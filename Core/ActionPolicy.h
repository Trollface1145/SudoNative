#pragma once

#include <QString>

namespace Sn {

// 当前会话允许哪些动作（由主窗口根据权限 / 启动模式 / 细粒度开关 / 内核状态计算）
// 原则：默认全部收紧，只有明确开启的能力才放开。
struct ActionPolicy {
    bool safeMode = true;
    bool allowTerminate = false;
    bool allowCrosshair = true;          // 只读瞄准，不执行任何操作
    bool allowIntegrityChange = false;
    bool allowImageDelete = false;
    bool allowKernelTerminate = false;
    bool fullMode = false;               // 完全模式（保护模式下内存写入等被拒绝）

    QString terminateHint;
    QString integrityHint;
    QString imageHint;
    QString kernelHint;
};

} // namespace Sn
