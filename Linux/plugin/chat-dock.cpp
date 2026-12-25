#include "chat-dock.hpp"
#include "automation.hpp"
#include "event-bus.hpp"
#include "obs-service.hpp"
#include "overlay-server.hpp"
#include "music-requests.hpp"
#include "streamer-hud.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QApplication>
#include <QCheckBox>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMainWindow>
#include <QMetaObject>
#include <QScrollBar>
#include <QPushButton>
#include <QTextBrowser>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <array>

namespace tiklite {
namespace {

constexpr const char *kChatDockId = "tiklite_live_chat";
constexpr const char *kChatDockTitle = "TikTok Live Chat";
constexpr int kMaxChatLines = 250;
constexpr int kPollIntervalMs = 160;

QString pickUserColor(const QString &name)
{
    static constexpr std::array<const char *, 8> kPalette = {
        "#7dd3fc", // sky
        "#86efac", // green
        "#fcd34d", // amber
        "#f9a8d4", // pink
        "#c4b5fd", // violet
        "#fdba74", // orange
        "#5eead4", // teal
        "#fca5a5", // coral
    };
    uint32_t h = 2166136261u;
    for (QChar ch : name) {
        h ^= ch.unicode();
        h *= 16777619u;
    }
    return QString::fromLatin1(kPalette[h % kPalette.size()]);
}

QString formatCompactNumber(qint64 n)
{
    if (n >= 1000000)
        return QString::number(static_cast<double>(n) / 1000000.0, 'f', 1) + QStringLiteral("M");
    if (n >= 10000)
        return QString::number(static_cast<double>(n) / 1000.0, 'f', 1) + QStringLiteral("K");
    return QString::number(n);
}

} // namespace

ChatDockWidget::ChatDockWidget(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("tikliteChatDockView"));
    setMinimumSize(240, 240);

    buildLayout();

    pollTimer_ = new QTimer(this);
    pollTimer_->setInterval(kPollIntervalMs);
    connect(pollTimer_, &QTimer::timeout, this, &ChatDockWidget::onPollTick);

    connect(&EventBus::shared(), &EventBus::profileUpdated, this,
            &ChatDockWidget::onProfileUpdated);

    refreshAccountHandle(false);
}

ChatDockWidget::~ChatDockWidget()
{
    disconnectSafely();
}

QSize ChatDockWidget::sizeHint() const
{
    return QSize(310, 560);
}

void ChatDockWidget::disconnectSafely()
{
    if (pollTimer_) {
        pollTimer_->stop();
    }
    if (active_) {
        tiklite_chat_disconnect();
        active_ = false;
    }
}

