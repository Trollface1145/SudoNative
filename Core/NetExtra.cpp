#include "Core/NetExtra.h"

#include <QHostAddress>
#include <QStringList>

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

    // DnsGetCacheDataTable 未在头文件导出，运行时取地址
    HMODULE dnsapi = LoadLibraryW(L"dnsapi.dll");
    if (!dnsapi) {
        if (error)
            *error = QStringLiteral("无法加载 dnsapi.dll：%1").arg(win32ErrorText(GetLastError()));
        return entries;
    }

    struct DnsRecordStub {
        struct DnsRecordStub* next;
        WORD wType;
        WORD wDataLength;
        DWORD dwFlags;
        DWORD dwTtl;
        DWORD dwReserved;
        void* Data;
    };
    using DnsGetCacheDataTableFn = BOOL(WINAPI*)(void*);
    auto getTable = reinterpret_cast<DnsGetCacheDataTableFn>(reinterpret_cast<void*>(
        GetProcAddress(dnsapi, "DnsGetCacheDataTable")));
    if (!getTable) {
        if (error)
            *error = QStringLiteral("dnsapi.dll 没有导出 DnsGetCacheDataTable。");
        FreeLibrary(dnsapi);
        return entries;
    }

    DnsRecordStub* record = nullptr;
    if (!getTable(&record)) {
        if (error)
            *error = QStringLiteral("DnsGetCacheDataTable 返回失败：%1").arg(win32ErrorText(GetLastError()));
        FreeLibrary(dnsapi);
        return entries;
    }

    for (DnsRecordStub* current = record; current; current = current->next) {
        DnsCacheEntry entry;
        entry.ttl = current->dwTtl;

        // DNS_RECORDW 头部之后是 wszName
        const wchar_t* name = reinterpret_cast<const wchar_t*>(reinterpret_cast<const BYTE*>(current) + 0x28);
        entry.name = QString::fromWCharArray(name);

        switch (current->wType) {
        case 1: {
            entry.typeText = QStringLiteral("A");
            if (current->Data) {
                QHostAddress host(*reinterpret_cast<const quint32*>(current->Data));
                entry.data = host.toString();
            }
            break;
        }
        case 28: {
            entry.typeText = QStringLiteral("AAAA");
            if (current->Data) {
                QHostAddress host(reinterpret_cast<const quint8*>(current->Data));
                entry.data = host.toString();
            }
            break;
        }
        case 5: {
            entry.typeText = QStringLiteral("CNAME");
            if (current->Data) {
                const DnsRecordStub* target = reinterpret_cast<const DnsRecordStub*>(current->Data);
                const wchar_t* targetName =
                    reinterpret_cast<const wchar_t*>(reinterpret_cast<const BYTE*>(target) + 0x28);
                entry.data = QString::fromWCharArray(targetName);
            }
            break;
        }
        default:
            entry.typeText = QStringLiteral("类型 %1").arg(current->wType);
            break;
        }

        if (!entry.name.isEmpty())
            entries.push_back(entry);
        if (entries.size() >= 2000)
            break;
    }

    FreeLibrary(dnsapi);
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
