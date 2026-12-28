#pragma once

#include <QJsonObject>
#include <QWidget>

class QLabel;
class QSizeGrip;
class QTextBrowser;

namespace lintik {

/// The streamer's private floating window. It is a plain desktop window, never an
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
    /// Empty when the OS excludes the HUD from screen capture, else the reason it does not.
    QString captureNote() const { return captureNote_; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void moveEvent(QMoveEvent *event) override;

private:
    Hud();
    void append(const QJsonObject &event);
    void updateStats();
    void rememberGeometry();

    QLabel *stats_ = nullptr;
    QTextBrowser *feed_ = nullptr;
    QSizeGrip *grip_ = nullptr;
    class QTimer *saveTimer_ = nullptr;
    QString captureNote_;
    int opacity_ = 70;
    bool applying_ = false;
};

} // namespace lintik
