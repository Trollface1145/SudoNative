#include "Core/Privilege.h"

#include <QCoreApplication>
#include <QDir>
#include <QString>

#include <windows.h>
#include <shellapi.h>

namespace Sn {

namespace {

struct RtlOsVersionInfo {
    ULONG dwOSVersionInfoSize;
    ULONG dwMajorVersion;
    ULONG dwMinorVersion;
    ULONG dwBuildNumber;
    ULONG dwPlatformId;
    WCHAR szCSDVersion[128];
};

quint32 queryBuildNumber()
{
    static quint32 cached = 0;
    if (cached != 0)
        return cached;

    RtlOsVersionInfo info{};
    info.dwOSVersionInfoSize = sizeof(info);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
        const auto fn = reinterpret_cast<RtlGetVersionFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
        if (fn) {
            fn(reinterpret_cast<PRTL_OSVERSIONINFOW>(&info));
            if (info.dwBuildNumber != 0) {
                cached = static_cast<quint32>(info.dwBuildNumber);
                return cached;
            }
        }
    }
    cached = 0;
    return 0;
}

QString currentUserDomainName()
{
    wchar_t user[256] = {};
    DWORD userLen = 256;
    if (!GetUserNameW(user, &userLen))
        return QString();

    QString domain = qEnvironmentVariable("USERDOMAIN");
    const QString name = QString::fromWCharArray(user).trimmed();
    domain = domain.trimmed();
    if (domain.isEmpty() || domain.compare(name, Qt::CaseInsensitive) == 0)
        return name;
    return QStringLiteral("%1\\%2").arg(domain, name);
}

IntegrityLevel integrityFromToken(HANDLE token)
{
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    if (size == 0)
        return IntegrityLevel::Unknown;
    QByteArray buffer(static_cast<int>(size), 0);
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size))
        return IntegrityLevel::Unknown;

    const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
    const DWORD count = *GetSidSubAuthorityCount(label->Label.Sid);
    if (count == 0)
        return IntegrityLevel::Unknown;
    const DWORD rid = *GetSidSubAuthority(label->Label.Sid, count - 1);

    if (rid < SECURITY_MANDATORY_LOW_RID)
        return IntegrityLevel::Untrusted;
    if (rid < SECURITY_MANDATORY_MEDIUM_RID)
        return IntegrityLevel::Low;
    if (rid < SECURITY_MANDATORY_MEDIUM_PLUS_RID)
        return IntegrityLevel::Medium;
    if (rid < SECURITY_MANDATORY_HIGH_RID)
        return IntegrityLevel::MediumPlus;
    if (rid < SECURITY_MANDATORY_SYSTEM_RID)
        return IntegrityLevel::High;
    if (rid < SECURITY_MANDATORY_PROTECTED_PROCESS_RID)
        return IntegrityLevel::System;
    return IntegrityLevel::Protected;
}

bool tokenElevated(HANDLE token)
{
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
        return false;
    return elevation.TokenIsElevated != 0;
}

bool findDebugPrivilege(HANDLE token, bool* present, bool* enabled)
{
    *present = false;
    *enabled = false;
    DWORD size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    if (size == 0)
        return false;
    QByteArray buffer(static_cast<int>(size), 0);
    if (!GetTokenInformation(token, TokenPrivileges, buffer.data(), size, &size))
        return false;

    LUID debugLuid{};
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &debugLuid))
        return false;

    const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.data());
    for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
        const LUID_AND_ATTRIBUTES& entry = privileges->Privileges[i];
        if (entry.Luid.LowPart == debugLuid.LowPart && entry.Luid.HighPart == debugLuid.HighPart) {
            *present = true;
            *enabled = (entry.Attributes & SE_PRIVILEGE_ENABLED) != 0;
            return true;
        }
    }
    return true;
}

} // namespace

quint32 windowsBuildNumber()
{
    return queryBuildNumber();
}

bool isWindows11()
{
    return windowsBuildNumber() >= 22000;
}

PrivilegeStatus queryPrivilegeStatus()
{
    PrivilegeStatus status;
    status.userName = currentUserDomainName();

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return status;

    status.isElevated = tokenElevated(token);
    status.integrity = integrityFromToken(token);
    findDebugPrivilege(token, &status.debugPrivilegePresent, &status.debugPrivilegeEnabled);
    CloseHandle(token);
    return status;
}

bool enableDebugPrivilege(QString* errorOut)
{
    if (errorOut)
        errorOut->clear();

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        const DWORD err = GetLastError();
        if (errorOut)
            *errorOut = QStringLiteral("打开当前进程令牌失败：%1").arg(win32ErrorText(err));
        return false;
    }

    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        const DWORD err = GetLastError();
        CloseHandle(token);
        if (errorOut)
            *errorOut = QStringLiteral("查询 SeDebugPrivilege LUID 失败：%1").arg(win32ErrorText(err));
        return false;
    }

    TOKEN_PRIVILEGES privileges{};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    SetLastError(ERROR_SUCCESS);
    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(privileges), nullptr, nullptr);
    const DWORD err = GetLastError();
    CloseHandle(token);

    if (!ok) {
        if (errorOut)
            *errorOut = QStringLiteral("AdjustTokenPrivileges 调用失败：%1").arg(win32ErrorText(err));
        return false;
    }
    if (err == ERROR_NOT_ALL_ASSIGNED) {
        if (errorOut)
            *errorOut = QStringLiteral("当前令牌中不存在 SeDebugPrivilege（请先以管理员身份重启）。");
        return false;
    }
    return true;
}

bool launchElevated(const QString& arguments, QString* errorOut)
{
    if (errorOut)
        errorOut->clear();

    const QString exePath = QCoreApplication::applicationFilePath();
    if (exePath.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("无法获取当前程序路径。");
        return false;
    }

    const std::wstring file = QDir::toNativeSeparators(exePath).toStdWString();
    const std::wstring params = arguments.toStdWString();

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = params.empty() ? nullptr : params.c_str();
    info.lpDirectory = nullptr;
    info.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&info)) {
        const DWORD err = GetLastError();
        if (errorOut) {
            if (err == ERROR_CANCELLED)
                *errorOut = QStringLiteral("用户取消了 UAC 提权请求（错误码 1223）。");
            else
                *errorOut = QStringLiteral("以管理员身份启动失败：%1").arg(win32ErrorText(err));
        }
        return false;
    }
    if (info.hProcess)
        CloseHandle(info.hProcess);
    return true;
}

} // namespace Sn
