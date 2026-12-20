#include "agent_server.h"
#include "agent_config.h"
#include "cursor_monitor.h"

#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSslCertificate>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTimer>

namespace {
constexpr int kMaxLineLength = 64 * 1024;
constexpr qint64 kHeartbeatTimeoutMs = 30000;
}

AgentServer::AgentServer(QObject* parent) : QObject(parent)
{
    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, &AgentServer::onWatchdogTick);

    m_cursorMonitor = new CursorMonitor(this);
    connect(m_cursorMonitor, &CursorMonitor::cursorStateChanged, this, [this](const QJsonObject& state) {
        const QSet<QSslSocket*> subscribers = m_cursorSubscribers;
        for (QSslSocket* socket : subscribers) {
            Connection* c = m_connections.value(socket);
            if (c != nullptr && c->authenticated) {
                sendMessage(c, QStringLiteral("cursor.state"), state);
            }
        }
    });
}

AgentServer::~AgentServer()
{
    for (Connection* c : std::as_const(m_connections)) {
        if (c->socket != nullptr) {
            c->socket->abort();
        }
        delete c;
    }
    m_connections.clear();
}

QStringList AgentServer::capabilities()
{
    return {QStringLiteral("session.heartbeat"), QStringLiteral("cursor.state"),
            QStringLiteral("system.ping")};
}

bool AgentServer::start(const QString& bindAddress, quint16 port, const QString& certPath,
                        const QString& keyPath, const QString& token, QString* error)
{
    QFile certFile(certPath);
    if (!certFile.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open certificate %1").arg(certPath);
        return false;
    }
    QFile keyFile(keyPath);
    if (!keyFile.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open private key %1").arg(keyPath);
        return false;
    }

    const QSslCertificate certificate(certFile.readAll(), QSsl::Pem);
    const QSslKey privateKey(keyFile.readAll(), QSsl::Rsa, QSsl::Pem, QSsl::PrivateKey);
    if (certificate.isNull() || privateKey.isNull()) {
        if (error) *error = QStringLiteral("invalid certificate or private key");
        return false;
    }

    QSslConfiguration config = QSslConfiguration::defaultConfiguration();
    config.setLocalCertificate(certificate);
    config.setPrivateKey(privateKey);
    config.setPeerVerifyMode(QSslSocket::VerifyNone);

    m_server = new QSslServer(this);
    m_server->setSslConfiguration(config);
    m_server->setHandshakeTimeout(10000);
    // QSslServer emits newConnection() as soon as the TCP socket is accepted,
    // before the TLS handshake has produced a pending QSslSocket. The
    // documented signal to use with nextPendingConnection() is
    // pendingConnectionAvailable() (emitted after the handshake succeeds).
    connect(m_server, &QTcpServer::pendingConnectionAvailable, this, &AgentServer::onNewConnection);

    QHostAddress address;
    if (!address.setAddress(bindAddress)) {
        if (error) *error = QStringLiteral("invalid bind address %1").arg(bindAddress);
        return false;
    }
    if (!m_server->listen(address, port)) {
        if (error) *error = QStringLiteral("listen failed: %1").arg(m_server->errorString());
        return false;
    }

    m_token = token;
    m_watchdog->start();
    return true;
}

quint16 AgentServer::serverPort() const
{
    return m_server != nullptr ? m_server->serverPort() : 0;
}

void AgentServer::onNewConnection()
{
    while (QTcpSocket* rawSocket = m_server->nextPendingConnection()) {
        auto* socket = qobject_cast<QSslSocket*>(rawSocket);
        if (socket == nullptr) {
            rawSocket->deleteLater();
            continue;
        }

        auto* connection = new Connection;
        connection->socket = socket;
        connection->peer = QStringLiteral("%1:%2").arg(socket->peerAddress().toString()).arg(socket->peerPort());
        connection->lastSeenMs = QDateTime::currentMSecsSinceEpoch();
        m_connections.insert(socket, connection);

        connect(socket, &QSslSocket::encrypted, this, [this, socket]() {
            Connection* c = m_connections.value(socket);
            if (c != nullptr) {
                c->encrypted = true;
                qInfo().noquote() << "AgentServer: TLS established with" << c->peer
                                  << socket->sessionProtocol() << socket->sessionCipher().name();
            }
        });
        connect(socket, &QSslSocket::readyRead, this, &AgentServer::onReadyRead);
        connect(socket, &QSslSocket::disconnected, this, &AgentServer::onDisconnected);
        connect(socket, &QSslSocket::sslErrors, this, [socket](const QList<QSslError>& errors) {
            for (const QSslError& e : errors) {
                qWarning().noquote() << "AgentServer: TLS error from" << socket->peerAddress().toString()
                                     << e.errorString();
            }
        });

        connection->encrypted = socket->isEncrypted();
        qInfo().noquote() << "AgentServer: client connected" << connection->peer
                          << "encrypted=" << connection->encrypted
                          << "bufferedBytes=" << socket->bytesAvailable();

        // QSslServer only hands over the socket after the TLS handshake. The
        // client may already have sent auth.hello in the same event-loop turn,
        // in which case readyRead has already fired before we connected it.
        if (socket->bytesAvailable() > 0) {
            processSocketData(socket);
        }
    }
}

