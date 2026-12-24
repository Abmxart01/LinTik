#include "update-ui.hpp"
#include "event-bus.hpp"
#include "tiklite-ffi.h"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSizePolicy>
#include <QUrl>
#include <QVBoxLayout>

namespace tiklite {
namespace {

constexpr const char *kFallbackReleasesUrl =
    "https://github.com/sergioregar/TikLite/releases/latest";

void openSafeUrl(const QString &primary, const QString &fallback)
{
    if (isSafeReleaseUrl(primary)) {
        QDesktopServices::openUrl(QUrl(primary));
        return;
    }
    if (isSafeReleaseUrl(fallback)) {
        QDesktopServices::openUrl(QUrl(fallback));
        return;
    }
    QDesktopServices::openUrl(QUrl(QString::fromUtf8(kFallbackReleasesUrl)));
}

} // namespace

bool isSafeReleaseUrl(const QString &url)
{
    const QUrl parsed(url.trimmed());
    if (!parsed.isValid())
        return false;
    if (parsed.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0)
        return false;
    if (parsed.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) != 0)
        return false;
    return parsed.path().startsWith(QStringLiteral("/sergioregar/TikLite/releases/"));
}

bool parseUpdateInfo(const RpcResult &res, UpdateInfo &out)
{
    if (!res.ok || !res.data.isObject())
        return false;

    const QJsonObject obj = res.data.toObject();
    out.currentVersion = obj.value(QStringLiteral("current_version")).toString();
    out.latestVersion = obj.value(QStringLiteral("latest_version")).toString();
    out.hasUpdate = obj.value(QStringLiteral("has_update")).toBool(false);
    out.skipped = obj.value(QStringLiteral("skipped")).toBool(false);
    out.downloadUrl = obj.value(QStringLiteral("download_url")).toString();
    out.releaseUrl = obj.value(QStringLiteral("release_url")).toString();
    out.notes = obj.value(QStringLiteral("notes")).toString();
    return true;
}

bool loadCachedUpdateInfo(UpdateInfo &out)
{
    auto res = takeRpc(tiklite_get_cached_update());
    return parseUpdateInfo(res, out);
}

UpdateDialog::UpdateDialog(const UpdateInfo &info, QWidget *parent)
    : QDialog(parent), info_(info)
{
    setWindowTitle(QStringLiteral("TikLite Update Available"));
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
    setMinimumWidth(440);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(10);

    auto *headline = new QLabel(
        QStringLiteral("TikLite v%1 is available").arg(info_.latestVersion), this);
    headline->setStyleSheet(QStringLiteral("font-size: 15px; font-weight: bold;"));
    root->addWidget(headline);

    auto *sub = new QLabel(
        QStringLiteral("Current version: v%1   ->   New version: v%2")
            .arg(info_.currentVersion, info_.latestVersion),
        this);
    root->addWidget(sub);

    auto *notesCaption = new QLabel(QStringLiteral("What's new"), this);
    notesCaption->setStyleSheet(QStringLiteral("font-weight: bold;"));
    root->addWidget(notesCaption);

    auto *notesBox = new QPlainTextEdit(this);
    notesBox->setReadOnly(true);
    notesBox->setFixedHeight(140);
    const QString shownNotes = info_.notes.trimmed().isEmpty()
                                   ? QStringLiteral("A new version of TikLite is ready to download.")
                                   : info_.notes.trimmed();
    notesBox->setPlainText(shownNotes);
    root->addWidget(notesBox);

#ifdef __linux__
    auto *hint = new QLabel(
        QStringLiteral("Close OBS Studio before installing the update."), this);
#else
    auto *hint = new QLabel(
        QStringLiteral("Close OBS Studio before running the installer."), this);
#endif
    hint->setWordWrap(true);
    root->addWidget(hint);

    auto *actions = new QHBoxLayout();
    actions->setContentsMargins(0, 6, 0, 0);
    actions->setSpacing(8);

    auto *skipBtn = new QPushButton(QStringLiteral("Skip Version"), this);
    skipBtn->setAutoDefault(false);
    skipBtn->setDefault(false);
    connect(skipBtn, &QPushButton::clicked, this, &UpdateDialog::onSkipClicked);
    actions->addWidget(skipBtn);

    actions->addStretch();

    auto *laterBtn = new QPushButton(QStringLiteral("Later"), this);
    laterBtn->setAutoDefault(false);
    laterBtn->setDefault(false);
    connect(laterBtn, &QPushButton::clicked, this, &QDialog::reject);
    actions->addWidget(laterBtn);

    auto *downloadBtn = new QPushButton(QStringLiteral("Download Update"), this);
    downloadBtn->setStyleSheet(QStringLiteral("font-weight: bold;"));
    downloadBtn->setAutoDefault(false);
    downloadBtn->setDefault(false);
    connect(downloadBtn, &QPushButton::clicked, this, &UpdateDialog::onDownloadClicked);
    actions->addWidget(downloadBtn);

    root->addLayout(actions);
    adjustSize();
}

