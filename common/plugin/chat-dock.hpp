#pragma once

#include <QPointer>
#include <QWidget>

namespace lintik {
class ChatView;
}

namespace tiklite {

/// Mounts the chat dock on the right side of OBS while TikTok Live is the active
/// streaming service, and follows the stream lifecycle. The connection itself
/// belongs to lintik::Hub.
class ChatDockController {
public:
    static ChatDockController &shared();

    void syncForService(bool isTikLiteActive, bool reveal = false);
    void onStreamingStarted();
    void onStreamingStopped();
    void shutdown();

private:
    void removeDock();

    QPointer<lintik::ChatView> view_;
    bool dockRegistered_ = false;
    bool shutdownStarted_ = false;
};

} // namespace tiklite
