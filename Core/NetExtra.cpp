#include "Core/NetExtra.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStringList>

#include <cstdio>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <windows.h>

#include "Core/Types.h"

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace Sn {

namespace {

QString ipv4Text(const SOCKADDR_INET& address)
{
    if (address.si_family == AF_INET) {
        QHostAddress host(address.Ipv4.sin_addr.S_un.S_addr);
        return host.toString();
    }
    if (address.si_family == AF_INET6) {
        QHostAddress host(reinterpret_cast<const quint8*>(&address.Ipv6.sin6_addr));
        return host.toString();
    }
    return QString();
}

QString macText(const UCHAR* bytes, ULONG length)
{
    if (length < 6)
        return QString();
    QStringList parts;
    for (int i = 0; i < 6; ++i)
        parts << QStringLiteral("%1").arg(bytes[i], 2, 16, QLatin1Char('0')).toUpper();
    return parts.join(QLatin1Char('-'));
}

QString neighborStateText(NL_NEIGHBOR_STATE state)
{
    switch (state) {
    case NlnsUnreachable: return QStringLiteral("不可达");
    case NlnsIncomplete: return QStringLiteral("未完成");
    case NlnsProbe: return QStringLiteral("探测中");
    case NlnsDelay: return QStringLiteral("延迟");
    case NlnsStale: return QStringLiteral("陈旧");
    case NlnsReachable: return QStringLiteral("可达");
    case NlnsPermanent: return QStringLiteral("永久");
    default: return QStringLiteral("状态 %1").arg(static_cast<int>(state));
    }
}

} // namespace

QVector<ArpEntry> queryArpTable(QString* error)
{
    QVector<ArpEntry> entries;

    PMIB_IPNET_TABLE2 table = nullptr;
    if (GetIpNetTable2(AF_UNSPEC, &table) != NO_ERROR) {
        if (error)
            *error = QStringLiteral("GetIpNetTable2 失败：%1").arg(win32ErrorText(GetLastError()));
        return entries;
    }

    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IPNET_ROW2& row = table->Table[i];
        ArpEntry entry;
        entry.address = ipv4Text(row.Address);
        entry.physical = macText(row.PhysicalAddress, 6);
        entry.stateText = neighborStateText(row.State);
        if (row.InterfaceLuid.Value != 0) {
            MIB_IF_ROW2 ifRow{};
            ifRow.InterfaceLuid = row.InterfaceLuid;
            if (GetIfEntry2(&ifRow) == NO_ERROR)
                entry.interfaceAlias = QString::fromWCharArray(ifRow.Alias);
        }
        entries.push_back(entry);
    }

    FreeMibTable(table);
    return entries;
}

