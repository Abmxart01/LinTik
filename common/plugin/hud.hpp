#pragma once

#include <QJsonObject>
#include <QWidget>

class QLabel;
class QTextBrowser;

namespace lintik {

/// The streamer's private chat window. It is a plain desktop window, never an
/// OBS source, so it is not part of any scene or of the overlay server.
class Hud : public QWidget {
    Q_OBJECT
public:
    static Hud &shared();
    static void destroy();

    static QJsonObject config();
    static void setValue(const QString &key, const QJsonValue &value);

    /// Re-reads the settings and shows, hides or restyles the window.
    void apply();
protected:
    void paintEvent(QPaintEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void moveEvent(QMoveEvent *event) override;

private:
    Hud();
    void append(const QJsonObject &event);
    void updateStats();
    void rememberGeometry();

    QLabel *stats_ = nullptr;
    QTextBrowser *feed_ = nullptr;
    class QTimer *saveTimer_ = nullptr;
    bool applying_ = false;
};

} // namespace lintik
