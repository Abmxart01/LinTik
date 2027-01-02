#include "hud.hpp"
#include "chat-view.hpp"
#include "hub.hpp"

#include <QCloseEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

namespace lintik {
namespace {
Hud *g_hud = nullptr;
}

Hud &Hud::shared()
{
    if (!g_hud)
        g_hud = new Hud();
    return *g_hud;
}

void Hud::destroy()
{
    if (g_hud)
        g_hud->rememberGeometry();
    delete g_hud;
    g_hud = nullptr;
}

QJsonObject Hud::config()
{
    return Hub::shared().ui().value(QStringLiteral("hud")).toObject();
}

void Hud::setValue(const QString &key, const QJsonValue &value)
{
    QJsonObject cfg = config();
    cfg.insert(key, value);
    Hub::shared().setUiSection(QStringLiteral("hud"), cfg);
    shared().apply();
}

Hud::Hud() : QWidget(nullptr)
{
    setObjectName(QStringLiteral("lintikHud"));
    setWindowTitle(QStringLiteral("LinTik HUD"));
    setAttribute(Qt::WA_QuitOnClose, false);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setMinimumSize(220, 160);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 6, 8, 2);
    root->setSpacing(2);
    stats_ = new QLabel(this);
    stats_->setAttribute(Qt::WA_TransparentForMouseEvents);
    feed_ = new QTextBrowser(this);
    feed_->setAttribute(Qt::WA_TransparentForMouseEvents);
    feed_->setFrameShape(QFrame::NoFrame);
    feed_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    feed_->setStyleSheet(QStringLiteral("background: transparent; color: white;"));
    feed_->document()->setMaximumBlockCount(180);
    root->addWidget(stats_);
    root->addWidget(feed_, 1);

    saveTimer_ = new QTimer(this);
    saveTimer_->setSingleShot(true);
    saveTimer_->setInterval(600);
    connect(saveTimer_, &QTimer::timeout, this, &Hud::rememberGeometry);

    connect(&Hub::shared(), &Hub::eventReceived, this, &Hud::append);
    connect(&Hub::shared(), &Hub::statsChanged, this, &Hud::updateStats);
    connect(&Hub::shared(), &Hub::historyCleared, feed_, &QTextBrowser::clear);
    updateStats();
}

void Hud::apply()
{
    const QJsonObject c = config();
    applying_ = true;
    // An ordinary window on purpose: anti-cheat systems can flag windows that stay
    // on top of a game, pass clicks through or hide from capture.
    // Off unless asked for: a window over a game may be flagged by its anti-cheat.
    const Qt::WindowFlags flags = c.value(QStringLiteral("on_top")).toBool() ? Qt::Window | Qt::WindowStaysOnTopHint : Qt::WindowFlags(Qt::Window);
    if (flags != windowFlags())
        setWindowFlags(flags); // hides the window; shown again below

    QFont font = QGuiApplication::font();
    const QString family = c.value(QStringLiteral("font_family")).toString();
    if (!family.isEmpty())
        font.setFamily(family);
    font.setPointSize(qBound(8, c.value(QStringLiteral("font_size")).toInt(12), 40));
    stats_->setFont(font);
    feed_->setFont(font);
    stats_->setStyleSheet(QStringLiteral("color: #cfd3da;"));
    stats_->setVisible(c.value(QStringLiteral("show_stats")).toBool(true));

    const QRect screen = QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->availableGeometry()
                                                          : QRect(0, 0, 1280, 720);
    QRect rect(c.value(QStringLiteral("x")).toInt(screen.left() + 40), c.value(QStringLiteral("y")).toInt(screen.top() + 80),
               c.value(QStringLiteral("w")).toInt(360), c.value(QStringLiteral("h")).toInt(480));
    bool onScreen = false;
    for (QScreen *s : QGuiApplication::screens())
        onScreen = onScreen || s->availableGeometry().intersects(rect);
    if (!onScreen)
        rect.moveTopLeft(screen.topLeft() + QPoint(40, 80)); // saved on a monitor that is gone
    setGeometry(rect);

    setVisible(c.value(QStringLiteral("visible")).toBool());
    update();
    applying_ = false;
}

void Hud::append(const QJsonObject &e)
{
    const QJsonObject c = config();
    const QString kind = e.value(QStringLiteral("kind")).toString();
    if ((kind == QStringLiteral("join") && !c.value(QStringLiteral("show_joins")).toBool(true)) || (kind == QStringLiteral("chat") && !c.value(QStringLiteral("show_chat")).toBool(true)) ||
        (kind == QStringLiteral("gift") && !c.value(QStringLiteral("show_gifts")).toBool(true)) ||
        (kind == QStringLiteral("follow") && !c.value(QStringLiteral("show_follows")).toBool(true)))
        return;
    feed_->append(ChatView::lineHtml(e, Hub::shared().isHighlighted(e), false));
    feed_->verticalScrollBar()->setValue(feed_->verticalScrollBar()->maximum());
}

void Hud::updateStats()
{
    stats_->setText(QStringLiteral("Viewers %1    Likes %2").arg(Hub::shared().viewers()).arg(Hub::shared().likes()));
}

void Hud::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(14, 16, 20));
}

void Hud::closeEvent(QCloseEvent *event)
{
    // Only the window's own close button turns the setting off, not OBS quitting.
    if (event->spontaneous())
        setValue(QStringLiteral("visible"), false);
    QWidget::closeEvent(event);
}

void Hud::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (!applying_ && isVisible())
        saveTimer_->start();
}

void Hud::moveEvent(QMoveEvent *event)
{
    QWidget::moveEvent(event);
    if (!applying_ && isVisible())
        saveTimer_->start();
}

void Hud::rememberGeometry()
{
    if (!isVisible())
        return;
    QJsonObject c = config();
    const QRect r = geometry();
    c.insert(QStringLiteral("x"), r.x());
    c.insert(QStringLiteral("y"), r.y());
    c.insert(QStringLiteral("w"), r.width());
    c.insert(QStringLiteral("h"), r.height());
    Hub::shared().setUiSection(QStringLiteral("hud"), c);
}

} // namespace lintik
