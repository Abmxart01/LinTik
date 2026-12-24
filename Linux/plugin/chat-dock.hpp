#pragma once

#include <QPointer>
#include <QString>
#include <QWidget>
#include <atomic>

class QCheckBox;
class QLabel;
class QTextBrowser;
class QTimer;

namespace tiklite {

/// Ultra-lightweight Pure Qt6 TikTok Live Chat dock (zero Chromium / zero obs-browser).
/// Automatically resolves the connected TikTok account handle, connects when streaming starts,
/// disconnects cleanly when streaming stops, and caps history at 250 lines (~10 MB RAM).
class ChatDockWidget : public QWidget {
    Q_OBJECT
public:
    explicit ChatDockWidget(QWidget *parent = nullptr);
    ~ChatDockWidget() override;

    QSize sizeHint() const override;
    void refreshAccountHandle(bool forceFetch = false);
    void onStreamingStarted();
    void onStreamingStopped();
    void disconnectSafely();

private slots:
    void onPollTick();
    void onProfileUpdated(QObject *origin);

private:
    void buildLayout();
    void updateIdlePlaceholder();
    void resetToDefaultView();
    void beginChatConnection(const QString &handle);
    void appendSystemLine(const QString &text);
    void appendChatEvent(const QString &kind, const QString &user, const QString &text,
                         qint64 count, qint64 value);
    void scrollToBottomIfNeeded(bool wasAtBottom);
    bool isAtBottom() const;

    QLabel *statusLabel_ = nullptr;
    QLabel *statsLabel_ = nullptr;
    QCheckBox *showJoinsCheck_ = nullptr;
    QTextBrowser *chatFeed_ = nullptr;
    QTimer *pollTimer_ = nullptr;

    QString accountHandle_;
    QString lastStatus_;
    QString lastError_;
    bool active_ = false;
    bool streamLive_ = false;
    std::atomic<uint64_t> handleGen_{0};
};

/// Mounts the Pure Qt6 TikTok Live Chat dock on the right side of OBS whenever TikTok Live
/// is selected as the active streaming service.
class ChatDockController {
public:
    static ChatDockController &shared();

    void syncForService(bool isTikLiteActive, bool reveal = false);
    void onStreamingStarted();
    void onStreamingStopped();
    void shutdown();

private:
    ChatDockController() = default;
    void removeDock();

    QPointer<ChatDockWidget> view_;
    bool dockRegistered_ = false;
    bool shutdownStarted_ = false;
};

} // namespace tiklite
