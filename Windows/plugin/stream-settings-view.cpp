#include "stream-settings-view.hpp"
#include "event-bus.hpp"
#include "obs-service.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"
#include "update-ui.hpp"

#include <obs-frontend-api.h>

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSizePolicy>
#include <QVBoxLayout>

namespace tiklite {
namespace {

constexpr int kLabelColumnWidth = 170;

QLabel *alignedLabel(const QString &text, QWidget *parent)
{
    auto *lbl = new QLabel(text, parent);
    lbl->setMinimumWidth(kLabelColumnWidth);
    lbl->setAlignment(Qt::AlignRight | Qt::AlignTrailing | Qt::AlignVCenter);
    return lbl;
}

QLabel *spacerColumn(QWidget *parent)
{
    auto *lbl = new QLabel(parent);
    lbl->setMinimumWidth(kLabelColumnWidth);
    return lbl;
}

QLabel *hyperlinkLabel(const QString &text, const QString &url, QWidget *parent)
{
    auto *lbl = new QLabel(QStringLiteral("<a href=\"%1\">%2</a>").arg(url, text), parent);
    lbl->setOpenExternalLinks(true);
    lbl->setTextInteractionFlags(Qt::TextBrowserInteraction);
    return lbl;
}

} // namespace

StreamSettingsView::StreamSettingsView(QWidget *parent) : QWidget(parent)
{
    buildLayout();
    syncFromEngine(false);

    connect(&EventBus::shared(), &EventBus::profileUpdated, this,
            &StreamSettingsView::onExternalProfileUpdate);
}

StreamSettingsView::~StreamSettingsView()
{
    if (authWaiting_) {
        tiklite_cancel_browser_auth();
    }
}

void StreamSettingsView::buildLayout()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 6, 0, 0);
    root->setSpacing(10);

    // Prominent update banner (visible only when a newer GitHub release is available)
    updateBanner_ = new UpdateBanner(false, this);
    root->addWidget(updateBanner_);

    // Destination section
    auto *destGroup = new QGroupBox(QStringLiteral("Destination"), this);
    root->addWidget(destGroup);

    destForm_ = new QFormLayout(destGroup);
    destForm_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    destForm_->setLabelAlignment(Qt::AlignRight | Qt::AlignTrailing | Qt::AlignVCenter);
    destForm_->setContentsMargins(10, 14, 10, 12);
    destForm_->setVerticalSpacing(10);
    destForm_->setHorizontalSpacing(10);

    serverCombo_ = new QComboBox(destGroup);
    serverCombo_->addItem(QStringLiteral("Automatic (TikTok Live ingest server)"));
    destForm_->addRow(alignedLabel(QStringLiteral("Server"), destGroup), serverCombo_);

    // Connected account row
    connectedCaption_ = alignedLabel(QStringLiteral("Connected account"), destGroup);
    connectedBox_ = new QWidget(destGroup);
    auto *connRow = new QHBoxLayout(connectedBox_);
    connRow->setContentsMargins(0, 0, 0, 0);
    connRow->setSpacing(10);

    handleLabel_ = new QLabel(QStringLiteral("Checking account..."), connectedBox_);
    handleLabel_->setStyleSheet(QStringLiteral("font-weight: bold;"));
    connRow->addWidget(handleLabel_);

    disconnectBtn_ = new QPushButton(QStringLiteral("Disconnect Account"), connectedBox_);
    disconnectBtn_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(disconnectBtn_, &QPushButton::clicked, this, &StreamSettingsView::onDisconnectClicked);
    connRow->addWidget(disconnectBtn_);
    connRow->addStretch();
    destForm_->addRow(connectedCaption_, connectedBox_);

    // Disconnected row
    disconnectedBox_ = new QWidget(destGroup);
    auto *disconnRow = new QHBoxLayout(disconnectedBox_);
    disconnRow->setContentsMargins(0, 2, 0, 0);
    disconnRow->setSpacing(8);

    connectBtn_ = new QPushButton(QStringLiteral("Connect Account"), disconnectedBox_);
    connectBtn_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connectBtn_->setToolTip(QStringLiteral("Sign in through your browser to link TikTok Live"));
    connect(connectBtn_, &QPushButton::clicked, this, &StreamSettingsView::onConnectClicked);
    disconnRow->addWidget(connectBtn_);
    disconnRow->addStretch();
    destForm_->addRow(spacerColumn(destGroup), disconnectedBox_);

    // Account Information section
    auto *infoGroup = new QGroupBox(QStringLiteral("Account Information"), this);
    root->addWidget(infoGroup);

    auto *infoForm = new QFormLayout(infoGroup);
    infoForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    infoForm->setLabelAlignment(Qt::AlignRight | Qt::AlignTrailing | Qt::AlignVCenter);
    infoForm->setContentsMargins(10, 14, 10, 12);
    infoForm->setVerticalSpacing(6);
    infoForm->setHorizontalSpacing(10);

    auto *infoBody = new QWidget(infoGroup);
    auto *infoLayout = new QVBoxLayout(infoBody);
    infoLayout->setContentsMargins(0, 0, 0, 0);
    infoLayout->setSpacing(6);

    statusLabel_ = new QLabel(
        QStringLiteral("TikTok LIVE PC Access: Required to stream"), infoBody);
    infoLayout->addWidget(statusLabel_);

    eligibilityLabel_ = new QLabel(
        QStringLiteral("Stream Title, Game Category, and Presets open when you press Start Streaming."),
        infoBody);
    infoLayout->addWidget(eligibilityLabel_);

    auto *refreshRow = new QHBoxLayout();
    refreshRow->setContentsMargins(0, 2, 0, 4);
    refreshBtn_ = new QPushButton(QStringLiteral("Refresh Status"), infoBody);
    refreshBtn_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(refreshBtn_, &QPushButton::clicked, this, &StreamSettingsView::onRefreshClicked);
    refreshRow->addWidget(refreshBtn_);
    refreshRow->addStretch();
    infoLayout->addLayout(refreshRow);

    infoLayout->addSpacing(4);
    infoLayout->addWidget(hyperlinkLabel(QStringLiteral("Apply for TikTok LIVE PC Access"),
                                         QString::fromUtf8(kAccessApplyUrl), infoBody));
    infoLayout->addWidget(hyperlinkLabel(QStringLiteral("Support TikLite, the base of LinTik (Donate)"),
                                         QString::fromUtf8(kSupportUrl), infoBody));

    infoForm->addRow(spacerColumn(infoGroup), infoBody);
    root->addStretch();
}

