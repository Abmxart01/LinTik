#include "audio.hpp"
#include "lintik.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

namespace lintik::audio {
namespace {

#ifdef _WIN32
const char *kMicType = "wasapi_input_capture";
const char *kDesktopType = "wasapi_output_capture";
#else
const char *kMicType = "pulse_input_capture";
const char *kDesktopType = "pulse_output_capture";
#endif

struct VoiceFilter {
    const char *id;
    const char *name;
    const char *settings;
};

// Processing order. The limiter is last so that nothing after it can clip.
const VoiceFilter kFilters[] = {
    {"noise_suppress_filter_v2", "LinTik Noise Removal", R"({"method":"rnnoise"})"},
    {"noise_gate_filter", "LinTik Noise Gate",
     R"({"open_threshold":-45.0,"close_threshold":-50.0,"attack_time":10,"hold_time":250,"release_time":150})"},
    {"basic_eq_filter", "LinTik Voice EQ", R"({"low":-3.0,"mid":0.0,"high":3.0})"},
    {"compressor_filter", "LinTik Compressor",
     R"({"ratio":3.0,"threshold":-18.0,"attack_time":6,"release_time":60,"output_gain":4.0})"},
    {"limiter_filter", "LinTik Limiter", R"({"threshold":-3.0,"release_time":60})"},
};

bool available(const char *id)
{
    return obs_source_get_display_name(id) != nullptr;
}

QStringList sourcesOfType(const char *type)
{
    struct Search {
        const char *type;
        QStringList names;
    } search{type, {}};
    obs_enum_sources(
        [](void *param, obs_source_t *source) {
            auto *s = static_cast<Search *>(param);
            if (qstrcmp(obs_source_get_unversioned_id(source), s->type) == 0)
                s->names << QString::fromUtf8(obs_source_get_name(source));
            return true;
        },
        &search);
    return search.names;
}

void removeFilters(obs_source_t *source)
{
    for (const VoiceFilter &f : kFilters) {
        if (obs_source_t *old = obs_source_get_filter_by_name(source, f.name)) {
            obs_source_filter_remove(source, old);
            obs_source_release(old);
        }
    }
}

/// Creates a source in the current scene unless one with this name exists.
bool addToScene(obs_scene_t *scene, const char *type, const char *name, obs_data_t *settings)
{
    if (obs_source_t *existing = obs_get_source_by_name(name)) {
        const bool present = obs_scene_find_source_recursive(scene, name) != nullptr;
        if (!present)
            obs_scene_add(scene, existing);
        obs_source_release(existing);
        return !present;
    }
    obs_source_t *source = obs_source_create(type, name, settings, nullptr);
    if (!source)
        return false;
    obs_scene_add(scene, source);
    obs_source_release(source);
    return true;
}

} // namespace

QStringList microphones()
{
    return sourcesOfType(kMicType);
}

QString enhanceVoice(const QString &microphone)
{
    obs_source_t *source = obs_get_source_by_name(microphone.toUtf8().constData());
    if (!source)
        return QStringLiteral("Choose a microphone first");
    removeFilters(source);
    QStringList skipped;
    for (const VoiceFilter &f : kFilters) {
        if (!available(f.id)) {
            skipped << QString::fromLatin1(f.name);
            continue;
        }
        obs_data_t *settings = obs_data_create_from_json(f.settings);
        obs_source_t *filter = obs_source_create_private(f.id, f.name, settings);
        obs_data_release(settings);
        if (filter) {
            obs_source_filter_add(source, filter);
            obs_source_release(filter);
        }
    }
    obs_source_release(source);
    obs_frontend_save();
    return skipped.isEmpty() ? QStringLiteral("Voice filters added to %1").arg(microphone)
                             : QStringLiteral("Added, but this OBS lacks: %1").arg(skipped.join(QStringLiteral(", ")));
}

QString removeEnhancement(const QString &microphone)
{
    obs_source_t *source = obs_get_source_by_name(microphone.toUtf8().constData());
    if (!source)
        return QStringLiteral("Choose a microphone first");
    removeFilters(source);
    obs_source_release(source);
    obs_frontend_save();
    return QStringLiteral("Voice filters removed from %1").arg(microphone);
}

namespace {

const char *kDucking = "LinTik Ducking";
const char *kMusicSources[] = {"LinTik Music", "LinTik Player", "LinTik Aeri"};

/// Removes the ducking filter from every music source.
void dropDucking()
{
    for (const char *name : kMusicSources) {
        obs_source_t *source = obs_get_source_by_name(name);
        if (!source)
            continue;
        if (obs_source_t *old = obs_source_get_filter_by_name(source, kDucking)) {
            obs_source_filter_remove(source, old);
            obs_source_release(old);
        }
        obs_source_release(source);
    }
}

} // namespace

QString duckMusic(const QString &microphone)
{
    if (microphone.isEmpty())
        return QStringLiteral("Choose a microphone first");
    if (!available("compressor_filter"))
        return QStringLiteral("This OBS has no compressor filter");
    dropDucking();
    obs_data_t *settings = obs_data_create_from_json(
        R"({"ratio":8.0,"threshold":-35.0,"attack_time":30,"release_time":600,"output_gain":0.0})");
    obs_data_set_string(settings, "sidechain_source", microphone.toUtf8().constData());
    QStringList done;
    for (const char *name : kMusicSources) {
        obs_source_t *source = obs_get_source_by_name(name);
        if (!source)
            continue;
        if (obs_source_t *filter = obs_source_create_private("compressor_filter", kDucking, settings)) {
            obs_source_filter_add(source, filter);
            obs_source_release(filter);
            done << QString::fromLatin1(name);
        }
        obs_source_release(source);
    }
    obs_data_release(settings);
    obs_frontend_save();
    return done.isEmpty() ? QStringLiteral("No music source yet: add the player or press Separate, then try again")
                          : QStringLiteral("Music now gets quieter while you talk: %1").arg(done.join(QStringLiteral(", ")));
}

QString removeDucking()
{
    dropDucking();
    obs_frontend_save();
    return QStringLiteral("Music keeps its volume while you talk");
}

QString addPlayer(const QString &url)
{
    if (!available("browser_source"))
        return QStringLiteral("This OBS has no Browser source");
    obs_source_t *current = obs_frontend_get_current_scene();
    obs_scene_t *scene = obs_scene_from_source(current);
    if (!scene) {
        obs_source_release(current);
        return QStringLiteral("No scene is selected");
    }
    obs_data_t *settings = obs_data_create();
    obs_data_set_string(settings, "url", url.toUtf8().constData());
    obs_data_set_int(settings, "width", 480);
    obs_data_set_int(settings, "height", 270);
    obs_data_set_bool(settings, "reroute_audio", true);
    obs_data_set_bool(settings, "shutdown", false);
    obs_data_set_bool(settings, "restart_when_active", false);
    // The overlay port can change between runs, so refresh an existing player.
    if (obs_source_t *existing = obs_get_source_by_name("LinTik Player")) {
        obs_source_update(existing, settings);
        obs_source_release(existing);
    }
    const bool added = addToScene(scene, "browser_source", "LinTik Player", settings);
    obs_data_release(settings);
    obs_source_release(current);
    obs_frontend_save();
    return added ? QStringLiteral("LinTik Player added to this scene. Place the video where you like.")
                 : QStringLiteral("LinTik Player is already in this scene");
}

QString separateSources()
{
    obs_source_t *current = obs_frontend_get_current_scene();
    obs_scene_t *scene = obs_scene_from_source(current);
    if (!scene) {
        obs_source_release(current);
        return QStringLiteral("No scene is selected");
    }
    QStringList added;
    // OBS's own global devices count, so nothing gets captured twice.
    if (microphones().isEmpty() && available(kMicType) && addToScene(scene, kMicType, "LinTik Mic", nullptr))
        added << QStringLiteral("LinTik Mic");
    if (sourcesOfType(kDesktopType).isEmpty() && available(kDesktopType) &&
        addToScene(scene, kDesktopType, "LinTik Computer Audio", nullptr))
        added << QStringLiteral("LinTik Computer Audio");
#ifdef _WIN32
    const QString player = settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("source")).toString();
    if (player == QStringLiteral("aeri") && available("wasapi_process_output_capture")) {
        obs_data_t *capture = obs_data_create();
        // "title:class:executable", matched by executable name (priority 2).
        obs_data_set_string(capture, "window", "::ytm-rs.exe");
        obs_data_set_int(capture, "priority", 2);
        if (addToScene(scene, "wasapi_process_output_capture", "LinTik Aeri", capture))
            added << QStringLiteral("LinTik Aeri");
        obs_data_release(capture);
    }
#endif
    obs_source_release(current);
    obs_frontend_save();
    return added.isEmpty() ? QStringLiteral("Already separated: check the audio mixer")
                           : QStringLiteral("Added to this scene: %1").arg(added.join(QStringLiteral(", ")));
}

} // namespace lintik::audio
