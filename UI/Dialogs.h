#pragma once

#include <QString>
#include <QWidget>

namespace Sn {
namespace Dialogs {

// 首次启动的使用警告，返回 true 表示用户确认并接受
bool showUsageWarning(QWidget* parent, bool* doNotShowAgain);

// 通用二次确认（危险操作）
bool confirmDangerous(QWidget* parent,
                      const QString& title,
                      const QString& text,
                      const QString& acceptText,
                      const QString& detail = QString());

// “以管理员重启”的应用内确认：说明将请求 UAC 与 SeDebugPrivilege
bool confirmElevateRequest(QWidget* parent);

// 启用 SeDebugPrivilege 前的再次确认
bool confirmEnableDebugPrivilege(QWidget* parent);

// 危险功能骨架弹窗（第一版不实现实际能力）
void showDisabledFeatureSkeleton(QWidget* parent, const QString& feature, const QString& plan);

} // namespace Dialogs
} // namespace Sn
