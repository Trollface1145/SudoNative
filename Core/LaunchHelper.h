#pragma once

#include <QString>

namespace Sn {

// 以管理员身份启动（走 UAC，等价于 shell 的“以管理员身份运行”）
bool launchElevated(const QString& program, const QString& arguments, QString* error);

// 以当前用户身份启动新进程（不请求提升）
bool launchCurrentUser(const QString& program, const QString& arguments, QString* error, quint32* pid = nullptr);

// 以指定账号启动（CreateProcessWithLogonW；不需要管理员权限，凭据只在本地使用、不落盘）
bool launchAsUser(const QString& program, const QString& arguments, const QString& user, const QString& domain,
                  const QString& password, QString* error, quint32* pid = nullptr);

} // namespace Sn
