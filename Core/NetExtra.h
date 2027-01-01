#pragma once

#include <QString>
#include <QVector>

namespace Sn {

// ---------------------------------------------------------------- ARP 缓存
struct ArpEntry {
    QString address;          // IPv4 / IPv6
    QString physical;         // MAC
    QString interfaceAlias;
    QString stateText;        // 可达 / 陈旧 / 永久 …
};

QVector<ArpEntry> queryArpTable(QString* error);

// ---------------------------------------------------------------- DNS 缓存
struct DnsCacheEntry {
    QString name;
    QString typeText;   // A / AAAA / CNAME
    QString data;
    quint32 ttl = 0;
};

QVector<DnsCacheEntry> queryDnsCache(QString* error);

// ---------------------------------------------------------------- ICMP
struct IcmpEchoResult {
    bool ok = false;
    QString address;
    quint32 roundTripMs = 0;
    quint8 ttl = 0;
    QString message;
};

// 单个主机 ICMP 回显（IcmpSendEcho2，IPv4 优先，失败再试 IPv6）
IcmpEchoResult pingHost(const QString& host, int timeoutMs = 2000);

} // namespace Sn
