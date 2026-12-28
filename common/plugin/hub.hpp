#pragma once

#include "lintik.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <deque>
#include <functional>

namespace lintik {

/// The single owner of the TikTok chat connection, the music player and the
/// automation executor. Every view listens to it, so there is never a second
/// connection. UI thread only.
class Hub : public QObject {
    Q_OBJECT
public:
    static Hub &shared();
    static void destroy();

    void start();
    void shutdown();

    /// Empty handle: use the override from settings, else the signed-in account.
    void connectChat(const QString &handle = QString());
    void disconnectChat();

    void testEvent(const QString &kind, const QString &text, qint64 count = 1, qint64 value = 1,
                   const QString &user = QStringLiteral("Test viewer"));
    /// Covers the whole program output with a dark screen, in every scene.
    void togglePrivacy();
    bool privacyOn() const { return privacy_; }
    void outputTrigger(const char *trigger);
    void runAction(const QJsonObject &action);

    // Music
    void playNext();
    /// Skip button and hotkey: skips in whichever player is selected.
    void skip();
    void togglePause();
    void stopMusic();
    void applyMusicSettings();
    void releaseSources();

    // UI settings (HUD, chat view); persisted by the core.
    QJsonObject ui() const { return ui_; }
    void setUiSection(const QString &key, const QJsonObject &value);

    const std::deque<QJsonObject> &history() const { return history_; }
    void clearHistory();
    bool isHighlighted(const QJsonObject &event) const;

    QString status() const { return status_; }
    QString statusDetail() const { return detail_; }
    QString handle() const { return handle_; }
    qint64 viewers() const { return viewers_; }
    qint64 likes() const { return likes_; }

signals:
    void privacyChanged(bool on);
    void eventReceived(const QJsonObject &event);
    void statsChanged();
    void statusChanged();
    void musicChanged();
    void historyCleared();
    void uiChanged();
    void donationStatus(const QString &text);

private:
    Hub();
    void poll();
    void openConnection();
    void append(const QJsonObject &event);
    void handleResult(const QJsonObject &result);
    void setStatus(const QString &status, const QString &detail = QString());
    void watchPlayer();
    void playCurrent(const QJsonValue &request);
    void revertLater(const QString &key, int seconds, std::function<void()> undo);

    QTimer pollTimer_;
    QTimer retryTimer_;
    QTimer playerTimer_;
    QTimer backgroundTimer_;
    QElapsedTimer playerClock_;
    QHash<QString, QPointer<QTimer>> reverts_;
    std::deque<QJsonObject> history_;
    QJsonObject ui_;
    QString handle_;
    QString status_ = QStringLiteral("offline");
    QString detail_;
    qint64 viewers_ = 0;
    qint64 likes_ = 0;
    int retry_ = 0;
    int failures_ = 0;
    bool wanted_ = false;
    bool playing_ = false;
    bool privacy_ = false;
    bool paused_ = false;
    bool stopped_ = false;
};

} // namespace lintik
