#include "window.hpp"
#include "audio.hpp"
#include "chat-view.hpp"
#include "hub.hpp"
#include "hud.hpp"
#include "task-pool.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace lintik {
namespace {

QPointer<MainWindow> g_window;

const char *kStyle = R"(
QWidget#lintikWindow, QWidget#lintikWindow QWidget { background: #14161a; color: #d8dbe2; }
QListWidget#nav { background: #1b1e24; border: 0; border-right: 1px solid #2a2e37; outline: 0; padding: 6px 0; }
QListWidget#nav::item { padding: 8px 12px; border-left: 2px solid transparent; }
QListWidget#nav::item:selected { background: #262b34; border-left: 2px solid #4fb8a3; color: #ffffff; }
QWidget#lintikWindow QLineEdit, QWidget#lintikWindow QComboBox, QWidget#lintikWindow QSpinBox,
QWidget#lintikWindow QFontComboBox { background: #1f232a; border: 1px solid #2f343e; border-radius: 4px; padding: 3px 6px; min-height: 20px; }
QWidget#lintikWindow QPushButton, QWidget#lintikWindow QToolButton { background: #252a33; border: 1px solid #343a46; border-radius: 4px; padding: 4px 12px; }
QWidget#lintikWindow QPushButton:hover, QWidget#lintikWindow QToolButton:hover { border-color: #4fb8a3; }
QWidget#lintikWindow QTableWidget, QWidget#lintikWindow QTextBrowser, QWidget#lintikWindow QListWidget#list { background: #101216; border: 1px solid #2a2e37; border-radius: 4px; }
QWidget#lintikWindow QHeaderView::section { background: #1b1e24; border: 0; border-bottom: 1px solid #2a2e37; padding: 4px; }
QLabel#heading { font-size: 17px; font-weight: 600; }
QLabel#section { color: #8a909c; font-weight: 600; margin-top: 10px; }
QLabel#hint { color: #8a909c; }
)";

QIcon navIcon(int kind)
{
    QPixmap pix(32, 32);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0xb8, 0xbd, 0xc7), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (kind) {
    case 0: p.drawRect(5, 5, 9, 9); p.drawRect(18, 5, 9, 9); p.drawRect(5, 18, 9, 9); p.drawRect(18, 18, 9, 9); break;
    case 1: p.drawRoundedRect(4, 6, 24, 17, 3, 3); p.drawLine(10, 23, 8, 28); break;
    case 2: p.drawLine(13, 23, 13, 7); p.drawLine(13, 7, 25, 5); p.drawLine(25, 5, 25, 21); p.drawEllipse(6, 20, 7, 6); p.drawEllipse(18, 18, 7, 6); break;
    case 3: p.drawArc(8, 6, 16, 18, 0, 180 * 16); p.drawLine(8, 15, 6, 23); p.drawLine(24, 15, 26, 23); p.drawLine(6, 23, 26, 23); p.drawLine(14, 27, 18, 27); break;
    case 4: p.drawRect(4, 4, 18, 18); p.drawRect(12, 12, 16, 16); break;
    case 5: p.drawRect(3, 6, 26, 17); p.drawLine(11, 27, 21, 27); p.drawLine(7, 11, 16, 11); break;
    case 6: p.drawPolyline(QPolygon({{18, 3}, {8, 18}, {16, 18}, {14, 29}, {24, 13}, {16, 13}, {18, 3}})); break;
    case 8: p.drawRoundedRect(12, 3, 8, 16, 4, 4); p.drawArc(7, 9, 18, 15, 180 * 16, 180 * 16); p.drawLine(16, 24, 16, 29); p.drawLine(11, 29, 21, 29); break;
    default: p.drawEllipse(11, 11, 10, 10);
        for (int i = 0; i < 8; ++i) { p.save(); p.translate(16, 16); p.rotate(i * 45); p.drawLine(0, -9, 0, -13); p.restore(); }
    }
    return QIcon(pix);
}

QLabel *label(const QString &text, const char *name = "")
{
    auto *l = new QLabel(text);
    l->setObjectName(QString::fromLatin1(name));
    l->setWordWrap(true);
    return l;
}

QPushButton *button(const QString &text, QObject *context, std::function<void()> fn)
{
    auto *b = new QPushButton(text);
    b->setAutoDefault(false);
    QObject::connect(b, &QPushButton::clicked, context, [fn]() { fn(); });
    return b;
}

QHBoxLayout *row(std::initializer_list<QWidget *> widgets)
{
    auto *layout = new QHBoxLayout();
    for (QWidget *w : widgets)
        layout->addWidget(w);
    layout->addStretch();
    return layout;
}

QSpinBox *spin(int min, int max, int value)
{
    auto *s = new QSpinBox();
    s->setRange(min, max);
    s->setValue(value);
    return s;
}

QCheckBox *check(const QString &text, bool on)
{
    auto *c = new QCheckBox(text);
    c->setChecked(on);
    return c;
}

/// A scrollable page with a title; returns its content layout.
QVBoxLayout *page(QScrollArea *&area, const QString &title)
{
    area = new QScrollArea();
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget();
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(18, 14, 18, 14);
    layout->setSpacing(6);
    layout->addWidget(label(title, "heading"));
    area->setWidget(body);
    return layout;
}

QTableWidget *table(const QStringList &headers)
{
    auto *t = new QTableWidget(0, headers.size());
    t->setHorizontalHeaderLabels(headers);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->verticalHeader()->hide();
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setMinimumHeight(150);
    return t;
}

void addRow(QTableWidget *t, const QStringList &cells, const QVariant &data)
{
    const int r = t->rowCount();
    t->insertRow(r);
    for (int c = 0; c < cells.size(); ++c) {
        auto *item = new QTableWidgetItem(cells[c]);
        item->setData(Qt::UserRole, data);
        t->setItem(r, c, item);
    }
}

QVariant selectedData(QTableWidget *t)
{
    const auto items = t->selectedItems();
    return items.isEmpty() ? QVariant() : items.first()->data(Qt::UserRole);
}

QStringList sceneNames()
{
    QStringList out;
    char **names = obs_frontend_get_scene_names();
    for (char **n = names; n && *n; ++n)
        out << QString::fromUtf8(*n);
    bfree(names);
    return out;
}

QStringList sourceNames()
{
    QStringList out;
    obs_enum_sources([](void *data, obs_source_t *source) {
        static_cast<QStringList *>(data)->append(QString::fromUtf8(obs_source_get_name(source)));
        return true;
    }, &out);
    out.sort();
    return out;
}

QJsonObject overlayConfig()
{
    return settings().value(QStringLiteral("overlay")).toObject();
}

bool saveOverlay(const QJsonObject &overlay, QString *error)
{
    call("set_overlay", {{QStringLiteral("value"), overlay}}, error);
    return error->isEmpty();
}

} // namespace

void MainWindow::open(QWidget *parent)
{
    if (!g_window)
        g_window = new MainWindow(parent);
    g_window->show();
    g_window->raise();
    g_window->activateWindow();
}

void MainWindow::destroy()
{
    delete g_window.data();
}

