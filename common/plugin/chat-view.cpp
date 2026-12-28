#include "chat-view.hpp"
#include "hub.hpp"

#include <QLocale>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QSpinBox>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

namespace lintik {

constexpr int kMaxLines = 500;

QString ChatView::lineHtml(const QJsonObject &e, bool highlighted, bool timestamps)
{
    const QString kind = e.value(QStringLiteral("kind")).toString();
    const QString user = e.value(QStringLiteral("user")).toString().toHtmlEscaped();
    const QString text = e.value(QStringLiteral("text")).toString().toHtmlEscaped();
    static const char *colors[] = {"#7dd3fc", "#86efac", "#fcd34d", "#f9a8d4", "#c4b5fd", "#fdba74", "#5eead4", "#fca5a5"};
    const QString color = QString::fromLatin1(colors[qHash(user) % 8]);

    QString body;
    if (kind == QStringLiteral("chat"))
        body = QStringLiteral("<b style='color:%1'>%2</b> %3").arg(color, user, text);
    else if (kind == QStringLiteral("gift"))
        body = QStringLiteral("<b style='color:#f2b84b'>%1</b> sent <b>%2 x%3</b> <span style='color:#8a909c'>%4 coins</span>")
                   .arg(user, text)
                   .arg(e.value(QStringLiteral("count")).toInteger(1))
                   .arg(e.value(QStringLiteral("value")).toInteger());
    else if (kind == QStringLiteral("donation"))
        body = QStringLiteral("<b style='color:#f2b84b'>%1</b> donated <b>Rp%2</b> %3")
                   .arg(user, QLocale(QLocale::Indonesian).toString(e.value(QStringLiteral("value")).toInteger()), text);
    else if (kind == QStringLiteral("follow"))
        body = QStringLiteral("<b style='color:#4fb8a3'>%1</b> followed").arg(user);
    else if (kind == QStringLiteral("share"))
        body = QStringLiteral("<span style='color:#93c5fd'>%1 shared the live</span>").arg(user);
    else if (kind == QStringLiteral("join"))
        body = QStringLiteral("<span style='color:#a5b4fc'><b>%1</b> joined</span>").arg(user);
    else
        body = QStringLiteral("<i style='color:#8a909c'>%1</i>").arg(text);

    if (timestamps)
        body.prepend(QStringLiteral("<span style='color:#6b7280'>%1</span> ").arg(e.value(QStringLiteral("time")).toString()));
    if (e.value(QStringLiteral("test")).toBool())
        body.append(QStringLiteral(" <span style='color:#6b7280'>(test)</span>"));
    // A one-cell table is the portable way to get a background in Qt rich text.
    return QStringLiteral("<table width='100%' cellpadding='2'><tr><td%1>%2</td></tr></table>")
        .arg(highlighted ? QStringLiteral(" bgcolor='#4a3d1c'") : QString(), body);
}

ChatView::ChatView(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(240, 240);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(4);

    status_ = new QLabel(this);
    status_->setWordWrap(true);
    root->addWidget(status_);

    // Reading chat only needs the TikTok username; it works however you go live.
    auto *account = new QHBoxLayout();
    auto *username = new QLineEdit(this);
    username->setPlaceholderText(QStringLiteral("TikTok username (without @)"));
    username->setText(Hub::shared().ui().value(QStringLiteral("account")).toObject().value(QStringLiteral("username")).toString());
    auto *connectChat = new QToolButton(this);
    connectChat->setText(QStringLiteral("Connect"));
    auto *disconnectChat = new QToolButton(this);
    disconnectChat->setText(QStringLiteral("Disconnect"));
    account->addWidget(username, 1);
    account->addWidget(connectChat);
    account->addWidget(disconnectChat);
    root->addLayout(account);
    auto join = [username]() {
        const QString handle = username->text().trimmed().remove(QLatin1Char('@'));
        QJsonObject saved = Hub::shared().ui().value(QStringLiteral("account")).toObject();
        saved.insert(QStringLiteral("username"), handle);
        Hub::shared().setUiSection(QStringLiteral("account"), saved);
        Hub::shared().connectChat(handle);
    };
    connect(connectChat, &QToolButton::clicked, this, join);
    connect(username, &QLineEdit::returnPressed, this, join);
    connect(disconnectChat, &QToolButton::clicked, this, []() { Hub::shared().disconnectChat(); });

    auto *tools = new QHBoxLayout();
    search_ = new QLineEdit(this);
    search_->setPlaceholderText(QStringLiteral("Search"));
    search_->setClearButtonEnabled(true);
    filter_ = new QComboBox(this);
    filter_->addItems({QStringLiteral("All"), QStringLiteral("Comments"), QStringLiteral("Gifts"),
                       QStringLiteral("Follows and shares"), QStringLiteral("Highlighted")});
    tools->addWidget(search_, 1);
    tools->addWidget(filter_);
    root->addLayout(tools);

    feed_ = new QTextBrowser(this);
    feed_->setOpenLinks(false);
    feed_->setPlaceholderText(QStringLiteral("Enter your TikTok username above and press Connect while you are live."));
    root->addWidget(feed_, 1);

    auto *options = new QHBoxLayout();
    system_ = new QCheckBox(QStringLiteral("System"), this);
    joins_ = new QCheckBox(QStringLiteral("Joins"), this);
    pause_ = new QToolButton(this);
    pause_->setText(QStringLiteral("Pause scroll"));
    pause_->setCheckable(true);
    fontSize_ = new QSpinBox(this);
    fontSize_->setRange(8, 32);
    fontSize_->setSuffix(QStringLiteral(" pt"));
    options->addWidget(system_);
    options->addWidget(joins_);
    options->addStretch();
    options->addWidget(pause_);
    options->addWidget(fontSize_);
    root->addLayout(options);

    auto *actions = new QHBoxLayout();
    auto *save = new QToolButton(this);
    save->setText(QStringLiteral("Save history"));
    auto *clear = new QToolButton(this);
    clear->setText(QStringLiteral("Clear"));
    actions->addStretch();
    actions->addWidget(save);
    actions->addWidget(clear);
    root->addLayout(actions);

    Hub &hub = Hub::shared();
    loadOptions();
    connect(search_, &QLineEdit::textChanged, this, &ChatView::rebuild);
    connect(filter_, &QComboBox::currentIndexChanged, this, &ChatView::rebuild);
    for (QCheckBox *box : {system_, joins_})
        connect(box, &QCheckBox::toggled, this, &ChatView::saveOptions);
    connect(fontSize_, &QSpinBox::valueChanged, this, &ChatView::saveOptions);
    connect(pause_, &QToolButton::toggled, this, [this](bool paused) {
        if (!paused)
            feed_->verticalScrollBar()->setValue(feed_->verticalScrollBar()->maximum());
    });
    connect(clear, &QToolButton::clicked, &hub, &Hub::clearHistory);
    connect(save, &QToolButton::clicked, this, [this]() {
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save chat history"),
                                                          QStringLiteral("lintik-chat.txt"), QStringLiteral("Text (*.txt)"));
        QFile file(path);
        if (path.isEmpty() || !file.open(QIODevice::WriteOnly))
            return;
        for (const QJsonObject &e : Hub::shared().history()) {
            file.write(QStringLiteral("%1\t%2\t%3\t%4\n")
                           .arg(e.value(QStringLiteral("time")).toString(), e.value(QStringLiteral("kind")).toString(),
                                e.value(QStringLiteral("user")).toString(), e.value(QStringLiteral("text")).toString().simplified())
                           .toUtf8());
        }
    });
    connect(&hub, &Hub::eventReceived, this, &ChatView::append);
    connect(&hub, &Hub::historyCleared, feed_, &QTextBrowser::clear);
    connect(&hub, &Hub::statusChanged, this, &ChatView::updateStatus);
    connect(&hub, &Hub::statsChanged, this, &ChatView::updateStatus);
    connect(&hub, &Hub::uiChanged, this, [this]() {
        loadOptions();
        rebuild();
    });
    updateStatus();
    rebuild();
}

