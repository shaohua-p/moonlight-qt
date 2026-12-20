#include "agent_config.h"
#include "agent_server.h"
#include "certificate.h"
#include "local_pipe_server.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSslCertificate>
#include <QSslSocket>
#include <QStandardPaths>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("MoonlightPluginProject"));
    QCoreApplication::setApplicationName(QStringLiteral("MoonlightHostAgent"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    // Qt's default TLS backend on Windows is Schannel, which cannot act as a
    // TLS *server*. QSslServer requires a backend with server support such as
    // OpenSSL (qopensslbackend.dll is shipped with the Qt SDK).
    const QStringList tlsBackends = QSslSocket::availableBackends();
    if (tlsBackends.contains(QStringLiteral("openssl"))) {
        QSslSocket::setActiveBackend(QStringLiteral("openssl"));
    }
    else {
        qWarning().noquote() << "OpenSSL TLS backend is not available; QSslServer needs it. Available backends:"
                             << tlsBackends.join(QStringLiteral(", "));
    }
    qInfo().noquote() << "TLS backend:" << QSslSocket::activeBackend();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Moonlight Host Agent (Phase 2 skeleton)\n"
        "TLS + token authenticated control channel for Moonlight plugins."));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption portOption(QStringLiteral("port"), QStringLiteral("TCP port (overrides config)"), QStringLiteral("port"));
    QCommandLineOption bindOption(QStringLiteral("bind"), QStringLiteral("Bind address (overrides config)"), QStringLiteral("address"));
    QCommandLineOption dataDirOption(QStringLiteral("data-dir"), QStringLiteral("Data directory (config, cert, key)"), QStringLiteral("dir"));
    parser.addOption(portOption);
    parser.addOption(bindOption);
    parser.addOption(dataDirOption);
    parser.process(app);

    QString dataDir = parser.value(dataDirOption);
    if (dataDir.isEmpty()) {
        dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    }

    quint16 portOverride = 0;
    if (parser.isSet(portOption)) {
        bool ok = false;
        const uint parsed = parser.value(portOption).toUInt(&ok);
        if (!ok || parsed == 0 || parsed > 65535) {
            qCritical().noquote() << "Invalid --port value";
            return 2;
        }
        portOverride = static_cast<quint16>(parsed);
    }

    AgentConfig config;
    QString error;
    if (!loadOrCreateAgentConfig(dataDir, portOverride, &config, &error)) {
        qCritical().noquote() << "Agent config error:" << error;
        return 2;
    }
    if (parser.isSet(bindOption)) {
        config.bindAddress = parser.value(bindOption);
    }

    if (!ensureSelfSignedCertificate(config.certPath, config.keyPath, &error)) {
        qCritical().noquote() << "Certificate error:" << error;
        return 2;
    }

    AgentServer server;
    if (!server.start(config.bindAddress, config.port, config.certPath, config.keyPath, config.token, &error)) {
        qCritical().noquote() << "Agent server error:" << error;
        return 2;
    }

    const QSslCertificate certificate = QSslCertificate::fromPath(config.certPath).value(0);
    const QString fingerprint = QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex());

    qInfo().noquote() << "Moonlight Host Agent 0.1.0";
    qInfo().noquote() << "Listening on" << config.bindAddress << "port" << server.serverPort() << "(TLS)";
    qInfo().noquote() << "Data directory:" << config.dataDir;
    qInfo().noquote() << "Pairing token:" << config.token;
    qInfo().noquote() << "Certificate SHA-256:" << fingerprint;
    qInfo().noquote() << "Capabilities:" << AgentServer::capabilities().join(QStringLiteral(", "));

    LocalPipeServer localPipe(config.token, &app);
    QString pipeError;
    if (localPipe.start(&pipeError)) {
        qInfo().noquote() << "Local named pipe:" << localPipe.pipeName();
    }
    else {
        qWarning().noquote() << "Local named pipe unavailable:" << pipeError;
    }

    qInfo().noquote() << "Waiting for authenticated clients...";

    return app.exec();
}
