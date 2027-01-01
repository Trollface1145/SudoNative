#pragma once

#include <QString>

namespace Sn {

struct FileDeleteResult {
    bool ok = false;
    bool scheduledOnReboot = false;   // 走的是 MOVEFILE_DELAY_UNTIL_REBOOT
    unsigned long win32Error = 0;
    long ntstatus = 0;
    QString message;
};

// Windows 保护目录 / 系统目录判断（%SystemRoot%、System32、WinSxS 等）
QString protectedDirectoryReason(const QString& path);

// 删除目标进程的主程序文件（用户态）：
// 1) NtSetInformationFile(FileDispositionInformationEx) —— 忽略只读属性 + POSIX 语义
// 2) NtSetInformationFile(FileDispositionInformation)
// 3) MoveFileExW(MOVEFILE_DELAY_UNTIL_REBOOT) 兜底
FileDeleteResult deleteImageFile(const QString& path);

} // namespace Sn
