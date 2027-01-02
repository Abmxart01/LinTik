#include "chat-dock.hpp"
#include "event-bus.hpp"
#include "hub.hpp"
#include "hud.hpp"
#include "window.hpp"
#include "obs-integration.hpp"
#include "obs-service.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QMainWindow>
#include <QPointer>
#include <QUuid>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("lintik", "en-US")

namespace {

QPointer<tiklite::ObsIntegration> g_integration;
bool g_obsStreamedTikLite = false;

struct Hotkey {
    const char *id;
    const char *title;
    void (*run)();
    obs_hotkey_id handle = OBS_INVALID_HOTKEY_ID;
};

void flipHud(const char *key)
{
    lintik::Hud::setValue(QString::fromLatin1(key), !lintik::Hud::config().value(QString::fromLatin1(key)).toBool());
}

Hotkey g_hotkeys[] = {
    {"lintik.privacy", "LinTik: Privacy screen on/off", [] { lintik::Hub::shared().togglePrivacy(); }},
    {"lintik.hud.visible", "LinTik: Show/hide streamer HUD", [] { flipHud("visible"); }},
    {"lintik.hud.click_through", "LinTik: Toggle HUD click-through", [] { flipHud("click_through"); }},
    {"lintik.music.pause", "LinTik: Pause/resume music", [] { lintik::Hub::shared().togglePause(); }},
    {"lintik.music.skip", "LinTik: Skip song", [] { lintik::Hub::shared().skip(); }},
};

void saveHotkeys(obs_data_t *save, bool saving, void *)
{
    for (const Hotkey &k : g_hotkeys) {
        if (saving) {
            obs_data_array_t *bindings = obs_hotkey_save(k.handle);
            obs_data_set_array(save, k.id, bindings);
            obs_data_array_release(bindings);
        } else {
            obs_data_array_t *bindings = obs_data_get_array(save, k.id);
            obs_hotkey_load(k.handle, bindings);
            obs_data_array_release(bindings);
        }
    }
}

void registerHotkeys()
{
    for (Hotkey &k : g_hotkeys) {
        k.handle = obs_hotkey_register_frontend(
            k.id, k.title,
            [](void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
                if (!pressed || !qApp)
                    return;
                auto run = static_cast<Hotkey *>(data)->run;
                // Hotkeys fire on OBS's hotkey thread.
                tiklite::TaskPool::shared().dispatchUi([run]() { run(); });
            },
            &k);
    }
    obs_frontend_add_save_callback(saveHotkeys, nullptr);
}

// Adds TikTok's own message page as one of OBS's Custom Browser Docks, once. The
// streamer signs in inside the dock; LinTik's sign-in is not used. OBS reads the
// list after loading plugins, so this must run from obs_module_load.
void addDirectMessageDock()
{
    // OBS 31 moved docks to the user config. Looked up at run time so a build made
    // against older headers still writes the right file.
    using Getter = config_t *(*)();
    QLibrary api(QStringLiteral("obs-frontend-api"), 0);
    auto get = reinterpret_cast<Getter>(api.resolve("obs_frontend_get_user_config"));
    if (!get)
        get = reinterpret_cast<Getter>(api.resolve("obs_frontend_get_global_config"));
    config_t *config = get ? get() : nullptr;
    if (!config || config_get_bool(config, "LinTik", "DmDockAdded"))
        return;

    const char *raw = config_get_string(config, "BasicWindow", "ExtraBrowserDocks");
    const QByteArray saved(raw ? raw : "");
    const QJsonDocument doc = QJsonDocument::fromJson(saved);
    // A list we cannot read is left alone rather than overwritten.
    if (!saved.isEmpty() && !doc.isArray())
        return;

    QJsonArray docks = doc.array();
    const QString url = QStringLiteral("https://www.tiktok.com/messages");
    bool present = false;
    for (const QJsonValue &dock : docks)
        present = present || dock.toObject().value(QStringLiteral("url")).toString().startsWith(url);
    if (!present) {
        docks.append(QJsonObject{{QStringLiteral("title"), QStringLiteral("DM TikTok")},
                                 {QStringLiteral("url"), url},
                                 {QStringLiteral("uuid"), QUuid::createUuid().toString(QUuid::WithoutBraces)}});
        config_set_string(config, "BasicWindow", "ExtraBrowserDocks",
                          QJsonDocument(docks).toJson(QJsonDocument::Compact).constData());
    }
    config_set_bool(config, "LinTik", "DmDockAdded", true);
    config_save_safe(config, "tmp", nullptr);
}

void shutdownLinTik()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    obs_frontend_remove_save_callback(saveHotkeys, nullptr);
    for (const Hotkey &k : g_hotkeys)
        obs_hotkey_unregister(k.handle);
    tiklite::ChatDockController::shared().shutdown();
    lintik::MainWindow::destroy();
    lintik::Hud::destroy();
    lintik::Hub::shared().shutdown();
    lintik::Hub::destroy();
    lintik::call("server_stop");
}

