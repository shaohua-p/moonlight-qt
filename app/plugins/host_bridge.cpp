#include "host_bridge.h"
#include "plugin_host.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QTimer>

namespace {
constexpr int kHeartbeatIntervalMs = 5000;
constexpr qint64 kIdleTimeoutMs = 20000;
constexpr int kMaxAgentLine = 256 * 1024;
}

HostBridge& HostBridge::instance()
{
    static HostBridge bridge;
    return bridge;
}

QString HostBridge::pinKeyFor(const QString& host, quint16 port) const
{
    return QStringLiteral("plugins/hostAgentPin/%1:%2").arg(host).arg(port);
}

QString HostBridge::nextId(const QString& prefix)
{
    return QStringLiteral("%1-%2").arg(prefix).arg(++m_idCounter);
}

bool HostBridge::connectToAgent(const QString& host, quint16 port, const QString& token, QString* error)
{
    if (host.isEmpty() || port == 0 || token.isEmpty()) {
        if (error) *error = QStringLiteral("host, port and token are required");
        return false;
    }

    disconnectFromAgent();
    m_host = host;
    m_port = port;
    m_token = token;
    m_lastError.clear();
    m_buffer.clear();
    m_encrypted = false;
    m_capabilities.clear();

    m_socket = new QSslSocket(this);
    m_socket->setProxy(QNetworkProxy::NoProxy);
    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    ssl.setPeerVerifyMode(QSslSocket::VerifyPeer);
    m_socket->setSslConfiguration(ssl);

    connect(m_socket, &QSslSocket::connected, this, &HostBridge::onConnected);
    connect(m_socket, &QSslSocket::encrypted, this, &HostBridge::onEncrypted);
    connect(m_socket, &QSslSocket::readyRead, this, &HostBridge::onReadyRead);
    connect(m_socket, &QSslSocket::disconnected, this, &HostBridge::onDisconnected);
    connect(m_socket, &QSslSocket::sslErrors, this, &HostBridge::onSslErrors);
    connect(m_socket, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        m_lastError = m_socket != nullptr ? m_socket->errorString() : QStringLiteral("socket error");
        qWarning().noquote() << "HostBridge: socket error:" << m_lastError;
    });

    if (m_heartbeat == nullptr) {
        m_heartbeat = new QTimer(this);
        m_heartbeat->setInterval(kHeartbeatIntervalMs);
        connect(m_heartbeat, &QTimer::timeout, this, &HostBridge::onHeartbeat);
    }

    qInfo().noquote() << "HostBridge: connecting to" << host << "port" << port;
    m_socket->connectToHostEncrypted(host, port);
    return true;
}

