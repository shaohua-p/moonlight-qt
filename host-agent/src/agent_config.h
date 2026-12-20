#pragma once

#include <QString>
#include <QtGlobal>

struct AgentConfig
{
    QString dataDir;
    QString certPath;
    QString keyPath;
    QString token;
    QString bindAddress = QStringLiteral("0.0.0.0");
    quint16 port = 47600;
};

// Loads (or creates on first run) the host agent's persistent config. Generates
// a random 256-bit pairing token if none exists. A non-zero portOverride wins
// over the stored port (useful for tests / command line overrides).
bool loadOrCreateAgentConfig(const QString& dataDir, quint16 portOverride, AgentConfig* out, QString* error);

// Constant-time-ish comparison helper for the pairing token.
bool agentTokenMatches(const QString& expected, const QString& provided);
