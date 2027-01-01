#include "Core/ProcessIntrospect.h"

#include <windows.h>
#include <sddl.h>

#include <cstring>

#include "Core/Privilege.h"
#include "Core/Types.h"

namespace Sn {

namespace {

constexpr ULONG kProcessBasicInformation = 0;
constexpr ULONG kProcessWow64Information = 26;

using NtQueryInformationProcessFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

struct ProcessBasicInfo {
    LONG ExitStatus;
    quint64 PebBaseAddress;
    quint64 AffinityMask;
    LONG BasePriority;
    quint64 UniqueProcessId;
    quint64 InheritedFromUniqueProcessId;
};

NtQueryInformationProcessFn resolveNtQueryInformationProcess()
{
    static NtQueryInformationProcessFn fn = []() -> NtQueryInformationProcessFn {
        HMODULE module = GetModuleHandleW(L"ntdll.dll");
        if (!module)
            return nullptr;
        return reinterpret_cast<NtQueryInformationProcessFn>(reinterpret_cast<void*>(
            GetProcAddress(module, "NtQueryInformationProcess")));
    }();
    return fn;
}

QString sidToString(PSID sid)
{
    if (!sid)
        return QString();
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid, &text))
        return QString();
    const QString result = QString::fromWCharArray(text);
    LocalFree(text);
    return result;
}

QString accountForSid(PSID sid)
{
    if (!sid)
        return QString();
    wchar_t name[256] = {};
    wchar_t domain[256] = {};
    DWORD nameSize = 256;
    DWORD domainSize = 256;
    SID_NAME_USE use = SidTypeUnknown;
    if (!LookupAccountSidW(nullptr, sid, name, &nameSize, domain, &domainSize, &use))
        return sidToString(sid);
    return domain[0] ? QStringLiteral("%1\\%2").arg(QString::fromWCharArray(domain),
                                                   QString::fromWCharArray(name))
                     : QString::fromWCharArray(name);
}

QString integrityText(DWORD integrityRid)
{
    if (integrityRid >= SECURITY_MANDATORY_PROTECTED_PROCESS_RID)
        return QStringLiteral("受保护进程（PPL）");
    if (integrityRid >= SECURITY_MANDATORY_SYSTEM_RID)
        return QStringLiteral("系统");
    if (integrityRid >= SECURITY_MANDATORY_HIGH_RID)
        return QStringLiteral("高");
    if (integrityRid >= SECURITY_MANDATORY_MEDIUM_RID)
        return QStringLiteral("中");
    return QStringLiteral("低");
}

QString privilegeState(DWORD attributes)
{
    if (attributes & SE_PRIVILEGE_ENABLED_BY_DEFAULT)
        return QStringLiteral("默认启用");
    if (attributes & SE_PRIVILEGE_ENABLED)
        return QStringLiteral("已启用");
    return QStringLiteral("未启用");
}

HANDLE openProcess(quint32 pid, DWORD access, QString* error)
{
    HANDLE handle = OpenProcess(access, FALSE, pid);
    if (!handle && error) {
        const DWORD code = GetLastError();
        *error = QStringLiteral("打开进程失败：%1").arg(win32ErrorText(code));
    }
    return handle;
}

} // namespace