void handleFrontendEvent(enum obs_frontend_event event, void *)
{
    switch (event) {
    case OBS_FRONTEND_EVENT_FINISHED_LOADING:
        if (g_integration) {
            g_integration->bindMainWindow();
        }
        tiklite::ChatDockController::shared().syncForService(
            tiklite::isActiveObsServiceTikLite(), tiklite::isActiveObsServiceTikLite());
        obs_frontend_add_tools_menu_item("LinTik", [](void *) {
            lintik::MainWindow::open(static_cast<QMainWindow *>(obs_frontend_get_main_window()));
        }, nullptr);
        lintik::Hud::shared().apply();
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
        lintik::Hub::shared().outputTrigger("stream_started");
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
        lintik::Hub::shared().outputTrigger("stream_stopped");
        tiklite::ChatDockController::shared().onStreamingStopped();
        if (g_obsStreamedTikLite || tiklite::isActiveObsServiceTikLite()) {
            tiklite::closeActiveBroadcastAsync();
        }
        g_obsStreamedTikLite = false;
        break;
    case OBS_FRONTEND_EVENT_RECORDING_STARTED:
        lintik::Hub::shared().outputTrigger("record_started");
        break;
    case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
        lintik::Hub::shared().outputTrigger("record_stopped");
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
        lintik::Hub::shared().releaseSources();
        break;
    case OBS_FRONTEND_EVENT_EXIT:
        shutdownLinTik();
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

QString configFile(const char *name)
{
    char *raw = obs_module_config_path(name);
    const QString path = raw ? QString::fromUtf8(raw) : QString();
    bfree(raw);
    return path;
}

void initProfileStorage()
{
    const QString profile = configFile("profile.json");
    if (profile.isEmpty()) {
        tiklite::takeRpc(tiklite_init(""));
        return;
    }
    const QDir dir = QFileInfo(profile).absoluteDir();
    dir.mkpath(QStringLiteral("."));
    // Carry the TikTok sign-in and presets over from TikLite. The original stays in place.
    const QString old = dir.absoluteFilePath(QStringLiteral("../tiklite/profile.json"));
    if (!QFile::exists(profile) && QFile::exists(old) && QFile::copy(old, profile))
        blog(LOG_INFO, "[lintik] Imported the TikLite profile.");
    tiklite::takeRpc(tiklite_init(profile.toUtf8().constData()));
}

void initLinTik()
{
    QString error;
    lintik::call("init", {{QStringLiteral("path"), configFile("lintik.json")}}, &error);
    if (!error.isEmpty())
        blog(LOG_WARNING, "[lintik] Settings: %s", error.toUtf8().constData());
    const QJsonValue server = lintik::call("server_start", {}, &error);
    if (error.isEmpty())
        blog(LOG_INFO, "[lintik] Overlay server on http://127.0.0.1:%d/overlay", server.toObject().value(QStringLiteral("port")).toInt());
    else
        blog(LOG_WARNING, "[lintik] Overlay server: %s", error.toUtf8().constData());
    lintik::Hub::shared().start();
    QObject::connect(&tiklite::EventBus::shared(), &tiklite::EventBus::profileUpdated, &lintik::Hub::shared(),
                     []() { lintik::Hub::shared().disconnectChat(); });
}

} // namespace

const char *obs_module_name(void)
{
    return "LinTik";
}

const char *obs_module_description(void)
{
    return "TikTok Live streaming toolkit for OBS Studio";
}

bool obs_module_load(void)
{
    tiklite::TaskPool::shared().start();
    if (obs_get_module("tiklite")) {
        blog(LOG_ERROR, "[lintik] TikLite is still installed. Remove it, then restart OBS.");
        return false;
    }
    initProfileStorage();
    initLinTik();
    registerHotkeys();
    addDirectMessageDock();

    // Crash recovery: silently close any leftover TikTok room if OBS previously crashed while live.
    tiklite::TaskPool::shared().submit([]() {
        if (tiklite_recover_orphaned()) {
            blog(LOG_INFO, "[lintik] Recovered and closed an orphaned broadcast from a previous session.");
        }
    });

    tiklite::registerObsService();
    obs_frontend_add_event_callback(handleFrontendEvent, nullptr);

    if (qApp) {
        g_integration = new tiklite::ObsIntegration(qApp);
        qApp->installEventFilter(g_integration);
    }

    blog(LOG_INFO, "[lintik] Plugin loaded.");
    return true;
}

void obs_module_unload(void)
{
    shutdownLinTik();
    tiklite::TaskPool::shared().beginShutdown();
    obs_frontend_remove_event_callback(handleFrontendEvent, nullptr);
    if (g_integration && qApp) {
        qApp->removeEventFilter(g_integration);
        delete g_integration;
    }
    tiklite::TaskPool::shared().shutdownAndDrain(2000);
    blog(LOG_INFO, "[lintik] Plugin unloaded.");
}
