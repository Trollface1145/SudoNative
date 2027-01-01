#include "Core/SignatureCheck.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>

#include <vector>

#include <windows.h>
#include <bcrypt.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include "Core/Types.h"

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace Sn {

namespace {

QString certificateName(HCERTSTORE store, const std::vector<BYTE>& blob)
{
    CRYPT_DATA_BLOB data = {};
    data.cbData = static_cast<DWORD>(blob.size());
    data.pbData = const_cast<BYTE*>(blob.data());

    HCRYPTMSG message = CryptMsgOpenToDecode(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, 0,
                                             static_cast<HCRYPTPROV_LEGACY>(0), nullptr, nullptr);
    if (!message)
        return QString();

    QString result;
    if (CryptMsgUpdate(message, data.pbData, data.cbData, TRUE)
        && CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, nullptr)) {
        DWORD size = 0;
        CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &size);
        if (size > 0) {
            std::vector<BYTE> info(size);
            if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, info.data(), &size)) {
                CERT_INFO* certInfo = reinterpret_cast<CERT_INFO*>(info.data());
                PCCERT_CONTEXT certificate = CertFindCertificateInStore(
                    store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT, certInfo, nullptr);
                if (certificate) {
                    wchar_t name[512] = {};
                    CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 512);
                    result = QString::fromWCharArray(name);
                    CertFreeCertificateContext(certificate);
                }
            }
        }
    }
    CryptMsgClose(message);
    return result;
}

QString hashToHex(const QByteArray& bytes)
{
    QString text;
    for (char byte : bytes)
        text += QStringLiteral("%1").arg(static_cast<unsigned char>(byte), 2, 16, QLatin1Char('0'));
    return text.toUpper();
}

QString fileTimeToText(const FILETIME& time)
{
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    if (value.QuadPart == 0)
        return QString();
    // FILETIME 是 1601 起的 100ns 计数，转成 1970 起的毫秒后交给 QDateTime
    const qint64 msecs = static_cast<qint64>(value.QuadPart / 10000ULL) - 11644473600000LL;
    return QDateTime::fromMSecsSinceEpoch(msecs).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString describeDigestAlgorithm(const QString& oid)
{
    if (oid == QStringLiteral("1.3.14.3.2.26"))
        return QStringLiteral("SHA-1");
    if (oid == QStringLiteral("2.16.840.1.101.3.4.2.1"))
        return QStringLiteral("SHA-256");
    if (oid == QStringLiteral("2.16.840.1.101.3.4.2.2"))
        return QStringLiteral("SHA-384");
    if (oid == QStringLiteral("2.16.840.1.101.3.4.2.3"))
        return QStringLiteral("SHA-512");
    if (oid == QStringLiteral("1.2.840.113549.2.5"))
        return QStringLiteral("MD5");
    return oid;
}

QString pszToString(const CERT_CONTEXT* certificate, DWORD type)
{
    if (!certificate)
        return QString();
    const DWORD length = CertGetNameStringW(certificate, type, 0, nullptr, nullptr, 0);
    if (length <= 1)
        return QString();
    std::vector<wchar_t> buffer(length);
    CertGetNameStringW(certificate, type, 0, nullptr, buffer.data(), length);
    return QString::fromWCharArray(buffer.data());
}

// 从文件的 PKCS7 里取出签名者证书，填满 SignatureResult 的证书字段
void fillCertificateDetails(const QString& path, SignatureResult* result)
{
    const std::wstring widePath = path.toStdWString();

    HCERTSTORE store = nullptr;
    HCRYPTMSG message = nullptr;
    DWORD encoding = 0;
    DWORD contentType = 0;
    DWORD formatType = 0;

    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, widePath.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0, &encoding, &contentType, &formatType, &store, &message,
                          nullptr)) {
        return;
    }

    PCCERT_CONTEXT certificate = nullptr;
    DWORD signerSize = 0;
    if (message && CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &signerSize) && signerSize > 0) {
        std::vector<BYTE> info(signerSize);
        if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, info.data(), &signerSize)) {
            auto* certInfo = reinterpret_cast<CERT_INFO*>(info.data());
            certificate = CertFindCertificateInStore(store, encoding | PKCS_7_ASN_ENCODING, 0,
                                                     CERT_FIND_SUBJECT_CERT, certInfo, nullptr);
        }
    }

    if (!certificate) {
        if (message)
            CryptMsgClose(message);
        if (store)
            CertCloseStore(store, 0);
        return;
    }

    if (result->signer.isEmpty())
        result->signer = pszToString(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE);
    result->issuer = pszToString(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE | CERT_NAME_ISSUER_FLAG);
    if (result->issuer.isEmpty())
        result->issuer = pszToString(certificate, CERT_NAME_FRIENDLY_DISPLAY_TYPE | CERT_NAME_ISSUER_FLAG);
    result->notBefore = fileTimeToText(certificate->pCertInfo->NotBefore);
    result->notAfter = fileTimeToText(certificate->pCertInfo->NotAfter);

    QString serial;
    for (DWORD i = 0; i < certificate->pCertInfo->SerialNumber.cbData; ++i) {
        serial += QStringLiteral("%1").arg(certificate->pCertInfo->SerialNumber.pbData[i], 2, 16,
                                           QLatin1Char('0'));
    }
    result->serial = serial.toUpper();

    QByteArray thumb(20, 0);
    DWORD thumbSize = static_cast<DWORD>(thumb.size());
    if (CertGetCertificateContextProperty(certificate, CERT_SHA1_HASH_PROP_ID,
                                          thumb.data(), &thumbSize))
        result->thumbprint = hashToHex(thumb.left(static_cast<int>(thumbSize)));

    // 摘要算法 OID 在 CMSG_SIGNER_INFO 里
    DWORD signerInfoSize = 0;
    if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signerInfoSize) && signerInfoSize > 0) {
        std::vector<BYTE> buffer(signerInfoSize);
        if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, buffer.data(), &signerInfoSize)) {
            auto* signerInfo = reinterpret_cast<CMSG_SIGNER_INFO*>(buffer.data());
            const char* oid = signerInfo->HashAlgorithm.pszObjId;
            result->signatureAlgorithm = describeDigestAlgorithm(QString::fromLatin1(oid ? oid : ""));
        }
    }

    CertFreeCertificateContext(certificate);
    if (message)
        CryptMsgClose(message);
    if (store)
        CertCloseStore(store, 0);
}