TokenInfo queryProcessToken(quint32 pid)
{
    TokenInfo info;
    QString error;
    const bool debugEnabled = enableDebugPrivilege(&error);

    HANDLE process = openProcess(pid, PROCESS_QUERY_INFORMATION, &info.message);
    if (!process)
        return info;

    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) {
        info.message = QStringLiteral("OpenProcessToken 失败：%1%2")
                           .arg(win32ErrorText(GetLastError()),
                                debugEnabled ? QString() : QStringLiteral("（SeDebugPrivilege 未启用）"));
        CloseHandle(process);
        return info;
    }

    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
        info.user = accountForSid(user->User.Sid);
        info.sid = sidToString(user->User.Sid);
    }

    size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    QByteArray integrityBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenIntegrityLevel, integrityBuffer.data(), size, &size)) {
        auto* level = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(integrityBuffer.data());
        DWORD rid = 0;
        if (level->Label.Sid) {
            const auto* count = reinterpret_cast<const DWORD*>(
                reinterpret_cast<const BYTE*>(GetSidSubAuthorityCount(level->Label.Sid)));
            if (count && *count > 0)
                rid = *GetSidSubAuthority(level->Label.Sid, *count - 1);
        }
        info.integrity = integrityText(rid);
    }

    size = 0;
    GetTokenInformation(token, TokenElevationType, nullptr, 0, &size);
    QByteArray elevationTypeBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenElevationType, elevationTypeBuffer.data(), size, &size)) {
        const auto type = *reinterpret_cast<TOKEN_ELEVATION_TYPE*>(elevationTypeBuffer.data());
        switch (type) {
        case TokenElevationTypeDefault: info.elevationType = QStringLiteral("默认（未过滤）"); break;
        case TokenElevationTypeFull: info.elevationType = QStringLiteral("完整提升"); break;
        case TokenElevationTypeLimited: info.elevationType = QStringLiteral("受限（UAC 过滤）"); break;
        default: info.elevationType = QStringLiteral("未知"); break;
        }
    }

    size = 0;
    GetTokenInformation(token, TokenElevation, nullptr, 0, &size);
    QByteArray elevationBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenElevation, elevationBuffer.data(), size, &size)) {
        const auto elevation = *reinterpret_cast<TOKEN_ELEVATION*>(elevationBuffer.data());
        info.elevation = elevation.TokenIsElevated ? QStringLiteral("已提升") : QStringLiteral("未提升");
    }

    size = 0;
    GetTokenInformation(token, TokenType, nullptr, 0, &size);
    QByteArray typeBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenType, typeBuffer.data(), size, &size)) {
        const auto type = *reinterpret_cast<TOKEN_TYPE*>(typeBuffer.data());
        info.tokenType = type == TokenPrimary ? QStringLiteral("主令牌") : QStringLiteral("模拟令牌");
    }

    size = 0;
    GetTokenInformation(token, TokenSessionId, nullptr, 0, &size);
    QByteArray sessionBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenSessionId, sessionBuffer.data(), size, &size)) {
        info.sessionId = QString::number(*reinterpret_cast<DWORD*>(sessionBuffer.data()));
    }

    // 特权列表
    size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    QByteArray privilegesBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenPrivileges, privilegesBuffer.data(), size, &size)) {
        auto* privileges = reinterpret_cast<TOKEN_PRIVILEGES*>(privilegesBuffer.data());
        for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
            wchar_t name[128] = {};
            DWORD nameSize = 128;
            if (LookupPrivilegeNameW(nullptr, &privileges->Privileges[i].Luid, name, &nameSize)) {
                info.privileges << QStringLiteral("%1（%2）")
                                       .arg(QString::fromWCharArray(name),
                                            privilegeState(privileges->Privileges[i].Attributes));
            }
        }
    }

    size = 0;
    GetTokenInformation(token, TokenGroups, nullptr, 0, &size);
    QByteArray groupsBuffer(size > 0 ? static_cast<int>(size) : 0, 0);
    if (size > 0 && GetTokenInformation(token, TokenGroups, groupsBuffer.data(), size, &size)) {
        auto* groups = reinterpret_cast<TOKEN_GROUPS*>(groupsBuffer.data());
        info.groupCount = static_cast<int>(groups->GroupCount);
    }

    CloseHandle(token);
    CloseHandle(process);

    if (info.privileges.size() > 40)
        info.privileges = info.privileges.mid(0, 40);
    info.ok = true;
    info.message = QStringLiteral("令牌读取成功：%1 个特权 · %2 个用户组").arg(info.privileges.size())
                       .arg(info.groupCount);
    return info;
}