void StreamSettingsView::applyConnectionState(bool connected, const QString &handle,
                                              const QString &appState, bool hasStatus,
                                              bool eligible)
{
    connected_ = connected;
    if (destForm_) {
        destForm_->setRowVisible(connectedBox_, connected);
        destForm_->setRowVisible(disconnectedBox_, !connected);
    }
    refreshBtn_->setVisible(connected);

    if (connected) {
        if (!handle.isEmpty() && handle != QStringLiteral("Unknown") &&
            handle != QStringLiteral("Checking account...")) {
            lastHandle_ = handle;
        }
        handleLabel_->setText(handle.isEmpty() ? QStringLiteral("Checking account...") : handle);

        if (hasStatus) {
            statusLabel_->setText(QStringLiteral("Approval Status: %1").arg(appState));
            eligibilityLabel_->setText(
                QStringLiteral("Live Access: %1")
                    .arg(eligible ? QStringLiteral("Enabled") : QStringLiteral("Disabled")));
        } else {
            statusLabel_->setText(QStringLiteral("Approval Status: Checking..."));
            eligibilityLabel_->setText(QStringLiteral("Live Access: Checking..."));
        }
    } else {
        lastHandle_.clear();
        statusLabel_->setText(QStringLiteral("TikTok LIVE PC Access: Required to stream"));
        eligibilityLabel_->setText(
            QStringLiteral("Stream Title, Game Category, and Presets open when you press Start Streaming."));
    }
}

void StreamSettingsView::syncFromEngine(bool fetchStatus)
{
    if (updateBanner_) {
        updateBanner_->refreshFromCache();
    }
    if (!tiklite_has_credential()) {
        applyConnectionState(false);
        return;
    }

    auto cached = takeRpc(tiklite_get_cached_status());
    if (cached.ok && cached.data.isObject()) {
        QJsonObject obj = cached.data.toObject();
        applyConnectionState(
            true, obj.value(QStringLiteral("handle")).toString(QStringLiteral("Unknown")),
            obj.value(QStringLiteral("application_state")).toString(QStringLiteral("Unknown")),
            true, obj.value(QStringLiteral("eligible")).toBool(false));
    } else {
        applyConnectionState(true);
    }

    if (fetchStatus) {
        fetchStatusAsync(false);
    }
}

