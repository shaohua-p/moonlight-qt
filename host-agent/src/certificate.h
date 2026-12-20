#pragma once

#include <QString>

// Generates a 2048-bit RSA self-signed certificate/key pair with OpenSSL when
// both files do not exist yet. The client uses token auth + certificate
// pinning (TOFU): the first connection stores the SHA-256 fingerprint and any
// later fingerprint change is rejected.
bool ensureSelfSignedCertificate(const QString& certPath, const QString& keyPath, QString* error);