void ChatDockWidget::buildLayout()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // Live status and event filters
    auto *metaRow = new QHBoxLayout();
    metaRow->setContentsMargins(0, 0, 0, 0);
    metaRow->setSpacing(8);

    statusLabel_ = new QLabel(QStringLiteral("Offline"), this);
    statusLabel_->setStyleSheet(QStringLiteral("font-weight: bold;"));
    metaRow->addWidget(statusLabel_);

    statsLabel_ = new QLabel(QStringLiteral("Viewers: 0  |  Likes: 0"), this);
    metaRow->addWidget(statsLabel_);
    metaRow->addStretch();

    showJoinsCheck_ = new QCheckBox(QStringLiteral("Joins"), this);
    showJoinsCheck_->setChecked(false);
    showJoinsCheck_->setToolTip(QStringLiteral("Show viewer join messages in chat"));
    metaRow->addWidget(showJoinsCheck_);
    root->addLayout(metaRow);

    // Keep desktop HUD actions on their own row so the status line remains compact.
    auto *hudRow = new QHBoxLayout();
    hudRow->setContentsMargins(0, 0, 0, 2);
    hudRow->setSpacing(6);

    auto *hudInfo = new QLabel(QStringLiteral("Desktop HUD"), this);
    hudInfo->setStyleSheet(QStringLiteral("color: palette(mid); font-size: 11px;"));
    hudRow->addWidget(hudInfo);
    hudRow->addStretch();

    auto *hudButton = new QPushButton(QStringLiteral("Show HUD"), this);
    hudButton->setToolTip(QStringLiteral("Show or hide the private desktop chat HUD."));
    hudButton->setCursor(Qt::PointingHandCursor);
    connect(hudButton, &QPushButton::clicked, this, []() {
        StreamerHudController::shared().toggleVisibility();
    });
    hudRow->addWidget(hudButton);

    auto *clickThroughButton = new QPushButton(
        StreamerHudController::shared().isClickThrough()
            ? QStringLiteral("Pass clicks: On")
            : QStringLiteral("Pass clicks: Off"), this);
    clickThroughButton->setToolTip(QStringLiteral(
        "Toggle mouse click-through for the Streamer HUD. Use this dock to turn it off again."));
    clickThroughButton->setCursor(Qt::PointingHandCursor);
    connect(clickThroughButton, &QPushButton::clicked, this, [clickThroughButton]() {
        const bool enabled = StreamerHudController::shared().toggleClickThrough();
        clickThroughButton->setText(enabled ? QStringLiteral("Pass clicks: On")
                                            : QStringLiteral("Pass clicks: Off"));
    });
    hudRow->addWidget(clickThroughButton);
    auto *overlayRow = new QHBoxLayout();
    overlayRow->setContentsMargins(0, 0, 0, 2);
    overlayRow->setSpacing(6);

    auto *overlayButton = new QPushButton(QStringLiteral("Public Overlay URL"), this);
    overlayButton->setToolTip(QStringLiteral("Start the local Browser Source overlay and copy its URL."));
    overlayButton->setCursor(Qt::PointingHandCursor);
    connect(overlayButton, &QPushButton::clicked, this, [this]() {
        OverlayServer::shared().showSetup(this);
    });
    overlayRow->addWidget(overlayButton);

    auto *cssButton = new QPushButton(QStringLiteral("Custom CSS"), this);
    cssButton->setToolTip(QStringLiteral("Edit public overlay CSS independently for each widget."));
    cssButton->setCursor(Qt::PointingHandCursor);
    connect(cssButton, &QPushButton::clicked, this, [this]() {
        OverlayServer::shared().showEditor(this);
    });
    overlayRow->addWidget(cssButton);

    auto *musicButton = new QPushButton(QStringLiteral("Music Requests"), this);
    musicButton->setToolTip(QStringLiteral("Review chat song requests and play approved local tracks through OBS."));
    musicButton->setCursor(Qt::PointingHandCursor);
    connect(musicButton, &QPushButton::clicked, this, [this]() {
        showMusicRequestDialog(this);
    });
    overlayRow->addWidget(musicButton);

    auto *automationButton = new QPushButton(QStringLiteral("Automation"), this);
    automationButton->setToolTip(QStringLiteral("Configure event-based OBS scene switching."));
    automationButton->setCursor(Qt::PointingHandCursor);
    connect(automationButton, &QPushButton::clicked, this, [this]() {
        showAutomationDialog(this);
    });
    overlayRow->addWidget(automationButton);
    overlayRow->addStretch();
    root->addLayout(overlayRow);

    // Pure Qt6 chat feed (hard-capped at 250 lines to keep memory usage flat)
    chatFeed_ = new QTextBrowser(this);
    chatFeed_->setReadOnly(true);
    chatFeed_->setOpenExternalLinks(false);
    chatFeed_->setOpenLinks(false);
    chatFeed_->document()->setMaximumBlockCount(kMaxChatLines);
    chatFeed_->document()->setDefaultStyleSheet(
        QStringLiteral("p { margin: 2px 0; line-height: 1.35; }"));
    chatFeed_->setStyleSheet(QStringLiteral(
        "QScrollBar:vertical { width: 6px; background: transparent; }"
        "QScrollBar::handle:vertical { background: rgba(255,255,255,0.22); border-radius: 3px; min-height: 24px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"));
    root->addWidget(chatFeed_, 1);

    updateIdlePlaceholder();
}

