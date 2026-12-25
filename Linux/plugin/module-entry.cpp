#include "chat-dock.hpp"
#include "automation.hpp"
#include "obs-integration.hpp"
#include "obs-service.hpp"
#include "overlay-server.hpp"
#include "music-requests.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/platform.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QPointer>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("tiklite", "en-US")

namespace {

QPointer<tiklite::ObsIntegration> g_integration;
bool g_obsStreamedTikLite = false;

void handleFrontendEvent(enum obs_frontend_event event, void *)
{
    switch (event) {
    case OBS_FRONTEND_EVENT_FINISHED_LOADING:
        if (g_integration) {
            g_integration->bindMainWindow();
            g_integration->scheduleStartupUpdateCheck();
        }
        tiklite::ChatDockController::shared().syncForService(
            tiklite::isActiveObsServiceTikLite(), tiklite::isActiveObsServiceTikLite());
        break;
    case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
        if (g_integration) {
            g_integration->bindMainWindow();
        }
        tiklite::ChatDockController::shared().syncForService(
            tiklite::isActiveObsServiceTikLite(), false);
        break;
    case OBS_FRONTEND_EVENT_STREAMING_STARTING:
        g_obsStreamedTikLite = tiklite::isActiveObsServiceTikLite();
        if (g_integration) {
            g_integration->setObsStarting(true);
        }
        break;
    case OBS_FRONTEND_EVENT_STREAMING_STARTED:
        g_obsStreamedTikLite = tiklite::isActiveObsServiceTikLite();
        if (g_integration) {
            g_integration->setObsStarting(false);
            g_integration->setObsStreaming(true);
        }
        if (g_obsStreamedTikLite) {
            tiklite::ChatDockController::shared().onStreamingStarted();
        }
        break;
    case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
        if (g_integration) {
            g_integration->setObsStarting(false);
            g_integration->setObsStreaming(false);
        }
        break;
    case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
        if (g_integration) {
            g_integration->setObsStarting(false);
            g_integration->setObsStreaming(false);
        }
        tiklite::ChatDockController::shared().onStreamingStopped();
        if (g_obsStreamedTikLite || tiklite::isActiveObsServiceTikLite()) {
            tiklite::closeActiveBroadcastAsync();
        }
        g_obsStreamedTikLite = false;
        break;
    case OBS_FRONTEND_EVENT_EXIT:
        tiklite::ChatDockController::shared().shutdown();
        tiklite::OverlayServer::shared().shutdown();
        tiklite::MusicRequestManager::shared().shutdown();
        tiklite::TaskPool::shared().beginShutdown();
        if (tiklite_has_live_session()) {
            tiklite::takeRpc(tiklite_close_broadcast_fast(3));
        }
        if (g_integration && qApp) {
            qApp->removeEventFilter(g_integration);
            delete g_integration;
        }
        tiklite::TaskPool::shared().shutdownAndDrain(2000);
        break;
    default:
        break;
    }
}

void initProfileStorage()
{
    char *rawPath = obs_module_config_path("profile.json");
    if (!rawPath) {
        tiklite::takeRpc(tiklite_init(""));
        return;
    }

    QFileInfo fi(QString::fromUtf8(rawPath));
    QDir(fi.absolutePath()).mkpath(QStringLiteral("."));
    tiklite::takeRpc(tiklite_init(rawPath));
    bfree(rawPath);
}

} // namespace

const char *obs_module_name(void)
{
    return "LinTik";
}

const char *obs_module_description(void)
{
    return "TikTok LIVE streaming tools for OBS Studio";
}

bool obs_module_load(void)
{
    tiklite::TaskPool::shared().start();
    initProfileStorage();

    // Crash recovery: silently close any leftover TikTok room if OBS previously crashed while live.
    tiklite::TaskPool::shared().submit([]() {
        if (tiklite_recover_orphaned()) {
            blog(LOG_INFO, "[tiklite] Recovered and closed an orphaned broadcast from a previous session.");
        }
    });

    tiklite::MusicRequestManager::shared();
    tiklite::AutomationManager::shared();

    if (!tiklite::OverlayServer::shared().start()) {
        blog(LOG_WARNING, "[lintik] Public overlay server unavailable: %s",
             tiklite::OverlayServer::shared().lastError().toUtf8().constData());
    }

    tiklite::registerObsService();
    obs_frontend_add_event_callback(handleFrontendEvent, nullptr);

    if (qApp) {
        g_integration = new tiklite::ObsIntegration(qApp);
        qApp->installEventFilter(g_integration);
    }

    blog(LOG_INFO, "[tiklite] Plugin loaded.");
    return true;
}

void obs_module_unload(void)
{
    tiklite::ChatDockController::shared().shutdown();
    tiklite::OverlayServer::shared().shutdown();
    tiklite::MusicRequestManager::shared().shutdown();
    tiklite::TaskPool::shared().beginShutdown();
    obs_frontend_remove_event_callback(handleFrontendEvent, nullptr);
    if (g_integration && qApp) {
        qApp->removeEventFilter(g_integration);
        delete g_integration;
    }
    tiklite::TaskPool::shared().shutdownAndDrain(2000);
    blog(LOG_INFO, "[tiklite] Plugin unloaded.");
}
