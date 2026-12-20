#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

class QSslServer;
class QSslSocket;
class QTimer;
class CursorMonitor;

class AgentServer : public QObject
{
    Q_OBJECT

public:
    explicit AgentServer(QObject* parent = nullptr);
    ~AgentServer() override;

    bool start(const QString& bindAddress, quint16 port, const QString& certPath,
               const QString& keyPath, const QString& token, QString* error);
    quint16 serverPort() const;
    int connectionCount() const { return m_connections.size(); }

    static QStringList capabilities();

signals:
    void clientAuthenticated(const QString& peer);

private:
    struct Connection {
        QSslSocket* socket = nullptr;
        QByteArray buffer;
        bool authenticated = false;
        bool encrypted = false;
        qint64 lastSeenMs = 0;
        QString peer;
    };

    void onNewConnection();
    void onReadyRead();
    void processSocketData(QSslSocket* socket);
    void onDisconnected();
    void handleLine(Connection* connection, const QByteArray& line);
    void sendMessage(Connection* connection, const QString& type, const QJsonObject& payload,
                     const QString& id = QString());
    void dropConnection(Connection* connection, const QString& reason);
    void onWatchdogTick();

    QSslServer* m_server = nullptr;
    QTimer* m_watchdog = nullptr;
    CursorMonitor* m_cursorMonitor = nullptr;
    QSet<QSslSocket*> m_cursorSubscribers;
    QString m_token;
    QHash<QSslSocket*, Connection*> m_connections;
};
