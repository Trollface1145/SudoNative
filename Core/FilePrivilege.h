#pragma once

#include <QString>

namespace Sn {

struct FilePrivilegeResult {
    bool ok = false;
    unsigned long win32Error = 0;
    QString message;
};

// 读取当前用户在该路径上的权限摘要（所有者、ACE 数量、能否写入）
QString describeFileAccess(const QString& path);

// 取得所有权：启用 SeTakeOwnershipPrivilege + SeRestorePrivilege，把 Owner 改成当前用户，
// 并顺手把 owner 的完全控制权限补进 DACL（否则拿到所有权仍然打不开文件）。
// recursive 只应来自用户显式勾选：递归会遍历整棵子树，默认必须是 false。
FilePrivilegeResult takeOwnership(const QString& path, bool recursive);

// 只补权限：在现有 DACL 上加一条“当前用户 = 完全控制”的 ACE，不改所有者。
FilePrivilegeResult grantFullControl(const QString& path, bool recursive);

// 删除“禁止访问”类 ACE（deny ACE），用于被显式拒绝导致打不开的文件。
FilePrivilegeResult removeDenyEntries(const QString& path, bool recursive);

} // namespace Sn
