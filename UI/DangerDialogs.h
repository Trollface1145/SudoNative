#pragma once

#include <QString>

#include "Core/Types.h"

class QWidget;

namespace Sn {
namespace DangerDialogs {

// 选择降级目标（只列出低于当前级别的选项）
bool chooseIntegrityTarget(QWidget* parent, IntegrityLevel current, IntegrityLevel* target);

// 降低完整性级别的二次确认
bool confirmIntegrityDowngrade(QWidget* parent, const QString& processName, quint32 pid,
                               const QString& path, IntegrityLevel from, IntegrityLevel to);

// 删除主程序文件的二次确认
bool confirmImageDelete(QWidget* parent, const QString& processName, quint32 pid,
                        const QString& path, const QString& extraRisk);

// Ring 0 结束进程的二次确认（额外提示测试签名 / HVCI / Secure Boot）
bool confirmKernelTerminate(QWidget* parent, const QString& processName, quint32 pid,
                            const QString& path, bool testSigning, bool secureBoot, bool hvci);

// 启动模式切换确认
bool confirmFullMode(QWidget* parent, bool enable);

// 内核组件部署 / 卸载确认
bool confirmKernelComponent(QWidget* parent, bool enable);

// 结果展示（自动带上审计日志路径）
void showResult(QWidget* parent, const QString& title, bool ok, const QString& message);

// 带 GetLastError / NTSTATUS 的危险操作结果
void showNativeResult(QWidget* parent, const QString& title, bool ok, const QString& message,
                      unsigned long win32Error, long ntstatus);

} // namespace DangerDialogs
} // namespace Sn
