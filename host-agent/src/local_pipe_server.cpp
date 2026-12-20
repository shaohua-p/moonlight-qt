#include "local_pipe_server.h"
#include "agent_config.h"
#include "agent_server.h"
#include "cursor_monitor.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>

namespace {
constexpr int kMaxLineLength = 64 * 1024;
constexpr qint64 kHeartbeatTimeoutMs = 30000;
}

QString LocalPipeServer::defaultPipeName()
{
    // Per-user pipe name; QLocalServer's UserAccessOption restricts access to
    // the creating user on Windows.
    QString user = qEnvironmentVariable("USERNAME", QStringLiteral("user"));
    user.remove(QLatin1Char('\\'));
    user.remove(QLatin1Char('/'));
    return QStringLiteral("MoonlightHostAgent-%1").arg(user);
}

LocalPipeServer::LocalPipeServer(const QString& token, QObject* parent)
    : QObject(parent), m_token(token)
{
    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, &LocalPipeServer::onWatchdogTick);

    m_cursorMonitor = new CursorMonitor(this);
    connect(m_cursorMonitor, &CursorMonitor::cursorStateChanged, this, [this](const QJsonObject& state) {
        const QSet<QLocalSocket*> subscribers = m_cursorSubscribers;
        for (QLocalSocket* socket : subscribers) {
            LocalConnection* c = m_connections.value(socket);
            if (c != nullptr && c->authenticated) {
                sendMessage(c, QStringLiteral("cursor.state"), state);
            }
        }
    });
}

bool LocalPipeServer::start(QString* error)
{
    m_pipeName = defaultPipeName();
    // Remove a stale pipe from a previous crashed run.
    QLocalServer::removeServer(m_pipeName);
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &LocalPipeServer::onNewConnection);
    if (!m_server->listen(m_pipeName)) {
        if (error) *error = QStringLiteral("named pipe listen failed: %1").arg(m_server->errorString());
        return false;
    }
    m_server->setMaxPendingConnections(16);
    m_watchdog->start();
    qInfo().noquote() << "LocalPipeServer: listening on named pipe" << m_pipeName;
    return true;
}

void LocalPipeServer::onNewConnection()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        auto* connection = new LocalConnection;
        connection->socket = socket;
        connection->lastSeenMs = QDateTime::currentMSecsSinceEpoch();
        m_connections.insert(socket, connection);

        connect(socket, &QLocalSocket::readyRead, this, &LocalPipeServer::onReadyRead);
        connect(socket, &QLocalSocket::disconnected, this, &LocalPipeServer::onDisconnected);
        qInfo().noquote() << "LocalPipeServer: local client connected";

        if (socket->bytesAvailable() > 0) {
            // In case data arrived before the readyRead connection was made.
            QMetaObject::invokeMethod(this, &LocalPipeServer::onReadyRead, Qt::QueuedConnection);
        }
    }
}

void LocalPipeServer::onReadyRead()
{
    auto* socket = qobject_cast<QLocalSocket*>(sender());
    if (socket == nullptr) return;
    LocalConnection* connection = m_connections.value(socket);
    if (connection == nullptr) return;

    connection->buffer.append(socket->readAll());
    connection->lastSeenMs = QDateTime::currentMSecsSinceEpoch();

    while (m_connections.value(socket) == connection) {
        const int newline = connection->buffer.indexOf('\n');
        if (newline < 0) {
            if (connection->buffer.size() > kMaxLineLength) {
                dropConnection(connection, QStringLiteral("line too long"));
            }
            return;
        }
        QByteArray line = connection->buffer.left(newline);
        connection->buffer.remove(0, newline + 1);
        if (line.endsWith('\r')) line.chop(1);
        if (!line.trimmed().isEmpty()) handleLine(connection, line);
    }
}

void LocalPipeServer::onDisconnected()
{
    auto* socket = qobject_cast<QLocalSocket*>(sender());
    if (socket == nullptr) return;
    LocalConnection* connection = m_connections.take(socket);
    if (connection != nullptr) {
        m_cursorSubscribers.remove(socket);
        if (m_cursorSubscribers.isEmpty()) m_cursorMonitor->stop();
        delete connection;
    }
    socket->deleteLater();
}

void LocalPipeServer::dropConnection(LocalConnection* connection, const QString& reason)
{
    if (connection == nullptr || m_connections.value(connection->socket) != connection) return;
    qWarning().noquote() << "LocalPipeServer: dropping client:" << reason;
    m_connections.remove(connection->socket);
    m_cursorSubscribers.remove(connection->socket);
    if (m_cursorSubscribers.isEmpty()) m_cursorMonitor->stop();
    connection->socket->disconnect(this);
    connection->socket->disconnectFromServer();
    connection->socket->deleteLater();
    delete connection;
}

