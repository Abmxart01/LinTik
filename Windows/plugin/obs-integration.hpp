#pragma once

#include <QObject>
#include <QPointer>

class QDialog;
class QPushButton;

namespace tiklite {

class UpdateDialog;

/// Non-invasive OBS Studio frontend bridge that:
/// 1. Registers "TikTok Live" in Settings -> Stream and mounts StreamSettingsView.
/// 2. Intercepts the Controls dock "Start Streaming" button to open BroadcastDialog cleanly.
/// 3. Shows a TikTok-only "Live Monitor" button in Controls while actively live on TikTok.
/// 4. Checks GitHub Releases once on startup and shows UpdateDialog when a newer release exists.
class ObsIntegration : public QObject {
    Q_OBJECT
public:
    explicit ObsIntegration(QObject *parent = nullptr);
    ~ObsIntegration() override;

    void bindMainWindow();
    void scheduleStartupUpdateCheck();
    void setObsStarting(bool starting);
    void setObsStreaming(bool streaming);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void bindSettingsDialog(QDialog *dialog);
    void ensureMonitorButton();
    void syncMonitorVisibility(bool streaming);
    bool interceptStartStreaming();

    QPointer<QPushButton> startStreamBtn_;
    QPointer<QPushButton> liveMonitorBtn_;
    QPointer<UpdateDialog> updateDialog_;
    bool modalOpen_ = false;
    bool obsStarting_ = false;
    bool updateCheckStarted_ = false;
};

} // namespace tiklite
