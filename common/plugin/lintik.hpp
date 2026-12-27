#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

extern "C" {
char *lintik_call(const char *request);
void lintik_free(char *ptr);
}

namespace lintik {

/// Runs one core command. Returns the data, or null with *error set.
inline QJsonValue call(const char *cmd, QJsonObject args = {}, QString *error = nullptr)
{
    args.insert(QStringLiteral("cmd"), QString::fromLatin1(cmd));
    char *raw = lintik_call(QJsonDocument(args).toJson(QJsonDocument::Compact).constData());
    const QJsonObject reply = QJsonDocument::fromJson(QByteArray(raw)).object();
    lintik_free(raw);
    const bool ok = reply.value(QStringLiteral("ok")).toBool();
    if (error)
        *error = ok ? QString() : reply.value(QStringLiteral("error")).toString();
    return ok ? reply.value(QStringLiteral("data")) : QJsonValue();
}

inline QJsonObject settings()
{
    return call("get_settings").toObject();
}

} // namespace lintik