MainWindow::MainWindow(QWidget *parent) : QWidget(parent, Qt::Window)
{
    setObjectName(QStringLiteral("lintikWindow"));
    setWindowTitle(QStringLiteral("LinTik"));
    setStyleSheet(QString::fromLatin1(kStyle));
    resize(900, 640);

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    nav_ = new QListWidget();
    nav_->setObjectName(QStringLiteral("nav"));
    nav_->setFixedWidth(170);
    pages_ = new QStackedWidget();
    root->addWidget(nav_);
    root->addWidget(pages_, 1);

    addPage(QStringLiteral("Overview"), overviewPage());
    addPage(QStringLiteral("Live Chat"), new ChatView());
    addPage(QStringLiteral("Music Request"), musicPage());
    addPage(QStringLiteral("Alerts"), alertsPage());
    addPage(QStringLiteral("Audio"), audioPage());
    addPage(QStringLiteral("Overlays"), overlaysPage());
    addPage(QStringLiteral("Streamer HUD"), hudPage());
    addPage(QStringLiteral("Automation"), automationPage());
    addPage(QStringLiteral("Settings"), settingsPage());
    connect(nav_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
    nav_->setCurrentRow(0);
}

void MainWindow::addPage(const QString &name, QWidget *page)
{
    const int n = pages_->count();
    nav_->addItem(new QListWidgetItem(navIcon(n == 4 ? 8 : n > 4 ? n - 1 : n), name));
    pages_->addWidget(page);
}

// ---------- Overview ----------

QWidget *MainWindow::overviewPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Overview"));
    Hub &hub = Hub::shared();

    auto *chat = label(QString());
    auto *output = label(QString());
    auto *song = label(QString());
    auto *server = label(QString());
    auto *user = new QLineEdit();
    user->setPlaceholderText(QStringLiteral("Signed-in account"));
    user->setMaximumWidth(220);

    l->addWidget(label(QStringLiteral("Live chat"), "section"));
    l->addWidget(chat);
    l->addLayout(row({user, button(QStringLiteral("Connect"), this, [user]() { Hub::shared().connectChat(user->text()); }),
                      button(QStringLiteral("Disconnect"), this, []() { Hub::shared().disconnectChat(); })}));
    l->addWidget(label(QStringLiteral("Output"), "section"));
    l->addWidget(output);
    l->addWidget(label(QStringLiteral("Now playing"), "section"));
    l->addWidget(song);
    l->addWidget(label(QStringLiteral("Overlay server"), "section"));
    l->addWidget(server);
    l->addWidget(label(QStringLiteral("Privacy screen"), "section"));
    l->addWidget(label(QStringLiteral("Covers your stream and recording with a blank screen while you type a password or open private data. "
                                      "Set a hotkey in OBS Settings > Hotkeys: \"LinTik: Privacy screen on/off\". Sound keeps going."), "hint"));
    auto *privacyState = label(QString(), "hint");
    auto showPrivacy = [privacyState](bool on) {
        privacyState->setText(on ? QStringLiteral("ON: viewers see a blank screen") : QStringLiteral("Off: viewers see your scene"));
    };
    showPrivacy(Hub::shared().privacyOn());
    QObject::connect(&Hub::shared(), &Hub::privacyChanged, privacyState, showPrivacy);
    l->addLayout(row({button(QStringLiteral("Privacy screen on/off"), this, []() { Hub::shared().togglePrivacy(); })}));
    l->addWidget(privacyState);
    l->addStretch();

    auto refresh = [chat, output, song, server]() {
        Hub &h = Hub::shared();
        chat->setText(QStringLiteral("%1 %2   Viewers %3   Likes %4")
                          .arg(h.status(), h.handle().isEmpty() ? QString() : QStringLiteral("@") + h.handle())
                          .arg(h.viewers()).arg(h.likes()) +
                      (h.statusDetail().isEmpty() ? QString() : QStringLiteral("\n") + h.statusDetail()));
        output->setText(QStringLiteral("Streaming: %1   Recording: %2")
                            .arg(obs_frontend_streaming_active() ? QStringLiteral("on") : QStringLiteral("off"),
                                 obs_frontend_recording_active() ? QStringLiteral("on") : QStringLiteral("off")));
        const QJsonObject now = call("music_view").toObject().value(QStringLiteral("now")).toObject();
        song->setText(now.isEmpty() ? QStringLiteral("Nothing playing")
                                    : now.value(QStringLiteral("track")).toObject().value(QStringLiteral("title")).toString());
        const QJsonObject urls = call("urls").toObject();
        server->setText(urls.value(QStringLiteral("running")).toBool()
                            ? urls.value(QStringLiteral("overlay")).toString()
                            : QStringLiteral("Not running. Check the port in Settings."));
    };
    connect(&hub, &Hub::statusChanged, area, refresh);
    connect(&hub, &Hub::statsChanged, area, refresh);
    connect(&hub, &Hub::musicChanged, area, refresh);
    auto *tick = new QTimer(area);
    connect(tick, &QTimer::timeout, area, [area, refresh]() {
        if (area->isVisible())
            refresh();
    });
    tick->start(1000);
    refresh();
    return area;
}

// ---------- Music ----------

