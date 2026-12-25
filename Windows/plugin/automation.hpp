#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

class QWidget;

namespace tiklite {

class AutomationManager final : public QObject {
    Q_OBJECT
public:
    struct Rule {
        bool enabled = false;
        QString sceneName;
    };

    static AutomationManager &shared();

    Rule ruleFor(const QString &eventKind) const;
    void setRule(const QString &eventKind, const Rule &rule);
    QStringList availableScenes() const;

private:
    explicit AutomationManager(QObject *parent = nullptr);
    void onChatEvent(const QString &kind, const QString &user, const QString &text,
                     qint64 count, qint64 value);
    void switchToScene(const QString &sceneName);

    QHash<QString, Rule> rules_;
};

void showAutomationDialog(QWidget *parent = nullptr);

} // namespace tiklite
