#include "obs-service.hpp"
#include "broadcast-dialog.hpp"
#include "event-bus.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QApplication>
#include <QJsonObject>
#include <QMetaObject>
#include <QString>
#include <QThread>
#include <QWidget>
#include <cstring>
#include <mutex>
#include <string>

namespace tiklite {
namespace {

const char *kSupportedVideoCodecs[] = {"h264", "hevc", nullptr};
const char *kSupportedAudioCodecs[] = {"aac", nullptr};

struct ServiceContext {
    std::mutex mu;
    std::string ingestUrl;
    std::string streamKey;
};

bool onServiceInitialize(void *data, obs_output_t *output)
{
    auto *ctx = static_cast<ServiceContext *>(data);

    // Reuse an already created live session (e.g., started via Start Streaming pre-flight dialog).
    auto existing = takeRpc(tiklite_get_live_session());
    if (existing.ok && existing.data.isObject()) {
        QJsonObject obj = existing.data.toObject();
        QString url = obj.value(QStringLiteral("ingest_url")).toString();
        QString key = obj.value(QStringLiteral("stream_key")).toString();
        if (!url.isEmpty() && !key.isEmpty()) {
            std::lock_guard<std::mutex> lock(ctx->mu);
            ctx->ingestUrl = url.toStdString();
            ctx->streamKey = key.toStdString();
            blog(LOG_INFO, "[tiklite] Attaching OBS output to active TikTok Live session.");
            return true;
        }
    }

    if (!tiklite_has_credential()) {
        const char *msg =
            "No TikTok Live account connected. Open OBS Settings -> Stream -> TikTok Live "
            "and click Connect Account.";
        blog(LOG_WARNING, "[tiklite] %s", msg);
        if (output) {
            obs_output_set_last_error(output, msg);
        }
        return false;
    }

    bool confirmed = false;
    QString url;
    QString key;

    auto promptUser = [&]() {
        auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
        BroadcastDialog dialog(parent);
        if (dialog.exec() == QDialog::Accepted) {
            confirmed = true;
            url = dialog.ingestUrl();
            key = dialog.streamKey();
        }
    };

    if (qApp && QThread::currentThread() == qApp->thread()) {
        promptUser();
    } else if (qApp) {
        QMetaObject::invokeMethod(qApp, promptUser, Qt::BlockingQueuedConnection);
    }

    if (!confirmed || url.isEmpty() || key.isEmpty()) {
        blog(LOG_INFO, "[tiklite] Broadcast start cancelled by user.");
        if (output) {
            obs_output_set_last_error(output, "TikTok Live broadcast start was cancelled.");
        }
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(ctx->mu);
        ctx->ingestUrl = url.toStdString();
        ctx->streamKey = key.toStdString();
    }

    blog(LOG_INFO, "[tiklite] TikTok Live session ready for OBS output.");
    return true;
}

} // namespace

bool isActiveObsServiceTikLite()
{
    obs_service_t *svc = obs_frontend_get_streaming_service();
    const char *type = svc ? obs_service_get_type(svc) : nullptr;
    return type && std::strcmp(type, kServiceTypeId) == 0;
}

void closeActiveBroadcastAsync()
{
    if (!tiklite_has_live_session())
        return;

    TaskPool::shared().submit([]() {
        auto res = takeRpc(tiklite_close_broadcast_fast(10));
        if (res.ok) {
            blog(LOG_INFO, "[tiklite] TikTok Live broadcast ended cleanly.");
        } else {
            blog(LOG_WARNING, "[tiklite] Broadcast close warning: %s",
                 res.error.toUtf8().constData());
        }
        if (!tiklite_has_live_session()) {
            EventBus::shared().emitBroadcastChanged(false, QString(), QString());
        }
    });
}

void registerObsService()
{
    struct obs_service_info info = {};
    info.id = kServiceTypeId;
    info.get_name = [](void *) -> const char * { return kServiceLabel; };
    info.create = [](obs_data_t *, obs_service_t *) -> void * { return new ServiceContext(); };
    info.destroy = [](void *data) { delete static_cast<ServiceContext *>(data); };
    info.initialize = onServiceInitialize;
    info.deactivate = [](void *data) {
        auto *ctx = static_cast<ServiceContext *>(data);
        {
            std::lock_guard<std::mutex> lock(ctx->mu);
            ctx->ingestUrl.clear();
            ctx->streamKey.clear();
        }
        closeActiveBroadcastAsync();
    };
    info.get_url = [](void *data) -> const char * {
        auto *ctx = static_cast<ServiceContext *>(data);
        thread_local std::string buf;
        std::lock_guard<std::mutex> lock(ctx->mu);
        buf = ctx->ingestUrl;
        return buf.c_str();
    };
    info.get_key = [](void *data) -> const char * {
        auto *ctx = static_cast<ServiceContext *>(data);
        thread_local std::string buf;
        std::lock_guard<std::mutex> lock(ctx->mu);
        buf = ctx->streamKey;
        return buf.c_str();
    };
    info.get_connect_info = [](void *data, uint32_t kind) -> const char * {
        auto *ctx = static_cast<ServiceContext *>(data);
        thread_local std::string urlBuf;
        thread_local std::string keyBuf;
        std::lock_guard<std::mutex> lock(ctx->mu);
        switch (static_cast<enum obs_service_connect_info>(kind)) {
        case OBS_SERVICE_CONNECT_INFO_SERVER_URL:
            urlBuf = ctx->ingestUrl;
            return urlBuf.c_str();
        case OBS_SERVICE_CONNECT_INFO_STREAM_KEY:
            keyBuf = ctx->streamKey;
            return keyBuf.c_str();
        default:
            return nullptr;
        }
    };
    info.get_defaults = [](obs_data_t *settings) {
        obs_data_set_default_string(settings, "service", kServiceLabel);
    };
    info.get_protocol = [](void *data) -> const char * {
        auto *ctx = static_cast<ServiceContext *>(data);
        if (ctx) {
            std::lock_guard<std::mutex> lock(ctx->mu);
            if (ctx->ingestUrl.rfind("rtmps://", 0) == 0) {
                return "RTMPS";
            }
        }
        return "RTMP";
    };
    info.get_output_type = [](void *) -> const char * { return "rtmp_output"; };
    info.get_supported_video_codecs = [](void *) -> const char ** { return kSupportedVideoCodecs; };
    info.get_supported_audio_codecs = [](void *) -> const char ** { return kSupportedAudioCodecs; };
    info.can_try_to_connect = [](void *) -> bool { return true; };

    obs_register_service(&info);
    blog(LOG_INFO, "[tiklite] Registered native OBS stream service '%s' (%s).", kServiceLabel,
         kServiceTypeId);
}

} // namespace tiklite
