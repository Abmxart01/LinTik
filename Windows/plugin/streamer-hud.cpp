#include "streamer-hud.hpp"

#include "event-bus.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QScrollBar>
#include <QSizeGrip>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTime>
#include <QVBoxLayout>

namespace tiklite {
namespace {

constexpr int kMaxHudMessages = 90;

QString compactNumber(qint64 value)
{
    if (value >= 1000000)
        return QString::number(static_cast<double>(value) / 1000000.0, 'f', 1) +
               QStringLiteral("M");
    if (value >= 10000)
        return QString::number(static_cast<double>(value) / 1000.0, 'f', 1) +
               QStringLiteral("K");
    return QString::number(value);
}

QString userColor(const QString &user)
{
    uint32_t hash = 2166136261u;
    for (QChar ch : user) {
        hash ^= ch.unicode();
        hash *= 16777619u;
    }
    static const char *palette[] = {
        "#8cc8ff", "#9de2bd", "#f4ca83", "#e7a9d0",
        "#c6b4ff", "#f3ad84", "#87d9d0", "#f0a3a3"
    };
    return QString::fromLatin1(palette[hash % (sizeof(palette) / sizeof(palette[0]))]);
}

} // namespace

StreamerHudWidget::StreamerHudWidget(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("linTikStreamerHud"));
    setWindowTitle(QStringLiteral("LinTik Streamer HUD"));
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setMinimumSize(320, 260);
    resize(390, 430);

    buildLayout();

    QObject::connect(&EventBus::shared(), &EventBus::chatEvent, this,
                     [this](const QString &kind, const QString &user, const QString &text,
                            qint64 count, qint64 value) {
                         appendChatEvent(kind, user, text, count, value);
                     });

    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("StreamerHUD"));
    const QByteArray savedGeometry = settings.value(QStringLiteral("geometry")).toByteArray();
    if (savedGeometry.isEmpty() || !restoreGeometry(savedGeometry)) {
        if (QScreen *screen = QGuiApplication::primaryScreen()) {
            const QRect area = screen->availableGeometry();
            move(area.right() - width() - 24, area.bottom() - height() - 48);
        }
    }
    setClickThrough(settings.value(QStringLiteral("clickThrough"), false).toBool());
}

StreamerHudWidget::~StreamerHudWidget()
{
    saveSettings();
}

void StreamerHudWidget::buildLayout()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);

    auto *panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("hudPanel"));
    panel->setStyleSheet(QStringLiteral(
        "QFrame#hudPanel {"
        " background: rgba(15, 18, 24, 238);"
        " border: 1px solid rgba(255,255,255,38);"
        " border-radius: 10px;"
        "}"));
    outer->addWidget(panel);

    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(12, 9, 8, 7);
    layout->setSpacing(7);

    header_ = new QWidget(panel);
    header_->setCursor(Qt::SizeAllCursor);
    header_->installEventFilter(this);
    auto *headerLayout = new QHBoxLayout(header_);
    headerLayout->setContentsMargins(1, 0, 1, 0);
    headerLayout->setSpacing(8);

    title_ = new QLabel(QStringLiteral("LINTIK  /  STREAMER HUD"), header_);
    title_->setStyleSheet(QStringLiteral(
        "QLabel { color: #eef2f7; font-size: 11px; font-weight: 700; letter-spacing: 1px; }"));
    title_->installEventFilter(this);
    headerLayout->addWidget(title_);

    modeLabel_ = new QLabel(QStringLiteral("DESKTOP"), header_);
    modeLabel_->setStyleSheet(QStringLiteral(
        "QLabel { color: #8f9baa; font-size: 9px; font-weight: 600; }"));
    headerLayout->addWidget(modeLabel_);
    headerLayout->addStretch();

    auto *hideButton = new QPushButton(QStringLiteral("×"), header_);
    hideButton->setFixedSize(24, 24);
    hideButton->setCursor(Qt::PointingHandCursor);
    hideButton->setToolTip(QStringLiteral("Hide Streamer HUD"));
    hideButton->setStyleSheet(QStringLiteral(
        "QPushButton { color: #aab4c0; background: transparent; border: 0;"
        " font-size: 18px; }"
        "QPushButton:hover { color: #ffffff; background: rgba(255,255,255,24);"
        " border-radius: 5px; }"));
    QObject::connect(hideButton, &QPushButton::clicked, this, [this]() { hide(); });
    headerLayout->addWidget(hideButton);
    layout->addWidget(header_);

    feed_ = new QTextBrowser(panel);
    feed_->setReadOnly(true);
    feed_->setOpenExternalLinks(false);
    feed_->setOpenLinks(false);
    feed_->setFrameShape(QFrame::NoFrame);
    feed_->document()->setMaximumBlockCount(kMaxHudMessages);
    feed_->document()->setDefaultStyleSheet(
        QStringLiteral("body { margin: 0; } p { margin: 3px 0; line-height: 1.35; }"));
    feed_->setStyleSheet(QStringLiteral(
        "QTextBrowser { color: #e7edf4; background: transparent; border: 0;"
        " font-size: 12px; selection-background-color: rgba(112,160,220,100); }"
        "QScrollBar:vertical { width: 5px; background: transparent; }"
        "QScrollBar::handle:vertical { background: rgba(255,255,255,52);"
        " border-radius: 2px; min-height: 22px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"));
    layout->addWidget(feed_, 1);

    auto *footer = new QHBoxLayout();
    footer->setContentsMargins(1, 0, 1, 0);
    auto *hint = new QLabel(QStringLiteral("Separate desktop window · drag header to move"), panel);
    hint->setStyleSheet(QStringLiteral("QLabel { color: #798595; font-size: 9px; }"));
    footer->addWidget(hint);
    footer->addStretch();
    auto *grip = new QSizeGrip(panel);
    grip->setFixedSize(13, 13);
    footer->addWidget(grip, 0, Qt::AlignBottom | Qt::AlignRight);
    layout->addLayout(footer);

    setToolTip(QStringLiteral(
        "Streamer-only desktop HUD. OBS Display Capture may capture this window; "
        "use Game Capture or an appropriate Window Capture setup when keeping it off-stream."));
}

