#pragma once

#include <QString>

namespace Sn {

struct SystemInfoData {
    QString osProductName;       // 例如：Windows 11 专业版
    QString osVersion;           // 例如：10.0.26100.1742
    QString displayVersion;      // 例如：24H2
    QString architecture;        // x64
    int logicalCores = 0;
    int physicalCores = 0;
    QString cpuName;
    quint64 totalPhysBytes = 0;
    quint64 availPhysBytes = 0;
    quint64 totalPageFileBytes = 0;
    quint64 availPageFileBytes = 0;
    quint64 totalVirtualBytes = 0;
    quint64 availVirtualBytes = 0;
    int pageSize = 0;
    int allocationGranularity = 0;
    int cpuMhz = 0;
    QString systemRoot;
    qint64 installTimeSec = 0;
    QString computerName;
    QString userName;
    qint64 bootTimeSec = 0;
    qint64 uptimeSec = 0;
};

SystemInfoData collectSystemInfo();

} // namespace Sn
