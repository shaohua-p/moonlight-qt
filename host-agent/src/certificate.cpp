#include "certificate.h"

#include <QByteArray>
#include <QFileInfo>
#include <QSaveFile>

#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

namespace {

QString opensslErrorString(const char* where)
{
    const unsigned long code = ERR_get_error();
    if (code == 0) {
        return QStringLiteral("%1 failed").arg(QString::fromLatin1(where));
    }
    char buffer[256];
    ERR_error_string_n(code, buffer, sizeof(buffer));
    return QStringLiteral("%1 failed: %2").arg(QString::fromLatin1(where), QString::fromLatin1(buffer));
}

bool writeBytes(const QString& path, const QByteArray& data, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, file.errorString());
        return false;
    }
    file.write(data);
    if (!file.commit()) {
        if (error) *error = QStringLiteral("cannot commit %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

} // namespace

bool ensureSelfSignedCertificate(const QString& certPath, const QString& keyPath, QString* error)
{
    if (QFileInfo::exists(certPath) && QFileInfo::exists(keyPath)) {
        return true;
    }

    EVP_PKEY* pkey = EVP_RSA_gen(2048);
    if (pkey == nullptr) {
        if (error) *error = opensslErrorString("EVP_RSA_gen");
        return false;
    }

    X509* x509 = X509_new();
    if (x509 == nullptr) {
        EVP_PKEY_free(pkey);
        if (error) *error = opensslErrorString("X509_new");
        return false;
    }

    bool ok = false;
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);

    do {
        if (X509_set_version(x509, 2) != 1) {
            if (error) *error = opensslErrorString("X509_set_version");
            break;
        }

        unsigned char serialBytes[16];
        if (RAND_bytes(serialBytes, sizeof(serialBytes)) != 1) {
            if (error) *error = opensslErrorString("RAND_bytes");
            break;
        }
        serialBytes[0] &= 0x7F;
        BIGNUM* serialBn = BN_bin2bn(serialBytes, sizeof(serialBytes), nullptr);
        if (serialBn == nullptr || BN_to_ASN1_INTEGER(serialBn, X509_get_serialNumber(x509)) == nullptr) {
            BN_free(serialBn);
            if (error) *error = opensslErrorString("serial number");
            break;
        }
        BN_free(serialBn);

        X509_gmtime_adj(X509_getm_notBefore(x509), 0);
        X509_gmtime_adj(X509_getm_notAfter(x509), 60L * 60 * 24 * 365 * 5);

        if (X509_set_pubkey(x509, pkey) != 1) {
            if (error) *error = opensslErrorString("X509_set_pubkey");
            break;
        }

        X509_NAME* name = X509_get_subject_name(x509);
        if (X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC,
                                       reinterpret_cast<const unsigned char*>("Moonlight"), -1, -1, 0) != 1 ||
            X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                       reinterpret_cast<const unsigned char*>("Moonlight Host Agent"), -1, -1, 0) != 1) {
            if (error) *error = opensslErrorString("X509_NAME_add_entry_by_txt");
            break;
        }
        if (X509_set_issuer_name(x509, name) != 1) {
            if (error) *error = opensslErrorString("X509_set_issuer_name");
            break;
        }

        X509V3_set_ctx(&ctx, x509, x509, nullptr, nullptr, 0);
        auto addExtension = [&x509, &ctx](int nid, const char* value) -> bool {
            X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
            if (ext == nullptr) return false;
            const bool added = X509_add_ext(x509, ext, -1) == 1;
            X509_EXTENSION_free(ext);
            return added;
        };
        if (!addExtension(NID_basic_constraints, "critical,CA:FALSE") ||
            !addExtension(NID_key_usage, "critical,digitalSignature,keyEncipherment") ||
            !addExtension(NID_ext_key_usage, "serverAuth") ||
            !addExtension(NID_subject_alt_name, "DNS:localhost,IP:127.0.0.1")) {
            if (error) *error = opensslErrorString("X509V3 extensions");
            break;
        }

        if (X509_sign(x509, pkey, EVP_sha256()) <= 0) {
            if (error) *error = opensslErrorString("X509_sign");
            break;
        }

        BIO* certBio = BIO_new(BIO_s_mem());
        BIO* keyBio = BIO_new(BIO_s_mem());
        if (certBio == nullptr || keyBio == nullptr ||
            PEM_write_bio_X509(certBio, x509) != 1 ||
            PEM_write_bio_PrivateKey(keyBio, pkey, nullptr, nullptr, 0, nullptr, nullptr) != 1) {
            BIO_free(certBio);
            BIO_free(keyBio);
            if (error) *error = opensslErrorString("PEM write");
            break;
        }

        char* certData = nullptr;
        const long certLen = BIO_get_mem_data(certBio, &certData);
        char* keyData = nullptr;
        const long keyLen = BIO_get_mem_data(keyBio, &keyData);
        const QByteArray certPem(certData, static_cast<int>(certLen));
        const QByteArray keyPem(keyData, static_cast<int>(keyLen));
        BIO_free(certBio);
        BIO_free(keyBio);

        if (!writeBytes(certPath, certPem, error) || !writeBytes(keyPath, keyPem, error)) {
            break;
        }
        ok = true;
    } while (false);

    X509_free(x509);
    EVP_PKEY_free(pkey);
    return ok;
}
