#include "automation.hpp"

#include "event-bus.hpp"

#include <obs-frontend-api.h>
#include <obs.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QVBoxLayout>

namespace tiklite {
namespace {

const QStringList kEventKinds = {
    QStringLiteral("gift"), QStringLiteral("follow"),
    QStringLiteral("share"), QStringLiteral("music-request")
};

QString eventLabel(const QString &kind)
{
    if (kind == QStringLiteral("gift"))
        return QStringLiteral("Gift received");
    if (kind == QStringLiteral("follow"))
        return QStringLiteral("New follower");
    if (kind == QStringLiteral("share"))
        return QStringLiteral("LIVE shared");
    return QStringLiteral("Music request");
}

} // namespace

AutomationManager &AutomationManager::shared()
{
    static AutomationManager manager;
    return manager;
}

AutomationManager::AutomationManager(QObject *parent) : QObject(parent)
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("Automation"));
    for (const QString &kind : kEventKinds) {
        Rule rule;
        rule.enabled = settings.value(QStringLiteral("rules/") + kind + QStringLiteral("/enabled"),
                                      false).toBool();
        rule.sceneName = settings.value(QStringLiteral("rules/") + kind +
                                         QStringLiteral("/scene")).toString();
        rules_.insert(kind, rule);
    }

    connect(&EventBus::shared(), &EventBus::chatEvent, this,
            [this](const QString &kind, const QString &user, const QString &text,
                   qint64 count, qint64 value) {
                onChatEvent(kind, user, text, count, value);
            });
}

AutomationManager::Rule AutomationManager::ruleFor(const QString &eventKind) const
{
    return rules_.value(eventKind);
}

void AutomationManager::setRule(const QString &eventKind, const Rule &rule)
{
    if (!kEventKinds.contains(eventKind))
        return;

    rules_.insert(eventKind, rule);
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("LinTik"), QStringLiteral("Automation"));
    settings.setValue(QStringLiteral("rules/") + eventKind + QStringLiteral("/enabled"),
                      rule.enabled);
    settings.setValue(QStringLiteral("rules/") + eventKind + QStringLiteral("/scene"),
                      rule.sceneName);
}

QStringList AutomationManager::availableScenes() const
{
    QStringList names;
    obs_frontend_source_list scenes = {};
    obs_frontend_get_scenes(&scenes);
    for (size_t i = 0; i < scenes.sources.num; ++i) {
        obs_source_t *source = scenes.sources.array[i];
        const char *name = obs_source_get_name(source);
        if (name && *name)
            names.append(QString::fromUtf8(name));
    }
    obs_frontend_source_list_free(&scenes);
    return names;
}

void AutomationManager::onChatEvent(const QString &kind, const QString &, const QString &,
                                    qint64, qint64)
{
    const Rule rule = rules_.value(kind);
    if (!rule.enabled || rule.sceneName.isEmpty())
        return;
    switchToScene(rule.sceneName);
}

void AutomationManager::switchToScene(const QString &sceneName)
{
    obs_frontend_source_list scenes = {};
    obs_frontend_get_scenes(&scenes);

    for (size_t i = 0; i < scenes.sources.num; ++i) {
        obs_source_t *scene = scenes.sources.array[i];
        const char *rawName = obs_source_get_name(scene);
        if (rawName && sceneName == QString::fromUtf8(rawName)) {
            obs_frontend_set_current_scene(scene);
            break;
        }
    }

    obs_frontend_source_list_free(&scenes);
}

void showAutomationDialog(QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("LinTik · OBS Automation"));
    dialog.setMinimumWidth(560);

    auto *root = new QVBoxLayout(&dialog);
    auto *description = new QLabel(
        QStringLiteral("Automatically switch OBS scenes when selected TikTok LIVE events arrive. "
                       "Rules run locally and use only events already received by LinTik."),
        &dialog);
    description->setWordWrap(true);
    root->addWidget(description);

    auto *grid = new QGridLayout();
    grid->addWidget(new QLabel(QStringLiteral("EVENT"), &dialog), 0, 0);
    grid->addWidget(new QLabel(QStringLiteral("ENABLED"), &dialog), 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("SWITCH TO SCENE"), &dialog), 0, 2);

    struct Row {
        QString kind;
        QCheckBox *enabled = nullptr;
        QComboBox *scene = nullptr;
    };
    QList<Row> rows;
    const QStringList scenes = AutomationManager::shared().availableScenes();

    int rowIndex = 1;
    for (const QString &kind : kEventKinds) {
        Row row;
        row.kind = kind;
        auto *name = new QLabel(eventLabel(kind), &dialog);
        row.enabled = new QCheckBox(&dialog);
        row.scene = new QComboBox(&dialog);
        row.scene->addItem(QStringLiteral("Do nothing"), QString());
        for (const QString &sceneName : scenes)
            row.scene->addItem(sceneName, sceneName);

        const auto saved = AutomationManager::shared().ruleFor(kind);
        row.enabled->setChecked(saved.enabled);
        const int savedIndex = row.scene->findData(saved.sceneName);
        if (savedIndex >= 0)
            row.scene->setCurrentIndex(savedIndex);

        grid->addWidget(name, rowIndex, 0);
        grid->addWidget(row.enabled, rowIndex, 1, Qt::AlignCenter);
        grid->addWidget(row.scene, rowIndex, 2);
        rows.append(row);
        ++rowIndex;
    }

    root->addLayout(grid);
    root->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel,
                                         Qt::Horizontal, &dialog);
    root->addWidget(buttons);

    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, rows]() {
        for (const Row &row : rows) {
            AutomationManager::Rule rule;
            rule.enabled = row.enabled->isChecked();
            rule.sceneName = row.scene->currentData().toString();
            if (rule.enabled && rule.sceneName.isEmpty()) {
                QMessageBox::warning(&dialog, QStringLiteral("Missing scene"),
                                     QStringLiteral("Choose a scene or disable the rule for %1.")
                                         .arg(eventLabel(row.kind)));
                return;
            }
            AutomationManager::shared().setRule(row.kind, rule);
        }
        dialog.accept();
    });

    dialog.exec();
}

} // namespace tiklite
