// Moonlight Plugin Host - Client side Host Agent bridge (Phase 2).
//
// Transport: TLS via QSslSocket with TOFU certificate pinning (SHA-256 of the
// self-signed agent certificate is remembered per host:port in QSettings).
// Session: auth.hello(token) -> auth.ok(capabilities), automatic 5s
// heartbeats, line-delimited JSON envelopes. Events are forwarded to Lua as
// host_connected / host_disconnected / host_cursor_state / host_message.

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSslError>
#include <QString>
#include <QStringList>

class QSslSocket;
class QTimer;

class HostBridge : public QObject
{
    Q_OBJECT

public:
    static HostBridge& instance();

    bool isConnected() const { return m_connected; }
    QStringList capabilities() const { return m_capabilities; }
    QString lastError() const { return m_lastError; }
    QJsonObject lastCursorState() const { return m_lastCursorState; }

    // Asynchronous connect attempt. The result arrives via stateChanged().
    bool connectToAgent(const QString& host, quint16 port, const QString& token, QString* error = nullptr);
    void disconnectFromAgent();

    // Send an arbitrary request envelope; returns false if not connected.
    bool sendRequest(const QString& type, const QJsonObject& payload, QString* outId = nullptr);

    QString pinKeyFor(const QString& host, quint16 port) const;

signals:
    void stateChanged(bool connected);
    void cursorStateReceived(const QJsonObject& state);
    void messageReceived(const QString& type, const QString& id, const QJsonObject& payload);

private slots:
    void onConnected();
    void onEncrypted();
    void onReadyRead();
    void onDisconnected();
    void onSslErrors(const QList<QSslError>& errors);
    void onHeartbeat();

private:
    HostBridge() = default;
    ~HostBridge() override = default;
    HostBridge(const HostBridge&) = delete;
    HostBridge& operator=(const HostBridge&) = delete;

    void setConnected(bool connected);
    void processLine(const QByteArray& line);
    void sendEnvelope(const QString& type, const QJsonObject& payload, const QString& id);
    QString nextId(const QString& prefix);

    QSslSocket* m_socket = nullptr;
    QTimer* m_heartbeat = nullptr;
    QByteArray m_buffer;
    QString m_host;
    quint16 m_port = 0;
    QString m_token;
    QString m_lastError;
    QStringList m_capabilities;
    QJsonObject m_lastCursorState;
    bool m_connected = false;
    bool m_encrypted = false;
    qint64 m_lastMessageMs = 0;
    quint64 m_idCounter = 0;
    int m_heartbeatSeq = 0;
};
