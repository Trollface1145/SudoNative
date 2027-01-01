#include "Core/NativeApi.h"

#include <QByteArray>
#include <QSettings>

#include <windows.h>
#include <winternl.h>

namespace Sn {
namespace NativeApi {

namespace {

constexpr ULONG kSystemCodeIntegrityInformation = 103;

struct CodeIntegrityInfo {
    ULONG Length;
    ULONG CodeIntegrityOptions;
};

bool queryIntegrityFlags(ULONG* flags)
{
    *flags = 0;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return false;
    using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
    const auto fn = reinterpret_cast<NtQuerySystemInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQuerySystemInformation")));
    if (!fn)
        return false;

    CodeIntegrityInfo info{};
    info.Length = sizeof(info);
    ULONG returned = 0;
    // SystemCodeIntegrityInformation 期望的是 SYSTEM_CODEINTEGRITY_INFORMATION 结构
    if (fn(kSystemCodeIntegrityInformation, &info, sizeof(info), &returned) != 0)
        return false;
    *flags = info.CodeIntegrityOptions;
    return true;
}

} // namespace

QString ntstatusText(long status)
{
    switch (static_cast<unsigned long>(status)) {
    case 0x00000000UL: return QStringLiteral("STATUS_SUCCESS（成功）");
    case 0xC0000001UL: return QStringLiteral("STATUS_UNSUCCESSFUL（操作未成功）");
    case 0xC0000005UL: return QStringLiteral("STATUS_ACCESS_VIOLATION（内存访问冲突）");
    case 0xC0000008UL: return QStringLiteral("STATUS_INVALID_HANDLE（句柄无效）");
    case 0xC000000DUL: return QStringLiteral("STATUS_INVALID_PARAMETER（参数无效）");
    case 0xC0000022UL: return QStringLiteral("STATUS_ACCESS_DENIED（拒绝访问）");
    case 0xC0000023UL: return QStringLiteral("STATUS_BUFFER_TOO_SMALL（缓冲区不足）");
    case 0xC0000034UL: return QStringLiteral("STATUS_OBJECT_NAME_NOT_FOUND（对象名不存在）");
    case 0xC0000035UL: return QStringLiteral("STATUS_OBJECT_NAME_COLLISION（对象名冲突）");
    case 0xC0000043UL: return QStringLiteral("STATUS_SHARING_VIOLATION（文件被占用）");
    case 0xC0000056UL: return QStringLiteral("STATUS_DELETE_PENDING（删除已挂起）");
    case 0xC000007AUL: return QStringLiteral("STATUS_PROCEDURE_NOT_FOUND（例程不存在）");
    case 0xC00000BBUL: return QStringLiteral("STATUS_NOT_SUPPORTED（不支持）");
    case 0xC0000101UL: return QStringLiteral("STATUS_DIRECTORY_NOT_EMPTY（目录非空）");
    case 0xC0000142UL: return QStringLiteral("STATUS_DLL_INIT_FAILED（DLL 初始化失败）");
    case 0xC0000225UL: return QStringLiteral("STATUS_NOT_FOUND（对象不存在）");
    case 0xC0000409UL: return QStringLiteral("STATUS_STACK_BUFFER_OVERRUN（栈缓冲区溢出）");
    default:
        break;
    }
    return QStringLiteral("0x%1").arg(QString::number(static_cast<unsigned long>(status), 16).toUpper()
                                     .rightJustified(8, QLatin1Char('0')));
}

bool testSigningEnabled()
{
    ULONG flags = 0;
    if (!queryIntegrityFlags(&flags))
        return false;
    // CODEINTEGRITY_OPTION_TESTSIGN = 0x00000002
    return (flags & 0x00000002UL) != 0;
}

bool secureBootEnabled()
{
    QSettings state(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State"),
                    QSettings::NativeFormat);
    return state.value(QStringLiteral("UEFISecureBootEnabled"), 0).toInt() != 0;
}

bool hvciEnabled()
{
    // 先看运行时的代码完整性选项：只有内核真的在用 HVCI 才算开启
    // （注册表里的 Enabled=1 只表示“配置意图”，虚拟机/未启用 VBS 时并不会拦截驱动）
    ULONG flags = 0;
    if (queryIntegrityFlags(&flags)) {
        constexpr ULONG kHvciKmciEnabled = 0x00020000UL;
        constexpr ULONG kHvciKmciAudit = 0x00040000UL;
        constexpr ULONG kHvciKmciStrict = 0x00080000UL;
        constexpr ULONG kHvciIum = 0x00200000UL;
        if ((flags & (kHvciKmciEnabled | kHvciKmciAudit | kHvciKmciStrict | kHvciIum)) != 0)
            return true;
        // 查询成功且没有任何 HVCI 位：运行时确实没开
        return false;
    }

    // 查询失败才退回注册表判断
    QSettings state(
        QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\"
                       "HypervisorEnforcedCodeIntegrity"),
        QSettings::NativeFormat);
    return state.value(QStringLiteral("Enabled"), 0).toInt() != 0;
}

bool debugPrivilegeEnabled()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;

    DWORD size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    bool enabled = false;
    if (size > 0) {
        QByteArray buffer(static_cast<int>(size), 0);
        if (GetTokenInformation(token, TokenPrivileges, buffer.data(), size, &size)) {
            LUID luid{};
            if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
                const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.constData());
                for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
                    const LUID_AND_ATTRIBUTES& entry = privileges->Privileges[i];
                    if (entry.Luid.LowPart == luid.LowPart && entry.Luid.HighPart == luid.HighPart) {
                        enabled = (entry.Attributes & SE_PRIVILEGE_ENABLED) != 0;
                        break;
                    }
                }
            }
        }
    }
    CloseHandle(token);
    return enabled;
}

} // namespace NativeApi
} // namespace Sn