void ChatView::loadOptions()
{
    loading_ = true;
    const QJsonObject chat = Hub::shared().ui().value(QStringLiteral("chat")).toObject();
    system_->setChecked(chat.value(QStringLiteral("system")).toBool(true));
    joins_->setChecked(chat.value(QStringLiteral("joins")).toBool(false));
    fontSize_->setValue(chat.value(QStringLiteral("font_size")).toInt(10));
    QFont font = feed_->font();
    font.setPointSize(fontSize_->value());
    feed_->setFont(font);
    loading_ = false;
}

void ChatView::saveOptions()
{
    if (loading_)
        return;
    QJsonObject chat = Hub::shared().ui().value(QStringLiteral("chat")).toObject();
    chat.insert(QStringLiteral("system"), system_->isChecked());
    chat.insert(QStringLiteral("joins"), joins_->isChecked());
    chat.insert(QStringLiteral("font_size"), fontSize_->value());
    Hub::shared().setUiSection(QStringLiteral("chat"), chat);
}

bool ChatView::accepts(const QJsonObject &e) const
{
    const QString kind = e.value(QStringLiteral("kind")).toString();
    if ((kind == QStringLiteral("system") && !system_->isChecked()) || (kind == QStringLiteral("join") && !joins_->isChecked()))
        return false;
    switch (filter_->currentIndex()) {
    case 1:
        if (kind != QStringLiteral("chat"))
            return false;
        break;
    case 2:
        if (kind != QStringLiteral("gift") && kind != QStringLiteral("donation"))
            return false;
        break;
    case 3:
        if (kind != QStringLiteral("follow") && kind != QStringLiteral("share"))
            return false;
        break;
    case 4:
        if (!Hub::shared().isHighlighted(e))
            return false;
        break;
    default:
        break;
    }
    const QString needle = search_->text().trimmed();
    return needle.isEmpty() || e.value(QStringLiteral("user")).toString().contains(needle, Qt::CaseInsensitive) ||
           e.value(QStringLiteral("text")).toString().contains(needle, Qt::CaseInsensitive);
}