QVector<DnsCacheEntry> queryDnsCache(QString* error)
{
    QVector<DnsCacheEntry> entries;

    // DnsGetCacheDataTable 返回的是 DNS 客户端内部缓存节点（不是公开的 DNS_RECORDW），
    // 名称之外字段的布局随版本变化，硬解会读出乱码。这里改走 DnsClient 模块的
    // Get-DnsClientCache：输出稳定、字段明确，拿不到就如实报错，不猜。
    QProcess process;
    process.setProgram(QStringLiteral("powershell.exe"));
    process.setArguments({ QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                          QStringLiteral("-Command"),
                          QStringLiteral("Get-DnsClientCache | Where-Object { $_.Data } | "
                                         "Select-Object Name,Type,Data,TimeToLive | ConvertTo-Json -Compress") });
    process.start();
    if (!process.waitForStarted(3000)) {
        if (error)
            *error = QStringLiteral("无法启动 powershell.exe，无法读取 DNS 客户端缓存。");
        return entries;
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(1000);
        if (error)
            *error = QStringLiteral("读取 DNS 客户端缓存超时（Get-DnsClientCache 没有在 30 秒内返回）。");
        return entries;
    }

    const QByteArray output = process.readAllStandardOutput().trimmed();
    if (output.isEmpty()) {
        const QString stderrText = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
        if (error) {
            *error = stderrText.isEmpty()
                         ? QStringLiteral("Get-DnsClientCache 没有返回任何数据。")
                         : QStringLiteral("Get-DnsClientCache 失败：%1").arg(stderrText.left(200));
        }
        return entries;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(output, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = QStringLiteral("解析 Get-DnsClientCache 输出失败：%1").arg(parseError.errorString());
        return entries;
    }

    QVector<QJsonObject> records;
    if (document.isArray()) {
        for (const QJsonValue& value : document.array()) {
            if (value.isObject())
                records.push_back(value.toObject());
        }
    } else if (document.isObject()) {
        records.push_back(document.object());
    }

    for (const QJsonObject& object : records) {
        DnsCacheEntry entry;
        entry.name = object.value(QStringLiteral("Name")).toString();
        const int type = object.value(QStringLiteral("Type")).toInt();
        switch (type) {
        case 1: entry.typeText = QStringLiteral("A"); break;
        case 28: entry.typeText = QStringLiteral("AAAA"); break;
        case 5: entry.typeText = QStringLiteral("CNAME"); break;
        case 12: entry.typeText = QStringLiteral("PTR"); break;
        case 2: entry.typeText = QStringLiteral("NS"); break;
        case 15: entry.typeText = QStringLiteral("MX"); break;
        case 16: entry.typeText = QStringLiteral("TXT"); break;
        case 6: entry.typeText = QStringLiteral("SOA"); break;
        case 33: entry.typeText = QStringLiteral("SRV"); break;
        case 65: entry.typeText = QStringLiteral("HTTPS"); break;
        default: entry.typeText = QStringLiteral("类型 %1").arg(type); break;
        }
        entry.data = object.value(QStringLiteral("Data")).toString();
        entry.ttl = static_cast<quint32>(qMax<qint64>(0, object.value(QStringLiteral("TimeToLive")).toVariant().toLongLong()));

        if (!entry.name.isEmpty())
            entries.push_back(entry);
        if (entries.size() >= 2000)
            break;
    }

    if (entries.isEmpty() && error)
        *error = QStringLiteral("DNS 客户端缓存当前为空。");
    return entries;
}

IcmpEchoResult pingHost(const QString& host, int timeoutMs)
{
    IcmpEchoResult result;
    const QString trimmed = host.trimmed();
    if (trimmed.isEmpty()) {
        result.message = QStringLiteral("主机为空。");
        return result;
    }

    in_addr address4{};
    IN6_ADDR address6{};
    const QString literal = trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))
                                ? trimmed.mid(1, trimmed.size() - 2)
                                : trimmed;

    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) {
        result.message = QStringLiteral("IcmpCreateFile 失败：%1").arg(win32ErrorText(GetLastError()));
        return result;
    }

    char payload[] = "SudoNative ICMP echo";
    const DWORD payloadSize = sizeof(payload) - 1;
    std::vector<BYTE> replyBuffer(sizeof(ICMP_ECHO_REPLY) + payloadSize + 64, 0);

    if (InetPtonA(AF_INET, literal.toLatin1().constData(), &address4) == 1) {
        const DWORD count = IcmpSendEcho(icmp, address4.S_un.S_addr, payload,
                                         static_cast<WORD>(payloadSize), nullptr, replyBuffer.data(),
                                         static_cast<DWORD>(replyBuffer.size()), static_cast<DWORD>(timeoutMs));
        if (count > 0) {
            auto* reply = reinterpret_cast<ICMP_ECHO_REPLY*>(replyBuffer.data());
            result.ok = reply->Status == IP_SUCCESS;
            result.address = QHostAddress(static_cast<quint32>(reply->Address)).toString();
            result.roundTripMs = reply->RoundTripTime;
            result.ttl = reply->Options.Ttl;
            if (!result.ok)
                result.message = QStringLiteral("ICMP 状态 %1").arg(reply->Status);
        } else {
            result.message = QStringLiteral("无回显应答：%1").arg(win32ErrorText(GetLastError()));
        }
        IcmpCloseHandle(icmp);
        return result;
    }

    if (InetPtonA(AF_INET6, literal.toLatin1().constData(), &address6) == 1) {
        SOCKADDR_IN6 source{};
        source.sin6_family = AF_INET6;
        SOCKADDR_IN6 destination{};
        destination.sin6_family = AF_INET6;
        destination.sin6_addr = address6;
        const DWORD count = Icmp6SendEcho2(icmp, nullptr, nullptr, nullptr, &source, &destination, payload,
                                           static_cast<WORD>(payloadSize), nullptr, replyBuffer.data(),
                                           static_cast<DWORD>(replyBuffer.size()), static_cast<DWORD>(timeoutMs));
        if (count > 0) {
            auto* reply = reinterpret_cast<ICMPV6_ECHO_REPLY*>(replyBuffer.data());
            result.ok = reply->Status == IP_SUCCESS;
            QHostAddress sourceAddress(reinterpret_cast<const quint8*>(&reply->Address));
            result.address = sourceAddress.toString();
            result.roundTripMs = reply->RoundTripTime;
            if (!result.ok)
                result.message = QStringLiteral("ICMPv6 状态 %1").arg(reply->Status);
        } else {
            result.message = QStringLiteral("无回显应答：%1").arg(win32ErrorText(GetLastError()));
        }
        IcmpCloseHandle(icmp);
        return result;
    }

    IcmpCloseHandle(icmp);
    result.message = QStringLiteral("无法解析地址：%1（先输入 IPv4 / IPv6 字面量）").arg(trimmed);
    return result;
}

} // namespace Sn
