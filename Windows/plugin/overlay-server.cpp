#include "overlay-server.hpp"

#include "event-bus.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QColor>
#include <QTextCharFormat>
#include <QSyntaxHighlighter>
#include <QRegularExpression>
#include <QFontDatabase>
#include <QFileDialog>
#include <QFile>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTextBrowser>
#include <QTextDocument>
#include <QStringList>
#include <QVBoxLayout>
#include <QTcpSocket>
#include <QUrlQuery>

namespace tiklite {
namespace {

constexpr int kMaxOverlayEvents = 120;

QStringList cssWidgetNames()
{
    return {QStringLiteral("Chat"), QStringLiteral("Gift alerts"),
            QStringLiteral("Follow alerts"), QStringLiteral("Counters"),
            QStringLiteral("Now Playing"), QStringLiteral("Music Queue")};
}

QString cssKeyFor(const QString &name)
{
    if (name == QStringLiteral("Gift alerts"))
        return QStringLiteral("gift");
    if (name == QStringLiteral("Follow alerts"))
        return QStringLiteral("follow");
    if (name == QStringLiteral("Counters"))
        return QStringLiteral("counters");
    if (name == QStringLiteral("Now Playing"))
        return QStringLiteral("nowplaying");
    if (name == QStringLiteral("Music Queue"))
        return QStringLiteral("musicqueue");
    return QStringLiteral("chat");
}

QString defaultCss()
{
    return QStringLiteral(
        "/* LinTik Public Overlay — customize each widget independently. */\n"
        ".lt-overlay { position: fixed; inset: 0; width: 100%; height: 100%; "
        "pointer-events: none; font-family: Arial, sans-serif; }\n"
        ".lt-chat-panel { position: fixed; right: 28px; bottom: 28px; width: min(390px, 90vw); "
        "background: rgba(13, 17, 23, .82); border: 1px solid rgba(255,255,255,.12); "
        "border-radius: 10px; padding: 12px 14px; }\n"
        ".lt-chat-row { margin: 5px 0; color: #f2f5f8; font-size: 17px; line-height: 1.35; "
        "overflow-wrap: anywhere; }\n"
        ".lt-user { color: #8cc8ff; font-weight: 700; margin-right: 6px; }\n"
        ".lt-message { color: #f2f5f8; }\n"
        ".lt-alert { position: fixed; top: 16%; left: 50%; transform: translateX(-50%); "
        "padding: 12px 16px; border-radius: 9px; background: rgba(16,20,27,.90); "
        "color: white; font-weight: 700; font-size: 19px; animation: lt-enter .18s ease-out; }\n"
        ".lt-now-playing { position: fixed; left: 28px; bottom: 28px; padding: 9px 13px; "
        "border-radius: 8px; background: rgba(13,17,23,.88); color: #f2f5f8; "
        "font-size: 14px; font-weight: 700; }\n"
        ".lt-stats { position: fixed; top: 28px; left: 28px; display: flex; gap: 12px; "
        "padding: 8px 12px; border-radius: 8px; background: rgba(13,17,23,.88); "
        "color: #f2f5f8; font-size: 13px; font-weight: 700; }\n"
        ".lt-alert-gift { border-left: 3px solid #efc36c; }\n"
        ".lt-alert-follow { border-left: 3px solid #83d6a7; }\n"
        ".lt-music-queue { position: fixed; top: 28px; right: 28px; width: 280px; "
        "padding: 10px 12px; border-radius: 9px; background: rgba(13,17,23,.88); "
        "color: #f2f5f8; font-size: 13px; }\n"
        ".lt-music-queue ol { margin: 7px 0 0; padding-left: 22px; }\n"
        ".lt-music-queue li { margin: 5px 0; overflow-wrap: anywhere; }\n"
        ".lt-muted { color: #99a4b1; font-size: 12px; }\n"
        "@keyframes lt-enter { from { opacity: 0; transform: translateY(8px); } to { opacity: 1; transform: translateY(0); } }\n");
}

QString previewHtml(const QString &css)
{
    return QStringLiteral(
        "<html><head><style>"
        "body{background:#151a22;color:#eef2f7;font:14px Arial;padding:12px}"
        ".lt-chat-panel{background:rgba(13,17,23,.82);border:1px solid #343d48;"
        "border-radius:10px;padding:12px}"
        ".lt-chat-row{margin:7px 0;font-size:14px}"
        ".lt-user{color:#8cc8ff;font-weight:700;margin-right:6px}"
        ".lt-alert{margin-top:10px;padding:10px;border-radius:8px;background:#222a35;color:white}"
        "</style><style>%1</style></head><body>"
        "<div class='lt-overlay'><div class='lt-chat-panel'><div class='lt-muted'>LIVE CHAT PREVIEW</div>"
        "<div class='lt-chat-row'><b class='lt-user'>@viewer_01</b>"
        "<span class='lt-message'>Halo bang, semangat live-nya!</span></div>"
        "<div class='lt-chat-row'><b class='lt-user'>@minecraft_id</b>"
        "<span class='lt-message'>Main survival lagi dong</span></div></div>"
        "<div class='lt-alert lt-alert-gift'>GIFT · @supporter sent Rose ×5</div>"
        "<div class='lt-alert lt-alert-follow'>FOLLOW · @newviewer followed</div>"
        "<div class='lt-now-playing'>NOW PLAYING · Example Track</div>"
        "<div class='lt-music-queue'><div class='lt-muted'>REQUEST QUEUE</div>"
        "<ol><li>@viewer_01 — Example Track</li><li>@viewer_02 — Another Song</li></ol></div>"
        "<div class='lt-stats'>VIEWERS 128 · LIKES 24K</div>"
        "<div class='lt-music-queue'><div class='lt-muted'>REQUEST QUEUE</div>"
        "<ol><li>@viewer_01 — Example Track</li><li>@viewer_02 — Another Song</li></ol></div></div>"
        "</body></html>").arg(css);
}

QString cssValidationError(const QString &css)
{
    const QString lower = css.toLower();
    if (lower.contains(QStringLiteral("@import")) ||
        lower.contains(QStringLiteral("url(")) ||
        lower.contains(QStringLiteral("expression(")) ||
        lower.contains(QStringLiteral("javascript:")) ||
        lower.contains(QStringLiteral("</style"))) {
        return QStringLiteral("External resources and executable CSS expressions are disabled.");
    }

    int braces = 0;
    int parentheses = 0;
    QChar quote;
    bool escaped = false;
    bool comment = false;
    for (int i = 0; i < css.size(); ++i) {
        const QChar ch = css.at(i);
        const QChar next = i + 1 < css.size() ? css.at(i + 1) : QChar();
        if (comment) {
            if (ch == QLatin1Char('*') && next == QLatin1Char('/')) {
                comment = false;
                ++i;
            }
            continue;
        }
        if (!quote.isNull()) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (ch == QLatin1Char('\\')) {
                escaped = true;
                continue;
            }
            if (ch == quote)
                quote = QChar();
            continue;
        }
        if (ch == QLatin1Char('/') && next == QLatin1Char('*')) {
            comment = true;
            ++i;
        } else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            quote = ch;
        } else if (ch == QLatin1Char('{')) {
            ++braces;
        } else if (ch == QLatin1Char('}')) {
            if (--braces < 0)
                return QStringLiteral("Unexpected closing brace '}'.");
        } else if (ch == QLatin1Char('(')) {
            ++parentheses;
        } else if (ch == QLatin1Char(')')) {
            if (--parentheses < 0)
                return QStringLiteral("Unexpected closing parenthesis ')'.");
        }
    }
    if (comment)
        return QStringLiteral("Unclosed CSS comment.");
    if (!quote.isNull())
        return QStringLiteral("Unclosed quoted string.");
    if (braces != 0)
        return QStringLiteral("CSS braces are unbalanced.");
    if (parentheses != 0)
        return QStringLiteral("CSS parentheses are unbalanced.");
    return {};
}