void AgentServer::onReadyRead()
{
    auto* socket = qobject_cast<QSslSocket*>(sender());
    if (socket == nullptr) return;
    processSocketData(socket);
}

void AgentServer::processSocketData(QSslSocket* socket)
{
    if (socket == nullptr) return;
    Connection* connection = m_connections.value(socket);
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
        if (!line.trimmed().isEmpty()) {
            handleLine(connection, line);
        }
    }
}

void AgentServer::onDisconnected()
{
    auto* socket = qobject_cast<QSslSocket*>(sender());
    if (socket == nullptr) return;
    Connection* connection = m_connections.take(socket);
    if (connection != nullptr) {
        qInfo().noquote() << "AgentServer: client disconnected" << connection->peer;
        m_cursorSubscribers.remove(socket);
        if (m_cursorSubscribers.isEmpty()) m_cursorMonitor->stop();
        delete connection;
    }
    socket->deleteLater();
}

void AgentServer::dropConnection(Connection* connection, const QString& reason)
{
    if (connection == nullptr || m_connections.value(connection->socket) != connection) {
        return;
    }
    qWarning().noquote() << "AgentServer: dropping" << connection->peer << ":" << reason;
    m_connections.remove(connection->socket);
    m_cursorSubscribers.remove(connection->socket);
    if (m_cursorSubscribers.isEmpty()) m_cursorMonitor->stop();
    connection->socket->disconnect(this);
    // Graceful close so a final auth.error / error reply can still be flushed.
    connection->socket->disconnectFromHost();
    connection->socket->deleteLater();
    delete connection;
}

void AgentServer::sendMessage(Connection* connection, const QString& type,
                              const QJsonObject& payload, const QString& id)
{
    if (connection == nullptr || connection->socket == nullptr) return;
    QJsonObject envelope;
    envelope.insert(QStringLiteral("v"), 1);
    envelope.insert(QStringLiteral("type"), type);
    envelope.insert(QStringLiteral("id"), id.isEmpty() ? QStringLiteral("agent-%1").arg(QDateTime::currentMSecsSinceEpoch()) : id);
    envelope.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    envelope.insert(QStringLiteral("payload"), payload);
    QByteArray bytes = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    bytes.append('\n');
    connection->socket->write(bytes);
}

void AgentServer::handleLine(Connection* connection, const QByteArray& line)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        dropConnection(connection, QStringLiteral("invalid JSON: %1").arg(parseError.errorString()));
        return;
    }
    const QJsonObject envelope = doc.object();
    const QString type = envelope.value(QStringLiteral("type")).toString();
    const QString id = envelope.value(QStringLiteral("id")).toString();
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();

    if (type == QLatin1String("auth.hello")) {
        const QString provided = payload.value(QStringLiteral("token")).toString();
        if (!agentTokenMatches(m_token, provided)) {
            qWarning().noquote() << "AgentServer: authentication failed for" << connection->peer;
            sendMessage(connection, QStringLiteral("auth.error"),
                        QJsonObject{{QStringLiteral("message"), QStringLiteral("invalid token")}}, id);
            dropConnection(connection, QStringLiteral("invalid token"));
            return;
        }
        connection->authenticated = true;
        QJsonObject reply;
        reply.insert(QStringLiteral("ok"), true);
        reply.insert(QStringLiteral("agent"), QStringLiteral("MoonlightHostAgent"));
        reply.insert(QStringLiteral("version"), QStringLiteral("0.1.0"));
        reply.insert(QStringLiteral("capabilities"), QJsonArray::fromStringList(capabilities()));
        sendMessage(connection, QStringLiteral("auth.ok"), reply, id);
        qInfo().noquote() << "AgentServer: client authenticated" << connection->peer;
        emit clientAuthenticated(connection->peer);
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
        // Start after the ack: start() samples immediately and emits the first
        // cursor.state, so the client sees ack then state.
        if (subscribed) {
            m_cursorMonitor->start(rateHz);
        }
    }
    else {
        sendMessage(connection, QStringLiteral("error"),
                    QJsonObject{{QStringLiteral("code"), QStringLiteral("unsupported")},
                                {QStringLiteral("message"), QStringLiteral("unsupported message type: ") + type}}, id);
    }
}

void AgentServer::onWatchdogTick()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QList<Connection*> connections = m_connections.values();
    for (Connection* c : connections) {
        if (c->authenticated && now - c->lastSeenMs > kHeartbeatTimeoutMs) {
            dropConnection(c, QStringLiteral("heartbeat timeout"));
        }
    }
}
