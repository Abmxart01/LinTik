#include "broadcast-dialog.hpp"
#include "event-bus.hpp"
#include "task-pool.hpp"
#include "tiklite-ffi.h"
#include "update-ui.hpp"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace tiklite {

BroadcastDialog::BroadcastDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("TikTok Live"));
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
    setModal(true);

    debounceTimer_ = new QTimer(this);
    debounceTimer_->setSingleShot(true);
    debounceTimer_->setInterval(200);
    connect(debounceTimer_, &QTimer::timeout, this, &BroadcastDialog::executeCategoryQuery);

    buildLayout();
    loadProfile();
    adjustSize();
}

void BroadcastDialog::reject()
{
    if (starting_)
        return;
    QDialog::reject();
}

void BroadcastDialog::closeEvent(QCloseEvent *event)
{
    if (starting_) {
        event->ignore();
        return;
    }
    QDialog::closeEvent(event);
}

bool BroadcastDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == categoryInput_ && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Down && suggestionBox_ && suggestionBox_->isVisible() &&
            suggestionBox_->count() > 0) {
            suggestionBox_->setCurrentRow(0);
            suggestionBox_->setFocus();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void BroadcastDialog::buildLayout()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);
    root->setSizeConstraint(QLayout::SetFixedSize);

    // Prominent update banner (visible only when an unskipped newer version is available)
    updateBanner_ = new UpdateBanner(true, this);
    connect(updateBanner_, &UpdateBanner::visibilityChanged, this, [this]() { adjustSize(); });
    root->addWidget(updateBanner_);

    // Compact 1-click preset selector
    auto *presetGroup = new QVBoxLayout();
    presetGroup->setContentsMargins(0, 0, 0, 0);
    presetGroup->setSpacing(4);

    auto *presetLabel = new QLabel(QStringLiteral("Preset"), this);
    presetLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    presetLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    presetGroup->addWidget(presetLabel);

    auto *presetRow = new QHBoxLayout();
    presetRow->setContentsMargins(0, 0, 0, 0);
    presetRow->setSpacing(6);

    presetCombo_ = new QComboBox(this);
    presetCombo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(presetCombo_, &QComboBox::currentIndexChanged, this, &BroadcastDialog::onPresetChanged);
    presetRow->addWidget(presetCombo_, 1);

    savePresetBtn_ = new QPushButton(QStringLiteral("Save"), this);
    savePresetBtn_->setAutoDefault(false);
    savePresetBtn_->setDefault(false);
    savePresetBtn_->setToolTip(QStringLiteral("Save current title and category as a reusable preset"));
    connect(savePresetBtn_, &QPushButton::clicked, this, &BroadcastDialog::onSavePresetClicked);
    presetRow->addWidget(savePresetBtn_);

    deletePresetBtn_ = new QPushButton(QStringLiteral("Delete"), this);
    deletePresetBtn_->setAutoDefault(false);
    deletePresetBtn_->setDefault(false);
    deletePresetBtn_->setEnabled(false);
    deletePresetBtn_->setToolTip(QStringLiteral("Delete selected preset"));
    connect(deletePresetBtn_, &QPushButton::clicked, this, &BroadcastDialog::onDeletePresetClicked);
    presetRow->addWidget(deletePresetBtn_);

    presetGroup->addLayout(presetRow);
    root->addLayout(presetGroup);

    // Stream Title
    auto *titleGroup = new QVBoxLayout();
    titleGroup->setContentsMargins(0, 0, 0, 0);
    titleGroup->setSpacing(4);

    auto *titleLabel = new QLabel(QStringLiteral("Stream Title"), this);
    titleLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    titleLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    titleGroup->addWidget(titleLabel);

    titleInput_ = new QLineEdit(this);
    titleInput_->setMinimumWidth(368);
    titleInput_->setPlaceholderText(QStringLiteral("Enter stream title..."));
    titleInput_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    titleGroup->addWidget(titleInput_);

    root->addLayout(titleGroup);

    // Game Category + fast cached autocomplete
    auto *catGroup = new QVBoxLayout();
    catGroup->setContentsMargins(0, 0, 0, 0);
    catGroup->setSpacing(4);

    auto *catLabel = new QLabel(QStringLiteral("Game Category"), this);
    catLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    catLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    catGroup->addWidget(catLabel);

    categoryInput_ = new QLineEdit(this);
    categoryInput_->setPlaceholderText(QStringLiteral("Search game category..."));
    categoryInput_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    categoryInput_->installEventFilter(this);
    connect(categoryInput_, &QLineEdit::textChanged, this, &BroadcastDialog::onCategoryEdited);
    connect(categoryInput_, &QLineEdit::returnPressed, this,
            &BroadcastDialog::onCategoryReturnPressed);
    catGroup->addWidget(categoryInput_);

    suggestionBox_ = new QListWidget(this);
    suggestionBox_->hide();
    suggestionBox_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    suggestionBox_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(suggestionBox_, &QListWidget::itemClicked, this, &BroadcastDialog::onSuggestionPicked);
    connect(suggestionBox_, &QListWidget::itemActivated, this,
            &BroadcastDialog::onSuggestionPicked);
    catGroup->addWidget(suggestionBox_);

    root->addLayout(catGroup);

    // Mature toggle
    matureCheck_ = new QCheckBox(QStringLiteral("18+ / Mature audience"), this);
    matureCheck_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    root->addWidget(matureCheck_);

    // Action row (explicitly disable autoDefault so Enter never triggers accidental Go Live)
    auto *actions = new QHBoxLayout();
    actions->setContentsMargins(0, 4, 0, 0);
    actions->setSpacing(8);
    actions->addStretch();

    cancelBtn_ = new QPushButton(QStringLiteral("Cancel"), this);
    cancelBtn_->setMinimumWidth(84);
    cancelBtn_->setAutoDefault(false);
    cancelBtn_->setDefault(false);
    connect(cancelBtn_, &QPushButton::clicked, this, &QDialog::reject);
    actions->addWidget(cancelBtn_);

    goLiveBtn_ = new QPushButton(QStringLiteral("Go Live"), this);
    goLiveBtn_->setMinimumWidth(84);
    goLiveBtn_->setAutoDefault(false);
    goLiveBtn_->setDefault(false);
    connect(goLiveBtn_, &QPushButton::clicked, this, &BroadcastDialog::onGoLiveClicked);
    actions->addWidget(goLiveBtn_);

    root->addLayout(actions);
}

