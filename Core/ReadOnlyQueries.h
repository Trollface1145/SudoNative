#pragma once

#include <QString>
#include <QVector>

namespace Sn {

struct KernelModuleEntry {
    QString baseName;       // 驱动文件名（如 ntfs.sys）
    QString fullPath;       // 完整路径，取不到为空
    quint64 baseAddress = 0;
    quint64 imageSize = 0;
};

struct TcpConnectionEntry {
    QString protocol;       // TCPv4 / TCPv6
    QString localAddress;
    quint16 localPort = 0;
    QString remoteAddress;
    quint16 remotePort = 0;
    QString state;          // 本地化状态文本
    quint32 pid = 0;
    QString processName;
};

// 只读：枚举已加载的内核模块（EnumDeviceDrivers）。
QVector<KernelModuleEntry> queryKernelModules(QString* error = nullptr);

// 只读：枚举 TCP 连接摘要（GetExtendedTcpTable，IPv4 + IPv6）。
QVector<TcpConnectionEntry> queryTcpConnections(QString* error = nullptr);

// 只读：进程 PID -> 映像名（来自 Toolhelp 快照）
QString queryProcessName(quint32 pid);

} // namespace Sn
