#pragma once

#include <QWidget>

class QListWidget;
class QStackedWidget;

namespace lintik {

/// The LinTik control window.
class MainWindow : public QWidget {
    Q_OBJECT
public:
    static void open(QWidget *parent);
    static void destroy();

private:
    explicit MainWindow(QWidget *parent);
    void addPage(const QString &name, QWidget *page);
    QWidget *overviewPage();
    QWidget *musicPage();
    QWidget *alertsPage();
    QWidget *audioPage();
    QWidget *overlaysPage();
    QWidget *hudPage();
    QWidget *automationPage();
    QWidget *settingsPage();

    QListWidget *nav_ = nullptr;
    QStackedWidget *pages_ = nullptr;
};

} // namespace lintik
