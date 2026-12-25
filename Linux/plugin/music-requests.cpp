#include "music-requests.hpp"

#include "event-bus.hpp"

#include <obs-frontend-api.h>
#include <obs.h>

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDirIterator>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QHash>
#include <QSettings>
#include <QSlider>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace tiklite {
namespace {

constexpr int kMaxRequests = 20;
constexpr int kRequestCooldownSeconds = 20;
const QStringList kAudioFilters = {
    QStringLiteral("*.mp3"), QStringLiteral("*.wav"), QStringLiteral("*.ogg"),
    QStringLiteral("*.flac"), QStringLiteral("*.m4a"), QStringLiteral("*.aac"),
    QStringLiteral("*.opus")
};

QString normalizeQuery(QString value)
{
    value = value.toCaseFolded();
    value.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")),
                  QStringLiteral(" "));
    return value.simplified();
}

} // namespace

MusicRequestManager &MusicRequestManager::shared()
{
    static MusicRequestManager manager;
    return manager;
}

MusicRequestManager::MusicRequestManager(QObject *parent) : QObject(parent)
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("MusicRequests"));
    musicFolder_ = settings.value(QStringLiteral("musicFolder")).toString();
    volume_ = qBound(0.0f, settings.value(QStringLiteral("volume"), 0.65).toFloat(), 1.0f);

    connect(&EventBus::shared(), &EventBus::chatEvent, this,
            [this](const QString &kind, const QString &user, const QString &text,
                   qint64 count, qint64 value) {
                onChatEvent(kind, user, text, count, value);
            });
}

MusicRequestManager::~MusicRequestManager()
{
    shutdown();
}

QVector<MusicRequestManager::Request> MusicRequestManager::requests() const
{
    return queue_;
}

QString MusicRequestManager::musicFolder() const
{
    return musicFolder_;
}

QString MusicRequestManager::nowPlaying() const
{
    return nowPlaying_;
}

