#include "obs-integration.hpp"
#include "broadcast-dialog.hpp"
#include "chat-dock.hpp"
#include "event-bus.hpp"
#include "obs-service.hpp"
#include "stream-settings-view.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"
#include "update-ui.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QAbstractButton>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QKeyEvent>
#include <QLayout>
#include <QMainWindow>
#include <QMessageBox>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <cstring>
#include <memory>

namespace tiklite {
namespace {

void ensureServiceEntry(QComboBox *combo)
{
    if (!combo)
        return;

    const bool prevBlocked = combo->blockSignals(true);
    const QString label = QString::fromUtf8(kServiceLabel);
    if (combo->findText(label) == -1) {
        int insertAt = combo->count();
        for (int i = 0; i < combo->count(); ++i) {
            if (combo->itemText(i).contains(QStringLiteral("Show All"), Qt::CaseInsensitive)) {
                insertAt = i;
                break;
            }
        }
        combo->insertItem(insertAt, label);
    }
    combo->blockSignals(prevBlocked);
}

void saveTikLiteAsObsService()
{
    obs_service_t *current = obs_frontend_get_streaming_service();
    obs_data_t *hotkeys = current ? obs_hotkeys_save_service(current) : nullptr;

    obs_data_t *props = obs_data_create();
    obs_data_set_string(props, "service", kServiceLabel);

    obs_service_t *created = obs_service_create(kServiceTypeId, "default_service", props, hotkeys);
    if (created) {
        obs_frontend_set_streaming_service(created);
        obs_frontend_save_streaming_service();
        obs_service_release(created);
        blog(LOG_INFO, "[tiklite] Active OBS streaming service set to '%s'.", kServiceLabel);
    }

    obs_data_release(props);
    if (hotkeys)
        obs_data_release(hotkeys);
}

int findWidgetRowInVBox(QVBoxLayout *vbox, QWidget *needle)
{
    if (!vbox || !needle)
        return -1;
    for (int i = 0; i < vbox->count(); ++i) {
        QLayoutItem *item = vbox->itemAt(i);
        if (!item)
            continue;
        if (item->widget() == needle)
            return i;
        if (QLayout *nested = item->layout()) {
            for (int j = 0; j < nested->count(); ++j) {
                if (nested->itemAt(j) && nested->itemAt(j)->widget() == needle)
                    return i;
            }
        }
    }
    return -1;
}

} // namespace

ObsIntegration::ObsIntegration(QObject *parent) : QObject(parent) {}

ObsIntegration::~ObsIntegration()
{
    if (updateDialog_) {
        updateDialog_->close();
        delete updateDialog_;
    }
    if (liveMonitorBtn_) {
        delete liveMonitorBtn_;
    }
}

void ObsIntegration::scheduleStartupUpdateCheck()
{
    if (updateCheckStarted_)
        return;
    updateCheckStarted_ = true;

    QPointer<ObsIntegration> self(this);
    QTimer::singleShot(2500, this, [self]() {
        if (!self || TaskPool::shared().shuttingDown())
            return;

        TaskPool::shared().submit([self]() {
            auto res = takeRpc(tiklite_check_updates());
            UpdateInfo info;
            if (!parseUpdateInfo(res, info)) {
                blog(LOG_DEBUG, "[tiklite] Update check skipped or failed: %s",
                     res.error.toUtf8().constData());
                return;
            }

            TaskPool::shared().dispatchUi([self, info]() {
                if (!self || TaskPool::shared().shuttingDown())
                    return;

                EventBus::shared().emitUpdateStateChanged();
                if (!info.shouldNotify())
                    return;

                blog(LOG_INFO, "[tiklite] Update available: v%s -> v%s",
                     info.currentVersion.toUtf8().constData(),
                     info.latestVersion.toUtf8().constData());

                // Never interrupt an active stream, recording, or open modal dialog.
                if (obs_frontend_streaming_active() || obs_frontend_recording_active() ||
                    self->modalOpen_ || self->updateDialog_) {
                    return;
                }

                auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
                auto *dlg = new UpdateDialog(info, mainWin);
                dlg->setAttribute(Qt::WA_DeleteOnClose, true);
                self->updateDialog_ = dlg;
                dlg->show();
                dlg->raise();
                dlg->activateWindow();
            });
        });
    });
}

void ObsIntegration::ensureMonitorButton()
{
    if (liveMonitorBtn_ || !startStreamBtn_)
        return;

    QWidget *host = startStreamBtn_->parentWidget();
    if (!host)
        return;

    QVBoxLayout *controlsLayout = nullptr;
    int insertIdx = -1;

    if (auto *vb = qobject_cast<QVBoxLayout *>(host->layout())) {
        int idx = findWidgetRowInVBox(vb, startStreamBtn_);
        if (idx != -1) {
            controlsLayout = vb;
            insertIdx = idx + 1;
        }
    } else if (QWidget *outer = host->parentWidget()) {
        if (auto *vb = qobject_cast<QVBoxLayout *>(outer->layout())) {
            int idx = findWidgetRowInVBox(vb, host);
            if (idx != -1) {
                controlsLayout = vb;
                insertIdx = idx + 1;
                host = outer;
            }
        }
    }

    if (!controlsLayout || insertIdx < 0)
        return;

    auto *btn = new QPushButton(QStringLiteral("Live Monitor"), host);
    btn->setObjectName(QStringLiteral("tikliteLiveMonitorBtn"));
    btn->setSizePolicy(startStreamBtn_->sizePolicy());
    btn->setToolTip(QStringLiteral("Open TikTok Live Monitor in your browser"));
    btn->hide();
    connect(btn, &QPushButton::clicked, btn, []() {
        QDesktopServices::openUrl(QUrl(QString::fromUtf8(kLiveMonitorUrl)));
    });

    controlsLayout->insertWidget(insertIdx, btn);
    liveMonitorBtn_ = btn;
    blog(LOG_INFO, "[tiklite] Mounted TikTok-only 'Live Monitor' button in OBS Controls.");
}

void ObsIntegration::syncMonitorVisibility(bool streaming)
{
    if (!startStreamBtn_) {
        bindMainWindow();
    }
    ensureMonitorButton();
    if (!liveMonitorBtn_)
        return;
    liveMonitorBtn_->setVisible(streaming && isActiveObsServiceTikLite());
}

void ObsIntegration::setObsStarting(bool starting)
{
    QMetaObject::invokeMethod(
        this, [this, starting]() { obsStarting_ = starting; }, Qt::AutoConnection);
}

void ObsIntegration::setObsStreaming(bool streaming)
{
    QMetaObject::invokeMethod(
        this, [this, streaming]() { syncMonitorVisibility(streaming); }, Qt::AutoConnection);
}

void ObsIntegration::bindMainWindow()
{
    if (startStreamBtn_) {
        ensureMonitorButton();
        syncMonitorVisibility(obs_frontend_streaming_active());
        return;
    }

    auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
    if (!mainWin)
        return;

    if (auto *btn = mainWin->findChild<QPushButton *>(QStringLiteral("streamButton"))) {
        startStreamBtn_ = btn;
        blog(LOG_INFO, "[tiklite] Attached Start Streaming pre-flight hook.");
        ensureMonitorButton();
        syncMonitorVisibility(obs_frontend_streaming_active());
    }
}

bool ObsIntegration::interceptStartStreaming()
{
    if (modalOpen_ || !isActiveObsServiceTikLite() || obs_frontend_streaming_active() ||
        tiklite_has_live_session()) {
        return false;
    }
    if (tiklite_is_starting()) {
        return true;
    }

    modalOpen_ = true;
    auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());

