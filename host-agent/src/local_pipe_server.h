#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>

class QLocalServer;
class QLocalSocket;
class QTimer;
class CursorMonitor;

// Same JSON-line protocol as the TLS AgentServer, exposed over a Windows named
// pipe for same-machine clients (no certificate needed, token still required).
class LocalPipeServer : public QObject
{
    Q_OBJECT

public:
    explicit LocalPipeServer(const QString& token, QObject* parent = nullptr);

    bool start(QString* error);
    QString pipeName() const { return m_pipeName; }

    static QString defaultPipeName();

private:
    struct LocalConnection {
        QLocalSocket* socket = nullptr;
        QByteArray buffer;
        bool authenticated = false;
        qint64 lastSeenMs = 0;
    };

    void onNewConnection();
    void onReadyRead();
    void onDisconnected();
    void handleLine(LocalConnection* connection, const QByteArray& line);
    void sendMessage(LocalConnection* connection, const QString& type,
                     const QJsonObject& payload, const QString& id = QString());
    void dropConnection(LocalConnection* connection, const QString& reason);
    void onWatchdogTick();

    QLocalServer* m_server = nullptr;
    QTimer* m_watchdog = nullptr;
    CursorMonitor* m_cursorMonitor = nullptr;
    QSet<QLocalSocket*> m_cursorSubscribers;
    QHash<QLocalSocket*, LocalConnection*> m_connections;
    QString m_token;
    QString m_pipeName;
};
