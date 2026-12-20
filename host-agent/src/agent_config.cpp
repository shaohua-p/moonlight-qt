#include "agent_config.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSaveFile>

namespace {

QString generateToken()
{
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator* rng = QRandomGenerator::system();
    for (int i = 0; i < bytes.size(); i += 4) {
        quint32 value = rng->generate();
        for (int j = 0; j < 4 && i + j < bytes.size(); ++j) {
            bytes[i + j] = static_cast<char>((value >> (j * 8)) & 0xFF);
        }
    }
    return QString::fromLatin1(bytes.toHex());
}

} // namespace

bool loadOrCreateAgentConfig(const QString& dataDir, quint16 portOverride, AgentConfig* out, QString* error)
{
    QDir dir(dataDir);
    if (!dir.exists() && !QDir().mkpath(dataDir)) {
        if (error) *error = QStringLiteral("cannot create data directory %1").arg(dataDir);
        return false;
    }

    AgentConfig config;
    config.dataDir = dir.absolutePath();
    config.certPath = dir.absoluteFilePath(QStringLiteral("cert.pem"));
    config.keyPath = dir.absoluteFilePath(QStringLiteral("key.pem"));

    const QString configPath = dir.absoluteFilePath(QStringLiteral("config.json"));
    QFile file(configPath);
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        const QJsonObject obj = doc.object();
        config.token = obj.value(QStringLiteral("token")).toString();
        const quint16 storedPort = static_cast<quint16>(obj.value(QStringLiteral("port")).toInt(47600));
        config.port = storedPort != 0 ? storedPort : 47600;
        config.bindAddress = obj.value(QStringLiteral("bind")).toString(QStringLiteral("0.0.0.0"));
    }

    bool dirty = false;
    if (config.token.size() < 32) {
        config.token = generateToken();
        dirty = true;
    }
    if (portOverride != 0) {
        config.port = portOverride;
    }

    if (dirty || !file.exists()) {
        QJsonObject obj;
        obj.insert(QStringLiteral("token"), config.token);
        obj.insert(QStringLiteral("port"), config.port);
        obj.insert(QStringLiteral("bind"), config.bindAddress);
        QSaveFile outFile(configPath);
        if (!outFile.open(QIODevice::WriteOnly)) {
            if (error) *error = QStringLiteral("cannot write %1").arg(configPath);
            return false;
        }
        outFile.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
        if (!outFile.commit()) {
            if (error) *error = QStringLiteral("cannot commit %1").arg(configPath);
            return false;
        }
    }

    if (out) *out = config;
    return true;
}

bool agentTokenMatches(const QString& expected, const QString& provided)
{
    const QByteArray a = expected.toUtf8();
    const QByteArray b = provided.toUtf8();
    if (a.isEmpty() || a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}