bool StreamerHudWidget::clickThrough() const
{
    return clickThrough_;
}

void StreamerHudWidget::setClickThrough(bool enabled)
{
    clickThrough_ = enabled;
    const bool wasVisible = isVisible();
    setWindowFlag(Qt::WindowTransparentForInput, enabled);
    if (wasVisible)
        show();
    if (modeLabel_) {
        modeLabel_->setText(enabled ? QStringLiteral("CLICK-THROUGH")
                                    : QStringLiteral("DESKTOP"));
    }
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("StreamerHUD"));
    settings.setValue(QStringLiteral("clickThrough"), enabled);
}

bool StreamerHudWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == header_ || watched == title_) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton) {
                dragging_ = true;
                dragOffset_ = mouse->globalPosition().toPoint() - frameGeometry().topLeft();
                return true;
            }
        } else if (event->type() == QEvent::MouseMove && dragging_) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->buttons().testFlag(Qt::LeftButton)) {
                move(mouse->globalPosition().toPoint() - dragOffset_);
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonRelease) {
            dragging_ = false;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void StreamerHudWidget::closeEvent(QCloseEvent *event)
{
    saveSettings();
    hide();
    event->ignore();
}

void StreamerHudWidget::appendChatEvent(const QString &kind, const QString &user,
                                        const QString &text, qint64 count, qint64 value)
{
    if (kind == QStringLiteral("stats")) {
        modeLabel_->setText(QStringLiteral("%1 VIEWERS · %2 LIKES")
                                .arg(compactNumber(count), compactNumber(value)));
        return;
    }
    if (kind == QStringLiteral("join") || kind == QStringLiteral("music-request") ||
        kind == QStringLiteral("music") || kind == QStringLiteral("music-clear"))
        return;

    const bool wasAtBottom = feed_->verticalScrollBar()->value() >=
                             feed_->verticalScrollBar()->maximum() - 18;
    const QString time = QTime::currentTime().toString(QStringLiteral("HH:mm"));
    const QString safeUser = user.toHtmlEscaped();
    const QString safeText = text.toHtmlEscaped();
    QString html;

    if (kind == QStringLiteral("chat")) {
        html = QStringLiteral(
            "<p><span style='color:#778495;font-size:10px'>[%1]</span> "
            "<b style='color:%2'>%3</b> <span style='color:#e7edf4'>%4</span></p>")
                   .arg(time, userColor(user), safeUser, safeText);
    } else if (kind == QStringLiteral("gift")) {
        const QString coins = value > 0
                                  ? QStringLiteral(" · %1 coins").arg(compactNumber(value))
                                  : QString();
        html = QStringLiteral(
            "<p><span style='color:#778495;font-size:10px'>[%1]</span> "
            "<span style='color:#f4c56d'>GIFT</span> "
            "<b style='color:#f3d79a'>%2</b> sent <b>%3 ×%4</b>%5</p>")
                   .arg(time, safeUser, safeText, QString::number(qMax<qint64>(1, count)),
                        coins.toHtmlEscaped());
    } else if (kind == QStringLiteral("follow")) {
        html = QStringLiteral(
            "<p><span style='color:#778495;font-size:10px'>[%1]</span> "
            "<span style='color:#91d7ae'>FOLLOW</span> "
            "<b style='color:#b8e6ca'>%2</b> followed</p>")
                   .arg(time, safeUser);
    } else if (kind == QStringLiteral("share")) {
        html = QStringLiteral(
            "<p><span style='color:#778495;font-size:10px'>[%1]</span> "
            "<span style='color:#8fc8f3'>SHARE</span> "
            "<b>%2</b> shared the LIVE</p>")
                   .arg(time, safeUser);
    } else {
        html = QStringLiteral("<p><span style='color:#778495'>[%1] %2</span></p>")
                   .arg(time, safeText);
    }

    feed_->append(html);
    if (wasAtBottom)
        feed_->verticalScrollBar()->setValue(feed_->verticalScrollBar()->maximum());
}

void StreamerHudWidget::saveSettings() const
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("StreamerHUD"));
    settings.setValue(QStringLiteral("geometry"), saveGeometry());
    settings.setValue(QStringLiteral("clickThrough"), clickThrough_);
}

StreamerHudController &StreamerHudController::shared()
{
    static StreamerHudController controller;
    return controller;
}

StreamerHudWidget *StreamerHudController::ensureView()
{
    if (!view_)
        view_ = new StreamerHudWidget();
    return view_;
}

void StreamerHudController::toggleVisibility()
{
    StreamerHudWidget *view = ensureView();
    if (view->isVisible()) {
        view->hide();
    } else {
        view->show();
        view->raise();
    }
}

bool StreamerHudController::toggleClickThrough()
{
    StreamerHudWidget *view = ensureView();
    view->setClickThrough(!view->clickThrough());
    return view->clickThrough();
}

bool StreamerHudController::isClickThrough() const
{
    if (view_)
        return view_->clickThrough();

    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("StreamerHUD"));
    return settings.value(QStringLiteral("clickThrough"), false).toBool();
}

void StreamerHudController::shutdown()
{
    if (view_) {
        view_->hide();
        delete view_;
        view_ = nullptr;
    }
}

} // namespace tiklite
