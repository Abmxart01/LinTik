#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QVector>

class QTcpSocket;

class QWidget;

namespace tiklite {

class OverlayServer final : public QObject {
    Q_OBJECT
public:
    static OverlayServer &shared();

    bool start();
    void shutdown();
    bool isRunning() const;
    QString url() const;
    QString lastError() const;
    QString cssFor(const QString &widget) const;
    void setCssFor(const QString &widget, const QString &css);

    void showSetup(QWidget *parent = nullptr);
    void showEditor(QWidget *parent = nullptr);

private:
    explicit OverlayServer(QObject *parent = nullptr);
    void acceptConnections();
    void handleSocket(QTcpSocket *socket);
    QByteArray makeOverlayHtml() const;
    QByteArray makeEventsJson(qint64 since) const;
    QString combinedCss() const;
    void appendEvent(const QString &kind, const QString &user, const QString &text,
                     qint64 count, qint64 value);

    QTcpServer server_;
    QVector<QJsonObject> events_;
    qint64 nextEventId_ = 1;
    QString lastError_;
    quint16 port_ = 37821;
};

} // namespace tiklite