void ChatDockWidget::updateIdlePlaceholder()
{
    if (!tiklite_has_credential()) {
        chatFeed_->setPlaceholderText(QStringLiteral(
            "Connect your TikTok account in Settings > Stream > TikTok Live."));
    } else if (!accountHandle_.isEmpty()) {
        chatFeed_->setPlaceholderText(
            QStringLiteral("Ready (@%1). Chat connects automatically when you start streaming.")
                .arg(accountHandle_));
    } else {
        chatFeed_->setPlaceholderText(
            QStringLiteral("Chat connects automatically when you start streaming."));
    }
}

void ChatDockWidget::refreshAccountHandle(bool forceFetch)
{
    const uint64_t gen = ++handleGen_;

    if (!tiklite_has_credential()) {
        accountHandle_.clear();
        if (active_) {
            resetToDefaultView();
        } else {
            updateIdlePlaceholder();
        }
        return;
    }

    if (!forceFetch) {
        auto cached = takeRpc(tiklite_get_cached_status());
        if (cached.ok && cached.data.isObject()) {
            const QString handle =
                cached.data.toObject().value(QStringLiteral("handle")).toString().trimmed();
            if (!handle.isEmpty() && handle != QStringLiteral("Unknown")) {
                accountHandle_ = handle;
                updateIdlePlaceholder();
                return;
            }
        }
    } else {
        accountHandle_.clear();
        updateIdlePlaceholder();
    }

    // Automatically resolve the connected TikTok @handle in the background
    // (works seamlessly for existing v1.0.0 users upgrading with an already-saved account).
    QPointer<ChatDockWidget> self(this);
    TaskPool::shared().submit([self, gen]() {
        auto res = takeRpc(tiklite_fetch_creator_status());
        if (!res.ok || !res.data.isObject())
            return;
        const QString handle =
            res.data.toObject().value(QStringLiteral("handle")).toString().trimmed();
        if (handle.isEmpty() || handle == QStringLiteral("Unknown"))
            return;

        TaskPool::shared().dispatchUi([self, gen, handle]() {
            if (!self || self->handleGen_.load() != gen || !tiklite_has_credential())
                return;
            self->accountHandle_ = handle;
            self->updateIdlePlaceholder();
        });
    });
}

void ChatDockWidget::onProfileUpdated(QObject *)
{
    // Account connected, disconnected, or switched: clear old handle and resolve the new one.
    refreshAccountHandle(true);
}

void ChatDockWidget::onStreamingStarted()
{
    streamLive_ = true;
    disconnectSafely();
    chatFeed_->clear();
    statsLabel_->setText(QStringLiteral("Viewers: 0  |  Likes: 0"));
    statusLabel_->setText(QStringLiteral("Connecting..."));

    // Inspect cached creator status in case Settings just fetched a fresh handle.
    if (accountHandle_.isEmpty()) {
        auto cached = takeRpc(tiklite_get_cached_status());
        if (cached.ok && cached.data.isObject()) {
            const QString handle =
                cached.data.toObject().value(QStringLiteral("handle")).toString().trimmed();
            if (!handle.isEmpty() && handle != QStringLiteral("Unknown")) {
                accountHandle_ = handle;
            }
        }
    }

    if (!accountHandle_.isEmpty()) {
        beginChatConnection(accountHandle_);
        return;
    }

    // Handle not fetched yet (e.g., user went live immediately after launching OBS):
    // resolve it first on the background worker, then connect live chat automatically.
    appendSystemLine(QStringLiteral("Loading connected TikTok account..."));
    QPointer<ChatDockWidget> self(this);
    TaskPool::shared().submit([self]() {
        QString resolvedHandle;
        auto res = takeRpc(tiklite_fetch_creator_status());
        if (res.ok && res.data.isObject()) {
            const QString h =
                res.data.toObject().value(QStringLiteral("handle")).toString().trimmed();
            if (!h.isEmpty() && h != QStringLiteral("Unknown")) {
                resolvedHandle = h;
            }
        }
        TaskPool::shared().dispatchUi([self, resolvedHandle]() {
            if (!self || !self->streamLive_)
                return;
            if (!resolvedHandle.isEmpty()) {
                self->accountHandle_ = resolvedHandle;
                self->updateIdlePlaceholder();
            }
            if (!self->accountHandle_.isEmpty()) {
                self->beginChatConnection(self->accountHandle_);
            } else {
                self->statusLabel_->setText(QStringLiteral("Error"));
                self->appendSystemLine(
                    QStringLiteral("Could not determine connected TikTok username."));
            }
        });
    });
}

