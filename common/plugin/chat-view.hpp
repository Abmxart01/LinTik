#pragma once

#include <QJsonObject>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTextBrowser;
class QToolButton;

namespace lintik {

/// Chat feed with search, filters, pause and highlighting. Reads the Hub's history.
class ChatView : public QWidget {
    Q_OBJECT
public:
    explicit ChatView(QWidget *parent = nullptr);

    static QString lineHtml(const QJsonObject &event, bool highlighted, bool timestamps = true);

private:
    void append(const QJsonObject &event);
    bool accepts(const QJsonObject &event) const;
    void rebuild();
    void updateStatus();
    void saveOptions();
    void loadOptions();

    QLabel *status_ = nullptr;
    QLineEdit *search_ = nullptr;
    QComboBox *filter_ = nullptr;
    QCheckBox *system_ = nullptr;
    QCheckBox *joins_ = nullptr;
    QToolButton *pause_ = nullptr;
    QSpinBox *fontSize_ = nullptr;
    QTextBrowser *feed_ = nullptr;
    bool loading_ = false;
};

} // namespace lintik
