#include "hub.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QDateTime>

#include <memory>

namespace lintik {
namespace {

constexpr int kMusicChannel = 40; // OBS frontend uses 0-6; global sources are heard in every scene.
constexpr int kSoundChannel = 41;
// Higher channels are drawn on top, so this one covers the scene and transitions.
constexpr int kPrivacyChannel = 63;
constexpr size_t kHistoryMax = 1000;
const char *kMusicName = "LinTik Music";
const char *kSoundName = "LinTik Sounds";

Hub *g_hub = nullptr;

struct Source {
    obs_source_t *ptr;
    explicit Source(obs_source_t *p) : ptr(p) {}
    ~Source() { obs_source_release(ptr); }
    Source(const Source &) = delete;
    operator obs_source_t *() const { return ptr; }
};

obs_source_t *audioSource(const char *name)
{
    if (obs_source_t *existing = obs_get_source_by_name(name))
        return existing;
    return obs_source_create("ffmpeg_source", name, nullptr, nullptr);
}

void playFile(obs_source_t *source, int channel, const QString &uri)
{
    const bool remote = uri.startsWith(QStringLiteral("http://")) || uri.startsWith(QStringLiteral("https://"));
    obs_set_output_source(channel, source);
    obs_data_t *data = obs_data_create();
    obs_data_set_bool(data, "is_local_file", !remote);
    obs_data_set_string(data, remote ? "input" : "local_file", uri.toUtf8().constData());
    obs_data_set_bool(data, "looping", false);
    obs_data_set_bool(data, "restart_on_activate", false);
    obs_data_set_bool(data, "close_when_inactive", false);
    obs_data_set_bool(data, "clear_on_media_end", true);
    obs_source_update(source, data);
    obs_data_release(data);
    obs_source_media_restart(source);
}

obs_sceneitem_t *findItem(const QByteArray &name)
{
    Source current(obs_frontend_get_current_scene());
    obs_scene_t *scene = obs_scene_from_source(current);
    return scene ? obs_scene_find_source_recursive(scene, name.constData()) : nullptr;
}

} // namespace

Hub &Hub::shared()
{
    if (!g_hub)
        g_hub = new Hub();
    return *g_hub;
}

void Hub::destroy()
{
    delete g_hub;
    g_hub = nullptr;
}

Hub::Hub()
{
    pollTimer_.setInterval(150);
    playerTimer_.setInterval(400);
    retryTimer_.setSingleShot(true);
    connect(&pollTimer_, &QTimer::timeout, this, &Hub::poll);
    connect(&playerTimer_, &QTimer::timeout, this, &Hub::watchPlayer);
    connect(&retryTimer_, &QTimer::timeout, this, &Hub::openConnection);
    backgroundTimer_.setInterval(1000);
    connect(&backgroundTimer_, &QTimer::timeout, this, [this]() {
        const QJsonObject result = call("poll").toObject();
        const QJsonObject status = result.value(QStringLiteral("donation_status")).toObject();
        QStringList lines;
        for (auto it = status.begin(); it != status.end(); ++it)
            lines << QStringLiteral("%1: %2").arg(it.key(), it.value().toString());
        static QString musicState;
        const QString songs = result.value(QStringLiteral("music_state")).toString();
        if (songs != musicState) {
            musicState = songs;
            emit musicChanged();
        }
        // Only on change, so that a message about a bad input stays readable.
        const QString connection = lines.join(QStringLiteral("   "));
        static QString shown;
        if (connection != shown)
            emit donationStatus(shown = connection);
        for (const auto &v : result.value(QStringLiteral("inbox")).toArray()) {
            const QJsonObject item = v.toObject();
            append(item.value(QStringLiteral("event")).toObject());
            handleResult(item);
        }
        if (!result.value(QStringLiteral("notices")).toArray().isEmpty())
            handleResult(result);
    });
}

void Hub::start()
{
    ui_ = settings().value(QStringLiteral("ui")).toObject();
    backgroundTimer_.start();
}

void Hub::shutdown()
{
    stopped_ = true;
    backgroundTimer_.stop();
    disconnectChat();
    releaseSources();
}

void Hub::setUiSection(const QString &key, const QJsonObject &value)
{
    if (ui_.value(key).toObject() == value)
        return;
    ui_.insert(key, value);
    call("set_ui", {{QStringLiteral("value"), ui_}});
    emit uiChanged();
}

// ---------- Chat connection ----------

void Hub::connectChat(const QString &handle)
{
    if (stopped_)
        return;
    disconnectChat();
    wanted_ = true;
    retry_ = 0;
    handle_ = handle.trimmed();
    if (handle_.isEmpty())
        handle_ = ui_.value(QStringLiteral("account")).toObject().value(QStringLiteral("username")).toString().trimmed();
    call("reset_session");
    viewers_ = likes_ = 0;
    emit statsChanged();
    if (!handle_.isEmpty()) {
        openConnection();
        return;
    }
    if (!tiklite_has_credential()) {
        wanted_ = false;
        setStatus(QStringLiteral("error"), QStringLiteral("Connect a TikTok account in Settings > Stream, or enter a username."));
        return;
    }
    setStatus(QStringLiteral("connecting"), QStringLiteral("Loading account"));
    tiklite::TaskPool::shared().submit([]() {
        auto res = tiklite::takeRpc(tiklite_fetch_creator_status());
        const QString found = res.ok ? res.data.toObject().value(QStringLiteral("handle")).toString().trimmed() : QString();
        tiklite::TaskPool::shared().dispatchUi([found]() {
            Hub &hub = Hub::shared();
            if (!hub.wanted_ || !hub.handle_.isEmpty())
                return;
            if (found.isEmpty() || found == QStringLiteral("Unknown")) {
                hub.wanted_ = false;
                hub.setStatus(QStringLiteral("error"), QStringLiteral("Could not determine the connected TikTok username."));
                return;
            }
            hub.handle_ = found;
            hub.openConnection();
        });
    });
}

void Hub::openConnection()
{
    if (!wanted_ || stopped_)
        return;
    auto res = tiklite::takeRpc(tiklite_chat_connect(handle_.toUtf8().constData()));
    if (!res.ok) {
        wanted_ = false;
        setStatus(QStringLiteral("error"), res.error);
        return;
    }
    setStatus(QStringLiteral("connecting"));
    pollTimer_.start();
}

void Hub::disconnectChat()
{
    wanted_ = false;
    retryTimer_.stop();
    pollTimer_.stop();
    tiklite_chat_disconnect();
    setStatus(QStringLiteral("offline"));
}

void Hub::setStatus(const QString &status, const QString &detail)
{
    if (status == status_ && detail == detail_)
        return;
    status_ = status;
    detail_ = detail;
    emit statusChanged();
}

void Hub::poll()
{
    auto res = tiklite::takeRpc(tiklite_chat_poll());
    if (!res.ok || !res.data.isObject())
        return;
    const QJsonObject snap = res.data.toObject();
    const qint64 viewers = snap.value(QStringLiteral("viewer_count")).toInteger();
    const qint64 likes = snap.value(QStringLiteral("total_likes")).toInteger();
    if (viewers != viewers_ || likes != likes_) {
        viewers_ = viewers;
        likes_ = likes;
        emit statsChanged();
    }
    bool liked = false;
    for (const auto &v : snap.value(QStringLiteral("events")).toArray()) {
        // Likes only feed the top list; as chat lines they would bury the comments.
        if (v.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("like"))
            liked = true;
        else
            append(v.toObject());
    }
    handleResult(call("ingest", {{QStringLiteral("snapshot"), snap}}).toObject());
    if (liked)
        emit statsChanged();

    const QString status = snap.value(QStringLiteral("status")).toString();
    const QString error = snap.value(QStringLiteral("last_error")).toString();
    if (status == QStringLiteral("ended")) {
        disconnectChat();
        setStatus(QStringLiteral("ended"));
    } else if (!snap.value(QStringLiteral("active")).toBool()) {
        pollTimer_.stop();
        if (wanted_) {
            // The engine gave up; keep trying with capped backoff.
            const int delay = qMin(60, 5 << qMin(retry_++, 4));
            setStatus(QStringLiteral("reconnecting"), QStringLiteral("%1 Retrying in %2 s.").arg(error).arg(delay));
            retryTimer_.start(delay * 1000);
        } else {
            setStatus(status, error);
        }
    } else {
        if (status == QStringLiteral("connected"))
            retry_ = 0;
        setStatus(status, error);
    }
}

void Hub::append(const QJsonObject &event)
{
    // A connection that keeps retrying repeats itself; say each thing once.
    const auto text = [](const QJsonObject &o) { return o.value(QStringLiteral("text")).toString(); };
    const auto isSystem = [](const QJsonObject &o) { return o.value(QStringLiteral("kind")).toString() == QStringLiteral("system"); };
    if (isSystem(event) && !history_.empty() && isSystem(history_.back()) && text(history_.back()) == text(event))
        return;
    QJsonObject e = event;
    e.insert(QStringLiteral("time"), QDateTime::currentDateTime().toString(QStringLiteral("HH:mm")));
    history_.push_back(e);
    if (history_.size() > kHistoryMax)
        history_.pop_front();
    emit eventReceived(e);
}

void Hub::clearHistory()
{
    history_.clear();
    emit historyCleared();
}

bool Hub::isHighlighted(const QJsonObject &event) const
{
    const QJsonObject chat = ui_.value(QStringLiteral("chat")).toObject();
    const QString kind = event.value(QStringLiteral("kind")).toString();
    if (kind == QStringLiteral("donation"))
        return true;
    if (kind == QStringLiteral("gift"))
        return event.value(QStringLiteral("value")).toInteger() >= chat.value(QStringLiteral("gift_coins")).toInteger(100);
    if (kind != QStringLiteral("chat"))
        return false;
    const QString text = event.value(QStringLiteral("text")).toString() + QLatin1Char(' ') + event.value(QStringLiteral("user")).toString();
    const QStringList words = chat.value(QStringLiteral("highlight")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &w : words) {
        if (!w.trimmed().isEmpty() && text.contains(w.trimmed(), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

void Hub::handleResult(const QJsonObject &result)
{
    const QJsonArray notices = result.value(QStringLiteral("notices")).toArray();
    for (const auto &n : notices)
        append({{QStringLiteral("kind"), QStringLiteral("system")}, {QStringLiteral("text"), n.toString()}});
    for (const auto &a : result.value(QStringLiteral("actions")).toArray())
        runAction(a.toObject());
    if (!notices.isEmpty()) {
        emit musicChanged();
        if (!playing_)
            playNext();
    }
}

void Hub::testEvent(const QString &kind, const QString &text, qint64 count, qint64 value, const QString &user)
{
    const QJsonObject ev{{QStringLiteral("kind"), kind}, {QStringLiteral("user"), user},
                         {QStringLiteral("handle"), user}, {QStringLiteral("text"), text},
                         {QStringLiteral("count"), count}, {QStringLiteral("value"), value}};
    const QJsonObject result = call("test_event", {{QStringLiteral("event"), ev}}).toObject();
    append(result.value(QStringLiteral("event")).toObject());
    handleResult(result);
}

void Hub::outputTrigger(const char *trigger)
{
    handleResult(call("output", {{QStringLiteral("trigger"), QString::fromLatin1(trigger)}}).toObject());
}

// ---------- Automation ----------

void Hub::revertLater(const QString &key, int seconds, std::function<void()> undo)
{
    if (seconds <= 0)
        return;
    // A rule firing again extends the timer and keeps the original state to restore.
    if (QTimer *pending = reverts_.value(key)) {
        pending->start(seconds * 1000);
        return;
    }
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, key, timer, undo]() {
        reverts_.remove(key);
        timer->deleteLater();
        undo();
    });
    reverts_.insert(key, timer);
    timer->start(seconds * 1000);
}

void Hub::runAction(const QJsonObject &a)
{
    if (stopped_)
        return;
    const QString type = a.value(QStringLiteral("action")).toString();
    const QString target = a.value(QStringLiteral("target")).toString();
    const QByteArray name = target.toUtf8();
    const int revert = a.value(QStringLiteral("revert_sec")).toInt();
    bool done = false;

    if (type == QStringLiteral("play_sound")) {
        Source sound(audioSource(kSoundName));
        if (sound.ptr && !target.isEmpty()) {
            playFile(sound, kSoundChannel, target);
            done = true;
        }
    } else if (type == QStringLiteral("switch_scene")) {
        Source next(obs_get_source_by_name(name.constData()));
        if (next.ptr && obs_scene_from_source(next)) {
            Source current(obs_frontend_get_current_scene());
            const QByteArray previous(current.ptr ? obs_source_get_name(current) : "");
            obs_frontend_set_current_scene(next);
            revertLater(QStringLiteral("scene"), revert, [previous]() {
                Source back(obs_get_source_by_name(previous.constData()));
                if (back.ptr)
                    obs_frontend_set_current_scene(back);
            });
            done = true;
        }
    } else if (type.endsWith(QStringLiteral("_source"))) {
        if (obs_sceneitem_t *item = findItem(name)) {
            const bool was = obs_sceneitem_visible(item);
            const bool now = type == QStringLiteral("show_source") || (type == QStringLiteral("toggle_source") && !was);
            obs_sceneitem_set_visible(item, now);
            obs_sceneitem_addref(item);
            std::shared_ptr<obs_sceneitem_t> held(item, obs_sceneitem_release);
            revertLater(QStringLiteral("visible:") + target, revert, [held, was]() { obs_sceneitem_set_visible(held.get(), was); });
            done = true;
        }
    } else {
        Source source(obs_get_source_by_name(name.constData()));
        if (source.ptr) {
            done = true;
            if (type == QStringLiteral("set_volume")) {
                obs_source_set_volume(source, static_cast<float>(qBound(0, a.value(QStringLiteral("value")).toInt(), 100)) / 100.0f);
            } else if (type == QStringLiteral("mute") || type == QStringLiteral("unmute")) {
                const bool was = obs_source_muted(source);
                obs_source_set_muted(source, type == QStringLiteral("mute"));
                revertLater(QStringLiteral("mute:") + target, revert, [name, was]() {
                    Source again(obs_get_source_by_name(name.constData()));
                    if (again.ptr)
                        obs_source_set_muted(again, was);
                });
            } else if (type == QStringLiteral("restart_media")) {
                obs_source_media_restart(source);
            }
        }
    }
    blog(done ? LOG_INFO : LOG_WARNING, "[lintik] Rule '%s': %s '%s'%s",
         a.value(QStringLiteral("rule")).toString().toUtf8().constData(), type.toUtf8().constData(),
         name.constData(), done ? "" : " failed: target not found");
}

// ---------- Music player ----------

void Hub::playCurrent(const QJsonValue &request)
{
    emit musicChanged();
    if (!request.isObject()) {
        playing_ = false;
        playerTimer_.stop();
        obs_set_output_source(kMusicChannel, nullptr);
        return;
    }
    const QString uri = request.toObject().value(QStringLiteral("track")).toObject().value(QStringLiteral("uri")).toString();
    Source source(audioSource(kMusicName));
    if (!source.ptr) {
        blog(LOG_ERROR, "[lintik] Cannot create a media source; is the obs-ffmpeg plugin available?");
        stopMusic();
        return;
    }
    playing_ = true;
    paused_ = false;
    playFile(source, kMusicChannel, uri);
    applyMusicSettings();
    playerClock_.start();
    playerTimer_.start();
    blog(LOG_INFO, "[lintik] Playing: %s",
         request.toObject().value(QStringLiteral("track")).toObject().value(QStringLiteral("title")).toString().toUtf8().constData());
}

void Hub::playNext()
{
    if (!stopped_)
        playCurrent(call("music_advance"));
}

void Hub::watchPlayer()
{
    Source source(obs_get_source_by_name(kMusicName));
    if (!source.ptr) {
        stopMusic();
        return;
    }
    const obs_media_state state = obs_source_media_get_state(source);
    const qint64 age = playerClock_.elapsed();
    if (state == OBS_MEDIA_STATE_PLAYING) {
        failures_ = 0;
        return;
    }
    if (paused_ || age < 1500)
        return;
    const bool ended = state == OBS_MEDIA_STATE_ENDED || state == OBS_MEDIA_STATE_STOPPED;
    const bool failed = state == OBS_MEDIA_STATE_ERROR || (!ended && age > 20000);
    if (failed) {
        blog(LOG_WARNING, "[lintik] Track could not be played; skipping.");
        if (++failures_ >= 3) {
            failures_ = 0;
            stopMusic();
            return;
        }
    }
    if (ended || failed)
        playNext();
}

void Hub::skip()
{
    if (!call("player_control", {{QStringLiteral("action"), QStringLiteral("next")}}).toObject().value(QStringLiteral("handled")).toBool())
        playNext();
}

void Hub::togglePause()
{
    if (call("player_control", {{QStringLiteral("action"), QStringLiteral("toggle")}}).toObject().value(QStringLiteral("handled")).toBool())
        return;
    Source source(obs_get_source_by_name(kMusicName));
    if (!playing_ || !source.ptr)
        return;
    paused_ = !paused_;
    obs_source_media_play_pause(source, paused_);
    call("music_paused", {{QStringLiteral("paused"), paused_}});
    emit musicChanged();
}

void Hub::stopMusic()
{
    playing_ = false;
    paused_ = false;
    playerTimer_.stop();
    Source source(obs_get_source_by_name(kMusicName));
    if (source.ptr)
        obs_source_media_stop(source);
    obs_set_output_source(kMusicChannel, nullptr);
    call("music_stop");
    emit musicChanged();
}

void Hub::togglePrivacy()
{
    if (privacy_) {
        obs_set_output_source(kPrivacyChannel, nullptr);
        privacy_ = false;
    } else {
        obs_video_info video;
        if (!obs_get_video_info(&video))
            return;
        obs_data_t *data = obs_data_create();
        obs_data_set_int(data, "color", 0xFF1C1A18); // ABGR
        obs_data_set_int(data, "width", video.base_width);
        obs_data_set_int(data, "height", video.base_height);
        obs_source_t *cover =
            obs_source_create_private(obs_get_latest_input_type_id("color_source"), "LinTik Privacy", data);
        obs_data_release(data);
        if (cover) {
            obs_set_output_source(kPrivacyChannel, cover);
            obs_source_release(cover);
            privacy_ = true;
        }
    }
    const QString state = privacy_ ? QStringLiteral("Privacy screen ON: viewers see a blank screen")
                                   : QStringLiteral("Privacy screen off: viewers see your scene");
    append({{QStringLiteral("kind"), QStringLiteral("system")}, {QStringLiteral("text"), state}});
    emit privacyChanged(privacy_);
}

void Hub::applyMusicSettings()
{
    const QJsonObject music = settings().value(QStringLiteral("music")).toObject();
    // The local folder player and the YouTube player share these settings.
    for (const char *name : {kMusicName, "LinTik Player"}) {
        Source source(obs_get_source_by_name(name));
        if (!source.ptr)
            continue;
        obs_source_set_volume(source, static_cast<float>(qBound(0, music.value(QStringLiteral("volume")).toInt(60), 100)) / 100.0f);
        obs_source_set_monitoring_type(source, music.value(QStringLiteral("monitor")).toBool()
                                                   ? OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT
                                                   : OBS_MONITORING_TYPE_NONE);
    }
}

void Hub::releaseSources()
{
    // Pending reverts hold scene item references that must not outlive the scene collection.
    for (const auto &t : reverts_)
        delete t.data();
    reverts_.clear();
    if (playing_)
        stopMusic();
    if (privacy_)
        togglePrivacy();
    obs_set_output_source(kMusicChannel, nullptr);
    obs_set_output_source(kSoundChannel, nullptr);
}

} // namespace lintik
