#pragma once

#include <QObject>
#include <QString>

namespace tiklite {

class EventBus : public QObject {
    Q_OBJECT
public:
    static EventBus &shared();

    void emitProfileUpdated(QObject *origin = nullptr);
    void emitBroadcastChanged(bool live, const QString &ingestUrl, const QString &streamKey);
    void emitChatEvent(const QString &kind, const QString &user, const QString &text,
                       qint64 count, qint64 value);
    void emitUpdateStateChanged();

signals:
    void profileUpdated(QObject *origin);
    void broadcastChanged(bool live, const QString &ingestUrl, const QString &streamKey);
    void chatEvent(const QString &kind, const QString &user, const QString &text,
                   qint64 count, qint64 value);
    void updateStateChanged();

private:
    explicit EventBus(QObject *parent = nullptr);
};

} // namespace tiklite
