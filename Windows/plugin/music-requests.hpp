#pragma once

#include <QObject>
#include <QDateTime>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

class QWidget;
class QTableWidget;
class QLabel;
class QSlider;

struct obs_source;

namespace tiklite {

class MusicRequestManager final : public QObject {
    Q_OBJECT
public:
    struct Request {
        QString user;
        QString query;
        QDateTime received;
    };

    static MusicRequestManager &shared();

    QVector<Request> requests() const;
    QString musicFolder() const;
    QString nowPlaying() const;
    QString findLocalTrack(const QString &query) const;
    bool approve(int index, const QString &filePath, QString *error = nullptr);
    void reject(int index);
    void skip();
    void pause();
    void resume();
    bool isPaused() const;
    void setMusicFolder(const QString &folder);
    void setVolume(float volume);
    float volume() const;
    void shutdown();

signals:
    void queueChanged();
    void playbackChanged(const QString &title, const QString &requester);

private:
    explicit MusicRequestManager(QObject *parent = nullptr);
    ~MusicRequestManager() override;

    void onChatEvent(const QString &kind, const QString &user, const QString &text,
                     qint64 count, qint64 value);
    void emitQueueSnapshot();
    bool playFile(const QString &filePath, QString *error);
    static QString titleFromPath(const QString &filePath);

    QVector<Request> queue_;
    QHash<QString, QDateTime> userCooldowns_;
    QSet<QString> scenesWithPlayer_;
    obs_source *musicSource_ = nullptr;
    QString musicFolder_;
    QString nowPlaying_;
    QString nowPlayingUser_;
    float volume_ = 0.65f;
    bool paused_ = false;
};

class MusicRequestDialog final : public QWidget {
    Q_OBJECT
public:
    explicit MusicRequestDialog(QWidget *parent = nullptr);
    void showDialog();

private:
    void refreshQueue();
    void approveSelected();
    void rejectSelected();
    int selectedRow() const;

    QTableWidget *table_ = nullptr;
    QLabel *nowPlayingLabel_ = nullptr;
    QSlider *volumeSlider_ = nullptr;
    QLabel *folderLabel_ = nullptr;
};

void showMusicRequestDialog(QWidget *parent = nullptr);

} // namespace tiklite