    if (!tiklite_has_credential()) {
        QMessageBox::information(
            parent, QStringLiteral("TikTok Live"),
            QStringLiteral("Please connect your account first in OBS Settings -> Stream -> "
                           "TikTok Live."));
        modalOpen_ = false;
        return true;
    }

    BroadcastDialog dialog(parent);
    const bool accepted = (dialog.exec() == QDialog::Accepted);
    modalOpen_ = false;

    if (accepted) {
        obs_frontend_streaming_start();

        // Safety net: if OBS encoder initialization fails before STREAMING_STARTING,
        // automatically close the newly created TikTok room so it never stays orphaned.
        QPointer<ObsIntegration> self(this);
        QTimer::singleShot(1500, this, [self]() {
            if (!self)
                return;
            if (!self->obsStarting_ && !obs_frontend_streaming_active() &&
                tiklite_has_live_session()) {
                blog(LOG_WARNING,
                     "[tiklite] OBS output failed to start after creating broadcast; closing room.");
                closeActiveBroadcastAsync();
            }
        });
    }
    return true;
}

bool ObsIntegration::eventFilter(QObject *watched, QEvent *event)
{
    if (startStreamBtn_ && watched == startStreamBtn_) {
        if (event->type() == QEvent::MouseButtonRelease) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton && startStreamBtn_->rect().contains(me->pos())) {
                if (interceptStartStreaming()) {
                    startStreamBtn_->setDown(false);
                    return true;
                }
            }
        } else if (event->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->key() == Qt::Key_Space || ke->key() == Qt::Key_Return ||
                ke->key() == Qt::Key_Enter) {
                if (interceptStartStreaming()) {
                    return true;
                }
            }
        }
    }

    if (event->type() == QEvent::Show) {
        if (!startStreamBtn_ && qobject_cast<QMainWindow *>(watched)) {
            bindMainWindow();
        }
        if (auto *dlg = qobject_cast<QDialog *>(watched)) {
            if (!dlg->property("tiklite_bound").toBool() &&
                dlg->findChild<QWidget *>(QStringLiteral("streamPage")) &&
                dlg->findChild<QComboBox *>(QStringLiteral("service"))) {
                bindSettingsDialog(dlg);
            }
        }
    }

    return QObject::eventFilter(watched, event);
}

