#include "Core/AuditLog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTextStream>

namespace Sn {

AuditLog& AuditLog::instance()
{
    static AuditLog log;
    return log;
}

void AuditLog::setDirectory(const QString& dir)
{
    QMutexLocker locker(&m_mutex);
    m_directory = dir;
}

QString AuditLog::directory() const
{
    QMutexLocker locker(&m_mutex);
    if (!m_directory.isEmpty())
        return m_directory;
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return QDir(base).filePath(QStringLiteral("SudoNative/audit"));
}

QString AuditLog::filePath() const
{
    const QString dir = directory();
    const QString name = QStringLiteral("audit-%1.log")
                             .arg(QDate::currentDate().toString(QStringLiteral("yyyyMMdd")));
    return QDir(dir).filePath(name);
}

QString AuditLog::sanitize(const QString& text)
{
    QString out = text;
    out.replace(QLatin1Char('\r'), QLatin1Char(' '));
    out.replace(QLatin1Char('\n'), QLatin1Char(' '));
    out.replace(QLatin1Char('"'), QLatin1Char('\''));
    if (out.size() > 512)
        out = out.left(512) + QStringLiteral("...");
    return out;
}

void AuditLog::record(const QString& action,
                      quint32 pid,
                      const QString& targetPath,
                      bool success,
                      unsigned long errorCode,
                      const QString& detail)
{
    QMutexLocker locker(&m_mutex);

    QString dir = m_directory;
    if (dir.isEmpty()) {
        const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        dir = QDir(base).filePath(QStringLiteral("SudoNative/audit"));
    }
    QDir().mkpath(dir);
    const QString path = QDir(dir).filePath(
        QStringLiteral("audit-%1.log").arg(QDate::currentDate().toString(QStringLiteral("yyyyMMdd"))));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;

    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);

    // 每次新建审计文件时先落一行版本头：事后能对上"这份日志是哪个构建、哪次会话产出的"
    if (file.size() == 0) {
        stream << QStringLiteral("# SudoNative %1 | opened %2\n")
                      .arg(QStringLiteral(SN_VERSION_STRING),
                           QDateTime::currentDateTime().toString(Qt::ISODate));
    }

    const QString stamp = QDateTime::currentDateTime().toString(Qt::ISODate);
    QString line = QStringLiteral("%1 | %2 | pid=%3 | path=\"%4\" | result=%5 | error=%6")
                       .arg(stamp,
                            sanitize(action),
                            QString::number(pid),
                            sanitize(targetPath),
                            success ? QStringLiteral("OK") : QStringLiteral("FAIL"),
                            QString::number(errorCode));
    if (!detail.isEmpty())
        line += QStringLiteral(" | detail=\"%1\"").arg(sanitize(detail));
    line += QLatin1Char('\n');

    stream << line;
    stream.flush();
}

} // namespace Sn