void HostBridge::disconnectFromAgent()
{
    if (m_heartbeat != nullptr) m_heartbeat->stop();
    if (m_socket != nullptr) {
        QSslSocket* socket = m_socket;
        m_socket = nullptr;
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    m_encrypted = false;
    m_buffer.clear();
    if (m_connected) {
        setConnected(false);
    }
}

void HostBridge::onConnected()
{
    qInfo().noquote() << "HostBridge: TCP connected, TLS handshake starting";
}

void HostBridge::onSslErrors(const QList<QSslError>& errors)
{
    // The agent uses a self-signed certificate. Continue the handshake so we
    // can perform explicit TOFU fingerprint pinning in onEncrypted(); a changed
    // pin aborts the connection there.
    for (const QSslError& e : errors) {
        qInfo().noquote() << "HostBridge: TLS validation note:" << e.errorString();
    }
    if (m_socket != nullptr) m_socket->ignoreSslErrors();
}

void HostBridge::onEncrypted()
{
    if (m_socket == nullptr || m_socket != sender()) return;

    const QSslCertificate cert = m_socket->peerCertificate();
    if (cert.isNull()) {
        m_lastError = QStringLiteral("agent presented no certificate");
        m_socket->abort();
        return;
    }
    const QString fingerprint = QString::fromLatin1(cert.digest(QCryptographicHash::Sha256).toHex());

    QSettings settings;
    const QString key = pinKeyFor(m_host, m_port);
    const QString pinned = settings.value(key).toString();
    if (!pinned.isEmpty() && pinned.compare(fingerprint, Qt::CaseInsensitive) != 0) {
        m_lastError = QStringLiteral("agent certificate fingerprint changed; refusing connection (possible MITM)");
        qWarning().noquote() << "HostBridge:" << m_lastError;
        m_socket->abort();
        return;
    }
    if (pinned.isEmpty()) {
        settings.setValue(key, fingerprint);
        qInfo().noquote() << "HostBridge: pinned agent certificate" << fingerprint;
    }

    m_encrypted = true;
    QJsonObject payload;
    payload.insert(QStringLiteral("token"), m_token);
    payload.insert(QStringLiteral("client"), QStringLiteral("Moonlight"));
    sendEnvelope(QStringLiteral("auth.hello"), payload, nextId(QStringLiteral("auth")));
}

void HostBridge::onReadyRead()
{
    if (m_socket == nullptr) return;
    m_buffer.append(m_socket->readAll());
    for (;;) {
        const int newline = m_buffer.indexOf('\n');
        if (newline < 0) {
            if (m_buffer.size() > kMaxAgentLine) {
                m_lastError = QStringLiteral("agent message too large");
                m_socket->abort();
            }
            return;
        }
        QByteArray line = m_buffer.left(newline);
        m_buffer.remove(0, newline + 1);
        if (line.endsWith('\r')) line.chop(1);
        if (!line.trimmed().isEmpty()) processLine(line);
        if (m_socket == nullptr) return;
    }
}

void HostBridge::processLine(const QByteArray& line)
{
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
        qWarning() << "HostBridge: ignoring invalid JSON from agent";
        return;
    }
    const QJsonObject env = doc.object();
    const QString type = env.value(QStringLiteral("type")).toString();
    const QString id = env.value(QStringLiteral("id")).toString();
    const QJsonObject payload = env.value(QStringLiteral("payload")).toObject();
    m_lastMessageMs = QDateTime::currentMSecsSinceEpoch();

    if (type == QLatin1String("auth.ok")) {
        m_capabilities.clear();
        const QJsonArray caps = payload.value(QStringLiteral("capabilities")).toArray();
        for (const QJsonValue& c : caps) {
            if (c.isString()) m_capabilities << c.toString();
        }
        qInfo().noquote() << "HostBridge: authenticated with agent; capabilities:"
                          << m_capabilities.join(QStringLiteral(", "));
        setConnected(true);
        if (m_heartbeat != nullptr) {
            m_heartbeat->start();
            onHeartbeat();
        }
        return;
    }
    if (type == QLatin1String("auth.error") || type == QLatin1String("error")) {
        const QString message = payload.value(QStringLiteral("message")).toString();
        m_lastError = message.isEmpty() ? QStringLiteral("agent error") : message;
        qWarning().noquote() << "HostBridge: agent rejected request:" << m_lastError;
        emit messageReceived(type, id, payload);
        return;
    }
    if (type == QLatin1String("session.heartbeat.ack") || type == QLatin1String("system.pong")) {
        return;
    }
    if (type == QLatin1String("cursor.state")) {
        m_lastCursorState = payload;
        emit cursorStateReceived(payload);
        PluginHost::instance().dispatchEvent(QStringLiteral("host_cursor_state"), payload);
        return;
    }

    emit messageReceived(type, id, payload);
    QJsonObject forwarded = payload;
    forwarded.insert(QStringLiteral("type"), type);
    forwarded.insert(QStringLiteral("id"), id);
    PluginHost::instance().dispatchEvent(QStringLiteral("host_message"), forwarded);
}

void HostBridge::onDisconnected()
{
    if (m_heartbeat != nullptr) m_heartbeat->stop();
    m_encrypted = false;
    m_buffer.clear();
    if (m_socket != nullptr) {
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    if (m_connected) {
        setConnected(false);
    }
    qInfo() << "HostBridge: disconnected from agent";
}

void HostBridge::setConnected(bool connected)
{
    if (m_connected == connected) return;
    m_connected = connected;
    emit stateChanged(connected);

    QJsonObject payload;
    payload.insert(QStringLiteral("capabilities"), QJsonArray::fromStringList(m_capabilities));
    payload.insert(QStringLiteral("host"), m_host);
    payload.insert(QStringLiteral("port"), m_port);
    PluginHost::instance().dispatchEvent(connected ? QStringLiteral("host_connected")
                                                   : QStringLiteral("host_disconnected"),
                                         payload);
}

void HostBridge::sendEnvelope(const QString& type, const QJsonObject& payload, const QString& id)
{
    if (m_socket == nullptr) return;
    QJsonObject env;
    env.insert(QStringLiteral("v"), 1);
    env.insert(QStringLiteral("type"), type);
    env.insert(QStringLiteral("id"), id);
    env.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    env.insert(QStringLiteral("payload"), payload);
    QByteArray bytes = QJsonDocument(env).toJson(QJsonDocument::Compact);
    bytes.append('\n');
    m_socket->write(bytes);
}

bool HostBridge::sendRequest(const QString& type, const QJsonObject& payload, QString* outId)
{
    if (!m_connected || !m_encrypted || m_socket == nullptr) {
        m_lastError = QStringLiteral("not connected to Host Agent");
        return false;
    }
    const QString id = nextId(QStringLiteral("req"));
    sendEnvelope(type, payload, id);
    if (outId) *outId = id;
    return true;
}

void HostBridge::onHeartbeat()
{
    if (!m_connected) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_lastMessageMs != 0 && now - m_lastMessageMs > kIdleTimeoutMs) {
        m_lastError = QStringLiteral("agent heartbeat timeout");
        qWarning() << "HostBridge:" << m_lastError;
        if (m_socket != nullptr) m_socket->abort();
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("seq"), ++m_heartbeatSeq);
    sendRequest(QStringLiteral("session.heartbeat"), payload);
}