void MusicRequestManager::emitQueueSnapshot()
{
    QJsonArray snapshot;
    for (const Request &request : queue_) {
        QJsonObject item;
        item.insert(QStringLiteral("user"), request.user);
        item.insert(QStringLiteral("query"), request.query);
        snapshot.append(item);
    }
    const QString payload = QString::fromUtf8(
        QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
    EventBus::shared().emitChatEvent(QStringLiteral("music-queue"), {}, payload,
                                     queue_.size(), 0);
}

void MusicRequestManager::onChatEvent(const QString &kind, const QString &user,
                                      const QString &text, qint64, qint64)
{
    if (kind != QStringLiteral("chat"))
        return;

    static const QRegularExpression command(
        QStringLiteral("^!(?:sr|song)\\s+(.+)$"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = command.match(text.trimmed());
    if (!match.hasMatch())
        return;

    const QString query = match.captured(1).trimmed();
    if (query.isEmpty() || query.size() > 100)
        return;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    const auto last = userCooldowns_.value(user);
    if (last.isValid() && last.secsTo(now) < kRequestCooldownSeconds)
        return;

    if (queue_.size() >= kMaxRequests)
        return;

    if (userCooldowns_.size() > 2000) {
        for (auto it = userCooldowns_.begin(); it != userCooldowns_.end();) {
            if (!it.value().isValid() || it.value().secsTo(now) > 3600)
                it = userCooldowns_.erase(it);
            else
                ++it;
        }
    }

    userCooldowns_.insert(user, now);
    queue_.append({user, query, now});
    EventBus::shared().emitChatEvent(QStringLiteral("music-request"), user, query, 1, 0);
    emitQueueSnapshot();
    emit queueChanged();
}

QString MusicRequestManager::titleFromPath(const QString &filePath)
{
    return QFileInfo(filePath).completeBaseName();
}

QString MusicRequestManager::findLocalTrack(const QString &query) const
{
    if (musicFolder_.isEmpty() || !QDir(musicFolder_).exists())
        return {};

    const QString needle = normalizeQuery(query);
    if (needle.isEmpty())
        return {};

    QString partial;
    int partialCount = 0;

    QDirIterator it(musicFolder_, kAudioFilters, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString name = normalizeQuery(QFileInfo(path).completeBaseName());
        if (name == needle)
            return path;
        if (name.contains(needle) || needle.contains(name)) {
            partial = path;
            ++partialCount;
            if (partialCount > 1)
                break;
        }
    }

    if (partialCount == 1)
        return partial;
    return {};
}

bool MusicRequestManager::playFile(const QString &filePath, QString *error)
{
    if (!QFileInfo::exists(filePath)) {
        if (error)
            *error = QStringLiteral("Audio file does not exist.");
        return false;
    }

    obs_source_t *sceneSource = obs_frontend_get_current_scene();
    if (!sceneSource) {
        if (error)
            *error = QStringLiteral("OBS has no active scene.");
        return false;
    }

    const char *sceneNameRaw = obs_source_get_name(sceneSource);
    const QString sceneName = QString::fromUtf8(sceneNameRaw ? sceneNameRaw : "");
    obs_scene_t *scene = obs_scene_from_source(sceneSource);
    if (!scene) {
        obs_source_release(sceneSource);
        if (error)
            *error = QStringLiteral("Could not access the active OBS scene.");
        return false;
    }

    obs_data_t *settings = obs_data_create();
    const QByteArray encodedPath = QFileInfo(filePath).absoluteFilePath().toUtf8();
    obs_data_set_string(settings, "local_file", encodedPath.constData());
    obs_data_set_bool(settings, "is_local_file", true);
    obs_data_set_bool(settings, "looping", false);
    obs_data_set_bool(settings, "restart_on_activate", false);
    obs_data_set_bool(settings, "close_when_inactive", false);

    if (!musicSource_) {
        musicSource_ = obs_source_create("ffmpeg_source", "LinTik Music Player", settings, nullptr);
        if (!musicSource_) {
            obs_data_release(settings);
            obs_source_release(sceneSource);
            if (error)
                *error = QStringLiteral("OBS could not create its FFmpeg media source.");
            return false;
        }
    } else {
        obs_source_update(musicSource_, settings);
    }

    if (!scenesWithPlayer_.contains(sceneName)) {
        obs_scene_add(scene, musicSource_);
        scenesWithPlayer_.insert(sceneName);
    }

    obs_source_set_volume(musicSource_, volume_);
    obs_data_release(settings);
    obs_source_release(sceneSource);

    obs_source_media_restart(musicSource_);
    paused_ = false;
    nowPlaying_ = titleFromPath(filePath);
    return true;
}

bool MusicRequestManager::approve(int index, const QString &filePath, QString *error)
{
    if (index < 0 || index >= queue_.size()) {
        if (error)
            *error = QStringLiteral("The selected request no longer exists.");
        return false;
    }

    const Request request = queue_.at(index);
    if (!playFile(filePath, error))
        return false;

    nowPlayingUser_ = request.user;
    queue_.removeAt(index);
    emitQueueSnapshot();
    EventBus::shared().emitChatEvent(QStringLiteral("music"), request.user,
                                     nowPlaying_, 1, 0);
    emit playbackChanged(nowPlaying_, nowPlayingUser_);
    emit queueChanged();
    return true;
}

void MusicRequestManager::reject(int index)
{
    if (index < 0 || index >= queue_.size())
        return;
    queue_.removeAt(index);
    emitQueueSnapshot();
    emit queueChanged();
}

void MusicRequestManager::skip()
{
    if (musicSource_)
        obs_source_media_stop(musicSource_);
    EventBus::shared().emitChatEvent(QStringLiteral("music-clear"), {}, {}, 0, 0);
    nowPlaying_.clear();
    nowPlayingUser_.clear();
    paused_ = false;
    emit playbackChanged({}, {});
}

void MusicRequestManager::pause()
{
    if (musicSource_) {
        obs_source_media_play_pause(musicSource_, true);
        paused_ = true;
    }
}

void MusicRequestManager::resume()
{
    if (musicSource_) {
        obs_source_media_play_pause(musicSource_, false);
        paused_ = false;
    }
}

bool MusicRequestManager::isPaused() const
{
    return paused_;
}

void MusicRequestManager::setMusicFolder(const QString &folder)
{
    if (!QDir(folder).exists())
        return;
    musicFolder_ = QDir(folder).absolutePath();
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("MusicRequests"));
    settings.setValue(QStringLiteral("musicFolder"), musicFolder_);
}

void MusicRequestManager::setVolume(float volume)
{
    volume_ = qBound(0.0f, volume, 1.0f);
    if (musicSource_)
        obs_source_set_volume(musicSource_, volume_);
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("MusicRequests"));
    settings.setValue(QStringLiteral("volume"), volume_);
}

float MusicRequestManager::volume() const
{
    return volume_;
}

void MusicRequestManager::shutdown()
{
    if (musicSource_) {
        obs_source_media_stop(musicSource_);
        obs_source_release(musicSource_);
        musicSource_ = nullptr;
    }
    scenesWithPlayer_.clear();
}

MusicRequestDialog::MusicRequestDialog(QWidget *parent) : QWidget(parent)
{
    setWindowTitle(QStringLiteral("LinTik · Music Requests"));
    setWindowFlags(Qt::Window);
    setMinimumSize(650, 430);

    auto *root = new QVBoxLayout(this);
    auto *intro = new QLabel(
        QStringLiteral("Viewers can request a track by commenting <b>!sr song name</b>. "
                       "Requests are matched against your local music folder; approve to play through OBS."),
        this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    nowPlayingLabel_ = new QLabel(QStringLiteral("NOT PLAYING"), this);
    nowPlayingLabel_->setStyleSheet(QStringLiteral(
        "font-weight:700; letter-spacing:1px; color:#b8c4d2; padding:5px 0;"));
    root->addWidget(nowPlayingLabel_);

    table_ = new QTableWidget(0, 3, this);
    table_->setHorizontalHeaderLabels({QStringLiteral("VIEWER"), QStringLiteral("REQUEST"), QStringLiteral("RECEIVED")});
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    root->addWidget(table_, 1);

    auto *folderRow = new QHBoxLayout();
    folderLabel_ = new QLabel(this);
    folderLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    folderLabel_->setStyleSheet(QStringLiteral("color:#8c98a7; font-size:11px;"));
    folderRow->addWidget(folderLabel_, 1);
    auto *folderButton = new QPushButton(QStringLiteral("Music Folder"), this);
    folderRow->addWidget(folderButton);
    root->addLayout(folderRow);

    auto *controls = new QHBoxLayout();
    auto *approve = new QPushButton(QStringLiteral("Approve & Play"), this);
    auto *reject = new QPushButton(QStringLiteral("Reject"), this);
    auto *pause = new QPushButton(QStringLiteral("Pause"), this);
    auto *resume = new QPushButton(QStringLiteral("Resume"), this);
    auto *skip = new QPushButton(QStringLiteral("Stop / Skip"), this);
    controls->addWidget(approve);
    controls->addWidget(reject);
    controls->addWidget(pause);
    controls->addWidget(resume);
    controls->addWidget(skip);
    controls->addStretch();

    auto *volumeLabel = new QLabel(QStringLiteral("Volume"), this);
    controls->addWidget(volumeLabel);
    volumeSlider_ = new QSlider(Qt::Horizontal, this);
    volumeSlider_->setRange(0, 100);
    volumeSlider_->setFixedWidth(110);
    volumeSlider_->setValue(static_cast<int>(MusicRequestManager::shared().volume() * 100));
    controls->addWidget(volumeSlider_);
    root->addLayout(controls);

    connect(&MusicRequestManager::shared(), &MusicRequestManager::queueChanged,
            this, &MusicRequestDialog::refreshQueue);
    connect(&MusicRequestManager::shared(), &MusicRequestManager::playbackChanged,
            this, [this](const QString &title, const QString &requester) {
                nowPlayingLabel_->setText(title.isEmpty()
                    ? QStringLiteral("NOT PLAYING")
                    : QStringLiteral("NOW PLAYING  ·  %1  ·  REQUESTED BY @%2").arg(title, requester));
            });
    connect(folderButton, &QPushButton::clicked, this, [this]() {
        const QString folder = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Choose local music folder"),
            MusicRequestManager::shared().musicFolder());
        if (!folder.isEmpty()) {
            MusicRequestManager::shared().setMusicFolder(folder);
            refreshQueue();
        }
    });
    connect(approve, &QPushButton::clicked, this, &MusicRequestDialog::approveSelected);
    connect(reject, &QPushButton::clicked, this, &MusicRequestDialog::rejectSelected);
    connect(pause, &QPushButton::clicked, this, []() {
        MusicRequestManager::shared().pause();
    });
    connect(resume, &QPushButton::clicked, this, []() {
        MusicRequestManager::shared().resume();
    });
    connect(skip, &QPushButton::clicked, this, []() {
        MusicRequestManager::shared().skip();
    });
    connect(volumeSlider_, &QSlider::valueChanged, this, [](int value) {
        MusicRequestManager::shared().setVolume(static_cast<float>(value) / 100.0f);
    });

    refreshQueue();
}

void MusicRequestDialog::showDialog()
{
    show();
    raise();
    activateWindow();
}

int MusicRequestDialog::selectedRow() const
{
    const QModelIndexList rows = table_->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : rows.first().row();
}

void MusicRequestDialog::refreshQueue()
{
    const auto requests = MusicRequestManager::shared().requests();
    table_->setRowCount(requests.size());
    for (int i = 0; i < requests.size(); ++i) {
        const auto &request = requests.at(i);
        table_->setItem(i, 0, new QTableWidgetItem(request.user));
        table_->setItem(i, 1, new QTableWidgetItem(request.query));
        table_->setItem(i, 2, new QTableWidgetItem(
            request.received.toLocalTime().toString(QStringLiteral("HH:mm:ss"))));
    }
    folderLabel_->setText(MusicRequestManager::shared().musicFolder().isEmpty()
        ? QStringLiteral("No local music folder selected")
        : QStringLiteral("Library: %1").arg(MusicRequestManager::shared().musicFolder()));
}

void MusicRequestDialog::approveSelected()
{
    const int row = selectedRow();
    if (row < 0)
        return;

    const auto requests = MusicRequestManager::shared().requests();
    if (row >= requests.size())
        return;

    const auto &request = requests.at(row);
    QString path = MusicRequestManager::shared().findLocalTrack(request.query);
    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Choose track for %1").arg(request.user),
            MusicRequestManager::shared().musicFolder(),
            QStringLiteral("Audio files (*.mp3 *.wav *.ogg *.flac *.m4a *.aac *.opus)"));
    }
    if (path.isEmpty())
        return;

    QString error;
    if (!MusicRequestManager::shared().approve(row, path, &error))
        QMessageBox::warning(this, QStringLiteral("Could not play track"), error);
}

void MusicRequestDialog::rejectSelected()
{
    const int row = selectedRow();
    if (row >= 0)
        MusicRequestManager::shared().reject(row);
}

void showMusicRequestDialog(QWidget *parent)
{
    auto *dialog = new MusicRequestDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->showDialog();
}

} // namespace tiklite
