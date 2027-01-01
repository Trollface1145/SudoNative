#include "Core/FileActions.h"

#include <QDir>
#include <QFileInfo>

#include <string>

#include <windows.h>

#include "Core/NativeApi.h"
#include "Core/Types.h"

namespace Sn {

namespace {

constexpr ULONG kFileDispositionInformation = 13;
constexpr ULONG kFileDispositionInformationEx = 64;

constexpr ULONG kFileDispositionFlagDelete = 0x00000001;
constexpr ULONG kFileDispositionFlagPosixSemantics = 0x00000002;
constexpr ULONG kFileDispositionFlagForceImageSectionCheck = 0x00000004;
constexpr ULONG kFileDispositionFlagIgnoreReadonlyAttribute = 0x00000010;

struct SnIoStatusBlock {
    union {
        LONG Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
};

struct SnFileDispositionInfo {
    BOOLEAN DeleteFile;
};

struct SnFileDispositionInfoEx {
    ULONG Flags;
};

using NtSetInformationFileFn = LONG(NTAPI*)(HANDLE, SnIoStatusBlock*, PVOID, ULONG, ULONG);

NtSetInformationFileFn ntSetInformationFile()
{
    static NtSetInformationFileFn fn = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll)
            fn = reinterpret_cast<NtSetInformationFileFn>(
                reinterpret_cast<void*>(GetProcAddress(ntdll, "NtSetInformationFile")));
    }
    return fn;
}

QString normalizedLower(const QString& path)
{
    QString value = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    return value.toLower();
}

QString systemRootLower()
{
    wchar_t buffer[MAX_PATH] = {};
    const UINT length = GetWindowsDirectoryW(buffer, MAX_PATH);
    if (length == 0)
        return QString();
    return QString::fromWCharArray(buffer, static_cast<int>(length)).toLower();
}

bool startsWithDirectory(const QString& path, const QString& directory)
{
    if (directory.isEmpty())
        return false;
    return path == directory || path.startsWith(directory + QLatin1Char('\\'));
}

} // namespace

QString protectedDirectoryReason(const QString& path)
{
    if (path.trimmed().isEmpty())
        return QStringLiteral("路径为空，无法判断。");

    const QString trimmed = path.trimmed();
    if (trimmed.startsWith(QStringLiteral("\\\\?\\")) || trimmed.startsWith(QStringLiteral("\\\\.\\")))
        return QStringLiteral("不支持设备路径 / 扩展路径前缀，请在普通路径上重试。");

    const QString lower = normalizedLower(path);
    const QString root = systemRootLower();
    if (startsWithDirectory(lower, root))
        return QStringLiteral("目标是 Windows 系统目录下的文件（%1），拒绝删除。").arg(root);

    const QString programFiles = normalizedLower(qEnvironmentVariable("ProgramFiles"));
    if (!programFiles.isEmpty() && startsWithDirectory(lower, programFiles))
        return QStringLiteral("目标是 Program Files 下的文件，属于受保护安装目录，拒绝删除。");

    const QString programFilesX86 = normalizedLower(qEnvironmentVariable("ProgramFiles(x86)"));
    if (!programFilesX86.isEmpty() && startsWithDirectory(lower, programFilesX86))
        return QStringLiteral("目标是 Program Files (x86) 下的文件，属于受保护安装目录，拒绝删除。");

    if (lower.startsWith(QStringLiteral("\\\\?\\")))
        return QStringLiteral("不支持设备路径前缀，请在普通路径上重试。");

    return QString();
}

FileDeleteResult deleteImageFile(const QString& path)
{
    FileDeleteResult result;

    if (path.trimmed().isEmpty()) {
        result.message = QStringLiteral("目标进程路径不可用（可能被拒绝访问）。");
        return result;
    }
    if (!QFileInfo::exists(path)) {
        result.win32Error = ERROR_FILE_NOT_FOUND;
        result.message = QStringLiteral("文件不存在：%1").arg(path);
        return result;
    }

    const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();

    HANDLE file = CreateFileW(nativePath.c_str(), DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开文件失败（可能被占用或无权限）：%1")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    const NtSetInformationFileFn setInfo = ntSetInformationFile();
    if (setInfo) {
        SnIoStatusBlock iosb{};
        SnFileDispositionInfoEx ex{};
        ex.Flags = kFileDispositionFlagDelete | kFileDispositionFlagPosixSemantics
                   | kFileDispositionFlagIgnoreReadonlyAttribute | kFileDispositionFlagForceImageSectionCheck;
        LONG status = setInfo(file, &iosb, &ex, sizeof(ex), kFileDispositionInformationEx);
        if (status == 0) {
            CloseHandle(file);
            result.ok = true;
            result.ntstatus = 0;
            result.message = QStringLiteral("已通过 FileDispositionInformationEx 删除文件。");
            return result;
        }
        result.ntstatus = status;

        SnFileDispositionInfo basic{};
        basic.DeleteFile = TRUE;
        status = setInfo(file, &iosb, &basic, sizeof(basic), kFileDispositionInformation);
        if (status == 0) {
            CloseHandle(file);
            result.ok = true;
            result.ntstatus = 0;
            result.message = QStringLiteral("已通过 FileDispositionInformation 删除文件。");
            return result;
        }
        result.ntstatus = status;
    }

    CloseHandle(file);
    result.win32Error = GetLastError();

    // 兜底：重启后删除
    if (MoveFileExW(nativePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) {
        result.ok = true;
        result.scheduledOnReboot = true;
        result.message = QStringLiteral("直接删除失败（NTSTATUS %1），已登记为“重启后删除”（MOVEFILE_DELAY_UNTIL_REBOOT）。")
                             .arg(NativeApi::ntstatusText(result.ntstatus));
        return result;
    }

    result.win32Error = GetLastError();
    result.message = QStringLiteral("删除失败：NTSTATUS %1 / %2")
                         .arg(NativeApi::ntstatusText(result.ntstatus), win32ErrorText(result.win32Error));
    return result;
}

} // namespace Sn