void BroadcastDialog::loadProfile()
{
    muteSignals_ = true;
    auto res = takeRpc(tiklite_get_profile());
    if (res.ok && res.data.isObject()) {
        QJsonObject profile = res.data.toObject();
        QJsonObject draft = profile.value(QStringLiteral("draft")).toObject();
        titleInput_->setText(draft.value(QStringLiteral("title")).toString());
        categoryInput_->setText(draft.value(QStringLiteral("category_title")).toString());
        categoryId_ = draft.value(QStringLiteral("category_id")).toString();
        matureCheck_->setChecked(draft.value(QStringLiteral("mature_audience")).toBool(false));
        presets_ = profile.value(QStringLiteral("presets")).toArray();
    }
    rebuildPresetCombo();
    muteSignals_ = false;
}

void BroadcastDialog::rebuildPresetCombo(const QString &selectName)
{
    const bool prevBlocked = presetCombo_->blockSignals(true);
    presetCombo_->clear();
    presetCombo_->addItem(QStringLiteral("Last used"));

    int targetIdx = 0;
    for (int i = 0; i < presets_.size(); ++i) {
        QString name = presets_.at(i).toObject().value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;
        presetCombo_->addItem(name);
        if (!selectName.isEmpty() && name.compare(selectName, Qt::CaseInsensitive) == 0) {
            targetIdx = presetCombo_->count() - 1;
        }
    }
    presetCombo_->setCurrentIndex(targetIdx);
    deletePresetBtn_->setEnabled(targetIdx > 0);
    presetCombo_->blockSignals(prevBlocked);
}

