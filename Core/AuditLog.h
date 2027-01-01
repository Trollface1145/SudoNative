#pragma once

#include <QString>
#include <QMutex>

namespace Sn {

// 审计日志：危险操作（结束进程、提权）必须记录。
// 记录内容：时间、操作、PID/路径、结果、错误码。绝不记录密码/令牌。
class AuditLog
{
public:
    static AuditLog& instance();

    // 默认目录：%LOCALAPPDATA%\SudoNative\audit
    void setDirectory(const QString& dir);
    QString directory() const;
    QString filePath() const;

    void record(const QString& action,
                quint32 pid,
                const QString& targetPath,
                bool success,
                unsigned long errorCode,
                const QString& detail = QString());

private:
    AuditLog() = default;
    static QString sanitize(const QString& text);

    mutable QMutex m_mutex;
    QString m_directory;
};

} // namespace Sn
