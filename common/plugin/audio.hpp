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

/// Makes sure mic, computer audio and music each have their own mixer source.
QString separateSources();

} // namespace lintik::audio