QString signatureSigner(const QString& path)
{
    const std::wstring widePath = path.toStdWString();

    HCERTSTORE store = nullptr;
    HCRYPTMSG message = nullptr;
    DWORD encoding = 0;
    DWORD contentType = 0;
    DWORD formatType = 0;

    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, widePath.c_str(), CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0, &encoding, &contentType, &formatType, &store, &message,
                          nullptr)) {
        return QString();
    }

    DWORD size = 0;
    QString signer;
    if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &size) && size > 0) {
        std::vector<BYTE> buffer(size);
        if (CryptMsgGetParam(message, CMSG_SIGNER_INFO_PARAM, 0, buffer.data(), &size)) {
            CMSG_SIGNER_INFO* info = reinterpret_cast<CMSG_SIGNER_INFO*>(buffer.data());
            CERT_INFO certInfo = {};
            certInfo.Issuer = info->Issuer;
            certInfo.SerialNumber = info->SerialNumber;

            PCCERT_CONTEXT certificate = CertFindCertificateInStore(store, encoding | PKCS_7_ASN_ENCODING, 0,
                                                                    CERT_FIND_SUBJECT_CERT, &certInfo, nullptr);
            if (certificate) {
                wchar_t name[512] = {};
                CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 512);
                signer = QString::fromWCharArray(name);
                CertFreeCertificateContext(certificate);
            }
        }
    }

    if (signer.isEmpty() && store && message) {
        // 回退：从 CMSG 里读第一条签名者证书
        DWORD signerSize = 0;
        if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, nullptr, &signerSize) && signerSize > 0) {
            std::vector<BYTE> info(signerSize);
            if (CryptMsgGetParam(message, CMSG_SIGNER_CERT_INFO_PARAM, 0, info.data(), &signerSize)) {
                CERT_INFO* certInfo = reinterpret_cast<CERT_INFO*>(info.data());
                PCCERT_CONTEXT certificate = CertFindCertificateInStore(store, encoding | PKCS_7_ASN_ENCODING, 0,
                                                                        CERT_FIND_SUBJECT_CERT, certInfo, nullptr);
                if (certificate) {
                    wchar_t name[512] = {};
                    CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 512);
                    signer = QString::fromWCharArray(name);
                    CertFreeCertificateContext(certificate);
                }
            }
        }
    }

    if (message)
        CryptMsgClose(message);
    if (store)
        CertCloseStore(store, 0);
    return signer;
}