void BroadcastDialog::onPresetChanged(int index)
{
    deletePresetBtn_->setEnabled(index > 0);
    if (muteSignals_ || index <= 0)
        return;

    const QString chosen = presetCombo_->itemText(index);
    for (const auto &v : presets_) {
        QJsonObject p = v.toObject();
        if (p.value(QStringLiteral("name")).toString().compare(chosen, Qt::CaseInsensitive) == 0) {
            debounceTimer_->stop();
            ++queryGen_;
            suggestionBox_->hide();

            muteSignals_ = true;
            titleInput_->setText(p.value(QStringLiteral("title")).toString());
            categoryInput_->setText(p.value(QStringLiteral("category_title")).toString());
            categoryId_ = p.value(QStringLiteral("category_id")).toString();
            matureCheck_->setChecked(p.value(QStringLiteral("mature_audience")).toBool(false));
            muteSignals_ = false;
            adjustSize();
            break;
        }
    }
}

void BroadcastDialog::onSavePresetClicked()
{
    QString defaultName = categoryInput_->text().trimmed();
    if (defaultName.isEmpty()) {
        defaultName = titleInput_->text().trimmed();
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, QStringLiteral("Save Preset"),
                                         QStringLiteral("Preset name:"), QLineEdit::Normal,
                                         defaultName, &ok)
                       .trimmed();
    if (!ok || name.isEmpty())
        return;

    QByteArray n = name.toUtf8();
    QByteArray t = titleInput_->text().trimmed().toUtf8();
    QByteArray c = categoryInput_->text().trimmed().toUtf8();
    QByteArray cid = categoryId_.trimmed().toUtf8();
    auto res = takeRpc(
        tiklite_save_preset(n.constData(), t.constData(), c.constData(), cid.constData(),
                            matureCheck_->isChecked()));
    if (!res.ok) {
        QMessageBox::critical(this, QStringLiteral("Error"), res.error);
        return;
    }

    if (res.data.isObject()) {
        presets_ = res.data.toObject().value(QStringLiteral("presets")).toArray();
        rebuildPresetCombo(name);
    }
    EventBus::shared().emitProfileUpdated(this);
}

void BroadcastDialog::onDeletePresetClicked()
{
    if (presetCombo_->currentIndex() <= 0)
        return;
    const QString name = presetCombo_->currentText();
    QByteArray n = name.toUtf8();
    auto res = takeRpc(tiklite_delete_preset(n.constData()));
    if (!res.ok) {
        QMessageBox::critical(this, QStringLiteral("Error"), res.error);
        return;
    }

    if (res.data.isObject()) {
        presets_ = res.data.toObject().value(QStringLiteral("presets")).toArray();
        rebuildPresetCombo();
    }
    EventBus::shared().emitProfileUpdated(this);
}

void BroadcastDialog::persistDraft()
{
    QByteArray t = titleInput_->text().trimmed().toUtf8();
    QByteArray c = categoryInput_->text().trimmed().toUtf8();
    QByteArray cid = categoryId_.trimmed().toUtf8();
    auto res = takeRpc(
        tiklite_save_draft(t.constData(), c.constData(), cid.constData(), matureCheck_->isChecked()));
    if (res.ok) {
        EventBus::shared().emitProfileUpdated(this);
    }
}

void BroadcastDialog::onCategoryEdited(const QString &text)
{
    if (muteSignals_)
        return;

    categoryId_.clear();
    pendingQuery_ = text.trimmed();
    if (pendingQuery_.isEmpty()) {
        debounceTimer_->stop();
        ++queryGen_;
        suggestionBox_->clear();
        suggestionBox_->hide();
        adjustSize();
        return;
    }
    debounceTimer_->start();
}