QWidget *MainWindow::musicPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Music Request"));
    const QJsonObject m = settings().value(QStringLiteral("music")).toObject();

    auto *now = label(QString());
    l->addWidget(now);
    l->addLayout(row({button(QStringLiteral("Play / Pause"), this, []() {
                          Hub &h = Hub::shared();
                          if (settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("source")).toString() != QStringLiteral("library")
                              || call("music_view").toObject().value(QStringLiteral("now")).isObject())
                              h.togglePause();
                          else
                              h.playNext();
                      }),
                      button(QStringLiteral("Skip"), this, []() { Hub::shared().skip(); }),
                      button(QStringLiteral("Stop"), this, []() {
                          call("player_control", {{QStringLiteral("action"), QStringLiteral("pause")}});
                          Hub::shared().stopMusic();
                      })}));

    l->addWidget(label(QStringLiteral("Queue"), "section"));
    auto *queue = table({QStringLiteral("Song"), QStringLiteral("Requested by"), QStringLiteral("State")});
    l->addWidget(queue);
    auto queueCmd = [queue](const char *cmd, int delta) {
        const QVariant id = selectedData(queue);
        if (!id.isValid())
            return;
        call(cmd, {{QStringLiteral("id"), id.toLongLong()}, {QStringLiteral("delta"), delta}});
        emit Hub::shared().musicChanged();
    };
    l->addLayout(row({button(QStringLiteral("Approve"), this, [queueCmd]() {
                          queueCmd("music_approve", 0);
                          // An approved request starts right away when the player is idle.
                          if (!call("music_view").toObject().value(QStringLiteral("now")).isObject())
                              Hub::shared().playNext();
                      }),
                      button(QStringLiteral("Reject / remove"), this, [queueCmd]() { queueCmd("music_remove", 0); }),
                      button(QStringLiteral("Up"), this, [queueCmd]() { queueCmd("music_move", -1); }),
                      button(QStringLiteral("Down"), this, [queueCmd]() { queueCmd("music_move", 1); })}));

    l->addWidget(label(QStringLiteral("Library"), "section"));
    auto *dir = new QLineEdit(m.value(QStringLiteral("library_dir")).toString());
    dir->setReadOnly(true);
    dir->setPlaceholderText(QStringLiteral("Folder with your audio files"));
    auto *librarySize = label(QString(), "hint");
    auto *search = new QLineEdit();
    search->setPlaceholderText(QStringLiteral("Search library"));
    auto *results = new QListWidget();
    results->setObjectName(QStringLiteral("list"));
    results->setFixedHeight(110);
    auto runSearch = [search, results]() {
        results->clear();
        for (const auto &v : call("music_search", {{QStringLiteral("query"), search->text()}}).toArray()) {
            auto *item = new QListWidgetItem(v.toObject().value(QStringLiteral("title")).toString(), results);
            item->setData(Qt::UserRole, v.toObject().toVariantMap());
        }
    };
    connect(search, &QLineEdit::textChanged, this, runSearch);
    auto addTrack = [](const QJsonObject &track) {
        call("music_add", {{QStringLiteral("track"), track}});
        emit Hub::shared().musicChanged();
    };
    connect(results, &QListWidget::itemDoubleClicked, this, [addTrack](QListWidgetItem *item) {
        addTrack(QJsonObject::fromVariantMap(item->data(Qt::UserRole).toMap()));
    });

    auto *history = table({QStringLiteral("Played"), QStringLiteral("Requested by")});
    auto *enabled = check(QStringLiteral("Accept requests from chat"), m.value(QStringLiteral("enabled")).toBool(true));
    auto *approval = check(QStringLiteral("I approve each request"), m.value(QStringLiteral("require_approval")).toBool(true));
    auto *monitor = check(QStringLiteral("Monitor in my headphones"), m.value(QStringLiteral("monitor")).toBool());
    auto *source = new QComboBox();
    source->addItem(QStringLiteral("Built-in YouTube player (may show ads)"), QStringLiteral("youtube"));
    source->addItem(QStringLiteral("Aeri app (unofficial, has its own ad blocking)"), QStringLiteral("aeri"));
    source->addItem(QStringLiteral("Local music folder"), QStringLiteral("library"));
    source->setCurrentIndex(qMax(0, source->findData(m.value(QStringLiteral("source")).toString())));
    auto *interrupt = check(QStringLiteral("Aeri: start requests at once (never cuts another viewer's request)"),
                            m.value(QStringLiteral("interrupt")).toBool(true));
    auto *command = new QLineEdit(m.value(QStringLiteral("request_command")).toString());
    auto *cancel = new QLineEdit(m.value(QStringLiteral("cancel_command")).toString());
    auto *cooldown = spin(0, 3600, m.value(QStringLiteral("cooldown_sec")).toInt());
    auto *perUser = spin(1, 20, m.value(QStringLiteral("per_user_limit")).toInt());
    auto *maxQueue = spin(1, 200, m.value(QStringLiteral("max_queue")).toInt());
    auto *volume = spin(0, 100, m.value(QStringLiteral("volume")).toInt());
    volume->setSuffix(QStringLiteral(" %"));
    auto *accepted = new QLineEdit(m.value(QStringLiteral("msg_accepted")).toString());
    auto *rejected = new QLineEdit(m.value(QStringLiteral("msg_rejected")).toString());
    QStringList blockedList;
    for (const auto &v : m.value(QStringLiteral("blocked_users")).toArray())
        blockedList << v.toString();
    auto *blocked = new QLineEdit(blockedList.join(QStringLiteral(", ")));
    blocked->setPlaceholderText(QStringLiteral("usernames, comma separated"));
    auto *autoplay = new QComboBox();

    // Writes the form over the stored config, keeping the playlists.
    auto save = [=](const QJsonObject *playlists) {
        QJsonObject cfg = settings().value(QStringLiteral("music")).toObject();
        cfg[QStringLiteral("enabled")] = enabled->isChecked();
        cfg[QStringLiteral("source")] = source->currentData().toString();
        cfg[QStringLiteral("interrupt")] = interrupt->isChecked();
        cfg[QStringLiteral("require_approval")] = approval->isChecked();
        cfg[QStringLiteral("monitor")] = monitor->isChecked();
        cfg[QStringLiteral("request_command")] = command->text().trimmed();
        cfg[QStringLiteral("cancel_command")] = cancel->text().trimmed();
        cfg[QStringLiteral("cooldown_sec")] = cooldown->value();
        cfg[QStringLiteral("per_user_limit")] = perUser->value();
        cfg[QStringLiteral("max_queue")] = maxQueue->value();
        cfg[QStringLiteral("volume")] = volume->value();
        cfg[QStringLiteral("msg_accepted")] = accepted->text();
        cfg[QStringLiteral("msg_rejected")] = rejected->text();
        cfg[QStringLiteral("library_dir")] = dir->text();
        cfg[QStringLiteral("autoplay_playlist")] = autoplay->currentData().toString();
        cfg[QStringLiteral("blocked_users")] = QJsonArray::fromStringList(blocked->text().split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts));
        if (playlists)
            cfg[QStringLiteral("playlists")] = *playlists;
        call("set_music", {{QStringLiteral("value"), cfg}});
        Hub::shared().applyMusicSettings();
    };

    auto rescan = [librarySize]() {
        librarySize->setText(QStringLiteral("Scanning..."));
        QPointer<QLabel> out(librarySize);
        tiklite::TaskPool::shared().submit([out]() {
            const int n = call("rescan").toObject().value(QStringLiteral("count")).toInt();
            tiklite::TaskPool::shared().dispatchUi([out, n]() {
                if (out)
                    out->setText(QStringLiteral("%1 audio files").arg(n));
            });
        });
    };
    l->addLayout(row({button(QStringLiteral("Choose folder"), this, [this, dir, save, rescan]() {
                          const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Music library"), dir->text());
                          if (d.isEmpty())
                              return;
                          dir->setText(d);
                          save(nullptr);
                          rescan();
                      }),
                      button(QStringLiteral("Rescan"), this, rescan), librarySize}));
    l->addWidget(dir);
    l->addWidget(search);
    l->addWidget(results);
    l->addWidget(label(QStringLiteral("Double-click a result to queue it."), "hint"));
    auto *url = new QLineEdit();
    url->setPlaceholderText(QStringLiteral("Direct audio URL you are licensed to stream (https://...mp3)"));
    auto *urlRow = new QHBoxLayout();
    urlRow->addWidget(url, 1);
    urlRow->addWidget(button(QStringLiteral("Queue URL"), this, [url, addTrack]() {
        const QUrl u(url->text().trimmed());
        if (!u.isValid() || (u.scheme() != QStringLiteral("https") && u.scheme() != QStringLiteral("http")))
            return;
        addTrack({{QStringLiteral("title"), u.fileName().isEmpty() ? u.host() : u.fileName()}, {QStringLiteral("uri"), u.toString()}});
        url->clear();
    }));
    l->addLayout(urlRow);

    l->addWidget(label(QStringLiteral("Playlists"), "section"));
    auto fillPlaylists = [autoplay](const QString &selected) {
        autoplay->clear();
        autoplay->addItem(QStringLiteral("No autoplay"), QString());
        for (const QString &n : settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("playlists")).toObject().keys())
            autoplay->addItem(n, n);
        autoplay->setCurrentIndex(qMax(0, autoplay->findData(selected)));
    };
    fillPlaylists(m.value(QStringLiteral("autoplay_playlist")).toString());
    l->addLayout(row({label(QStringLiteral("Autoplay when queue is empty")), autoplay,
                      button(QStringLiteral("Save queue as playlist"), this, [this, save, fillPlaylists, autoplay]() {
                          const QJsonObject view = call("music_view").toObject();
                          QJsonArray tracks;
                          if (view.value(QStringLiteral("now")).isObject())
                              tracks.append(view.value(QStringLiteral("now")).toObject().value(QStringLiteral("track")));
                          for (const auto &v : view.value(QStringLiteral("queue")).toArray())
                              tracks.append(v.toObject().value(QStringLiteral("track")));
                          if (tracks.isEmpty())
                              return;
                          const QString n = QInputDialog::getText(this, QStringLiteral("Playlist"), QStringLiteral("Name")).trimmed();
                          if (n.isEmpty())
                              return;
                          QJsonObject lists = settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("playlists")).toObject();
                          lists[n] = tracks;
                          const QString keep = autoplay->currentData().toString();
                          save(&lists);
                          fillPlaylists(keep);
                      }),
                      button(QStringLiteral("Queue playlist"), this, [autoplay, addTrack]() {
                          const QJsonObject lists = settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("playlists")).toObject();
                          for (const auto &t : lists.value(autoplay->currentData().toString()).toArray())
                              addTrack(t.toObject());
                      }),
                      button(QStringLiteral("Delete playlist"), this, [save, fillPlaylists, autoplay]() {
                          QJsonObject lists = settings().value(QStringLiteral("music")).toObject().value(QStringLiteral("playlists")).toObject();
                          lists.remove(autoplay->currentData().toString());
                          autoplay->setCurrentIndex(0);
                          save(&lists);
                          fillPlaylists(QString());
                      })}));

    l->addWidget(label(QStringLiteral("Request rules"), "section"));
    l->addWidget(enabled);
    l->addWidget(approval);
    l->addWidget(monitor);
    l->addLayout(row({label(QStringLiteral("Play requests with")), source}));
    l->addWidget(interrupt);
    l->addWidget(label(QStringLiteral("Aeri: in the app turn on Settings > Connections > Stream Deck. Using it may breach YouTube's terms."), "hint"));
    auto *testName = new QLineEdit(QStringLiteral("Penonton Tes"));
    auto *testSong = new QLineEdit();
    testSong->setPlaceholderText(QStringLiteral("song name, e.g. museo eliza maturan"));
    l->addWidget(label(QStringLiteral("Test a request without going live"), "section"));
    auto *testRow = new QHBoxLayout();
    testRow->addWidget(testName);
    testRow->addWidget(testSong, 1);
    testRow->addWidget(button(QStringLiteral("Test !play"), this, [command, testName, testSong]() {
        const QString song = testSong->text().trimmed();
        const QString name = testName->text().trimmed();
        if (song.isEmpty() || name.isEmpty())
            return;
        Hub::shared().testEvent(QStringLiteral("chat"), command->text().trimmed() + QLatin1Char(' ') + song, 1, 1, name);
    }));
    l->addLayout(testRow);
    l->addWidget(label(QStringLiteral("The song really plays, and the test shows on your overlays. The cooldown applies per name: "
                                      "change the name to request again at once."), "hint"));
    auto *player = label(QStringLiteral("Built-in player: add it once per scene (in other scenes use Add > Existing). Viewers hear it; you do not "
                                        "unless monitoring is on. Without a player in the live scene, requests wait."), "hint");
    l->addLayout(row({button(QStringLiteral("Add player to this scene"), this, [player, source]() {
                          if (source->currentData().toString() == QStringLiteral("aeri")) {
                              player->setText(QStringLiteral("Aeri plays the music itself, so there is no video player to add. For the on-screen "
                                                             "box, add the Overlays page URL as a Browser Source."));
                              return;
                          }
                          player->setText(audio::addPlayer(call("urls").toObject().value(QStringLiteral("player")).toString()));
                          Hub::shared().applyMusicSettings();
                      })}));
    l->addWidget(player);
    auto *form = new QFormLayout();
    form->addRow(QStringLiteral("Request command"), command);
    form->addRow(QStringLiteral("Cancel command"), cancel);
    form->addRow(QStringLiteral("Cooldown (seconds)"), cooldown);
    form->addRow(QStringLiteral("Requests per viewer"), perUser);
    form->addRow(QStringLiteral("Queue capacity"), maxQueue);
    form->addRow(QStringLiteral("Volume"), volume);
    form->addRow(QStringLiteral("Accepted message"), accepted);
    form->addRow(QStringLiteral("Rejected message"), rejected);
    form->addRow(QStringLiteral("Blocked viewers"), blocked);
    l->addLayout(form);
    l->addLayout(row({button(QStringLiteral("Save music settings"), this, [save]() { save(nullptr); })}));
    l->addWidget(label(QStringLiteral("History"), "section"));
    l->addWidget(history);
    l->addStretch();

    auto refresh = [now, queue, history, librarySize]() {
        const QJsonObject view = call("music_view").toObject();
        const QJsonObject current = view.value(QStringLiteral("now")).toObject();
        now->setText(current.isEmpty()
                         ? QStringLiteral("Nothing playing")
                         : QStringLiteral("%1: %2").arg(view.value(QStringLiteral("paused")).toBool() ? QStringLiteral("Paused") : QStringLiteral("Playing"),
                                                        current.value(QStringLiteral("track")).toObject().value(QStringLiteral("title")).toString()));
        const QVariant keep = selectedData(queue);
        queue->setRowCount(0);
        for (const auto &v : view.value(QStringLiteral("queue")).toArray()) {
            const QJsonObject r = v.toObject();
            const qint64 id = r.value(QStringLiteral("id")).toInteger();
            addRow(queue, {r.value(QStringLiteral("track")).toObject().value(QStringLiteral("title")).toString(),
                           r.value(QStringLiteral("user")).toString(),
                           r.value(QStringLiteral("approved")).toBool() ? QStringLiteral("Approved") : QStringLiteral("Waiting")}, id);
            if (keep.toLongLong() == id)
                queue->selectRow(queue->rowCount() - 1);
        }
        history->setRowCount(0);
        for (const auto &v : view.value(QStringLiteral("history")).toArray()) {
            const QJsonObject r = v.toObject();
            addRow(history, {r.value(QStringLiteral("track")).toObject().value(QStringLiteral("title")).toString(),
                             r.value(QStringLiteral("user")).toString()}, 0);
        }
        librarySize->setText(QStringLiteral("%1 audio files").arg(view.value(QStringLiteral("library_size")).toInt()));
    };
    connect(&Hub::shared(), &Hub::musicChanged, area, refresh);
    refresh();
    return area;
}

