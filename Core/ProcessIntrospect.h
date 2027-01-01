#pragma once

#include <QString>
#include <QStringList>

#include "Core/RemoteHook.h"

namespace Sn {

// ---------------------------------------------------------------- 进程令牌
struct TokenInfo {
    bool ok = false;
    QString user;            // DOMAIN\user
    QString sid;
    QString integrity;       // 完整性级别
    QString elevationType;   // 令牌类型（主令牌 / 模拟令牌）
    QString elevation;       // 是否已提升
    QString sessionId;
    QString tokenType;       // 主令牌 / 模拟令牌
    QStringList privileges;  // 特权名 + 状态
    int groupCount = 0;
    QString message;
};

TokenInfo queryProcessToken(quint32 pid);

// ---------------------------------------------------------------- PEB
struct PebInfo {
    bool ok = false;
    quint64 pebBase = 0;
    quint64 imageBase = 0;
    quint64 ldr = 0;
    quint64 processParameters = 0;
    quint64 commandLineBuffer = 0;
    quint32 commandLineLength = 0;
    quint32 beingDebugged = 0;
    QString commandLine;
    QString message;
};

PebInfo queryProcessPeb(quint32 pid);

// 修改 PEB->BeingDebugged（1 = 让目标认为自己在被调试；0 = 清掉调试标记）
bool setProcessPebBeingDebugged(quint32 pid, bool value, QString* error);

// 修改 PEB 里某个字段（address = 目标进程内的绝对地址）
bool writeProcessMemory(quint32 pid, quint64 address, const QByteArray& bytes, QString* error);

// ---------------------------------------------------------------- 模块
// 远程卸载模块：CreateRemoteThread 调目标进程里的 FreeLibrary(base)（x64）
bool unloadRemoteModule(quint32 pid, quint64 baseAddress, QString* error);

} // namespace Sn