void ChatDockWidget::resetToDefaultView()
{
    disconnectSafely();
    lastStatus_ = QStringLiteral("offline");
    lastError_.clear();
    statusLabel_->setText(QStringLiteral("Offline"));
    statsLabel_->setText(QStringLiteral("Viewers: 0  |  Likes: 0"));
    chatFeed_->clear();
    updateIdlePlaceholder();
}

void ChatDockWidget::onStreamingStopped()
{
    streamLive_ = false;
    resetToDefaultView();
}

void ChatDockWidget::beginChatConnection(const QString &handle)
{
    QByteArray u = handle.toUtf8();
    blog(LOG_INFO, "[tiklite] Connecting live chat for @%s...", u.constData());
    auto res = takeRpc(tiklite_chat_connect(u.constData()));
    if (!res.ok) {
        blog(LOG_WARNING, "[tiklite] Live chat connect failed: %s",
             res.error.toUtf8().constData());
        statusLabel_->setText(QStringLiteral("Error"));
        appendSystemLine(res.error);
        return;
    }

    active_ = true;
    lastStatus_ = QStringLiteral("connecting");
    lastError_.clear();
    statusLabel_->setText(QStringLiteral("Connecting..."));
    appendSystemLine(QStringLiteral("Connecting to @%1 live chat...").arg(handle));
    pollTimer_->start();
}

bool ChatDockWidget::isAtBottom() const
{
    QScrollBar *sb = chatFeed_->verticalScrollBar();
    return !sb || sb->value() >= sb->maximum() - 24;
}

void ChatDockWidget::scrollToBottomIfNeeded(bool wasAtBottom)
{
    if (wasAtBottom) {
        QScrollBar *sb = chatFeed_->verticalScrollBar();
        if (sb) {
            sb->setValue(sb->maximum());
        }
    }
}

void ChatDockWidget::appendSystemLine(const QString &text)
{
    const bool atBottom = isAtBottom();
    const QString ts = QTime::currentTime().toString(QStringLiteral("HH:mm"));
    const QString html =
        QStringLiteral("<span style=\"color:#8b949e; font-size:11px;\">[%1] %2</span>")
            .arg(ts, text.toHtmlEscaped());
    chatFeed_->append(html);
    scrollToBottomIfNeeded(atBottom);
}