QString hashWithAlgorithm(const QString& path, LPCWSTR algorithm, QString* error)
{
    BCRYPT_ALG_HANDLE algorithmHandle = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithmHandle, algorithm, nullptr, 0) != 0) {
        if (error)
            *error = QStringLiteral("打开哈希算法失败");
        return QString();
    }

    DWORD objectSize = 0;
    DWORD hashSize = 0;
    DWORD result = 0;
    BCryptGetProperty(algorithmHandle, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize),
                      &result, 0);
    BCryptGetProperty(algorithmHandle, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashSize), sizeof(hashSize), &result,
                      0);

    std::vector<BYTE> object(objectSize);
    std::vector<BYTE> hash(hashSize);

    BCRYPT_HASH_HANDLE hashHandle = nullptr;
    if (BCryptCreateHash(algorithmHandle, &hashHandle, object.data(), objectSize, nullptr, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithmHandle, 0);
        if (error)
            *error = QStringLiteral("创建哈希对象失败");
        return QString();
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        BCryptDestroyHash(hashHandle);
        BCryptCloseAlgorithmProvider(algorithmHandle, 0);
        if (error)
            *error = QStringLiteral("无法打开文件：%1").arg(file.errorString());
        return QString();
    }

    while (!file.atEnd()) {
        const QByteArray chunk = file.read(1 << 20);
        if (chunk.isEmpty())
            break;
        if (BCryptHashData(hashHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(chunk.constData())),
                           static_cast<ULONG>(chunk.size()), 0)
            != 0) {
            file.close();
            BCryptDestroyHash(hashHandle);
            BCryptCloseAlgorithmProvider(algorithmHandle, 0);
            if (error)
                *error = QStringLiteral("计算哈希失败");
            return QString();
        }
    }
    file.close();

    if (BCryptFinishHash(hashHandle, hash.data(), hashSize, 0) != 0) {
        BCryptDestroyHash(hashHandle);
        BCryptCloseAlgorithmProvider(algorithmHandle, 0);
        if (error)
            *error = QStringLiteral("读取哈希结果失败");
        return QString();
    }

    BCryptDestroyHash(hashHandle);
    BCryptCloseAlgorithmProvider(algorithmHandle, 0);

    QString text;
    for (BYTE byte : hash)
        text += QStringLiteral("%1").arg(byte, 2, 16, QLatin1Char('0'));
    return text.toUpper();
}

} // namespace

SignatureResult verifyFileSignature(const QString& path)
{
    SignatureResult result;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        result.detail = QStringLiteral("文件不存在");
        return result;
    }

    const std::wstring widePath = info.absoluteFilePath().toStdWString();

    WINTRUST_FILE_INFO fileInfo = {};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = widePath.c_str();

    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA data = {};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.pFile = &fileInfo;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;

    const LONG status = WinVerifyTrust(static_cast<HWND>(nullptr), &policy, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(nullptr), &policy, &data);

    result.checked = true;
    result.status = status;
    result.hasSignature = status != TRUST_E_NOSIGNATURE && status != TRUST_E_SUBJECT_FORM_UNKNOWN
                          && status != TRUST_E_PROVIDER_UNKNOWN;

    switch (status) {
    case ERROR_SUCCESS:
        result.valid = true;
        result.detail = QStringLiteral("签名有效且证书链可信");
        break;
    case TRUST_E_NOSIGNATURE:
        result.detail = QStringLiteral("没有数字签名");
        break;
    case TRUST_E_EXPLICIT_DISTRUST:
        result.detail = QStringLiteral("签名被显式不信任");
        break;
    case TRUST_E_SUBJECT_NOT_TRUSTED:
        result.detail = QStringLiteral("签名者不被信任（自签名 / 测试证书常见）");
        break;
    case CRYPT_E_SECURITY_SETTINGS:
        result.detail = QStringLiteral("策略禁止校验该文件");
        break;
    case CERT_E_UNTRUSTEDROOT:
        result.detail = QStringLiteral("证书根不受信任（常见于测试签名证书）");
        break;
    case CERT_E_CHAINING:
        result.detail = QStringLiteral("证书链不完整（离线机器常见）");
        break;
    case TRUST_E_BAD_DIGEST:
        result.detail = QStringLiteral("文件被修改，摘要不匹配");
        break;
    default:
        result.detail = status == static_cast<LONG>(0x800B0109)
                            ? QStringLiteral("证书根不受信任")
                            : QStringLiteral("校验失败（0x%1）").arg(static_cast<quint32>(status), 8, 16,
                                                                   QLatin1Char('0'));
        break;
    }

    if (result.hasSignature) {
        result.signer = signatureSigner(info.absoluteFilePath());
        fillCertificateDetails(info.absoluteFilePath(), &result);
    }

    return result;
}

FileHashResult hashFile(const QString& path)
{
    FileHashResult result;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        result.error = QStringLiteral("文件不存在");
        return result;
    }
    result.sizeBytes = static_cast<quint64>(info.size());

    QString error;
    result.sha256 = hashWithAlgorithm(info.absoluteFilePath(), BCRYPT_SHA256_ALGORITHM, &error);
    if (result.sha256.isEmpty()) {
        result.error = error;
        return result;
    }
    result.md5 = hashWithAlgorithm(info.absoluteFilePath(), BCRYPT_MD5_ALGORITHM, nullptr);
    result.ok = true;
    return result;
}

} // namespace Sn