bool cssIsSafe(const QString &css)
{
    return cssValidationError(css).isEmpty();
}

} // namespace

OverlayServer &OverlayServer::shared()
{
    static OverlayServer instance;
    return instance;
}

OverlayServer::OverlayServer(QObject *parent) : QObject(parent)
{
    connect(&server_, &QTcpServer::newConnection, this, &OverlayServer::acceptConnections);
    connect(&EventBus::shared(), &EventBus::chatEvent, this,
            [this](const QString &kind, const QString &user, const QString &text,
                   qint64 count, qint64 value) {
                appendEvent(kind, user, text, count, value);
            });
}

bool OverlayServer::start()
{
    if (server_.isListening())
        return true;

    if (!server_.listen(QHostAddress::LocalHost, port_)) {
        lastError_ = server_.errorString();
        return false;
    }

    lastError_.clear();
    return true;
}

void OverlayServer::shutdown()
{
    server_.close();
    events_.clear();
}

bool OverlayServer::isRunning() const
{
    return server_.isListening();
}

QString OverlayServer::url() const
{
    return QStringLiteral("http://127.0.0.1:%1/").arg(port_);
}

QString OverlayServer::lastError() const
{
    return lastError_;
}

QString OverlayServer::cssFor(const QString &widget) const
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("Overlay"));
    const QString key = cssKeyFor(widget);
    const QString fallback = key == QStringLiteral("chat") ? defaultCss() : QString();
    return settings.value(QStringLiteral("css/") + key, fallback).toString();
}

