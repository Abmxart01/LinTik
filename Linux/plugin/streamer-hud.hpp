#pragma once

#include <QPointer>
#include <QPoint>
#include <QString>
#include <QWidget>

class QCloseEvent;
class QEvent;
class QLabel;
class QTextBrowser;
class QMouseEvent;
class QWidget;

namespace tiklite {

class StreamerHudWidget final : public QWidget {
public:
    explicit StreamerHudWidget(QWidget *parent = nullptr);
    ~StreamerHudWidget() override;

    bool clickThrough() const;
    void setClickThrough(bool enabled);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void buildLayout();
    void appendChatEvent(const QString &kind, const QString &user, const QString &text,
                         qint64 count, qint64 value);
    void saveSettings() const;

    QWidget *header_ = nullptr;
    QLabel *title_ = nullptr;
    QLabel *modeLabel_ = nullptr;
    QTextBrowser *feed_ = nullptr;
    QPoint dragOffset_;
    bool dragging_ = false;
    bool clickThrough_ = false;
};

class StreamerHudController final {
public:
    static StreamerHudController &shared();

    void toggleVisibility();
    bool toggleClickThrough();
    bool isClickThrough() const;
    void shutdown();

private:
    StreamerHudController() = default;
    StreamerHudWidget *ensureView();

    QPointer<StreamerHudWidget> view_;
};

} // namespace tiklite
