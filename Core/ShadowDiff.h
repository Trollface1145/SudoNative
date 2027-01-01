#pragma once

#include <QString>
#include <QVector>

#include "Core/Snapshot.h"

namespace Sn {

// ============================================================ 差异模型
enum class DiffKind {
    Added = 0,        // 当前有、基线没有
    Removed,          // 基线有、当前没有
    Changed,          // 两边都有，属性不一致
    OnlyKernel,       // 只有内核视图能看到（需要内核组件）
    OnlyUserMode      // 只有用户态能看到
};

QString diffKindText(DiffKind kind);

struct DiffOptions {
    bool processes = true;
    bool services = true;
    bool startup = true;
    bool listeners = true;     // 只比监听端口，避免临时端口刷屏
    bool drivers = true;
};

struct DiffEntry {
    QString group;            // 进程 / 服务 / 启动项 / 监听端口 / 驱动
    QString key;              // 稳定键（同名进程按 名称+路径）
    QString name;             // 展示名
    DiffKind kind = DiffKind::Added;
    QString baselineText;     // 基线侧的值（新增时为空）
    QString currentText;      // 当前侧的值（消失时为空）
    QString evidence;         // 证据：路径 / 注册表位置 / 端口
    quint32 pid = 0;          // 可跳转的 PID（0 表示不能跳）
};

// 当前 vs 基线：新增 / 消失 / 属性变化。纯函数，便于冒烟测试。
QVector<DiffEntry> diffSnapshots(const Snapshot& baseline, const Snapshot& current,
                                 const DiffOptions& options);

// ============================================================ 内核视图
// 只有 SudoNativeCore 的设备真的打开、且驱动确实返回了数据时才 available=true；
// 驱动没加载 / 没有对应 IOCTL 时如实说明原因，绝不伪造内核数据。
struct KernelModuleViewEntry {
    QString name;
    quint64 baseAddress = 0;
    quint64 imageSize = 0;
};

struct KernelProcessViewEntry {
    quint32 pid = 0;
    quint32 parentPid = 0;
    quint32 threadCount = 0;
    quint32 handleCount = 0;
    quint32 sessionId = 0;
    bool protectedProcess = false;
    bool protectedLight = false;
    qint64 createTimeQuad = 0;
    QString imageName;
};

struct KernelView {
    bool processViewAvailable = false;
    QString processViewReason;
    quint32 kernelProcessTotal = 0;        // 内核报告的进程总数
    QVector<KernelProcessViewEntry> processes;
    bool moduleViewAvailable = false;      // EnumDeviceDrivers 返回的内核模块列表
    QVector<KernelModuleViewEntry> modules;
    bool capabilityKnown = false;          // 是否成功读到驱动能力位图
    quint32 capabilities = 0;
};

KernelView queryKernelView();

// 用户态视图 vs 内核视图：只在一边出现的进程（差异不等于恶意，只是线索）。
// 内核视图不可用时返回空表 —— 不拿用户态数据凑数。
QVector<DiffEntry> diffProcessViews(const Snapshot& userMode, const KernelView& kernelView);

} // namespace Sn
