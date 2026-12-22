#pragma once

#include <QDialog>
#include <QFrame>
#include <QString>

class QLabel;
class QPushButton;

namespace tiklite {

struct UpdateInfo {
    QString currentVersion;
    QString latestVersion;
    bool hasUpdate = false;
    bool skipped = false;
    QString downloadUrl;
    QString releaseUrl;
    QString notes;

    bool shouldNotify() const { return hasUpdate && !skipped && !latestVersion.isEmpty(); }
};

/// Validates that an update URL belongs strictly to TikLite's GitHub Releases over HTTPS.
bool isSafeReleaseUrl(const QString &url);

/// Parses UpdateInfo from a JSON RpcResult payload returned by tiklite_check_updates /
/// tiklite_get_cached_update.
bool parseUpdateInfo(const struct RpcResult &res, UpdateInfo &out);

/// Reads the in-memory cached update result from the Rust engine (zero network I/O).
bool loadCachedUpdateInfo(UpdateInfo &out);

/// Noticeable modal/top-level popup shown once after OBS finishes loading when a new
/// TikLite release is detected on GitHub.
class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    explicit UpdateDialog(const UpdateInfo &info, QWidget *parent = nullptr);
    ~UpdateDialog() override = default;

private slots:
    void onDownloadClicked();
    void onSkipClicked();

private:
    UpdateInfo info_;
};

/// High-contrast update banner embedded at the top of Start Streaming and Settings -> Stream
/// whenever an unskipped newer version is available.
class UpdateBanner : public QFrame {
    Q_OBJECT
public:
    explicit UpdateBanner(bool compact = false, QWidget *parent = nullptr);
    ~UpdateBanner() override = default;

    void refreshFromCache();

signals:
    void visibilityChanged();

private slots:
    void onUpdateNowClicked();
    void onDetailsClicked();

private:
    UpdateInfo info_;
    QLabel *titleLabel_ = nullptr;
    QLabel *subtitleLabel_ = nullptr;
    QPushButton *detailsBtn_ = nullptr;
    QPushButton *updateBtn_ = nullptr;
};

} // namespace tiklite
