#include "Core/SystemInfo.h"

#include <QDateTime>
#include <QSettings>

#include <windows.h>

#include "Core/Privilege.h"

namespace Sn {

namespace {

QString registryString(const QString& path, const QString& key)
{
    QSettings settings(path, QSettings::NativeFormat);
    const QVariant value = settings.value(key);
    return value.toString();
}

QString osProductName(quint32 buildNumber)
{
    QString name = registryString(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"),
                                  QStringLiteral("ProductName"));
    if (name.isEmpty())
        return QStringLiteral("Windows");
    if (buildNumber >= 22000 && name.contains(QStringLiteral("Windows 10")))
        name.replace(QStringLiteral("Windows 10"), QStringLiteral("Windows 11"));
    return name;
}

int physicalCoreCount()
{
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
    if (length == 0)
        return 0;

    QByteArray buffer(static_cast<int>(length), 0);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                                          reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()),
                                          &length))
        return 0;

    int cores = 0;
    DWORD offset = 0;
    while (offset < length) {
        const auto* entry = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.constData() + offset);
        if (entry->Relationship == RelationProcessorCore)
            ++cores;
        if (entry->Size == 0)
            break;
        offset += entry->Size;
    }
    return cores;
}

} // namespace

SystemInfoData collectSystemInfo()
{
    SystemInfoData data;

    const quint32 build = windowsBuildNumber();
    const QString currentVersionPath =
        QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");

    data.osProductName = osProductName(build);
    data.displayVersion = registryString(currentVersionPath, QStringLiteral("DisplayVersion"));
    if (data.displayVersion.isEmpty())
        data.displayVersion = registryString(currentVersionPath, QStringLiteral("ReleaseId"));

    const QString ubr = registryString(currentVersionPath, QStringLiteral("UBR"));
    data.osVersion = QStringLiteral("10.0.%1%2").arg(build).arg(ubr.isEmpty() ? QString() : QStringLiteral(".%1").arg(ubr));

    data.architecture = QStringLiteral("x64");

    SYSTEM_INFO sysInfo{};
    GetNativeSystemInfo(&sysInfo);
    data.logicalCores = static_cast<int>(sysInfo.dwNumberOfProcessors);
    data.physicalCores = physicalCoreCount();
    if (data.physicalCores <= 0)
        data.physicalCores = data.logicalCores;

    data.cpuName = registryString(
        QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
        QStringLiteral("ProcessorNameString"));
    data.cpuName = data.cpuName.simplified();

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        data.totalPhysBytes = memory.ullTotalPhys;
        data.availPhysBytes = memory.ullAvailPhys;
        data.totalPageFileBytes = memory.ullTotalPageFile;
        data.availPageFileBytes = memory.ullAvailPageFile;
        data.totalVirtualBytes = memory.ullTotalVirtual;
        data.availVirtualBytes = memory.ullAvailVirtual;
    }

    SYSTEM_INFO basicInfo{};
    GetSystemInfo(&basicInfo);
    data.pageSize = static_cast<int>(basicInfo.dwPageSize);
    data.allocationGranularity = static_cast<int>(basicInfo.dwAllocationGranularity);

    const QString cpuPath =
        QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0");
    data.cpuMhz = registryString(cpuPath, QStringLiteral("~MHz")).toInt();

    wchar_t systemRoot[512] = {};
    const UINT rootLen = GetWindowsDirectoryW(systemRoot, 512);
    if (rootLen > 0)
        data.systemRoot = QString::fromWCharArray(systemRoot, static_cast<int>(rootLen));

    const qint64 install = registryString(currentVersionPath, QStringLiteral("InstallDate")).toLongLong();
    if (install > 0) {
        const qint64 unixSeconds = install - 11644473600LL;      // FILETIME → Unix 秒
        if (unixSeconds > 0)
            data.installTimeSec = unixSeconds;
    }
    if (data.installTimeSec == 0 && !data.systemRoot.isEmpty()) {
        // 注册表没有 InstallDate 时，用系统目录里 kernel32.dll 的创建时间近似系统安装时间
        const QString probe = data.systemRoot + QStringLiteral("\\System32\\kernel32.dll");
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        if (GetFileAttributesExW(reinterpret_cast<const wchar_t*>(probe.utf16()),
                                 GetFileExInfoStandard, &attributes)) {
            ULARGE_INTEGER created;
            created.LowPart = attributes.ftCreationTime.dwLowDateTime;
            created.HighPart = attributes.ftCreationTime.dwHighDateTime;
            if (created.QuadPart > 116444736000000000ULL) {
                data.installTimeSec = static_cast<qint64>((created.QuadPart - 116444736000000000ULL) / 10000000ULL);
            }
        }
    }

    wchar_t computer[256] = {};
    DWORD computerLen = 256;
    if (GetComputerNameW(computer, &computerLen))
        data.computerName = QString::fromWCharArray(computer);
    data.userName = qEnvironmentVariable("USERNAME");

    data.uptimeSec = static_cast<qint64>(GetTickCount64() / 1000ULL);
    data.bootTimeSec = QDateTime::currentSecsSinceEpoch() - data.uptimeSec;
    if (data.bootTimeSec < 0)
        data.bootTimeSec = 0;

    return data;
}

} // namespace Sn