void UpdateDialog::onDownloadClicked()
{
    openSafeUrl(info_.downloadUrl, info_.releaseUrl);
    accept();
}

void UpdateDialog::onSkipClicked()
{
    QByteArray v = info_.latestVersion.toUtf8();
    takeRpc(tiklite_skip_update_version(v.constData()));
    EventBus::shared().emitUpdateStateChanged();
    reject();
}

UpdateBanner::UpdateBanner(bool compact, QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("tikliteUpdateBanner"));
    setFrameShape(QFrame::StyledPanel);
    setFrameShadow(QFrame::Plain);
    setStyleSheet(QStringLiteral(
        "#tikliteUpdateBanner {"
        "  border: 1px solid palette(mid);"
        "  border-radius: 4px;"
        "}"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(compact ? 10 : 12, compact ? 8 : 10, compact ? 10 : 12,
                              compact ? 8 : 10);
    outer->setSpacing(8);

    auto *textCol = new QVBoxLayout();
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(2);

    titleLabel_ = new QLabel(this);
    titleLabel_->setStyleSheet(QStringLiteral("font-weight: bold;"));
    textCol->addWidget(titleLabel_);

    subtitleLabel_ = new QLabel(this);
    subtitleLabel_->setWordWrap(true);
    textCol->addWidget(subtitleLabel_);

    outer->addLayout(textCol, 1);

    detailsBtn_ = new QPushButton(QStringLiteral("Details"), this);
    detailsBtn_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    detailsBtn_->setAutoDefault(false);
    detailsBtn_->setDefault(false);
    connect(detailsBtn_, &QPushButton::clicked, this, &UpdateBanner::onDetailsClicked);
    outer->addWidget(detailsBtn_, 0, Qt::AlignVCenter);

    updateBtn_ = new QPushButton(QStringLiteral("Update"), this);
    updateBtn_->setStyleSheet(QStringLiteral("font-weight: bold;"));
    updateBtn_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    updateBtn_->setAutoDefault(false);
    updateBtn_->setDefault(false);
    connect(updateBtn_, &QPushButton::clicked, this, &UpdateBanner::onUpdateNowClicked);
    outer->addWidget(updateBtn_, 0, Qt::AlignVCenter);

    hide();

    connect(&EventBus::shared(), &EventBus::updateStateChanged, this,
            &UpdateBanner::refreshFromCache);
    refreshFromCache();
}

void UpdateBanner::refreshFromCache()
{
    UpdateInfo latest;
    const bool showBanner = loadCachedUpdateInfo(latest) && latest.shouldNotify();
    const bool wasVisible = isVisible();

    if (showBanner) {
        info_ = latest;
        titleLabel_->setText(QStringLiteral("Update available: v%1").arg(info_.latestVersion));
        subtitleLabel_->setText(QStringLiteral("Installed: v%1").arg(info_.currentVersion));
        show();
    } else {
        hide();
    }

    if (wasVisible != isVisible()) {
        emit visibilityChanged();
    }
}

void UpdateBanner::onUpdateNowClicked()
{
    openSafeUrl(info_.downloadUrl, info_.releaseUrl);
}

void UpdateBanner::onDetailsClicked()
{
    UpdateDialog dlg(info_, window());
    dlg.exec();
    refreshFromCache();
}

} // namespace tiklite
