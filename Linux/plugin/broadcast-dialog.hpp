#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QString>
#include <atomic>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTimer;

namespace tiklite {

class UpdateBanner;

/// Compact pre-flight modal shown when clicking OBS "Start Streaming" with TikTok Live selected.
/// Includes 1-click saved presets, instant cached game search, and safe in-flight guards.
class BroadcastDialog : public QDialog {
    Q_OBJECT
public:
    explicit BroadcastDialog(QWidget *parent = nullptr);
    ~BroadcastDialog() override = default;

    QString ingestUrl() const { return ingestUrl_; }
    QString streamKey() const { return streamKey_; }

public slots:
    void reject() override;

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onPresetChanged(int index);
    void onSavePresetClicked();
    void onDeletePresetClicked();
    void onCategoryEdited(const QString &text);
    void executeCategoryQuery();
    void onCategoryReturnPressed();
    void onSuggestionPicked(QListWidgetItem *item);
    void onGoLiveClicked();

private:
    void buildLayout();
    void loadProfile();
    void rebuildPresetCombo(const QString &selectName = QString());
    void persistDraft();
    void setControlsEnabled(bool enabled);

    QString categoryId_;
    QString pendingQuery_;
    QString ingestUrl_;
    QString streamKey_;
    QJsonArray presets_;
    bool muteSignals_ = false;
    bool starting_ = false;
    std::atomic<uint64_t> queryGen_{0};

    QTimer *debounceTimer_ = nullptr;
    UpdateBanner *updateBanner_ = nullptr;
    QComboBox *presetCombo_ = nullptr;
    QPushButton *savePresetBtn_ = nullptr;
    QPushButton *deletePresetBtn_ = nullptr;
    QLineEdit *titleInput_ = nullptr;
    QLineEdit *categoryInput_ = nullptr;
    QListWidget *suggestionBox_ = nullptr;
    QCheckBox *matureCheck_ = nullptr;
    QPushButton *cancelBtn_ = nullptr;
    QPushButton *goLiveBtn_ = nullptr;
};

} // namespace tiklite