// ---------- Alerts ----------

QWidget *MainWindow::alertsPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Alerts"));
    l->addWidget(label(QStringLiteral("Visual alerts appear on the public overlay. Sounds play as the OBS source \"LinTik Sounds\"."), "hint"));

    struct Kind { const char *id; const char *title; const char *rule; };
    for (const Kind k : {Kind{"gift", "Gift alert", "Alert sound: gift"}, Kind{"follow", "Follow alert", "Alert sound: follow"},
                        Kind{"donation", "Donation alert", "Alert sound: donation"}}) {
        const QString type = QString::fromLatin1(k.id), ruleName = QString::fromLatin1(k.rule);
        const QJsonObject overlay = overlayConfig();
        QJsonObject widget;
        for (const auto &v : overlay.value(QStringLiteral("profiles")).toObject().value(overlay.value(QStringLiteral("active_profile")).toString()).toObject().value(QStringLiteral("widgets")).toArray()) {
            if (v.toObject().value(QStringLiteral("type")).toString() == type) {
                widget = v.toObject();
                break;
            }
        }
        const QJsonObject s = widget.value(QStringLiteral("settings")).toObject();
        QString sound;
        for (const auto &v : settings().value(QStringLiteral("rules")).toArray())
            if (v.toObject().value(QStringLiteral("name")).toString() == ruleName)
                sound = v.toObject().value(QStringLiteral("target")).toString();

        l->addWidget(label(QString::fromLatin1(k.title), "section"));
        auto *visible = check(QStringLiteral("Show on overlay"), widget.value(QStringLiteral("visible")).toBool(true));
        auto *duration = spin(1, 60, s.value(QStringLiteral("duration_sec")).toVariant().toInt() > 0 ? s.value(QStringLiteral("duration_sec")).toVariant().toInt() : 5);
        duration->setSuffix(QStringLiteral(" s"));
        const QString minKey = type == QStringLiteral("donation") ? QStringLiteral("min_amount") : QStringLiteral("min_coins");
        const bool hasMinimum = type != QStringLiteral("follow");
        auto *coins = spin(0, 100000000, s.value(minKey).toVariant().toInt());
        auto *file = new QLineEdit(sound);
        file->setPlaceholderText(QStringLiteral("No sound"));
        auto *form = new QFormLayout();
        form->addRow(QString(), visible);
        form->addRow(QStringLiteral("Duration"), duration);
        if (hasMinimum) {
            form->addRow(type == QStringLiteral("donation") ? QStringLiteral("Minimum amount (Rp)") : QStringLiteral("Minimum coins"), coins);
        } else {
            coins->setParent(area);
            coins->hide();
        }
        auto *soundRow = new QHBoxLayout();
        soundRow->addWidget(file, 1);
        soundRow->addWidget(button(QStringLiteral("Browse"), this, [this, file]() {
            const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Alert sound"), file->text(),
                                                           QStringLiteral("Audio (*.mp3 *.ogg *.wav *.flac *.m4a *.opus)"));
            if (!f.isEmpty())
                file->setText(f);
        }));
        form->addRow(QStringLiteral("Sound"), soundRow);
        l->addLayout(form);
        auto *result = label(QString(), "hint");
        l->addLayout(row({button(QStringLiteral("Save"), this, [=]() {
                              QJsonObject cfg = overlayConfig();
                              QJsonObject profiles = cfg.value(QStringLiteral("profiles")).toObject();
                              const QString active = cfg.value(QStringLiteral("active_profile")).toString();
                              QJsonObject profile = profiles.value(active).toObject();
                              QJsonArray widgets = profile.value(QStringLiteral("widgets")).toArray();
                              for (int i = 0; i < widgets.size(); ++i) {
                                  QJsonObject w = widgets[i].toObject();
                                  if (w.value(QStringLiteral("type")).toString() != type)
                                      continue;
                                  QJsonObject ws = w.value(QStringLiteral("settings")).toObject();
                                  ws[QStringLiteral("duration_sec")] = duration->value();
                                  if (hasMinimum)
                                      ws[minKey] = coins->value();
                                  w[QStringLiteral("settings")] = ws;
                                  w[QStringLiteral("visible")] = visible->isChecked();
                                  widgets[i] = w;
                              }
                              profile[QStringLiteral("widgets")] = widgets;
                              profiles[active] = profile;
                              cfg[QStringLiteral("profiles")] = profiles;
                              QString error;
                              saveOverlay(cfg, &error);

                              QJsonArray rules;
                              for (const auto &v : settings().value(QStringLiteral("rules")).toArray())
                                  if (v.toObject().value(QStringLiteral("name")).toString() != ruleName)
                                      rules.append(v);
                              if (!file->text().isEmpty())
                                  rules.append(QJsonObject{{QStringLiteral("name"), ruleName}, {QStringLiteral("enabled"), true},
                                                           {QStringLiteral("trigger"), type}, {QStringLiteral("action"), QStringLiteral("play_sound")},
                                                           {QStringLiteral("target"), file->text()}, {QStringLiteral("threshold"), hasMinimum ? coins->value() : 0}});
                              if (error.isEmpty())
                                  call("set_rules", {{QStringLiteral("value"), rules}}, &error);
                              result->setText(error.isEmpty() ? QStringLiteral("Saved") : error);
                          }),
                          button(QStringLiteral("Test"), this, [type]() {
                              if (type == QStringLiteral("donation"))
                                  Hub::shared().testEvent(type, QStringLiteral("Semangat streamingnya!"), 1, 25000);
                              else
                                  Hub::shared().testEvent(type, type == QStringLiteral("gift") ? QStringLiteral("Rose") : QStringLiteral("followed the host"),
                                                          type == QStringLiteral("gift") ? 5 : 1, 500);
                          }),
                          result}));
    }
    l->addWidget(label(QStringLiteral("Saweria and Trakteer"), "section"));
    const QJsonObject d = settings().value(QStringLiteral("donation")).toObject();
    l->addWidget(label(QStringLiteral("Paste, then press Connect. Saweria: your overlay URL (the one with streamKey=). "
                                      "Trakteer: the Channel ID from trakteer.id/manage/webhook/websocket. Keep both private."), "hint"));
    auto secretField = [](const QString &value, const QString &placeholder) {
        auto *e = new QLineEdit(value);
        e->setEchoMode(QLineEdit::PasswordEchoOnEdit);
        e->setPlaceholderText(placeholder);
        return e;
    };
    auto *saweria = secretField(d.value(QStringLiteral("saweria")).toString(), QStringLiteral("https://saweria.co/widgets/alert?streamKey=..."));
    auto *trakteer = secretField(d.value(QStringLiteral("trakteer")).toString(), QStringLiteral("Channel ID"));
    auto *direct = new QFormLayout();
    direct->addRow(QStringLiteral("Saweria"), saweria);
    direct->addRow(QStringLiteral("Trakteer"), trakteer);
    l->addLayout(direct);
    auto *connection = label(QString(), "hint");
    l->addLayout(row({button(QStringLiteral("Connect"), this, [saweria, trakteer, connection]() {
                          connection->clear();
                          QString error;
                          call("connect_donations", {{QStringLiteral("saweria"), saweria->text()}, {QStringLiteral("trakteer"), trakteer->text()}}, &error);
                          if (!error.isEmpty())
                              connection->setText(error);
                      }),
                      button(QStringLiteral("Reset goal and leaderboard"), this, []() { call("reset_totals"); })}));
    l->addWidget(connection);
    connect(&Hub::shared(), &Hub::donationStatus, connection, [connection](const QString &text) { connection->setText(text); });

    auto *advanced = check(QStringLiteral("Advanced: webhook through a tunnel (only if Connect does not work)"), d.value(QStringLiteral("enabled")).toBool());
    l->addWidget(advanced);
    auto *webhook = new QWidget();
    auto *w = new QVBoxLayout(webhook);
    w->setContentsMargins(0, 0, 0, 0);
    l->addWidget(webhook);
    webhook->setVisible(advanced->isChecked());
    connect(advanced, &QCheckBox::toggled, webhook, &QWidget::setVisible);
    auto *enabled = check(QStringLiteral("Receive donation webhooks"), d.value(QStringLiteral("enabled")).toBool());
    auto *port = spin(1024, 65535, d.value(QStringLiteral("port")).toInt(4748));
    auto *publicUrl = new QLineEdit();
    publicUrl->setPlaceholderText(QStringLiteral("https://your-tunnel.trycloudflare.com"));
    auto *form = new QFormLayout();
    form->addRow(QString(), enabled);
    form->addRow(QStringLiteral("Local port"), port);
    form->addRow(QStringLiteral("Public tunnel address"), publicUrl);
    w->addLayout(form);
    w->addWidget(label(QStringLiteral("Run: cloudflared tunnel --url http://127.0.0.1:<port>. Paste the address above, then copy each webhook "
                                      "URL into Saweria or Trakteer. Keep these URLs private: anyone who has one can send fake donations."), "hint"));
    auto *status = label(QString(), "hint");
    auto saveDonation = [enabled, port, status](bool newSecret) {
        QString error;
        call("set_donation", {{QStringLiteral("enabled"), enabled->isChecked()}, {QStringLiteral("port"), port->value()},
                              {QStringLiteral("new_secret"), newSecret}}, &error);
        status->setText(error.isEmpty() ? QStringLiteral("Saved") : error);
    };
    auto copyUrl = [publicUrl, status](const char *provider) {
        const QString base = publicUrl->text().trimmed();
        if (!base.startsWith(QStringLiteral("https://"))) {
            status->setText(QStringLiteral("Paste the https:// tunnel address first"));
            return;
        }
        const QString secret = settings().value(QStringLiteral("donation")).toObject().value(QStringLiteral("secret")).toString();
        QGuiApplication::clipboard()->setText(QStringLiteral("%1/hook/%2/%3").arg(base.endsWith(QLatin1Char('/')) ? base.chopped(1) : base,
                                                                                  secret, QString::fromLatin1(provider)));
        status->setText(QStringLiteral("Copied"));
    };
    w->addLayout(row({button(QStringLiteral("Save"), this, [saveDonation]() { saveDonation(false); }),
                      button(QStringLiteral("Copy Saweria URL"), this, [copyUrl]() { copyUrl("saweria"); }),
                      button(QStringLiteral("Copy Trakteer URL"), this, [copyUrl]() { copyUrl("trakteer"); }),
                      button(QStringLiteral("New secret"), this, [saveDonation]() { saveDonation(true); }),
                      status}));
    l->addStretch();
    return area;
}