PebInfo queryProcessPeb(quint32 pid)
{
    PebInfo info;
    auto ntQuery = resolveNtQueryInformationProcess();
    if (!ntQuery) {
        info.message = QStringLiteral("无法解析 NtQueryInformationProcess。");
        return info;
    }

    HANDLE process = openProcess(pid, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, &info.message);
    if (!process)
        return info;

    ProcessBasicInfo basic{};
    if (ntQuery(process, kProcessBasicInformation, &basic, sizeof(basic), nullptr) != 0) {
        info.message = QStringLiteral("NtQueryInformationProcess 失败。");
        CloseHandle(process);
        return info;
    }
    info.pebBase = basic.PebBaseAddress;

    // x64 PEB：+0x002 BeingDebugged，+0x010 ImageBaseAddress，+0x018 Ldr，+0x020 ProcessParameters
    struct RemotePeb {
        quint8 inheritedAddressFilled;
        quint8 beingDebugged;
        quint8 padding[6];
        quint64 imageBaseAddress;
        quint64 ldr;
        quint64 processParameters;
    } peb{};

    SIZE_T read = 0;
    if (info.pebBase && ReadProcessMemory(process, reinterpret_cast<LPCVOID>(info.pebBase), &peb, sizeof(peb), &read)) {
        info.imageBase = peb.imageBaseAddress;
        info.ldr = peb.ldr;
        info.processParameters = peb.processParameters;
        info.beingDebugged = peb.beingDebugged;

        // RTL_USER_PROCESS_PARAMETERS：CommandLine 的 UNICODE_STRING 在 +0x070（Windows 10 x64）
        const quint64 params = peb.processParameters;
        if (params) {
            struct UnicodeStringRemote {
                quint16 length;
                quint16 maximumLength;
                quint32 padding;
                quint64 buffer;
            };
            UnicodeStringRemote commandLine{};
            if (ReadProcessMemory(process, reinterpret_cast<LPCVOID>(params + 0x70), &commandLine,
                                  sizeof(commandLine), &read)) {
                info.commandLineLength = commandLine.length;
                info.commandLineBuffer = commandLine.buffer;
                if (commandLine.buffer && commandLine.length > 0 && commandLine.length < 8192) {
                    QByteArray text(static_cast<int>(commandLine.length) + 2, '\0');
                    if (ReadProcessMemory(process, reinterpret_cast<LPCVOID>(commandLine.buffer), text.data(),
                                          static_cast<SIZE_T>(commandLine.length), &read)) {
                        info.commandLine = QString::fromWCharArray(
                            reinterpret_cast<const wchar_t*>(text.constData()),
                            static_cast<int>(commandLine.length / 2));
                    }
                }
            }
        }
        info.ok = true;
        info.message = QStringLiteral("PEB 位于 0x%1").arg(info.pebBase, 0, 16);
    } else {
        info.message = QStringLiteral("读取 PEB 失败：%1").arg(win32ErrorText(GetLastError()));
    }

    CloseHandle(process);
    return info;
}

bool writeProcessMemory(quint32 pid, quint64 address, const QByteArray& bytes, QString* error)
{
    HANDLE process = openProcess(pid, PROCESS_VM_WRITE | PROCESS_VM_OPERATION, error);
    if (!process)
        return false;

    SIZE_T written = 0;
    const bool ok = WriteProcessMemory(process, reinterpret_cast<LPVOID>(address), bytes.constData(),
                                      static_cast<SIZE_T>(bytes.size()), &written) != FALSE;
    if (!ok) {
        if (error)
            *error = QStringLiteral("WriteProcessMemory 失败：%1").arg(win32ErrorText(GetLastError()));
    }
    CloseHandle(process);
    return ok;
}

bool setProcessPebBeingDebugged(quint32 pid, bool value, QString* error)
{
    const PebInfo info = queryProcessPeb(pid);
    if (!info.ok) {
        if (error)
            *error = info.message;
        return false;
    }
    QByteArray byte(1, value ? 1 : 0);
    return writeProcessMemory(pid, info.pebBase + 0x02, byte, error);
}

bool unloadRemoteModule(quint32 pid, quint64 baseAddress, QString* error)
{
    if (baseAddress == 0) {
        if (error)
            *error = QStringLiteral("模块基址不能为 0。");
        return false;
    }

    HANDLE process = openProcess(pid, PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION
                                          | PROCESS_VM_WRITE,
                                 error);
    if (!process)
        return false;

    // 目标进程里的 kernel32!FreeLibrary 地址（x64 下同一份 kernel32 在各进程内基址可能不同，
    // 因此用目标模块枚举解析，而不是直接搬本进程地址）
    quint64 freeLibrary = resolveRemoteExport(pid, QStringLiteral("kernel32.dll"), QStringLiteral("FreeLibrary"),
                                              error);
    if (freeLibrary == 0) {
        CloseHandle(process);
        return false;
    }

    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(
                                           static_cast<quintptr>(freeLibrary)),
                                       reinterpret_cast<LPVOID>(static_cast<quintptr>(baseAddress)), 0, nullptr);
    if (!thread) {
        if (error)
            *error = QStringLiteral("创建远程线程失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(process);
        return false;
    }

    const DWORD wait = WaitForSingleObject(thread, 5000);
    DWORD exitCode = 0;
    bool ok = false;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeThread(thread, &exitCode);
        // FreeLibrary 返回非 0 表示卸载成功；某些进程里模块未找到会返回 0
        ok = exitCode != 0;
    }
    if (!ok && error) {
        *error = wait == WAIT_OBJECT_0
                     ? QStringLiteral("FreeLibrary 返回 0（模块未被卸载，可能仍被引用）")
                     : QStringLiteral("等待远程线程超时");
    }

    CloseHandle(thread);
    CloseHandle(process);
    return ok;
}

} // namespace Sn
