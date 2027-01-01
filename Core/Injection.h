#pragma once

#include <QString>

namespace Sn {

struct InjectResult {
    bool ok = false;
    QString message;
    quint32 remoteThreadId = 0;
    quint64 moduleBase = 0;
};

// 远程注入 DLL（OpenProcess → VirtualAllocEx → WriteProcessMemory → CreateRemoteThread(LoadLibraryW)）
// 需要管理员 + SeDebugPrivilege；目标与自身的位数必须一致（x64 宿主只能注入 x64 进程）。
InjectResult injectDll(quint32 pid, const QString& dllPath);

// 从目标进程卸载已注入的 DLL（CreateRemoteThread(FreeLibrary)）
InjectResult ejectDll(quint32 pid, const QString& dllPath);

// 目标进程的位数描述：x64 / x86 / ARM64 / 未知
QString remoteProcessArchitecture(quint32 pid);

} // namespace Sn
