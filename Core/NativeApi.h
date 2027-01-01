#pragma once

#include <QString>

namespace Sn {
namespace NativeApi {

// NTSTATUS（LONG）转可读文本；未知码返回 0xXXXXXXXX
QString ntstatusText(long status);

// 测试签名 / Secure Boot / HVCI 状态（用于内核组件可用性提示）
bool testSigningEnabled();
bool secureBootEnabled();
bool hvciEnabled();

// 当前进程是否已启用 SeDebugPrivilege
bool debugPrivilegeEnabled();

} // namespace NativeApi
} // namespace Sn
