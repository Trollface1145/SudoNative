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
// 只有 SudoNativeCore 的设备真的打开、且确实提供了对应 IOCTL 时才 available=true。
// 当前驱动是白名单接口（结束进程 / MSR / 内核删文件），没有内核进程枚举 IOCTL，
// 所以进程级内核视图一律不可用 —— 这里如实返回，不伪造数据。
struct KernelModuleViewEntry {
    QString name;
    quint64 baseAddress = 0;
    quint64 imageSize = 0;
};

struct KernelView {
    bool processViewAvailable = false;
    QString processViewReason;
    bool moduleViewAvailable = false;    // EnumDeviceDrivers 返回的内核模块列表
    QVector<KernelModuleViewEntry> modules;
};

KernelView queryKernelView();

} // namespace Sn
