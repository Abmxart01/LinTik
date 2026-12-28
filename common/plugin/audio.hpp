// Microphone clean-up filters and separate capture sources, built from OBS's own.
#pragma once

#include <QString>
#include <QStringList>

namespace lintik::audio {

/// Names of the microphone sources in this scene collection.
QStringList microphones();

/// Adds (or resets) the LinTik voice filters. Returns a line for the streamer.
QString enhanceVoice(const QString &microphone);
QString removeEnhancement(const QString &microphone);

/// Adds the Browser Source that plays YouTube requests to the current scene,
/// with its sound in the OBS mixer.
QString addPlayer(const QString &url);

/// Turns the music down while the streamer talks, on every music source that
/// exists. Returns a line for the streamer.
QString duckMusic(const QString &microphone);
QString removeDucking();

/// Makes sure mic, computer audio and music each have their own mixer source.
QString separateSources();

} // namespace lintik::audio
