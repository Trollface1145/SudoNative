#include "Core/Types.h"

#include <QDateTime>
#include <QStringList>
#include <QTimeZone>

#include <windows.h>

namespace Sn {

QString integrityLevelText(IntegrityLevel level)
{
    switch (level) {
    case IntegrityLevel::Untrusted:    return QStringLiteral("不受信任");
    case IntegrityLevel::Low:          return QStringLiteral("低");
    case IntegrityLevel::Medium:       return QStringLiteral("中");
    case IntegrityLevel::MediumPlus:   return QStringLiteral("中+");
    case IntegrityLevel::High:         return QStringLiteral("高");
    case IntegrityLevel::System:       return QStringLiteral("系统");
    case IntegrityLevel::Protected:    return QStringLiteral("保护");
    case IntegrityLevel::Unknown:
    default:                            return QStringLiteral("—");
    }
}

QString processCategoryText(ProcessCategory category)
{
    switch (category) {
    case ProcessCategory::System:     return QStringLiteral("系统进程");
    case ProcessCategory::Active:     return QStringLiteral("活跃进程（前台）");
    case ProcessCategory::Background: return QStringLiteral("后台进程");
    case ProcessCategory::Suspended:  return QStringLiteral("挂起进程");
    case ProcessCategory::Running:    return QStringLiteral("运行进程");
    }
    return QStringLiteral("运行进程");
}

ProcessCategory classifyProcess(const ProcessSample& sample)
{
    static const QStringList kSystemNames = {
        QStringLiteral("System"), QStringLiteral("Idle"), QStringLiteral("Registry"),
        QStringLiteral("Memory Compression"), QStringLiteral("Secure System"), QStringLiteral("smss.exe"),
        QStringLiteral("csrss.exe"), QStringLiteral("wininit.exe"), QStringLiteral("winlogon.exe"),
        QStringLiteral("services.exe"), QStringLiteral("lsass.exe"), QStringLiteral("lsm.exe"),
        QStringLiteral("svchost.exe"), QStringLiteral("fontdrvhost.exe"), QStringLiteral("dwm.exe"),
        QStringLiteral("WUDFHost.exe"), QStringLiteral("sihost.exe"),
    };

    // 内核/system 会话里的进程优先算系统进程：PID 0/4、会话 0 且受保护、常见系统镜像名
    if (sample.pid <= 4)
        return ProcessCategory::System;
    if (kSystemNames.contains(sample.name, Qt::CaseInsensitive))
        return ProcessCategory::System;
    if (sample.sessionKnown && sample.sessionId == 0 && sample.isProtected)
        return ProcessCategory::System;

    if (sample.threadStateKnown && sample.suspended)
        return ProcessCategory::Suspended;
    if (sample.isForeground)
        return ProcessCategory::Active;
    if (sample.hasVisibleWindow)
        return ProcessCategory::Background;
    return ProcessCategory::Running;
}

QString formatBytes(quint64 bytes)
{
    if (bytes == 0)
        return QStringLiteral("0 B");
    static const char* units[] = { "B", "KB", "MB", "GB", "TB" };
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0)
        return QStringLiteral("%1 B").arg(bytes);
    return QStringLiteral("%1 %2").arg(value, 0, 'f', value >= 100.0 ? 0 : 1).arg(QLatin1String(units[unit]));
}

QString formatDuration(qint64 seconds)
{
    if (seconds < 0)
        return QStringLiteral("—");
    const qint64 days = seconds / 86400;
    const qint64 hours = (seconds % 86400) / 3600;
    const qint64 minutes = (seconds % 3600) / 60;
    const qint64 secs = seconds % 60;
    if (days > 0)
        return QStringLiteral("%1 天 %2 小时 %3 分").arg(days).arg(hours).arg(minutes);
    if (hours > 0)
        return QStringLiteral("%1 小时 %2 分 %3 秒").arg(hours).arg(minutes).arg(secs);
    return QStringLiteral("%1 分 %2 秒").arg(minutes).arg(secs);
}

QString formatDateTime(qint64 epochSeconds)
{
    if (epochSeconds <= 0)
        return QStringLiteral("—");
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(epochSeconds).toLocalTime();
    return dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString win32ErrorText(unsigned long errorCode)
{
    if (errorCode == 0)
        return QStringLiteral("无错误");

    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                                            | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr,
                                        static_cast<DWORD>(errorCode),
                                        0,
                                        reinterpret_cast<LPWSTR>(&buffer),
                                        0,
                                        nullptr);
    QString message;
    if (length > 0 && buffer) {
        message = QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed();
        LocalFree(buffer);
    }
    if (message.isEmpty())
        return QStringLiteral("错误码 %1").arg(errorCode);
    return QStringLiteral("%1（错误码 %2）").arg(message, QString::number(errorCode));
}

} // namespace Sn