// ---------- Audio ----------

QWidget *MainWindow::audioPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Audio"));

    l->addWidget(label(QStringLiteral("Clear voice"), "section"));
    l->addWidget(label(QStringLiteral("Adds noise removal, a noise gate, voice EQ, a compressor and a limiter. Distortion made before OBS "
                                      "cannot be repaired: if your voice already crackles, lower the microphone level in your system settings."), "hint"));
    auto *mic = new QComboBox();
    mic->setMinimumWidth(240);
    auto *result = label(QString(), "hint");
    auto refresh = [mic]() {
        const QString current = mic->currentText();
        mic->clear();
        mic->addItems(audio::microphones());
        if (mic->findText(current) >= 0)
            mic->setCurrentText(current);
    };
    l->addLayout(row({mic, button(QStringLiteral("Refresh"), this, refresh)}));
    l->addLayout(row({button(QStringLiteral("Make my voice clear"), this, [mic, result, refresh]() {
                          if (mic->count() == 0)
                              refresh();
                          result->setText(audio::enhanceVoice(mic->currentText()));
                      }),
                      button(QStringLiteral("Remove"), this, [mic, result]() { result->setText(audio::removeEnhancement(mic->currentText())); })}));
    l->addWidget(result);

    l->addWidget(label(QStringLiteral("Music under my voice"), "section"));
    l->addWidget(label(QStringLiteral("Turns the music down while the microphone chosen above picks you up, and back up when you stop."), "hint"));
    auto *ducked = label(QString(), "hint");
    l->addLayout(row({button(QStringLiteral("Lower music while I talk"), this, [mic, ducked, refresh]() {
                          if (mic->count() == 0)
                              refresh();
                          ducked->setText(audio::duckMusic(mic->currentText()));
                      }),
                      button(QStringLiteral("Turn off"), this, [ducked]() { ducked->setText(audio::removeDucking()); })}));
    l->addWidget(ducked);

    l->addWidget(label(QStringLiteral("Separate audio"), "section"));
    auto *separated = label(QString(), "hint");
    l->addLayout(row({button(QStringLiteral("Separate mic, computer and music"), this, [separated, refresh]() {
                          separated->setText(audio::separateSources());
                          refresh();
                      })}));
    l->addWidget(separated);
    l->addWidget(label(QStringLiteral("Local music folder: viewers hear it and you do not, unless \"Monitor in my headphones\" is on "
                                      "(Music Request page)."), "hint"));
    l->addWidget(label(QStringLiteral("YouTube requests: the \"LinTik Player\" source has its own mixer channel. Viewers hear it; turn on "
                                      "monitoring only if you want to hear it too."), "hint"));