void LocalPipeServer::sendMessage(LocalConnection* connection, const QString& type,
                                  const QJsonObject& payload, const QString& id)
{
    if (connection == nullptr || connection->socket == nullptr) return;
    QJsonObject envelope;
    envelope.insert(QStringLiteral("v"), 1);
    envelope.insert(QStringLiteral("type"), type);
    envelope.insert(QStringLiteral("id"), id.isEmpty()
                                             ? QStringLiteral("local-%1").arg(QDateTime::currentMSecsSinceEpoch())
                                             : id);
    envelope.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    envelope.insert(QStringLiteral("payload"), payload);
    QByteArray bytes = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    bytes.append('\n');
    connection->socket->write(bytes);
}

void LocalPipeServer::handleLine(LocalConnection* connection, const QByteArray& line)
{
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
        dropConnection(connection, QStringLiteral("invalid JSON"));
        return;
    }
    const QJsonObject envelope = doc.object();
    const QString type = envelope.value(QStringLiteral("type")).toString();
    const QString id = envelope.value(QStringLiteral("id")).toString();
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();

    if (type == QLatin1String("auth.hello")) {
        if (!agentTokenMatches(m_token, payload.value(QStringLiteral("token")).toString())) {
            sendMessage(connection, QStringLiteral("auth.error"),
                        QJsonObject{{QStringLiteral("message"), QStringLiteral("invalid token")}}, id);
            dropConnection(connection, QStringLiteral("invalid token"));
            return;
        }
        connection->authenticated = true;
        QJsonObject reply;
        reply.insert(QStringLiteral("ok"), true);
        reply.insert(QStringLiteral("agent"), QStringLiteral("MoonlightHostAgent(local)"));
        reply.insert(QStringLiteral("version"), QStringLiteral("0.1.0"));
        reply.insert(QStringLiteral("capabilities"), QJsonArray::fromStringList(AgentServer::capabilities()));
        sendMessage(connection, QStringLiteral("auth.ok"), reply, id);
        qInfo() << "LocalPipeServer: client authenticated";
        return;
    }

    if (!connection->authenticated) {
        sendMessage(connection, QStringLiteral("error"),
                    QJsonObject{{QStringLiteral("code"), QStringLiteral("auth_required")},
                                {QStringLiteral("message"), QStringLiteral("send auth.hello first")}}, id);
        dropConnection(connection, QStringLiteral("unauthenticated request"));
        return;
    }

    if (type == QLatin1String("session.heartbeat")) {
        sendMessage(connection, QStringLiteral("session.heartbeat.ack"),
                    QJsonObject{{QStringLiteral("time"), QDateTime::currentMSecsSinceEpoch()}}, id);
    }
    else if (type == QLatin1String("system.ping")) {
        QJsonObject pong = payload;
        pong.insert(QStringLiteral("agentTime"), QDateTime::currentMSecsSinceEpoch());
        sendMessage(connection, QStringLiteral("system.pong"), pong, id);
    }
    else if (type == QLatin1String("cursor.subscribe")) {
        const bool enable = payload.value(QStringLiteral("enable")).toBool(true);
        const int rateHz = qBound(1, payload.value(QStringLiteral("rateHz")).toInt(30), 60);
        bool subscribed = false;
        if (enable) {
            m_cursorSubscribers.insert(connection->socket);
            subscribed = true;
        }
        else {
            m_cursorSubscribers.remove(connection->socket);
            if (m_cursorSubscribers.isEmpty()) m_cursorMonitor->stop();
        }
        QJsonObject ack;
        ack.insert(QStringLiteral("subscribed"), subscribed);
        ack.insert(QStringLiteral("rateHz"), subscribed ? rateHz : 0);
        sendMessage(connection, QStringLiteral("cursor.subscribe.ack"), ack, id);
        if (subscribed) m_cursorMonitor->start(rateHz);
    }
    else {
        sendMessage(connection, QStringLiteral("error"),
                    QJsonObject{{QStringLiteral("code"), QStringLiteral("unsupported")},
                                {QStringLiteral("message"), QStringLiteral("unsupported message type: ") + type}}, id);
    }
}

void LocalPipeServer::onWatchdogTick()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QList<LocalConnection*> connections = m_connections.values();
    for (LocalConnection* c : connections) {
        if (c->authenticated && now - c->lastSeenMs > kHeartbeatTimeoutMs) {
            dropConnection(c, QStringLiteral("heartbeat timeout"));
        }
    }
}