void ObsIntegration::bindSettingsDialog(QDialog *dialog)
{
    auto *streamPage = dialog->findChild<QWidget *>(QStringLiteral("streamPage"));
    auto *serviceCombo = dialog->findChild<QComboBox *>(QStringLiteral("service"));
    auto *streamStack = dialog->findChild<QStackedWidget *>(QStringLiteral("streamStackWidget"));
    if (!streamPage || !serviceCombo || !streamStack)
        return;

    auto *pageLayout = qobject_cast<QVBoxLayout *>(streamPage->layout());
    if (!pageLayout)
        return;

    dialog->setProperty("tiklite_bound", true);
    ensureServiceEntry(serviceCombo);

    const QString label = QString::fromUtf8(kServiceLabel);
    if (isActiveObsServiceTikLite()) {
        int idx = serviceCombo->findText(label);
        if (idx != -1 && serviceCombo->currentIndex() != idx) {
            const bool prevBlocked = serviceCombo->blockSignals(true);
            serviceCombo->setCurrentIndex(idx);
            serviceCombo->blockSignals(prevBlocked);
        }
    }

    auto *scroll = new QScrollArea(streamPage);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName(QStringLiteral("tikliteStreamScroll"));

    auto *view = new StreamSettingsView(scroll);
    scroll->setWidget(view);
    scroll->hide();
    pageLayout->addWidget(scroll, 1);

    auto lastMode = std::make_shared<int>(-1);
    auto refreshVisibility = [serviceCombo, streamStack, scroll, view, label, lastMode]() {
        ensureServiceEntry(serviceCombo);
        const bool selected = (serviceCombo->currentText() == label);
        const int mode = selected ? 1 : 0;
        if (selected) {
            streamStack->hide();
            scroll->show();
            view->setEnabled(!obs_frontend_streaming_active());
            if (*lastMode != 1) {
                view->syncFromEngine(true);
            }
        } else {
            scroll->hide();
            streamStack->show();
        }
        *lastMode = mode;
    };

    connect(serviceCombo, &QComboBox::currentIndexChanged, dialog,
            [dialog, refreshVisibility](int) {
                QTimer::singleShot(0, dialog, [refreshVisibility]() { refreshVisibility(); });
            });
    connect(serviceCombo, &QComboBox::currentTextChanged, dialog,
            [refreshVisibility](const QString &) { refreshVisibility(); });

    auto commitService = [serviceCombo, label]() {
        if (obs_frontend_streaming_active())
            return;
        if (serviceCombo->currentText() == label) {
            QTimer::singleShot(0, []() {
                if (!TaskPool::shared().shuttingDown()) {
                    saveTikLiteAsObsService();
                    ChatDockController::shared().syncForService(true, true);
                }
            });
        } else {
            QTimer::singleShot(50, []() {
                if (!TaskPool::shared().shuttingDown()) {
                    ChatDockController::shared().syncForService(isActiveObsServiceTikLite(), false);
                }
            });
        }
    };

    connect(dialog, &QDialog::accepted, view, commitService);
    if (auto *buttons = dialog->findChild<QDialogButtonBox *>(QStringLiteral("buttonBox"))) {
        connect(buttons, &QDialogButtonBox::clicked, view,
                [buttons, commitService](QAbstractButton *btn) {
                    if (buttons->buttonRole(btn) == QDialogButtonBox::ApplyRole) {
                        commitService();
                    }
                });
    }

    refreshVisibility();
}

} // namespace tiklite
