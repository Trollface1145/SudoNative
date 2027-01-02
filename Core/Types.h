#pragma once

#include <QMetaType>
#include <QString>
#include <QVector>

namespace Sn {

// 完整性级别（与 Windows 令牌完整性 RID 对应）
enum class IntegrityLevel : int {
    Unknown = -1,
    Untrusted = 0,
    Low = 1,
    Medium = 2,
    MediumPlus = 3,
    High = 4,
    System = 5,
    Protected = 6
};

QString integrityLevelText(IntegrityLevel level);

// 单个进程的一次采样结果
struct ProcessSample {
    quint32 pid = 0;
    quint32 ppid = 0;
    QString name;

    QString path;
    bool pathDenied = false;

    QString commandLine;
    bool commandLineDenied = false;

    QString architecture;                    // x64 / x86 / ARM64 / 未知
    QString userName;                        // DOMAIN\user，取不到为空
    IntegrityLevel integrity = IntegrityLevel::Unknown;

    qint64 startTimeSec = 0;                 // Unix 秒，0 表示未知
    qint64 startTimeQuad = 0;                // 创建时间原始值（100ns since 1601），0 表示未知
    quint32 threadCount = 0;
    quint32 handleCount = 0;
    bool handleCountKnown = false;

    quint64 workingSetBytes = 0;
    quint64 privateBytes = 0;
    quint64 virtualSizeBytes = 0;
    quint64 peakWorkingSetBytes = 0;
    quint32 pageFaultCount = 0;
    bool memoryKnown = false;
    bool vmKnown = false;

    quint32 sessionId = 0;
    bool sessionKnown = false;
    QString priorityText;                    // 优先级类（普通 / 高 / 实时…）
    quint32 gdiObjects = 0;
    quint32 userObjects = 0;
    bool guiResourcesKnown = false;

    QString description;                     // 文件说明（版本信息）
    QString company;                         // 公司名称（版本信息）
    QString parentName;                      // 父进程名（按 PPID 反查）

    double cpuPercent = 0.0;                 // 按逻辑核数归一后的整机占比
    bool cpuKnown = false;

    quint64 ioReadBytes = 0;                 // 进程累计读字节（GetProcessIoCounters）
    quint64 ioWriteBytes = 0;                // 进程累计写字节
    bool ioKnown = false;

    bool hasVisibleWindow = false;           // 当前桌面存在归属该进程的可见顶层窗口
    bool isForeground = false;               // 前台窗口属于该进程
    bool suspended = false;                  // 全部线程都处于 Suspended 等待
    bool threadStateKnown = false;

    bool accessDenied = false;               // OpenProcess 失败：精细字段不可用
    bool isProtected = false;                // 受保护进程（PPL）
};

// 进程归类（任务管理器口径）
enum class ProcessCategory : int {
    System = 0,     // 系统进程
    Active,         // 活跃进程（前台进程）
    Background,     // 后台进程（有窗口但不在前台）
    Suspended,      // 挂起进程（全部线程挂起）
    Running         // 运行进程（无界面、正常调度）
};

QString processCategoryText(ProcessCategory category);
ProcessCategory classifyProcess(const ProcessSample& sample);

// 整机一次采样结果
struct SystemSample {
    double cpuPercent = 0.0;
    bool cpuKnown = false;
    quint64 totalPhysBytes = 0;
    quint64 usedPhysBytes = 0;
    double memPercent = 0.0;
};

QString formatBytes(quint64 bytes);
QString formatDuration(qint64 seconds);
QString formatDateTime(qint64 epochSeconds);

// Win32 错误码 -> 可读文本（FormatMessageW，失败时回退“错误码 N”）
QString win32ErrorText(unsigned long errorCode);

} // namespace Sn

Q_DECLARE_METATYPE(Sn::ProcessSample)
Q_DECLARE_METATYPE(QVector<Sn::ProcessSample>)
Q_DECLARE_METATYPE(Sn::SystemSample)
Q_DECLARE_METATYPE(Sn::IntegrityLevel)