void ChatView::append(const QJsonObject &e)
{
    if (!accepts(e))
        return;
    QScrollBar *bar = feed_->verticalScrollBar();
    const int position = bar->value();
    const bool follow = !pause_->isChecked() && position >= bar->maximum() - 24;
    feed_->document()->setMaximumBlockCount(kMaxLines * 3); // each one-cell table uses about three blocks
    feed_->append(lineHtml(e, Hub::shared().isHighlighted(e)));
    bar->setValue(follow ? bar->maximum() : position);
}

void ChatView::rebuild()
{
    QString html;
    int count = 0;
    const auto &history = Hub::shared().history();
    for (auto it = history.rbegin(); it != history.rend() && count < kMaxLines; ++it) {
        if (accepts(*it)) {
            html.prepend(lineHtml(*it, Hub::shared().isHighlighted(*it)));
            ++count;
        }
    }
    if (html.isEmpty())
        feed_->clear();
    else
        feed_->setHtml(html);
    feed_->verticalScrollBar()->setValue(feed_->verticalScrollBar()->maximum());
}

void ChatView::updateStatus()
{
    Hub &hub = Hub::shared();
    QString state = hub.status();
    state[0] = state[0].toUpper();
    QString line = QStringLiteral("<b>%1</b>&nbsp;&nbsp;Viewers %2&nbsp;&nbsp;Likes %3")
                       .arg(state).arg(hub.viewers()).arg(hub.likes());
    if (!hub.statusDetail().isEmpty())
        line += QStringLiteral("<br><span style='color:#e5747b'>%1</span>").arg(hub.statusDetail().toHtmlEscaped());
    const QJsonArray likers = call("top_likes").toArray();
    for (int i = 0; i < qMin(3, likers.size()); ++i) {
        const QJsonObject liker = likers.at(i).toObject();
        line += QStringLiteral("%1%2. %3 (%4)")
                    .arg(i == 0 ? QStringLiteral("<br>Top likes: ") : QStringLiteral("&nbsp;&nbsp;"))
                    .arg(i + 1)
                    .arg(liker.value(QStringLiteral("name")).toString().toHtmlEscaped())
                    .arg(liker.value(QStringLiteral("amount")).toInteger());
    }
    status_->setText(line);
}

} // namespace lintik