void ChatDockWidget::appendChatEvent(const QString &kind, const QString &user, const QString &text,
                                     qint64 count, qint64 value)
{
    if (kind == QStringLiteral("join") && !showJoinsCheck_->isChecked())
        return;

    EventBus::shared().emitChatEvent(kind, user, text, count, value);

    const bool atBottom = isAtBottom();
    const QString ts = QTime::currentTime().toString(QStringLiteral("HH:mm"));
    const QString safeUser = user.toHtmlEscaped();
    const QString safeText = text.toHtmlEscaped();

    QString html;
    if (kind == QStringLiteral("chat")) {
        const QString color = pickUserColor(user);
        html = QStringLiteral(
                   "<span style=\"color:#8b949e; font-size:11px;\">[%1]</span> "
                   "<span style=\"color:%2; font-weight:bold;\">%3:</span> %4")
                   .arg(ts, color, safeUser, safeText);
    } else if (kind == QStringLiteral("gift")) {
        const QString coins =
            value > 0 ? QStringLiteral(" (%1 coins)").arg(formatCompactNumber(value)) : QString();
        html = QStringLiteral(
                   "<span style=\"color:#8b949e; font-size:11px;\">[%1]</span> "
                   "<span style=\"color:#fbbf24; font-weight:bold;\">[Gift] %2</span> "
                   "sent <b>%3 x%4</b>%5")
                   .arg(ts, safeUser, safeText, QString::number(count), coins.toHtmlEscaped());
    } else if (kind == QStringLiteral("follow")) {
        html = QStringLiteral(
                   "<span style=\"color:#8b949e; font-size:11px;\">[%1]</span> "
                   "<span style=\"color:#4ade80; font-weight:bold;\">%2</span> followed")
                   .arg(ts, safeUser);
    } else if (kind == QStringLiteral("share")) {
        html = QStringLiteral(
                   "<span style=\"color:#8b949e; font-size:11px;\">[%1]</span> "
                   "<span style=\"color:#93c5fd;\">%2 shared the live</span>")
                   .arg(ts, safeUser);
    } else if (kind == QStringLiteral("join")) {
        html = QStringLiteral(
                   "<span style=\"color:#8b949e; font-size:11px;\">[%1] %2 joined</span>")
                   .arg(ts, safeUser);
    } else {
        html = QStringLiteral("<span style=\"color:#8b949e; font-size:11px;\">[%1] %2</span>")
                   .arg(ts, safeText);
    }

    chatFeed_->append(html);
    scrollToBottomIfNeeded(atBottom);
}

void ChatDockWidget::onPollTick()
{
    auto res = takeRpc(tiklite_chat_poll());
    if (!res.ok || !res.data.isObject())
        return;

    const QJsonObject obj = res.data.toObject();
    const QString status = obj.value(QStringLiteral("status")).toString();
    const QString err = obj.value(QStringLiteral("last_error")).toString();
    const qint64 viewers = obj.value(QStringLiteral("viewer_count")).toInteger(0);
    const qint64 likes = obj.value(QStringLiteral("total_likes")).toInteger(0);
    const bool stillActive = obj.value(QStringLiteral("active")).toBool(false);

    statsLabel_->setText(QStringLiteral("Viewers: %1  |  Likes: %2")
                             .arg(formatCompactNumber(viewers), formatCompactNumber(likes)));
    EventBus::shared().emitChatEvent(QStringLiteral("stats"), {}, {}, viewers, likes);

    const QJsonArray events = obj.value(QStringLiteral("events")).toArray();
    for (const auto &v : events) {
        const QJsonObject ev = v.toObject();
        appendChatEvent(ev.value(QStringLiteral("kind")).toString(),
                        ev.value(QStringLiteral("user")).toString(),
                        ev.value(QStringLiteral("text")).toString(),
                        ev.value(QStringLiteral("count")).toInteger(1),
                        ev.value(QStringLiteral("value")).toInteger(0));
    }

    if (status != lastStatus_ || err != lastError_) {
        lastStatus_ = status;
        lastError_ = err;

        if (status == QStringLiteral("connected")) {
            statusLabel_->setText(QStringLiteral("Live"));
        } else if (status == QStringLiteral("connecting")) {
            statusLabel_->setText(QStringLiteral("Connecting..."));
        } else if (status == QStringLiteral("reconnecting")) {
            statusLabel_->setText(QStringLiteral("Reconnecting..."));
            if (!err.isEmpty()) {
                appendSystemLine(err);
            }
        } else if (status == QStringLiteral("ended")) {
            streamLive_ = false;
            resetToDefaultView();
            return;
        } else if (status == QStringLiteral("error")) {
            statusLabel_->setText(QStringLiteral("Error"));
            if (!err.isEmpty()) {
                blog(LOG_WARNING, "[tiklite] Live chat error: %s", err.toUtf8().constData());
                appendSystemLine(err);
            }
        } else {
            statusLabel_->setText(QStringLiteral("Offline"));
        }
    }

    if (!stillActive && active_) {
        active_ = false;
        pollTimer_->stop();
        if (lastStatus_ == QStringLiteral("connecting") ||
            lastStatus_ == QStringLiteral("reconnecting")) {
            statusLabel_->setText(QStringLiteral("Error"));
            const QString msg = lastError_.isEmpty()
                                    ? QStringLiteral("Live chat connection closed unexpectedly.")
                                    : lastError_;
            appendSystemLine(msg);
        }
    }
}

