#include "Core/ReadOnlyQueries.h"

#include <QFileInfo>
#include <QHash>

#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/Types.h"

namespace Sn {

namespace {

QString ipv4Text(DWORD address)
{
    IN_ADDR addr{};
    addr.S_un.S_addr = address;
    wchar_t buffer[INET_ADDRSTRLEN] = {};
    if (InetNtopW(AF_INET, &addr, buffer, INET_ADDRSTRLEN))
        return QString::fromWCharArray(buffer);
    return QStringLiteral("0.0.0.0");
}

QString ipv6Text(const UCHAR* address)
{
    IN6_ADDR addr{};
    memcpy(addr.u.Byte, address, 16);
    wchar_t buffer[INET6_ADDRSTRLEN] = {};
    if (InetNtopW(AF_INET6, &addr, buffer, INET6_ADDRSTRLEN))
        return QString::fromWCharArray(buffer);
    return QStringLiteral("::");
}

QString tcpStateText(DWORD state)
{
    switch (state) {
    case MIB_TCP_STATE_CLOSED:      return QStringLiteral("已关闭");
    case MIB_TCP_STATE_LISTEN:      return QStringLiteral("监听");
    case MIB_TCP_STATE_SYN_SENT:    return QStringLiteral("SYN 已发送");
    case MIB_TCP_STATE_SYN_RCVD:    return QStringLiteral("SYN 已接收");
    case MIB_TCP_STATE_ESTAB:       return QStringLiteral("已建立");
    case MIB_TCP_STATE_FIN_WAIT1:   return QStringLiteral("FIN 等待 1");
    case MIB_TCP_STATE_FIN_WAIT2:   return QStringLiteral("FIN 等待 2");
    case MIB_TCP_STATE_CLOSE_WAIT:  return QStringLiteral("关闭等待");
    case MIB_TCP_STATE_CLOSING:     return QStringLiteral("正在关闭");
    case MIB_TCP_STATE_LAST_ACK:    return QStringLiteral("最后确认");
    case MIB_TCP_STATE_TIME_WAIT:   return QStringLiteral("时间等待");
    case MIB_TCP_STATE_DELETE_TCB:  return QStringLiteral("删除 TCB");
    default:                        return QString::number(state);
    }
}

QHash<quint32, QString> snapshotProcessNames()
{
    QHash<quint32, QString> names;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return names;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            names.insert(entry.th32ProcessID, QString::fromWCharArray(entry.szExeFile));
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return names;
}

} // namespace

QVector<KernelModuleEntry> queryKernelModules(QString* error)
{
    QVector<KernelModuleEntry> modules;
    if (error)
        error->clear();

    const DWORD needed = 1024 * 64;
    QVector<LPVOID> addresses(static_cast<int>(needed / sizeof(LPVOID)), nullptr);
    DWORD bytesNeeded = 0;
    if (!EnumDeviceDrivers(addresses.data(), static_cast<DWORD>(addresses.size() * sizeof(LPVOID)), &bytesNeeded)) {
        if (error)
            *error = QStringLiteral("EnumDeviceDrivers 失败：%1").arg(win32ErrorText(GetLastError()));
        return modules;
    }

    const int count = static_cast<int>(bytesNeeded / sizeof(LPVOID));
    for (int i = 0; i < count; ++i) {
        KernelModuleEntry entry;
        entry.baseAddress = reinterpret_cast<quint64>(addresses[static_cast<qsizetype>(i)]);

        wchar_t baseName[MAX_PATH] = {};
        if (GetDeviceDriverBaseNameW(addresses[static_cast<qsizetype>(i)], baseName, MAX_PATH))
            entry.baseName = QString::fromWCharArray(baseName);

        wchar_t fullPath[MAX_PATH] = {};
        if (GetDeviceDriverFileNameW(addresses[static_cast<qsizetype>(i)], fullPath, MAX_PATH))
            entry.fullPath = QString::fromWCharArray(fullPath);

        // EnumDeviceDrivers 不返回镜像大小；按驱动文件大小补一个只读近似值。
        // 取不到就保持 0（UI 显示 0 B），绝不用别的模块大小顶替。
        if (!entry.fullPath.isEmpty()) {
            QString filePath = entry.fullPath;
            if (filePath.startsWith(QStringLiteral("\\??\\")))
                filePath.remove(0, 4);
            if (filePath.startsWith(QStringLiteral("\\SystemRoot"), Qt::CaseInsensitive)) {
                const QString root = qEnvironmentVariable("SystemRoot");
                filePath = root + filePath.mid(11); // 去掉 "\SystemRoot"，保留后面的 "\System32\..."
            }
            const QFileInfo info(filePath);
            if (info.exists() && info.size() > 0)
                entry.imageSize = quint64(info.size());
        }

        if (entry.baseName.isEmpty() && entry.fullPath.isEmpty())
            continue;
        modules.append(entry);
    }
    return modules;
}

QVector<TcpConnectionEntry> queryTcpConnections(QString* error)
{
    QVector<TcpConnectionEntry> connections;
    if (error)
        error->clear();

    const QHash<quint32, QString> names = snapshotProcessNames();

    // IPv4
    DWORD size = 0;
    DWORD result = GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
    if (result == ERROR_INSUFFICIENT_BUFFER && size > 0) {
        QByteArray buffer(static_cast<int>(size), 0);
        result = GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
        if (result == ERROR_SUCCESS) {
            const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.constData());
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const MIB_TCPROW_OWNER_PID& row = table->table[i];
                TcpConnectionEntry entry;
                entry.protocol = QStringLiteral("TCPv4");
                entry.localAddress = ipv4Text(row.dwLocalAddr);
                entry.localPort = static_cast<quint16>(ntohs(static_cast<u_short>(row.dwLocalPort)));
                entry.remoteAddress = ipv4Text(row.dwRemoteAddr);
                entry.remotePort = static_cast<quint16>(ntohs(static_cast<u_short>(row.dwRemotePort)));
                entry.state = tcpStateText(row.dwState);
                entry.pid = row.dwOwningPid;
                entry.processName = names.value(entry.pid);
                connections.append(entry);
            }
        }
    }

    // IPv6
    size = 0;
    result = GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0);
    if (result == ERROR_INSUFFICIENT_BUFFER && size > 0) {
        QByteArray buffer(static_cast<int>(size), 0);
        result = GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0);
        if (result == ERROR_SUCCESS) {
            const auto* table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(buffer.constData());
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const MIB_TCP6ROW_OWNER_PID& row = table->table[i];
                TcpConnectionEntry entry;
                entry.protocol = QStringLiteral("TCPv6");
                entry.localAddress = ipv6Text(row.ucLocalAddr);
                entry.localPort = static_cast<quint16>(ntohs(row.dwLocalPort));
                entry.remoteAddress = ipv6Text(row.ucRemoteAddr);
                entry.remotePort = static_cast<quint16>(ntohs(row.dwRemotePort));
                entry.state = tcpStateText(row.dwState);
                entry.pid = row.dwOwningPid;
                entry.processName = names.value(entry.pid);
                connections.append(entry);
            }
        }
    }

    if (connections.isEmpty() && error)
        *error = QStringLiteral("未取得 TCP 连接摘要（可能无网络栈或权限受限）。");
    return connections;
}

QString queryProcessName(quint32 pid)
{
    return snapshotProcessNames().value(pid);
}

} // namespace Sn