void BroadcastDialog::executeCategoryQuery()
{
    const QString query = pendingQuery_;
    if (query.isEmpty())
        return;

    const uint64_t gen = ++queryGen_;
    QPointer<BroadcastDialog> self(this);
    TaskPool::shared().submit([self, query, gen]() {
        QByteArray q = query.toUtf8();
        auto res = takeRpc(tiklite_query_categories(q.constData()));
        TaskPool::shared().dispatchUi([self, res, gen]() {
            if (!self || self->queryGen_.load() != gen)
                return;
            self->suggestionBox_->clear();
            if (!res.ok || !res.data.isArray()) {
                self->suggestionBox_->hide();
                self->adjustSize();
                return;
            }
            QJsonArray arr = res.data.toArray();
            for (const auto &item : arr) {
                QJsonObject obj = item.toObject();
                auto *row = new QListWidgetItem(obj.value(QStringLiteral("title")).toString());
                row->setData(Qt::UserRole, obj.value(QStringLiteral("id")).toString());
                self->suggestionBox_->addItem(row);
            }
            const int n = static_cast<int>(arr.size());
            if (n > 0) {
                const int rowH = std::max(24, self->suggestionBox_->sizeHintForRow(0));
                self->suggestionBox_->setFixedHeight(std::min(130, n * rowH + 8));
                self->suggestionBox_->show();
            } else {
                self->suggestionBox_->hide();
            }
            self->adjustSize();
        });
    });
}

void BroadcastDialog::onCategoryReturnPressed()
{
    if (suggestionBox_->isVisible() && suggestionBox_->count() > 0) {
        QListWidgetItem *item = suggestionBox_->currentItem();
        if (!item) {
            item = suggestionBox_->item(0);
        }
        onSuggestionPicked(item);
    }
}

void BroadcastDialog::onSuggestionPicked(QListWidgetItem *item)
{
    if (!item)
        return;
    debounceTimer_->stop();
    ++queryGen_;
    muteSignals_ = true;
    categoryInput_->setText(item->text());
    categoryId_ = item->data(Qt::UserRole).toString();
    muteSignals_ = false;
    suggestionBox_->hide();
    adjustSize();
}

void BroadcastDialog::setControlsEnabled(bool enabled)
{
    presetCombo_->setEnabled(enabled);
    savePresetBtn_->setEnabled(enabled);
    deletePresetBtn_->setEnabled(enabled && presetCombo_->currentIndex() > 0);
    titleInput_->setEnabled(enabled);
    categoryInput_->setEnabled(enabled);
    matureCheck_->setEnabled(enabled);
    cancelBtn_->setEnabled(enabled);
    goLiveBtn_->setEnabled(enabled);
}

void BroadcastDialog::onGoLiveClicked()
{
    if (starting_ || tiklite_is_starting())
        return;

    debounceTimer_->stop();
    ++queryGen_;
    suggestionBox_->hide();
    persistDraft();

    starting_ = true;
    setControlsEnabled(false);
    goLiveBtn_->setText(QString::fromUtf8("Starting\xE2\x80\xA6"));
    adjustSize();

    QString title = titleInput_->text().trimmed();
    QString cat = categoryInput_->text().trimmed();
    QString cid = categoryId_.trimmed();
    bool mature = matureCheck_->isChecked();

    QPointer<BroadcastDialog> self(this);
    const bool queued = TaskPool::shared().submit([self, title, cat, cid, mature]() {
        QByteArray t = title.toUtf8();
        QByteArray c = cat.toUtf8();
        QByteArray id = cid.toUtf8();
        auto res = takeRpc(
            tiklite_create_broadcast(t.constData(), c.constData(), id.constData(), mature));

        TaskPool::shared().dispatchUi([self, res]() {
            if (!self)
                return;
            self->starting_ = false;
            self->setControlsEnabled(true);
            self->goLiveBtn_->setText(QStringLiteral("Go Live"));

            if (res.ok && res.data.isObject()) {
                QJsonObject obj = res.data.toObject();
                self->ingestUrl_ = obj.value(QStringLiteral("ingest_url")).toString();
                self->streamKey_ = obj.value(QStringLiteral("stream_key")).toString();
                EventBus::shared().emitBroadcastChanged(true, self->ingestUrl_, self->streamKey_);
                self->accept();
            } else {
                QMessageBox::critical(
                    self, QStringLiteral("Error"),
                    QStringLiteral("Failed to start TikTok Live broadcast: %1").arg(res.error));
            }
        });
    });

    if (!queued) {
        starting_ = false;
        setControlsEnabled(true);
        goLiveBtn_->setText(QStringLiteral("Go Live"));
    }
}

} // namespace tiklite
