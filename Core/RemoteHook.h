#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace Sn {

struct RemoteModule {
    QString name;
    QString path;
    quint64 base = 0;
    quint64 size = 0;
};

struct PatchOutcome {
    bool ok = false;
    QString message;
    quint64 address = 0;
    QByteArray originalBytes;   // 用于回滚
    QByteArray patchedBytes;
};

// 枚举目标进程已加载模块（用于挑选 Hook 目标）
QVector<RemoteModule> enumerateRemoteModules(quint32 pid, QString* error);

// 在目标模块里解析导出函数地址（解析远端 PE 导出表，支持转发导出）
quint64 resolveRemoteExport(quint32 pid, const QString& moduleName, const QString& exportName,
                            QString* error);

// 把一段机器码写入目标进程地址（先 VirtualProtectEx 放开写权限，写完恢复并 FlushInstructionCache）
// 该函数只负责“写”，回滚需要的原始字节通过 PatchOutcome::originalBytes 返回。
PatchOutcome writeRemoteCode(quint32 pid, quint64 address, const QByteArray& code);

// 安装跳板式 inline Hook：在 address 处写入 `FF 25 00 00 00 00 <8 字节目标地址>`，
// 目标必须是 x64 进程（16 字节对齐的 14 字节补丁）。
PatchOutcome installInlineJump(quint32 pid, quint64 address, quint64 destination);

// 回滚：把原始字节写回去
bool restoreRemoteCode(quint32 pid, quint64 address, const QByteArray& original, QString* error);

// 解析十六进制字节串（支持空格、逗号、0x 前缀、连续写法）；失败返回空
QByteArray parseHexBytes(const QString& text, QString* error);

// 解析地址表达式：`0x1234abcd`、`1234`（十进制/十六进制自动判断）
bool parseAddress(const QString& text, quint64* out);

} // namespace Sn