void OverlayServer::setCssFor(const QString &widget, const QString &css)
{
    if (!cssIsSafe(css))
        return;

    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("Overlay"));
    settings.setValue(QStringLiteral("css/") + cssKeyFor(widget), css);
}

QString OverlayServer::combinedCss() const
{
    QString result;
    for (const QString &name : cssWidgetNames()) {
        const QString css = cssFor(name);
        if (!css.trimmed().isEmpty())
            result += QStringLiteral("\n/* %1 */\n").arg(name) + css + QLatin1Char('\n');
    }
    return result;
}

void OverlayServer::appendEvent(const QString &kind, const QString &user, const QString &text,
                                qint64 count, qint64 value)
{
    if (kind != QStringLiteral("chat") && kind != QStringLiteral("gift") &&
        kind != QStringLiteral("follow") && kind != QStringLiteral("share") &&
        kind != QStringLiteral("stats") && kind != QStringLiteral("music") &&
        kind != QStringLiteral("music-clear") && kind != QStringLiteral("music-request") &&
        kind != QStringLiteral("music-queue"))
        return;

    if (kind == QStringLiteral("stats") || kind == QStringLiteral("music-queue")) {
        for (int i = events_.size() - 1; i >= 0; --i) {
            if (events_.at(i).value(QStringLiteral("kind")).toString() == kind)
                events_.removeAt(i);
        }
    }

    QJsonObject event;
    event.insert(QStringLiteral("id"), nextEventId_++);
    event.insert(QStringLiteral("kind"), kind);
    event.insert(QStringLiteral("user"), user);
    event.insert(QStringLiteral("text"), text);
    event.insert(QStringLiteral("count"), count);
    event.insert(QStringLiteral("value"), value);
    events_.append(event);
    while (events_.size() > kMaxOverlayEvents)
        events_.removeFirst();
}

