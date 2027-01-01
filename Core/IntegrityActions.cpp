#include "Core/IntegrityActions.h"

#include <QByteArray>

#include <string>

#include <windows.h>
#include <sddl.h>

#include "Core/NativeApi.h"

namespace Sn {

namespace {

DWORD ridOf(IntegrityLevel level)
{
    switch (level) {
    case IntegrityLevel::Untrusted:  return 0x0000;
    case IntegrityLevel::Low:        return 0x1000;
    case IntegrityLevel::Medium:     return 0x2000;
    case IntegrityLevel::MediumPlus: return 0x2100;
    case IntegrityLevel::High:       return 0x3000;
    case IntegrityLevel::System:     return 0x4000;
    case IntegrityLevel::Protected:  return 0x5000;
    case IntegrityLevel::Unknown:
    default:                         return 0xFFFFFFFF;
    }
}

IntegrityLevel levelFromRid(DWORD rid)
{
    if (rid < 0x1000)
        return IntegrityLevel::Untrusted;
    if (rid < 0x2000)
        return IntegrityLevel::Low;
    if (rid < 0x2100)
        return IntegrityLevel::Medium;
    if (rid < 0x3000)
        return IntegrityLevel::MediumPlus;
    if (rid < 0x4000)
        return IntegrityLevel::High;
    if (rid < 0x5000)
        return IntegrityLevel::System;
    return IntegrityLevel::Protected;
}

bool readTokenIntegrity(HANDLE token, IntegrityLevel* level)
{
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    if (size == 0)
        return false;
    QByteArray buffer(static_cast<int>(size), 0);
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size))
        return false;
    const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.constData());
    const DWORD count = *GetSidSubAuthorityCount(label->Label.Sid);
    if (count == 0)
        return false;
    *level = levelFromRid(*GetSidSubAuthority(label->Label.Sid, count - 1));
    return true;
}

} // namespace

QString integritySidString(IntegrityLevel level)
{
    const DWORD rid = ridOf(level);
    if (rid == 0xFFFFFFFF)
        return QString();
    return QStringLiteral("S-1-16-%1").arg(rid);
}

IntegrityChangeResult changeIntegrityLevel(quint32 pid, IntegrityLevel target)
{
    IntegrityChangeResult result;
    result.to = target;

    if (pid == 0 || pid == 4) {
        result.message = QStringLiteral("PID 0 / 4 不是可操作的用户进程。");
        return result;
    }
    const DWORD targetRid = ridOf(target);
    if (targetRid == 0xFFFFFFFF || target == IntegrityLevel::System || target == IntegrityLevel::Protected) {
        result.message = QStringLiteral("目标完整性级别无效：只允许降到 低 / 中 / 中+ / 高。");
        return result;
    }

    if (!NativeApi::debugPrivilegeEnabled()) {
        result.message = QStringLiteral("需要先启用 SeDebugPrivilege（可在横幅选择“继续”或设置中启用）。");
        return result;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("OpenProcess 失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &token)) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("OpenProcessToken 失败：%1").arg(win32ErrorText(result.win32Error));
        CloseHandle(process);
        return result;
    }
    CloseHandle(process);

    IntegrityLevel current = IntegrityLevel::Unknown;
    if (!readTokenIntegrity(token, &current)) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("读取 TokenIntegrityLevel 失败：%1")
                             .arg(win32ErrorText(result.win32Error));
        CloseHandle(token);
        return result;
    }
    result.from = current;

    if (current == IntegrityLevel::Unknown) {
        result.message = QStringLiteral("无法确定目标当前完整性级别，已拒绝。");
        CloseHandle(token);
        return result;
    }
    if (targetRid >= ridOf(current)) {
        result.message = QStringLiteral("只允许降级：当前为 %1，目标 %2 不是更低级别（拒绝升权）。")
                             .arg(integrityLevelText(current), integrityLevelText(target));
        CloseHandle(token);
        return result;
    }

    PSID sid = nullptr;
    const std::wstring sidText = integritySidString(target).toStdWString();
    if (!ConvertStringSidToSidW(sidText.c_str(), &sid)) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("构造完整性 SID 失败：%1").arg(win32ErrorText(result.win32Error));
        CloseHandle(token);
        return result;
    }

    TOKEN_MANDATORY_LABEL label{};
    label.Label.Sid = sid;
    label.Label.Attributes = SE_GROUP_INTEGRITY;

    const DWORD labelSize = sizeof(TOKEN_MANDATORY_LABEL) + GetLengthSid(sid);
    SetLastError(ERROR_SUCCESS);
    const BOOL ok = SetTokenInformation(token, TokenIntegrityLevel, &label, labelSize);
    const DWORD error = GetLastError();
    LocalFree(sid);
    CloseHandle(token);

    if (!ok) {
        result.win32Error = error;
        result.ntstatus = static_cast<long>(error);
        result.message = QStringLiteral("SetTokenInformation(TokenIntegrityLevel) 失败：%1 · NTSTATUS %2")
                             .arg(win32ErrorText(error), NativeApi::ntstatusText(result.ntstatus));
        return result;
    }

    result.ok = true;
    result.message = QStringLiteral("已从 %1 降为 %2。")
                         .arg(integrityLevelText(result.from), integrityLevelText(target));
    return result;
}

} // namespace Sn
