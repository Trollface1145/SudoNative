#pragma once

#include <QString>

#include "Core/Types.h"

namespace Sn {

struct PrivilegeStatus {
    bool isElevated = false;                       // 进程令牌是否已提升（管理员）
    QString userName;                              // 当前用户
    IntegrityLevel integrity = IntegrityLevel::Unknown;
    bool debugPrivilegePresent = false;            // 令牌中存在 SeDebugPrivilege
    bool debugPrivilegeEnabled = false;            // SeDebugPrivilege 当前已启用
};

PrivilegeStatus queryPrivilegeStatus();

// 显式启用 SeDebugPrivilege。失败时 errorOut 给出原因，调用方必须降级提示，不得静默失败。
bool enableDebugPrivilege(QString* errorOut);

// 以管理员身份重启自身（ShellExecuteEx runas）。返回 false 时 errorOut 给出原因（1223 = 用户取消 UAC）。
bool launchElevated(const QString& arguments, QString* errorOut);

// Windows 版本与外观相关
quint32 windowsBuildNumber();
bool isWindows11();

} // namespace Sn