void StreamSettingsView::fetchStatusAsync(bool alertOnError)
{
    if (!tiklite_has_credential())
        return;

    refreshBtn_->setEnabled(false);

    QPointer<StreamSettingsView> self(this);
    const bool queued = TaskPool::shared().submit([self, alertOnError]() {
        auto res = takeRpc(tiklite_fetch_creator_status());
        TaskPool::shared().dispatchUi([self, res, alertOnError]() {
            if (!self)
                return;
            self->refreshBtn_->setEnabled(true);
            if (!tiklite_has_credential()) {
                self->applyConnectionState(false);
                return;
            }

            if (res.ok && res.data.isObject()) {
                QJsonObject obj = res.data.toObject();
                self->applyConnectionState(
                    true, obj.value(QStringLiteral("handle")).toString(QStringLiteral("Unknown")),
                    obj.value(QStringLiteral("application_state"))
                        .toString(QStringLiteral("Unknown")),
                    true, obj.value(QStringLiteral("eligible")).toBool(false));
            } else {
                const QString shownHandle =
                    self->lastHandle_.isEmpty() ? QStringLiteral("Unknown") : self->lastHandle_;
                self->applyConnectionState(true, shownHandle, QStringLiteral("Error"), true, false);
                if (alertOnError) {
                    QMessageBox::critical(
                        self, QStringLiteral("Error"),
                        QStringLiteral("Failed to load account info: %1").arg(res.error));
                }
            }
        });
    });

    if (!queued) {
        refreshBtn_->setEnabled(true);
    }
}

void StreamSettingsView::onConnectClicked()
{
    if (authWaiting_) {
        connectBtn_->setEnabled(false);
        connectBtn_->setText(QString::fromUtf8("Cancelling\xE2\x80\xA6"));
        tiklite_cancel_browser_auth();
        return;
    }

    if (tiklite_is_auth_active()) {
        QMessageBox::information(
            this, QStringLiteral("Sign-In Active"),
            QStringLiteral("A browser sign-in is already in progress."));
        return;
    }

    authWaiting_ = true;
    connectBtn_->setText(QStringLiteral("Cancel Login"));
    connectBtn_->setToolTip(QStringLiteral("Cancel waiting for browser sign-in"));

    QPointer<StreamSettingsView> self(this);
    const bool queued = TaskPool::shared().submit([self]() {
        auto res = takeRpc(tiklite_begin_browser_auth(300));
        TaskPool::shared().dispatchUi([self, res]() {
            if (!self)
                return;
            self->authWaiting_ = false;
            self->connectBtn_->setEnabled(true);
            self->connectBtn_->setText(QStringLiteral("Connect Account"));
            self->connectBtn_->setToolTip(
                QStringLiteral("Sign in through your browser to link TikTok Live"));

            if (res.ok) {
                self->lastHandle_.clear();
                EventBus::shared().emitProfileUpdated(self);
                self->applyConnectionState(true);
                self->fetchStatusAsync(true);
            } else if (!res.error.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive)) {
                QMessageBox::critical(self, QStringLiteral("Sign-In Error"), res.error);
            }
        });
    });

    if (!queued) {
        authWaiting_ = false;
        connectBtn_->setText(QStringLiteral("Connect Account"));
    }
}

void StreamSettingsView::onDisconnectClicked()
{
    if (obs_frontend_streaming_active() || tiklite_has_live_session()) {
        QMessageBox::warning(
            this, QStringLiteral("Stream Active"),
            QStringLiteral("Please stop your live stream before disconnecting your account."));
        return;
    }

    auto choice = QMessageBox::question(
        this, QStringLiteral("Disconnect Account"),
        QStringLiteral("Disconnect your TikTok Live account?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    auto res = takeRpc(tiklite_save_credential(""));
    if (!res.ok) {
        QMessageBox::critical(this, QStringLiteral("Error"), res.error);
        return;
    }

    lastHandle_.clear();
    EventBus::shared().emitProfileUpdated(this);
    applyConnectionState(false);
}

void StreamSettingsView::onRefreshClicked()
{
    fetchStatusAsync(true);
}

void StreamSettingsView::onExternalProfileUpdate(QObject *origin)
{
    if (origin == this || authWaiting_)
        return;
    syncFromEngine(false);
}

} // namespace tiklite
