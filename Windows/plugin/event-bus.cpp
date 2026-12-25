#include "event-bus.hpp"

#include <QApplication>
#include <QMetaObject>
#include <QPointer>

namespace tiklite {

EventBus::EventBus(QObject *parent) : QObject(parent) {}

EventBus &EventBus::shared()
{
    static EventBus bus;
    return bus;
}

void EventBus::emitProfileUpdated(QObject *origin)
{
    if (!QApplication::instance())
        return;
    QPointer<QObject> src(origin);
    QMetaObject::invokeMethod(
        this, [this, src]() { emit profileUpdated(src.data()); }, Qt::QueuedConnection);
}

void EventBus::emitBroadcastChanged(bool live, const QString &ingestUrl, const QString &streamKey)
{
    if (!QApplication::instance())
        return;
    QMetaObject::invokeMethod(
        this,
        [this, live, ingestUrl, streamKey]() { emit broadcastChanged(live, ingestUrl, streamKey); },
        Qt::QueuedConnection);
}

void EventBus::emitChatEvent(const QString &kind, const QString &user,
                            const QString &text, qint64 count, qint64 value)
{
    if (!QApplication::instance())
        return;
    QMetaObject::invokeMethod(
        this,
        [this, kind, user, text, count, value]() {
            emit chatEvent(kind, user, text, count, value);
        },
        Qt::QueuedConnection);
}

void EventBus::emitUpdateStateChanged()
{
    if (!QApplication::instance())
        return;
    QMetaObject::invokeMethod(
        this, [this]() { emit updateStateChanged(); }, Qt::QueuedConnection);
}

} // namespace tiklite