#ifdef _WIN32
    l->addWidget(label(QStringLiteral("Aeri: viewers hear it through the \"LinTik Aeri\" source. So that you do not hear it, set Aeri's output in "
                                      "the Windows volume mixer to a device you are not listening to. It must also differ from the device that "
                                      "OBS captures as computer audio, or viewers hear the music twice."), "hint"));
    l->addLayout(row({button(QStringLiteral("Open Windows volume mixer"), this,
                             []() { QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:apps-volume"))); })}));
#endif
    refresh();
    l->addStretch();
    return area;
}

// ---------- Overlays ----------

QWidget *MainWindow::overlaysPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Overlays"));
    const QString overlayUrl = call("urls").toObject().value(QStringLiteral("overlay")).toString();
    auto *url = new QLineEdit(overlayUrl);
    url->setReadOnly(true);
    l->addWidget(label(QStringLiteral("Add an OBS Browser Source with this URL, sized to your canvas."), "hint"));
    l->addWidget(url);
    l->addLayout(row({button(QStringLiteral("Copy URL"), this, [url]() { QGuiApplication::clipboard()->setText(url->text()); }),
                      button(QStringLiteral("Open overlay and CSS editor"), this, []() {
                          const QJsonObject urls = call("urls").toObject();
                          if (urls.value(QStringLiteral("running")).toBool())
                              QDesktopServices::openUrl(QUrl(urls.value(QStringLiteral("editor")).toString()));
                      })}));
    l->addWidget(label(QStringLiteral("Active profile"), "section"));
    auto *profiles = new QComboBox();
    auto fill = [profiles]() {
        const QJsonObject cfg = overlayConfig();
        profiles->blockSignals(true);
        profiles->clear();
        profiles->addItems(cfg.value(QStringLiteral("profiles")).toObject().keys());
        profiles->setCurrentText(cfg.value(QStringLiteral("active_profile")).toString());
        profiles->blockSignals(false);
    };
    fill();
    connect(profiles, &QComboBox::currentTextChanged, this, [](const QString &name) {
        QJsonObject cfg = overlayConfig();
        cfg[QStringLiteral("active_profile")] = name;
        QString error;
        saveOverlay(cfg, &error);
    });
    l->addLayout(row({profiles, button(QStringLiteral("Refresh"), this, fill)}));
    l->addWidget(label(QStringLiteral("Send test events"), "section"));
    l->addLayout(row({button(QStringLiteral("Comment"), this, []() { Hub::shared().testEvent(QStringLiteral("chat"), QStringLiteral("Hello from a test comment")); }),
                      button(QStringLiteral("Gift"), this, []() { Hub::shared().testEvent(QStringLiteral("gift"), QStringLiteral("Rose"), 5, 500); }),
                      button(QStringLiteral("Follow"), this, []() { Hub::shared().testEvent(QStringLiteral("follow"), QStringLiteral("followed the host")); })}));
    l->addWidget(label(QStringLiteral("Test events also run your automation rules."), "hint"));
    l->addStretch();
    return area;
}

// ---------- Streamer HUD ----------

QWidget *MainWindow::hudPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Streamer HUD"));
    l->addWidget(label(QStringLiteral("A private window for you. It is not an OBS source and is never part of the public overlay."), "hint"));
    auto *note = label(QString(), "hint");

    auto toggle = [this, l, note](const QString &text, const char *key, bool fallback) {
        auto *box = check(text, Hud::config().value(QString::fromLatin1(key)).toBool(fallback));
        connect(box, &QCheckBox::toggled, this, [key, note](bool on) {
            Hud::setValue(QString::fromLatin1(key), on);
            note->setText(Hud::shared().captureNote());
        });
        l->addWidget(box);
        return box;
    };
    auto *visible = toggle(QStringLiteral("Show HUD"), "visible", false);
    auto *through = toggle(QStringLiteral("Click-through (mouse passes to the game)"), "click_through", false);
    toggle(QStringLiteral("Exclude from screen capture"), "capture_exclude", true);
    toggle(QStringLiteral("Viewer and like counts"), "show_stats", true);
    toggle(QStringLiteral("Comments"), "show_chat", true);
    toggle(QStringLiteral("Gifts"), "show_gifts", true);
    toggle(QStringLiteral("Follows"), "show_follows", true);
    toggle(QStringLiteral("Who joined (greet new viewers)"), "show_joins", true);
    l->addLayout(row({button(QStringLiteral("Test join"), this,
                             []() { Hub::shared().testEvent(QStringLiteral("join"), QStringLiteral("joined the live")); })}));

    auto *form = new QFormLayout();
    auto *family = new QFontComboBox();
    const QString stored = Hud::config().value(QStringLiteral("font_family")).toString();
    if (!stored.isEmpty())
        family->setCurrentFont(QFont(stored));
    connect(family, &QFontComboBox::currentFontChanged, this, [](const QFont &f) { Hud::setValue(QStringLiteral("font_family"), f.family()); });
    form->addRow(QStringLiteral("Font"), family);
    auto number = [this, form](const QString &text, const char *key, int min, int max, int fallback) {
        auto *s = spin(min, max, Hud::config().value(QString::fromLatin1(key)).toInt(fallback));
        connect(s, &QSpinBox::valueChanged, this, [key](int v) { Hud::setValue(QString::fromLatin1(key), v); });
        form->addRow(text, s);
    };
    number(QStringLiteral("Font size"), "font_size", 8, 40, 12);
    number(QStringLiteral("Background opacity (%)"), "opacity", 0, 100, 70);
    number(QStringLiteral("Position X"), "x", -16000, 16000, 40);
    number(QStringLiteral("Position Y"), "y", -16000, 16000, 80);
    number(QStringLiteral("Width"), "w", 220, 4000, 360);
    number(QStringLiteral("Height"), "h", 160, 4000, 480);
    l->addLayout(form);
    l->addWidget(label(QStringLiteral("Drag the HUD to move it and use its corner to resize. Assign hotkeys in OBS Settings > Hotkeys (search \"LinTik\")."), "hint"));
    note->setText(Hud::shared().captureNote());
    l->addWidget(note);
    l->addStretch();

    // Hotkeys change these too.
    connect(&Hub::shared(), &Hub::uiChanged, area, [visible, through]() {
        const QSignalBlocker a(visible), b(through);
        visible->setChecked(Hud::config().value(QStringLiteral("visible")).toBool());
        through->setChecked(Hud::config().value(QStringLiteral("click_through")).toBool());
    });
    return area;
}

// ---------- Automation ----------

QWidget *MainWindow::automationPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Automation"));
    auto *rules = table({QStringLiteral("Name"), QStringLiteral("When"), QStringLiteral("Do"), QStringLiteral("Target"), QStringLiteral("On")});
    l->addWidget(rules);

    auto *name = new QLineEdit();
    auto *trigger = new QComboBox();
    trigger->addItems({QStringLiteral("chat"), QStringLiteral("gift"), QStringLiteral("donation"), QStringLiteral("follow"), QStringLiteral("share"),
                       QStringLiteral("like_milestone"), QStringLiteral("viewers_reach"), QStringLiteral("stream_started"),
                       QStringLiteral("stream_stopped"), QStringLiteral("record_started"), QStringLiteral("record_stopped")});
    auto *match = new QLineEdit();
    match->setPlaceholderText(QStringLiteral("Comment text or gift name contains (empty = any)"));
    auto *threshold = spin(0, 100000000, 0);
    auto *cooldown = spin(0, 86400, 5);
    auto *action = new QComboBox();
    action->addItems({QStringLiteral("switch_scene"), QStringLiteral("show_source"), QStringLiteral("hide_source"),
                      QStringLiteral("toggle_source"), QStringLiteral("set_volume"), QStringLiteral("mute"),
                      QStringLiteral("unmute"), QStringLiteral("restart_media"), QStringLiteral("play_sound")});
    auto *target = new QComboBox();
    target->setEditable(true);
    auto *value = spin(0, 100, 100);
    auto *revert = spin(0, 3600, 0);
    auto *enabled = check(QStringLiteral("Enabled"), true);
    auto fillTargets = [action, target]() {
        const QString keep = target->currentText();
        target->clear();
        if (action->currentText() == QStringLiteral("switch_scene"))
            target->addItems(sceneNames());
        else if (action->currentText() != QStringLiteral("play_sound"))
            target->addItems(sourceNames());
        target->setEditText(keep);
    };
    connect(action, &QComboBox::currentTextChanged, this, fillTargets);

    auto *form = new QFormLayout();
    form->addRow(QStringLiteral("Name"), name);
    form->addRow(QStringLiteral("When"), trigger);
    form->addRow(QStringLiteral("Filter"), match);
    form->addRow(QStringLiteral("Threshold (coins, every N likes, viewers)"), threshold);
    form->addRow(QStringLiteral("Cooldown (seconds)"), cooldown);
    form->addRow(QStringLiteral("Do"), action);
    form->addRow(QStringLiteral("Scene, source or sound file"), target);
    form->addRow(QStringLiteral("Volume (%)"), value);
    form->addRow(QStringLiteral("Undo after (seconds, 0 = keep)"), revert);
    form->addRow(QString(), enabled);
    l->addLayout(form);
    auto *result = label(QString(), "hint");

    auto reload = [rules]() {
        const int keep = rules->currentRow();
        rules->setRowCount(0);
        for (const auto &v : settings().value(QStringLiteral("rules")).toArray()) {
            const QJsonObject r = v.toObject();
            addRow(rules, {r.value(QStringLiteral("name")).toString(), r.value(QStringLiteral("trigger")).toString(),
                           r.value(QStringLiteral("action")).toString(), r.value(QStringLiteral("target")).toString(),
                           r.value(QStringLiteral("enabled")).toBool() ? QStringLiteral("yes") : QStringLiteral("no")}, rules->rowCount());
        }
        if (keep >= 0 && keep < rules->rowCount())
            rules->selectRow(keep);
    };
    connect(rules, &QTableWidget::itemSelectionChanged, this, [=]() {
        const QVariant i = selectedData(rules);
        if (!i.isValid())
            return;
        const QJsonObject r = settings().value(QStringLiteral("rules")).toArray().at(i.toInt()).toObject();
        name->setText(r.value(QStringLiteral("name")).toString());
        trigger->setCurrentText(r.value(QStringLiteral("trigger")).toString());
        match->setText(r.value(QStringLiteral("match")).toString());
        threshold->setValue(r.value(QStringLiteral("threshold")).toInt());
        cooldown->setValue(r.value(QStringLiteral("cooldown_sec")).toInt());
        action->setCurrentText(r.value(QStringLiteral("action")).toString());
        fillTargets();
        target->setEditText(r.value(QStringLiteral("target")).toString());
        value->setValue(r.value(QStringLiteral("value")).toInt());
        revert->setValue(r.value(QStringLiteral("revert_sec")).toInt());
        enabled->setChecked(r.value(QStringLiteral("enabled")).toBool());
    });
    auto current = [=]() {
        return QJsonObject{{QStringLiteral("name"), name->text().isEmpty() ? QStringLiteral("Rule") : name->text()},
                           {QStringLiteral("enabled"), enabled->isChecked()}, {QStringLiteral("trigger"), trigger->currentText()},
                           {QStringLiteral("match"), match->text()}, {QStringLiteral("threshold"), threshold->value()},
                           {QStringLiteral("cooldown_sec"), cooldown->value()}, {QStringLiteral("action"), action->currentText()},
                           {QStringLiteral("target"), target->currentText()}, {QStringLiteral("value"), value->value()},
                           {QStringLiteral("revert_sec"), revert->value()}};
    };
    auto store = [reload, result](const QJsonArray &list) {
        QString error;
        call("set_rules", {{QStringLiteral("value"), list}}, &error);
        result->setText(error.isEmpty() ? QStringLiteral("Saved") : error);
        reload();
    };
    l->addLayout(row({button(QStringLiteral("Add as new rule"), this, [current, store]() {
                          QJsonArray list = settings().value(QStringLiteral("rules")).toArray();
                          list.append(current());
                          store(list);
                      }),
                      button(QStringLiteral("Update selected"), this, [rules, current, store]() {
                          QJsonArray list = settings().value(QStringLiteral("rules")).toArray();
                          const QVariant i = selectedData(rules);
                          if (i.isValid() && i.toInt() < list.size()) {
                              list[i.toInt()] = current();
                              store(list);
                          }
                      }),
                      button(QStringLiteral("Delete selected"), this, [rules, store]() {
                          QJsonArray list = settings().value(QStringLiteral("rules")).toArray();
                          const QVariant i = selectedData(rules);
                          if (i.isValid() && i.toInt() < list.size()) {
                              list.removeAt(i.toInt());
                              store(list);
                          }
                      }),
                      button(QStringLiteral("Run action now"), this, [current]() { Hub::shared().runAction(current()); }),
                      result}));
    l->addStretch();
    fillTargets();
    reload();
    // The Alerts page edits rules as well.
    connect(nav_, &QListWidget::currentRowChanged, area, [reload, fillTargets](int i) {
        if (i == 6) {
            reload();
            fillTargets();
        }
    });
    return area;
}

// ---------- Settings ----------

QWidget *MainWindow::settingsPage()
{
    QScrollArea *area = nullptr;
    QVBoxLayout *l = page(area, QStringLiteral("Settings"));
    const QJsonObject chat = Hub::shared().ui().value(QStringLiteral("chat")).toObject();
    auto *highlight = new QLineEdit(chat.value(QStringLiteral("highlight")).toString());
    highlight->setPlaceholderText(QStringLiteral("words or names, comma separated"));
    auto *giftCoins = spin(0, 1000000, chat.value(QStringLiteral("gift_coins")).toInt(100));
    auto *username = new QLineEdit(Hub::shared().ui().value(QStringLiteral("account")).toObject().value(QStringLiteral("username")).toString());
    username->setPlaceholderText(QStringLiteral("Leave empty to use the signed-in account"));
    auto *port = spin(1024, 65535, settings().value(QStringLiteral("port")).toInt(4747));
    auto *result = label(QString(), "hint");

    auto *form = new QFormLayout();
    form->addRow(QStringLiteral("Highlight comments containing"), highlight);
    form->addRow(QStringLiteral("Highlight gifts from (coins)"), giftCoins);
    form->addRow(QStringLiteral("Chat username"), username);
    form->addRow(QStringLiteral("Overlay server port"), port);
    l->addLayout(form);
    l->addLayout(row({button(QStringLiteral("Save"), this, [=]() {
                          QJsonObject c = Hub::shared().ui().value(QStringLiteral("chat")).toObject();
                          c[QStringLiteral("highlight")] = highlight->text();
                          c[QStringLiteral("gift_coins")] = giftCoins->value();
                          Hub::shared().setUiSection(QStringLiteral("chat"), c);
                          Hub::shared().setUiSection(QStringLiteral("account"), {{QStringLiteral("username"), username->text().trimmed()}});
                          QString error;
                          if (port->value() != settings().value(QStringLiteral("port")).toInt()) {
                              call("set_port", {{QStringLiteral("port"), port->value()}}, &error);
                              call("server_stop");
                              if (error.isEmpty())
                                  call("server_start", {}, &error);
                          }
                          result->setText(error.isEmpty() ? QStringLiteral("Saved. Update Browser Source URLs if the port changed.") : error);
                      }),
                      result}));
    l->addWidget(label(QStringLiteral("TikTok account"), "section"));
    l->addWidget(label(QStringLiteral("Sign in and out under OBS Settings > Stream > TikTok Live.")));
    l->addWidget(label(QStringLiteral("About"), "section"));
    l->addWidget(label(QStringLiteral("LinTik 2.0.0, GNU GPL v3.0. Based on TikLite by sergioregar. Not affiliated with TikTok.")));
    l->addStretch();
    return area;
}

} // namespace lintik
