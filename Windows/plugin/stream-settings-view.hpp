#pragma once

#include <QString>
#include <QWidget>

class QComboBox;
class QFormLayout;
class QLabel;
class QPushButton;

namespace tiklite {

class UpdateBanner;

/// Native OBS Settings -> Stream panel for TikTok Live.
/// Clean Destination + Account Information layout with single-click browser sign-in.
class StreamSettingsView : public QWidget {
    Q_OBJECT
public:
    explicit StreamSettingsView(QWidget *parent = nullptr);
    ~StreamSettingsView() override;

    void syncFromEngine(bool fetchStatus = true);

private slots:
    void onConnectClicked();
    void onDisconnectClicked();
    void onRefreshClicked();
    void onExternalProfileUpdate(QObject *origin);

private:
    void buildLayout();
    void applyConnectionState(bool connected, const QString &handle = QString(),
                              const QString &appState = QString(), bool hasStatus = false,
                              bool eligible = false);
    void fetchStatusAsync(bool alertOnError);

    QString lastHandle_;
    bool authWaiting_ = false;
    bool connected_ = false;

    QFormLayout *destForm_ = nullptr;
    QComboBox *serverCombo_ = nullptr;

    QWidget *disconnectedBox_ = nullptr;
    QPushButton *connectBtn_ = nullptr;

    QWidget *connectedBox_ = nullptr;
    QLabel *connectedCaption_ = nullptr;
    QLabel *handleLabel_ = nullptr;
    QPushButton *disconnectBtn_ = nullptr;

    QLabel *statusLabel_ = nullptr;
    QLabel *eligibilityLabel_ = nullptr;
    QPushButton *refreshBtn_ = nullptr;
    UpdateBanner *updateBanner_ = nullptr;
};

} // namespace tiklite
