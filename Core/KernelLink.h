#pragma once

#include <QString>
#include <QVector>

namespace Sn {

enum class KernelComponentState {
    Unavailable = 0,   // 找不到 SudoNativeCore.sys 或环境不允许
    Installed,          // 服务已注册，未运行
    Running,            // 驱动已加载，设备可打开
    Unknown
};

struct KernelStatus {
    KernelComponentState state = KernelComponentState::Unavailable;
    QString detail;
    QString sysPath;          // 期望的驱动文件路径
    bool fileExists = false;
    bool serviceExists = false;
    bool serviceRunning = false;
    bool testSigning = false;
    bool secureBoot = false;
    bool hvci = false;
    bool deviceOpen = false;
};

struct KernelAction {
    bool ok = false;
    unsigned long win32Error = 0;
    long ntstatus = 0;
    unsigned long verifyFlags = 0;   // 终止类 IOCTL 的核对标记（见 Public.h 的 SN_VERIFY_*）
    QString message;
};

// 驱动文件名与设备名（与 Driver/SudoNativeCore 保持一致）
QString kernelDriverFileName();
QString kernelServiceName();

KernelStatus queryKernelStatus();

// 注册并启动内核组件（需要管理员、已签名驱动、测试签名或关闭 DSE）
KernelAction enableKernelComponent();
// 停止并删除服务
KernelAction disableKernelComponent();

// 白名单 IOCTL：仅结束指定 PID，不提供任意读写。
// ABI 4 起必须带身份：创建时间（100ns）+ 映像名，驱动按它们核对 EPROCESS，不裸按 PID 杀。
struct KernelTerminateTarget {
    quint32 pid = 0;
    qint64 createTimeQuad = 0;   // 0 = 不校验（仅 ABI<4 的旧驱动会接受）
    QString imageName;           // 空 = 不校验
};

KernelAction kernelTerminateProcess(const KernelTerminateTarget& target);

// 只读：向内核对某个 PID 的身份（创建时间 + 映像短名）。
// 用途：非提权时 OpenProcess 拿不到 SYSTEM 进程的创建时间，Ring 0 通道必须有身份才能动手，
// 于是改从内核枚举视图里取——这仍然是“先认人再动手”，不是裸按 PID。
bool kernelProcessIdentity(quint32 pid, qint64* createTimeQuad, QString* imageName);

// ---------------- 内核态进程枚举（只读，影子对比的内核视图） ----------------
struct KernelProcessEntry {
    quint32 pid = 0;
    quint32 parentPid = 0;
    quint32 threadCount = 0;
    quint32 handleCount = 0;
    quint32 sessionId = 0;
    quint32 flags = 0;              // bit0 PPL，bit1 PPL 轻量级
    qint64 createTimeQuad = 0;      // 100ns since 1601（与 FILETIME 同口径）
    QString imageName;
};

struct KernelProcessList {
    bool ok = false;
    bool available = false;         // 设备能打开且驱动支持该能力
    long ntstatus = 0;
    unsigned long win32Error = 0;
    quint32 total = 0;
    QString message;
    QVector<KernelProcessEntry> processes;
};

// 从内核态拿全量进程快照（分页拉取，最多 maxEntries 条）。
// 驱动未就绪 → ok=false、available=false，message 说明原因，绝不伪造数据。
KernelProcessList kernelEnumerateProcesses(quint32 maxEntries = 8192);

// 以内核身份删除文件（内核句柄 + FileDispositionInformationEx / POSIX 语义）。
// 用途：删运行中的映像（用户态会拿到 STATUS_CANNOT_DELETE / 拒绝访问）。需要内核组件已加载。
KernelAction deleteFileAtKernel(const QString& path);

// ---------------- 内核身份下的 CPU 时钟控制（行星齿轮变速箱 / 超频写入） ----------------
struct CpuClockSnapshot {
    bool ok = false;
    quint32 processorCount = 0;
    quint64 perfStatus = 0;       // IA32_PERF_STATUS
    quint64 perfControl = 0;      // IA32_PERF_CTL
    quint64 hwpCapabilities = 0;  // IA32_HWP_CAPABILITIES
    quint64 hwpRequest = 0;       // IA32_HWP_REQUEST
    quint64 maxNonTurboRatio = 0;
    bool perfSupported = false;   // 本机存在 0x198（Intel）
    bool perfCtlSupported = false;// 本机存在 0x199
    bool hwpSupported = false;    // 本机支持 HWP（Skylake 及以后）
    QString message;
};

// 读取当前处理器频率/MSR 快照（需要内核组件已加载）
CpuClockSnapshot queryCpuClock();

// 写 IA32_PERF_CTL(0x199)：value 直接是 MSR 原值，目标倍频在 bits[15:8]
KernelAction writePerfControl(quint64 value, quint32 processorNumber = 0xFFFFFFFFu);

// 写 IA32_HWP_REQUEST(0x774)：低字节最小性能、[15:8] 最大性能、[23:16] 期望性能
KernelAction writeHwpRequest(quint64 value, quint32 processorNumber = 0xFFFFFFFFu);

} // namespace Sn