void OverlayServer::acceptConnections()
{
    while (server_.hasPendingConnections()) {
        QTcpSocket *socket = server_.nextPendingConnection();
        if (!socket)
            continue;
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
            handleSocket(socket);
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void OverlayServer::handleSocket(QTcpSocket *socket)
{
    QByteArray request = socket->property("requestBuffer").toByteArray();
    request += socket->readAll();
    socket->setProperty("requestBuffer", request);

    if (!request.contains("\r\n\r\n"))
        return;

    const QByteArray firstLine = request.left(request.indexOf("\r\n"));
    const QList<QByteArray> parts = firstLine.split(' ');
    if (parts.size() < 2) {
        socket->disconnectFromHost();
        return;
    }

    const QByteArray method = parts.at(0);
    const QUrl target(QString::fromUtf8(parts.at(1)));
    const QString path = target.path();
    int status = 200;
    QByteArray body;
    QByteArray contentType("text/plain; charset=utf-8");

    if (method != "GET") {
        status = 405;
        body = "Method not allowed";
    } else if (path == QStringLiteral("/") || path == QStringLiteral("/overlay")) {
        body = makeOverlayHtml();
        contentType = "text/html; charset=utf-8";
    } else if (path == QStringLiteral("/style.css")) {
        body = combinedCss().toUtf8();
        contentType = "text/css; charset=utf-8";
    } else if (path == QStringLiteral("/events")) {
        const QUrlQuery query(target);
        bool ok = false;
        const qint64 since = query.queryItemValue(QStringLiteral("since")).toLongLong(&ok);
        body = makeEventsJson(ok ? since : 0);
        contentType = "application/json; charset=utf-8";
    } else if (path == QStringLiteral("/health")) {
        body = "LinTik overlay server is running";
    } else {
        status = 404;
        body = "Not found";
    }

    QByteArray reason = status == 200 ? "OK" : (status == 404 ? "Not Found" :
                         (status == 405 ? "Method Not Allowed" : "Error"));
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
    response += "Content-Type: " + contentType + "\r\n";
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += "Cache-Control: no-store\r\n";
    response += "Connection: close\r\n\r\n";
    response += body;

    socket->write(response);
    socket->disconnectFromHost();
}

QByteArray OverlayServer::makeEventsJson(qint64 since) const
{
    QJsonArray result;
    for (const QJsonObject &event : events_) {
        if (event.value(QStringLiteral("id")).toInteger() > since)
            result.append(event);
    }
    return QJsonDocument(result).toJson(QJsonDocument::Compact);
}

QByteArray OverlayServer::makeOverlayHtml() const
{
    const QString html = QString::fromUtf8(R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>LinTik Overlay</title>
<style>
html,body{margin:0;width:100%;height:100%;overflow:hidden;background:transparent}
*{box-sizing:border-box}
.lt-overlay{position:fixed;inset:0;width:100%;height:100%;pointer-events:none;font-family:Arial,sans-serif}
.lt-chat-panel{position:fixed;right:28px;bottom:28px;width:min(420px,90vw);padding:12px 14px;
border-radius:10px;background:rgba(13,17,23,.78);border:1px solid rgba(255,255,255,.10);
max-height:55vh;overflow:hidden}
.lt-chat-row{margin:5px 0;color:#f2f5f8;font-size:17px;line-height:1.35;overflow-wrap:anywhere}
.lt-user{font-weight:700;color:#8cc8ff;margin-right:6px}
.lt-alert{display:none;position:fixed;top:16%;left:50%;transform:translateX(-50%);
padding:12px 16px;border-radius:9px;background:rgba(16,20,27,.90);
color:#fff;font-weight:700;font-size:19px}
.lt-alert-gift{border-left:3px solid #efc36c}
.lt-alert-follow{border-left:3px solid #83d6a7}
.lt-now-playing{display:none;position:fixed;left:28px;bottom:28px;padding:9px 13px;
border-radius:8px;background:rgba(13,17,23,.88);color:#f2f5f8;font-size:14px;font-weight:700}
.lt-stats{position:fixed;top:28px;left:28px;display:flex;gap:12px;padding:8px 12px;
border-radius:8px;background:rgba(13,17,23,.88);color:#f2f5f8;font-size:13px;font-weight:700}
.lt-music-queue{position:fixed;top:28px;right:28px;width:280px;padding:10px 12px;
border-radius:9px;background:rgba(13,17,23,.88);color:#f2f5f8;font-size:13px}
.lt-music-queue ol{margin:7px 0 0;padding-left:22px}
.lt-music-queue li{margin:5px 0;overflow-wrap:anywhere}
.lt-muted{font-size:11px;color:#9ba7b4;letter-spacing:.08em;margin-bottom:7px}
@keyframes lt-in{from{opacity:0;transform:translateY(8px)}to{opacity:1;transform:translateY(0)}}
.lt-in{animation:lt-in .18s ease-out}
)HTML") + combinedCss() + QString::fromUtf8(R"HTML(
</style>
</head>
<body>
<div class="lt-overlay">
  <div id="lt-now-playing" class="lt-now-playing"></div>
  <div id="lt-stats" class="lt-stats"><span>VIEWERS <b id="lt-viewers">0</b></span><span>LIKES <b id="lt-likes">0</b></span></div>
  <div id="lt-music-queue" class="lt-music-queue"><div class="lt-muted">REQUEST QUEUE</div><ol id="lt-music-queue-list"><li>No requests yet</li></ol></div>
  <div id="lt-chat-panel" class="lt-chat-panel">
    <div class="lt-muted">LIVE CHAT</div>
    <div id="lt-chat"></div>
  </div>
  <div id="lt-alert" class="lt-alert"></div>
</div>
<script>
(() => {
  const chat = document.getElementById('lt-chat');
  const alertBox = document.getElementById('lt-alert');
  const nowPlaying = document.getElementById('lt-now-playing');
  const customStyle = document.getElementById('lt-custom-css');
  const viewers = document.getElementById('lt-viewers');
  const likes = document.getElementById('lt-likes');
  const musicQueue = document.getElementById('lt-music-queue-list');
  let lastId = 0;
  let alertTimer = 0;
  const make = (tag, cls, text) => {
    const node = document.createElement(tag);
    if (cls) node.className = cls;
    node.textContent = text;
    return node;
  };
  function render(event) {
    const kind = String(event.kind || '');
    if (kind === 'chat') {
      const row = make('div', 'lt-chat-row', '');
      row.appendChild(make('span', 'lt-user', String(event.user || 'viewer')));
      row.appendChild(make('span', 'lt-message', String(event.text || '')));
      chat.appendChild(row);
      while (chat.children.length > 12) chat.removeChild(chat.firstChild);
      return;
    }
    if (kind === 'stats') {
      const number = value => new Intl.NumberFormat().format(Number(value || 0));
      viewers.textContent = number(event.count);
      likes.textContent = number(event.value);
      return;
    }
    if (kind === 'music-queue') {
      let requests = [];
      try { requests = JSON.parse(String(event.text || '[]')); } catch (_) {}
      musicQueue.replaceChildren();
      if (!Array.isArray(requests) || requests.length === 0) {
        musicQueue.appendChild(make('li', '', 'No requests yet'));
      } else {
        for (const request of requests.slice(0, 20)) {
          const user = String(request.user || 'viewer');
          const query = String(request.query || '');
          musicQueue.appendChild(make('li', '', '@' + user + ' — ' + query));
        }
      }
      return;
    }
    if (kind === 'music') {
      nowPlaying.textContent = 'NOW PLAYING · ' + String(event.text || '');
      nowPlaying.style.display = 'block';
      return;
    }
    if (kind === 'music-clear') {
      nowPlaying.textContent = '';
      nowPlaying.style.display = 'none';
      return;
    }
    if (kind === 'gift' || kind === 'follow' || kind === 'share') {
      let message = '';
      if (kind === 'gift') message = 'GIFT · ' + String(event.user || 'viewer') +
        ' sent ' + String(event.text || 'a gift') + ' ×' + String(event.count || 1);
      else if (kind === 'follow') message = 'FOLLOW · ' + String(event.user || 'viewer') + ' followed';
      else message = 'SHARE · ' + String(event.user || 'viewer') + ' shared the LIVE';
      alertBox.className = 'lt-alert lt-alert-' + (kind === 'gift' ? 'gift' : 'follow') + ' lt-in';
      alertBox.textContent = message;
      alertBox.style.display = 'block';
      window.clearTimeout(alertTimer);
      alertTimer = window.setTimeout(() => { alertBox.style.display = 'none'; }, 5000);
    }
  }
  async function pollCss() {
    try {
      const response = await fetch('/style.css?ts=' + Date.now(), {cache:'no-store'});
      if (response.ok) customStyle.textContent = await response.text();
    } catch (_) { /* CSS remains at its last valid value. */ }
  }
  async function poll() {
    try {
      const response = await fetch('/events?since=' + lastId, {cache:'no-store'});
      if (!response.ok) return;
      const events = await response.json();
      for (const event of events) {
        lastId = Math.max(lastId, Number(event.id || 0));
        render(event);
      }
    } catch (_) { /* OBS Browser Source retries on the next poll. */ }
  }
  poll();
  pollCss();
  window.setInterval(poll, 350);
  window.setInterval(pollCss, 1500);
})();
</script>
</body>
</html>)HTML");
    return html.toUtf8();
}

void OverlayServer::showSetup(QWidget *parent)
{
    if (!start()) {
        QMessageBox::warning(parent, QStringLiteral("LinTik Overlay"),
                             QStringLiteral("Could not start the local overlay server: %1")
                                 .arg(lastError_));
        return;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("LinTik Public Overlay"));
    dialog.setMinimumWidth(440);
    auto *layout = new QVBoxLayout(&dialog);
    auto *description = new QLabel(
        QStringLiteral("Add a Browser Source in OBS and use this local URL. "
                       "This overlay is public output; the Streamer HUD remains separate."),
        &dialog);
    description->setWordWrap(true);
    layout->addWidget(description);

    auto *urlField = new QLineEdit(url(), &dialog);
    urlField->setReadOnly(true);
    layout->addWidget(urlField);

    auto *buttons = new QHBoxLayout();
    auto *copy = new QPushButton(QStringLiteral("Copy URL"), &dialog);
    auto *editor = new QPushButton(QStringLiteral("Edit Custom CSS"), &dialog);
    buttons->addWidget(copy);
    buttons->addWidget(editor);
    buttons->addStretch();
    auto *close = new QPushButton(QStringLiteral("Close"), &dialog);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(copy, &QPushButton::clicked, &dialog, [this, urlField]() {
        QApplication::clipboard()->setText(urlField->text());
    });
    connect(editor, &QPushButton::clicked, &dialog, [this, &dialog]() {
        showEditor(&dialog);
    });
    connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    dialog.exec();
}

void OverlayServer::showEditor(QWidget *parent)
{
    if (!start()) {
        QMessageBox::warning(parent, QStringLiteral("LinTik Overlay"),
                             QStringLiteral("Overlay server is unavailable: %1").arg(lastError_));
        return;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("LinTik · Custom CSS"));
    dialog.resize(980, 650);
    auto *root = new QVBoxLayout(&dialog);

    auto *toolbar = new QHBoxLayout();
    toolbar->addWidget(new QLabel(QStringLiteral("Widget"), &dialog));
    auto *selector = new QComboBox(&dialog);
    selector->addItems(cssWidgetNames());
    toolbar->addWidget(selector, 1);
    auto *importButton = new QPushButton(QStringLiteral("Import CSS"), &dialog);
    auto *exportButton = new QPushButton(QStringLiteral("Export CSS"), &dialog);
    auto *reset = new QPushButton(QStringLiteral("Reset"), &dialog);
    toolbar->addWidget(importButton);
    toolbar->addWidget(exportButton);
    toolbar->addWidget(reset);
    root->addLayout(toolbar);

    auto *positionRow = new QHBoxLayout();
    positionRow->addWidget(new QLabel(QStringLiteral("Position · from top-left"), &dialog));
    auto *xPosition = new QSpinBox(&dialog);
    xPosition->setRange(0, 9999);
    xPosition->setValue(28);
    xPosition->setPrefix(QStringLiteral("X "));
    xPosition->setToolTip(QStringLiteral("Horizontal position in pixels from the left edge."));
    auto *yPosition = new QSpinBox(&dialog);
    yPosition->setRange(0, 9999);
    yPosition->setValue(28);
    yPosition->setPrefix(QStringLiteral("Y "));
    yPosition->setToolTip(QStringLiteral("Vertical position in pixels from the top edge."));
    auto *applyPosition = new QPushButton(QStringLiteral("Apply Position"), &dialog);
    positionRow->addWidget(xPosition);
    positionRow->addWidget(yPosition);
    positionRow->addWidget(applyPosition);
    positionRow->addStretch();
    root->addLayout(positionRow);

    auto *columns = new QHBoxLayout();
    auto *editor = new QPlainTextEdit(&dialog);
    editor->setPlaceholderText(QStringLiteral("/* Write CSS for this widget */"));
    editor->setTabStopDistance(4 * editor->fontMetrics().horizontalAdvance(QLatin1Char(' ')));
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    class CssHighlighter final : public QSyntaxHighlighter {
    public:
        explicit CssHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}
    protected:
        void highlightBlock(const QString &text) override
        {
            QTextCharFormat property;
            property.setForeground(QColor("#8cc8ff"));
            QTextCharFormat selector;
            selector.setForeground(QColor("#c6a5f7"));
            QTextCharFormat value;
            value.setForeground(QColor("#a9d6a5"));
            QTextCharFormat comment;
            comment.setForeground(QColor("#7e8b99"));
            comment.setFontItalic(true);
            QTextCharFormat number;
            number.setForeground(QColor("#e9bf82"));

            QRegularExpressionMatchIterator it =
                QRegularExpression(QStringLiteral("/\\*.*?\\*/")).globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(), match.capturedLength(), comment);
            }
            it = QRegularExpression(QStringLiteral("(^|})\\s*([^{}]+)(?=\\{)")).globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(2), match.capturedLength(2), selector);
            }
            it = QRegularExpression(QStringLiteral("\\b[\\w-]+(?=\\s*:)")).globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(), match.capturedLength(), property);
            }
            it = QRegularExpression(QStringLiteral(":\\s*([^;{}]+)")).globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(1), match.capturedLength(1), value);
            }
            it = QRegularExpression(QStringLiteral("#[0-9a-fA-F]{3,8}\\b|\\b\\d+(?:\\.\\d+)?(?:px|em|rem|%)?\\b")).globalMatch(text);
            while (it.hasNext()) {
                const auto match = it.next();
                setFormat(match.capturedStart(), match.capturedLength(), number);
            }
        }
    };
    new CssHighlighter(editor->document());
    editor->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background:#10151c; color:#dce6f0; border:1px solid #303b49;"
        " padding:10px; font-family:Consolas,monospace; font-size:12px; }"));
    auto *preview = new QTextBrowser(&dialog);
    preview->setMinimumWidth(360);
    preview->setStyleSheet(QStringLiteral("QTextBrowser { background:#151a22; border:0; }"));
    columns->addWidget(editor, 3);
    columns->addWidget(preview, 2);
    root->addLayout(columns, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel,
                                         Qt::Horizontal, &dialog);
    root->addWidget(buttons);

    QString currentWidget = selector->currentText();
    auto loadCurrent = [this, editor, preview, &currentWidget]() {
        editor->setPlainText(cssFor(currentWidget));
        const QString error = cssValidationError(editor->toPlainText());
        if (error.isEmpty())
            preview->setHtml(previewHtml(editor->toPlainText()));
        else
            preview->setPlainText(error);
    };
    loadCurrent();

    connect(selector, &QComboBox::currentTextChanged, &dialog,
            [this, editor, preview, &currentWidget](const QString &widget) {
                currentWidget = widget;
                editor->setPlainText(cssFor(currentWidget));
                const QString error = cssValidationError(editor->toPlainText());
                if (error.isEmpty())
                    preview->setHtml(previewHtml(editor->toPlainText()));
                else
                    preview->setPlainText(error);
            });
    connect(applyPosition, &QPushButton::clicked, &dialog,
            [editor, selector, xPosition, yPosition]() {
                QString cssSelector;
                const QString widget = selector->currentText();
                if (widget == QStringLiteral("Chat"))
                    cssSelector = QStringLiteral(".lt-chat-panel");
                else if (widget == QStringLiteral("Gift alerts"))
                    cssSelector = QStringLiteral(".lt-alert-gift");
                else if (widget == QStringLiteral("Follow alerts"))
                    cssSelector = QStringLiteral(".lt-alert-follow");
                else if (widget == QStringLiteral("Counters"))
                    cssSelector = QStringLiteral(".lt-stats");
                else if (widget == QStringLiteral("Now Playing"))
                    cssSelector = QStringLiteral(".lt-now-playing");
                else
                    cssSelector = QStringLiteral(".lt-music-queue");

                const QString rule = QStringLiteral(
                    "\\n/* LinTik position override — %1 */\\n"
                    "%1 { position: fixed; left: %2px; top: %3px; "
                    "right: auto; bottom: auto; transform: none; }\\n")
                    .arg(cssSelector)
                    .arg(xPosition->value())
                    .arg(yPosition->value());
                editor->appendPlainText(rule);
            });
    connect(editor, &QPlainTextEdit::textChanged, &dialog,
            [editor, preview]() {
                const QString error = cssValidationError(editor->toPlainText());
                if (error.isEmpty())
                    preview->setHtml(previewHtml(editor->toPlainText()));
                else
                    preview->setPlainText(error);
            });
    connect(importButton, &QPushButton::clicked, &dialog, [editor, &dialog]() {
        const QString path = QFileDialog::getOpenFileName(
            &dialog, QStringLiteral("Import CSS"), {}, QStringLiteral("CSS files (*.css);;All files (*.*)"));
        if (path.isEmpty())
            return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(&dialog, QStringLiteral("Import failed"), file.errorString());
            return;
        }
        if (file.size() > 256 * 1024) {
            QMessageBox::warning(&dialog, QStringLiteral("Import failed"),
                                 QStringLiteral("CSS file exceeds the 256 KB limit."));
            return;
        }
        editor->setPlainText(QString::fromUtf8(file.readAll()));
    });
    connect(exportButton, &QPushButton::clicked, &dialog, [editor, &dialog]() {
        const QString path = QFileDialog::getSaveFileName(
            &dialog, QStringLiteral("Export CSS"), QStringLiteral("lintik-overlay.css"),
            QStringLiteral("CSS files (*.css)"));
        if (path.isEmpty())
            return;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QMessageBox::warning(&dialog, QStringLiteral("Export failed"), file.errorString());
            return;
        }
        file.write(editor->toPlainText().toUtf8());
    });
    connect(reset, &QPushButton::clicked, &dialog,
            [this, editor, preview, selector]() {
                const QString resetCss = selector->currentText() == QStringLiteral("Chat")
                                              ? defaultCss() : QString();
                editor->setPlainText(resetCss);
                preview->setHtml(previewHtml(editor->toPlainText()));
            });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [this, &dialog, editor, &currentWidget]() {
        const QString css = editor->toPlainText();
        const QString validationError = cssValidationError(css);
        if (!validationError.isEmpty()) {
            QMessageBox::warning(&dialog, QStringLiteral("CSS validation failed"),
                                 validationError);
            return;
        }
        setCssFor(currentWidget, css);
        dialog.accept();
    });
    dialog.exec();
}

} // namespace tiklite
