#include "chat-dock.hpp"
#include "chat-view.hpp"
#include "hub.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QDockWidget>
#include <QMainWindow>

namespace tiklite {
namespace {
constexpr const char *kChatDockId = "tiklite_live_chat"; // unchanged so saved dock layouts survive
constexpr const char *kChatDockTitle = "LinTik Live Chat";
} // namespace

ChatDockController &ChatDockController::shared()
{
    static ChatDockController instance;
    return instance;
}

void ChatDockController::syncForService(bool isTikLiteActive, bool reveal)
{
    if (shutdownStarted_)
        return;
    // The dock is offered for any streaming service; reading chat does not need one.
    Q_UNUSED(isTikLiteActive);
    if (!dockRegistered_) {
        auto *view = new lintik::ChatView();
        if (!obs_frontend_add_dock_by_id(kChatDockId, kChatDockTitle, view)) {
            blog(LOG_WARNING, "[lintik] Failed to register the live chat dock.");
            delete view;
            return;
        }
        view_ = view;
        dockRegistered_ = true;
        auto *dock = qobject_cast<QDockWidget *>(view->parentWidget());
        auto *mainWin = static_cast<QMainWindow *>(obs_frontend_get_main_window());
        if (dock && mainWin) {
            dock->setFloating(false);
            mainWin->addDockWidget(Qt::RightDockWidgetArea, dock);
        }
    }
    if (reveal && view_) {
        if (auto *dock = qobject_cast<QDockWidget *>(view_->parentWidget())) {
            dock->show();
            dock->raise();
        }
    }
}

void ChatDockController::onStreamingStarted()
{
    if (shutdownStarted_)
        return;
    syncForService(true, true);
    lintik::Hub::shared().connectChat();
}

void ChatDockController::onStreamingStopped()
{
    if (!shutdownStarted_)
        lintik::Hub::shared().disconnectChat();
}

void ChatDockController::removeDock()
{
    if (!dockRegistered_)
        return;
    obs_frontend_remove_dock(kChatDockId);
    view_ = nullptr;
    dockRegistered_ = false;
}

void ChatDockController::shutdown()
{
    if (shutdownStarted_)
        return;
    shutdownStarted_ = true;
    removeDock();
}

} // namespace tiklite