// ---------- ChatDockController ----------

ChatDockController &ChatDockController::shared()
{
    static ChatDockController instance;
    return instance;
}

void ChatDockController::syncForService(bool isTikLiteActive, bool reveal)
{
    if (shutdownStarted_)
        return;

    if (!isTikLiteActive) {
        removeDock();
        return;
    }

    if (dockRegistered_ && view_) {
        view_->refreshAccountHandle(false);
        if (auto *dock = qobject_cast<QDockWidget *>(view_->parentWidget())) {
            if (auto *mainWin = static_cast<QMainWindow *>(obs_frontend_get_main_window())) {
                if (dock->isFloating() ||
                    mainWin->dockWidgetArea(dock) != Qt::RightDockWidgetArea) {
                    dock->setFloating(false);
                    mainWin->addDockWidget(Qt::RightDockWidgetArea, dock);
                }
            }
            if (reveal) {
                dock->show();
                dock->raise();
            }
        }
        return;
    }

    auto *view = new ChatDockWidget();
    if (!obs_frontend_add_dock_by_id(kChatDockId, kChatDockTitle, view)) {
        blog(LOG_WARNING, "[tiklite] Failed to register Pure Qt6 TikTok Live Chat dock.");
        delete view;
        return;
    }

    view_ = view;
    dockRegistered_ = true;

    if (auto *dock = qobject_cast<QDockWidget *>(view->parentWidget())) {
        if (auto *mainWin = static_cast<QMainWindow *>(obs_frontend_get_main_window())) {
            dock->setFloating(false);
            mainWin->addDockWidget(Qt::RightDockWidgetArea, dock);
        }
        if (reveal) {
            dock->show();
            dock->raise();
        }
    }

    blog(LOG_INFO, "[tiklite] Mounted Pure Qt6 TikTok Live Chat dock on right area (zero CEF).");
}

void ChatDockController::onStreamingStarted()
{
    if (!qApp)
        return;
    QMetaObject::invokeMethod(
        qApp,
        [this]() {
            if (shutdownStarted_)
                return;
            if (!view_ && isActiveObsServiceTikLite()) {
                syncForService(true, true);
            }
            if (view_) {
                view_->onStreamingStarted();
            }
        },
        Qt::AutoConnection);
}

void ChatDockController::onStreamingStopped()
{
    if (!qApp)
        return;
    QMetaObject::invokeMethod(
        qApp,
        [this]() {
            if (view_) {
                view_->onStreamingStopped();
            }
        },
        Qt::AutoConnection);
}

void ChatDockController::removeDock()
{
    if (!dockRegistered_)
        return;

    StreamerHudController::shared().shutdown();
    if (view_) {
        view_->disconnectSafely();
    }
    obs_frontend_remove_dock(kChatDockId);
    view_ = nullptr;
    dockRegistered_ = false;
    blog(LOG_INFO, "[tiklite] Removed Pure Qt6 TikTok Live Chat dock (service inactive).");
}

void ChatDockController::shutdown()
{
    if (shutdownStarted_)
        return;
    shutdownStarted_ = true;
    StreamerHudController::shared().shutdown();
    tiklite_chat_disconnect();
    removeDock();
}

} // namespace tiklite
