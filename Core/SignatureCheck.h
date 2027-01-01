#pragma once

#include <QString>

namespace Sn {

struct SignatureResult {
    bool checked = false;       // 是否成功完成校验流程
    bool hasSignature = false;  // 文件里是否有 Authenticode 签名
    bool valid = false;         // 签名链是否可信
    QString signer;             // 签名者（证书 Subject 的 CN）
    QString issuer;             // 签发者
    QString serial;             // 证书序列号
    QString thumbprint;         // 证书 SHA-1 指纹
    QString notBefore;          // 证书生效时间
    QString notAfter;           // 证书失效时间
    QString signatureAlgorithm; // 摘要/签名算法（取签名者摘要算法 OID 的可读名）
    QString detail;             // 结论 / 错误说明
    long status = 0;            // WinVerifyTrust 原始返回码
};

SignatureResult verifyFileSignature(const QString& path);

struct FileHashResult {
    bool ok = false;
    QString sha256;
    QString md5;
    quint64 sizeBytes = 0;
    QString error;
};

FileHashResult hashFile(const QString& path);

} // namespace Sn
