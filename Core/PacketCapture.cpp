#include "Core/PacketCapture.h"

#include <QAbstractSocket>
#include <QDateTime>
#include <QHostAddress>
#include <QStringList>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>

namespace Sn {

namespace {

constexpr int kMaxQueue = 4000;

QString winError(int code)
{
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                                            | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, static_cast<DWORD>(code), 0,
                                        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    QString text = length ? QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed()
                          : QStringLiteral("错误码 %1").arg(code);
    if (buffer)
        LocalFree(buffer);
    return text;
}

QString hexDump(const QByteArray& data, int limit)
{
    const int count = qMin(data.size(), limit);
    QStringList lines;
    for (int offset = 0; offset < count; offset += 16) {
        QString hex;
        QString ascii;
        for (int index = offset; index < offset + 16 && index < count; ++index) {
            const quint8 byte = static_cast<quint8>(data.at(index));
            hex += QStringLiteral("%1 ").arg(byte, 2, 16, QLatin1Char('0')).toUpper();
            ascii += (byte >= 0x20 && byte < 0x7F) ? QLatin1Char(static_cast<char>(byte)) : QLatin1Char('.');
        }
        lines << QStringLiteral("%1  %2 |%3|")
                     .arg(offset, 4, 16, QLatin1Char('0'))
                     .arg(hex.leftJustified(48, QLatin1Char(' ')))
                     .arg(ascii);
    }
    if (data.size() > count)
        lines << QStringLiteral("… 共 %1 字节，仅显示前 %2 字节").arg(data.size()).arg(count);
    return lines.join(QLatin1Char('\n'));
}

QString tcpFlagsText(quint8 flags)
{
    static const struct { quint8 bit; const char* text; } table[] = {
        { 0x01, "FIN" }, { 0x02, "SYN" }, { 0x04, "RST" }, { 0x08, "PSH" },
        { 0x10, "ACK" }, { 0x20, "URG" }, { 0x40, "ECE" }, { 0x80, "CWR" },
    };
    QStringList parts;
    for (const auto& entry : table) {
        if (flags & entry.bit)
            parts << QString::fromLatin1(entry.text);
    }
    return parts.isEmpty() ? QStringLiteral("无标志") : parts.join(QLatin1Char('|'));
}

QString dnsQuestionName(const QByteArray& payload)
{
    // 只解析单个问题名的标签序列，遇到压缩指针 / 越界就停
    if (payload.size() < 13)
        return QString();
    QStringList labels;
    int offset = 12;
    while (offset < payload.size()) {
        const int length = static_cast<quint8>(payload.at(offset));
        if (length == 0 || length > 63 || offset + 1 + length > payload.size())
            break;
        labels << QString::fromLatin1(payload.mid(offset + 1, length));
        offset += length + 1;
        if (labels.size() > 16)
            break;
    }
    return labels.join(QLatin1Char('.'));
}

bool looksTextual(const QByteArray& data)
{
    if (data.isEmpty())
        return false;
    const int sample = qMin(data.size(), 256);
    int printable = 0;
    for (int index = 0; index < sample; ++index) {
        const quint8 byte = static_cast<quint8>(data.at(index));
        if ((byte >= 0x20 && byte < 0x7F) || byte == '\r' || byte == '\n' || byte == '\t')
            ++printable;
    }
    return printable * 100 / sample >= 92;
}

QString httpHint(const QByteArray& payload)
{
    static const char* methods[] = { "GET ", "POST ", "PUT ", "HEAD ", "DELETE ", "OPTIONS ", "PATCH ", "CONNECT " };
    for (const char* method : methods) {
        if (payload.startsWith(method)) {
            const int end = payload.indexOf("\r\n");
            const QByteArray line = (end > 0) ? payload.left(end) : payload.left(120);
            return QStringLiteral("HTTP 请求：%1").arg(QString::fromLatin1(line));
        }
    }
    if (payload.startsWith("HTTP/")) {
        const int end = payload.indexOf("\r\n");
        const QByteArray line = (end > 0) ? payload.left(end) : payload.left(120);
        return QStringLiteral("HTTP 响应：%1").arg(QString::fromLatin1(line));
    }
    return QString();
}

} // namespace

QVector<CaptureInterface> listCaptureInterfaces(QString* error)
{
    QVector<CaptureInterface> interfaces;

    ULONG size = 16 * 1024;
    QByteArray buffer(static_cast<int>(size), 0);
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                        reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(static_cast<int>(size));
        result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR) {
        if (error)
            *error = QStringLiteral("枚举网卡失败：%1").arg(winError(static_cast<int>(result)));
        return interfaces;
    }

    for (IP_ADAPTER_ADDRESSES* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter;
         adapter = adapter->Next) {
        if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        QString address;
        for (IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress; unicast;
             unicast = unicast->Next) {
            if (!unicast->Address.lpSockaddr || unicast->Address.lpSockaddr->sa_family != AF_INET)
                continue;
            const auto* v4 = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
            char text[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &v4->sin_addr, text, sizeof(text))) {
                address = QString::fromLatin1(text);
                break;
            }
        }
        if (address.isEmpty())
            continue;
        CaptureInterface entry;
        entry.name = QString::fromWCharArray(adapter->Description);
        entry.alias = QString::fromWCharArray(adapter->FriendlyName);
        entry.address = address;
        interfaces.push_back(entry);
    }

    if (interfaces.isEmpty() && error)
        *error = QStringLiteral("没有找到可用的 IPv4 网卡地址。");
    return interfaces;
}

quint16 computeIpChecksum(const quint8* data, int length)
{
    quint32 sum = 0;
    for (int index = 0; index + 1 < length; index += 2)
        sum += (static_cast<quint32>(data[index]) << 8) | data[index + 1];
    if (length & 1)
        sum += static_cast<quint32>(data[length - 1]) << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<quint16>(~sum & 0xFFFF);
}

CapturedPacket decodeIpv4Packet(const QByteArray& raw, quint32 serial)
{
    CapturedPacket packet;
    packet.serial = serial;
    packet.timestampMs = QDateTime::currentMSecsSinceEpoch();
    packet.raw = raw;
    if (raw.size() < 20)
        return packet;

    const auto* bytes = reinterpret_cast<const quint8*>(raw.constData());
    const int version = bytes[0] >> 4;
    const int headerLength = (bytes[0] & 0x0F) * 4;
    if (version != 4 || headerLength < 20 || headerLength > raw.size())
        return packet;

    packet.ipHeaderLength = headerLength;
    const quint16 totalLength = static_cast<quint16>((bytes[2] << 8) | bytes[3]);
    packet.ipLength = totalLength > 0 ? totalLength : static_cast<quint16>(raw.size());
    packet.ttl = bytes[8];
    packet.protocol = bytes[9];
    packet.sourceAddress = QHostAddress(static_cast<quint32>((static_cast<quint32>(bytes[12]) << 24)
                                                             | (static_cast<quint32>(bytes[13]) << 16)
                                                             | (static_cast<quint32>(bytes[14]) << 8) | bytes[15]))
                               .toString();
    packet.destinationAddress = QHostAddress(
                                    static_cast<quint32>((static_cast<quint32>(bytes[16]) << 24)
                                                         | (static_cast<quint32>(bytes[17]) << 16)
                                                         | (static_cast<quint32>(bytes[18]) << 8) | bytes[19]))
                                    .toString();

    const int available = qMin<int>(raw.size(), packet.ipLength);
    const int bodyLength = qMax(0, available - headerLength);
    const QByteArray body = raw.mid(headerLength, bodyLength);

    switch (packet.protocol) {
    case 6: { // TCP
        packet.protocolText = QStringLiteral("TCP");
        if (body.size() >= 20) {
            const int dataOffset = (static_cast<quint8>(body.at(12)) >> 4) * 4;
            packet.transportHeaderLength = qBound(20, dataOffset, body.size());
            packet.sourcePort = static_cast<quint16>((static_cast<quint8>(body.at(0)) << 8)
                                                     | static_cast<quint8>(body.at(1)));
            packet.destinationPort = static_cast<quint16>((static_cast<quint8>(body.at(2)) << 8)
                                                          | static_cast<quint8>(body.at(3)));
            const quint32 seq = (static_cast<quint32>(static_cast<quint8>(body.at(4))) << 24)
                                | (static_cast<quint32>(static_cast<quint8>(body.at(5))) << 16)
                                | (static_cast<quint32>(static_cast<quint8>(body.at(6))) << 8)
                                | static_cast<quint8>(body.at(7));
            const quint32 ack = (static_cast<quint32>(static_cast<quint8>(body.at(8))) << 24)
                                | (static_cast<quint32>(static_cast<quint8>(body.at(9))) << 16)
                                | (static_cast<quint32>(static_cast<quint8>(body.at(10))) << 8)
                                | static_cast<quint8>(body.at(11));
            packet.flagsText = tcpFlagsText(static_cast<quint8>(body.at(13)));
            packet.payload = body.mid(packet.transportHeaderLength);
            packet.analysis = QStringLiteral("TCP 序号 %1 · 确认号 %2 · 窗口 %3 · 标志 %4")
                                  .arg(seq)
                                  .arg(ack)
                                  .arg((static_cast<quint8>(body.at(14)) << 8) | static_cast<quint8>(body.at(15)))
                                  .arg(packet.flagsText);
        }
        break;
    }
    case 17: { // UDP
        packet.protocolText = QStringLiteral("UDP");
        if (body.size() >= 8) {
            packet.transportHeaderLength = 8;
            packet.sourcePort = static_cast<quint16>((static_cast<quint8>(body.at(0)) << 8)
                                                     | static_cast<quint8>(body.at(1)));
            packet.destinationPort = static_cast<quint16>((static_cast<quint8>(body.at(2)) << 8)
                                                          | static_cast<quint8>(body.at(3)));
            packet.payload = body.mid(8);
            packet.analysis = QStringLiteral("UDP 长度 %1")
                                  .arg((static_cast<quint8>(body.at(4)) << 8) | static_cast<quint8>(body.at(5)));
        }
        break;
    }
    case 1: { // ICMP
        packet.protocolText = QStringLiteral("ICMP");
        packet.transportHeaderLength = 0;
        packet.payload = body;
        if (body.size() >= 2) {
            const int type = static_cast<quint8>(body.at(0));
            const int code = static_cast<quint8>(body.at(1));
            QString typeText;
            switch (type) {
            case 0: typeText = QStringLiteral("回显应答"); break;
            case 3: typeText = QStringLiteral("目标不可达"); break;
            case 8: typeText = QStringLiteral("回显请求"); break;
            case 11: typeText = QStringLiteral("超时"); break;
            default: typeText = QStringLiteral("类型 %1").arg(type); break;
            }
            packet.flagsText = QStringLiteral("%1 / code %2").arg(typeText).arg(code);
            packet.analysis = QStringLiteral("ICMP %1").arg(packet.flagsText);
        }
        break;
    }
    default:
        packet.protocolText = QStringLiteral("协议 %1").arg(packet.protocol);
        packet.transportHeaderLength = 0;
        packet.payload = body;
        packet.analysis = QStringLiteral("未解析的 IP 协议 %1").arg(packet.protocol);
        break;
    }

    // 应用层嗅探（只识别明文特征，不解密）
    if (!packet.payload.isEmpty()) {
        const QString http = httpHint(packet.payload);
        if (!http.isEmpty())
            packet.appHint = http;
        else if (packet.payload.size() >= 3 && static_cast<quint8>(packet.payload.at(0)) == 0x16
                 && static_cast<quint8>(packet.payload.at(1)) == 0x03)
            packet.appHint = QStringLiteral("TLS 记录（加密，不做解密）");
        else if (packet.destinationPort == 53 || packet.sourcePort == 53) {
            const QString name = dnsQuestionName(packet.payload);
            packet.appHint = name.isEmpty() ? QStringLiteral("DNS 报文（未解析出问题名）")
                                            : QStringLiteral("DNS 查询：%1").arg(name);
        } else if (looksTextual(packet.payload))
            packet.appHint = QStringLiteral("明文文本（%1 字节）").arg(packet.payload.size());
    }

    packet.summary = QStringLiteral("%1 %2:%3 → %4:%5  %6  %7 B")
                         .arg(packet.protocolText)
                         .arg(packet.sourceAddress)
                         .arg(packet.sourcePort)
                         .arg(packet.destinationAddress)
                         .arg(packet.destinationPort)
                         .arg(packet.flagsText)
                         .arg(packet.payload.size());
    if (!packet.appHint.isEmpty())
        packet.summary += QStringLiteral("  · %1").arg(packet.appHint.left(60));

    QStringList analysis;
    analysis << QStringLiteral("IP：%1 → %2 · 版本 4 · 头长 %3 字节 · 总长 %4 字节 · TTL %5 · 协议 %6")
                    .arg(packet.sourceAddress, packet.destinationAddress)
                    .arg(packet.ipHeaderLength)
                    .arg(packet.ipLength)
                    .arg(packet.ttl)
                    .arg(packet.protocolText);
    if (!packet.analysis.isEmpty())
        analysis << packet.analysis;
    analysis << QStringLiteral("载荷：%1 字节%2")
                    .arg(packet.payload.size())
                    .arg(packet.appHint.isEmpty() ? QString() : QStringLiteral(" · 应用层：%1").arg(packet.appHint));
    analysis << QStringLiteral("载荷十六进制（前 128 字节）：");
    analysis << hexDump(packet.payload, 128);
    packet.analysis = analysis.join(QLatin1Char('\n'));

    return packet;
}

PacketCapture::PacketCapture() = default;

PacketCapture::~PacketCapture()
{
    stop();
}

bool PacketCapture::start(const QString& localAddress, QString* error)
{
    if (m_running.load())
        return true;

    const QString trimmed = localAddress.trimmed();
    QHostAddress bindAddress;
    if (!bindAddress.setAddress(trimmed) || bindAddress.protocol() != QAbstractSocket::IPv4Protocol) {
        if (error)
            *error = QStringLiteral("请选择一个有效的本机 IPv4 地址。");
        return false;
    }

    WSADATA wsa{};
    const int wsaResult = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (wsaResult != 0) {
        if (error)
            *error = QStringLiteral("WSAStartup 失败：%1").arg(winError(wsaResult));
        return false;
    }

    SOCKET handle = socket(AF_INET, SOCK_RAW, IPPROTO_IP);
    if (handle == INVALID_SOCKET) {
        const int code = WSAGetLastError();
        WSACleanup();
        if (error) {
            *error = QStringLiteral("创建 RAW socket 失败：%1。抓包需要管理员权限（RAW socket + SIO_RCVALL）。")
                         .arg(winError(code));
        }
        return false;
    }

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = 0;
    local.sin_addr.s_addr = htonl(bindAddress.toIPv4Address());
    if (bind(handle, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        closesocket(handle);
        WSACleanup();
        if (error)
            *error = QStringLiteral("绑定 %1 失败：%2").arg(trimmed, winError(code));
        return false;
    }

    DWORD receiveAll = 1;
    if (ioctlsocket(handle, SIO_RCVALL, &receiveAll) == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        closesocket(handle);
        WSACleanup();
        if (error) {
            *error = QStringLiteral("开启 SIO_RCVALL 失败：%1。这一项必须管理员权限，且只支持 IPv4。")
                         .arg(winError(code));
        }
        return false;
    }

    int timeout = 200;
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.clear();
    }
    m_socket = static_cast<quintptr>(handle);
    m_boundAddress = trimmed;
    m_captured.store(0);
    m_dropped.store(0);
    m_serial.store(0);
    m_stopRequested.store(false);
    m_running.store(true);
    m_thread = std::thread(&PacketCapture::workerLoop, this);
    return true;
}

void PacketCapture::stop()
{
    if (!m_running.load() && !m_thread.joinable())
        return;
    m_stopRequested.store(true);
    if (m_thread.joinable())
        m_thread.join();
    if (m_socket != static_cast<quintptr>(~0ull)) {
        closesocket(static_cast<SOCKET>(m_socket));
        m_socket = static_cast<quintptr>(~0ull);
        WSACleanup();
    }
    m_running.store(false);
}

void PacketCapture::push(CapturedPacket packet)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_queue.size() >= kMaxQueue) {
        m_queue.removeFirst();
        m_dropped.fetch_add(1);
    }
    m_queue.push_back(std::move(packet));
}

QVector<CapturedPacket> PacketCapture::drain(int maxCount)
{
    QVector<CapturedPacket> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    const int take = qMin(maxCount, m_queue.size());
    out.reserve(take);
    for (int index = 0; index < take; ++index)
        out.push_back(m_queue.at(index));
    if (take > 0)
        m_queue.remove(0, take);
    return out;
}

void PacketCapture::workerLoop()
{
    QByteArray buffer(65536, 0);
    while (!m_stopRequested.load()) {
        const SOCKET handle = static_cast<SOCKET>(m_socket);
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(handle, &readSet);
        timeval wait{ 0, 200 * 1000 };
        const int ready = select(0, &readSet, nullptr, nullptr, &wait);
        if (ready <= 0)
            continue;
        const int received = recv(handle, buffer.data(), buffer.size(), 0);
        if (received <= 0)
            continue;
        const quint32 serial = m_serial.fetch_add(1) + 1;
        CapturedPacket packet = decodeIpv4Packet(buffer.left(received), serial);
        if (packet.ipHeaderLength < 20)
            continue;
        push(std::move(packet));
        m_captured.fetch_add(1);
    }
    m_running.store(false);
}

RewriteResult rewritePacketPayload(const CapturedPacket& packet, const QByteArray& newPayload,
                                   const QString& localAddress, bool send)
{
    RewriteResult result;
    if (packet.raw.size() < packet.ipHeaderLength || packet.ipHeaderLength < 20) {
        result.message = QStringLiteral("原始报文无效，无法改写。");
        return result;
    }
    if (packet.transportHeaderLength <= 0) {
        result.message = QStringLiteral("只有 TCP / UDP 报文支持改写（当前是 %1）。").arg(packet.protocolText);
        return result;
    }
    if (packet.raw.size() < packet.ipHeaderLength + packet.transportHeaderLength) {
        result.message = QStringLiteral("传输层头部不完整，无法改写。");
        return result;
    }

    QByteArray ipHeader = packet.raw.left(packet.ipHeaderLength);
    QByteArray transport = packet.raw.mid(packet.ipHeaderLength, packet.transportHeaderLength);
    transport.append(newPayload);

    const int total = ipHeader.size() + transport.size();
    if (total > 65535) {
        result.message = QStringLiteral("改写后报文 %1 字节，超过 IPv4 上限 65535。").arg(total);
        return result;
    }

    ipHeader[2] = static_cast<char>((total >> 8) & 0xFF);
    ipHeader[3] = static_cast<char>(total & 0xFF);
    ipHeader[10] = 0;
    ipHeader[11] = 0;
    const quint16 ipSum = computeIpChecksum(reinterpret_cast<const quint8*>(ipHeader.constData()),
                                            ipHeader.size());
    ipHeader[10] = static_cast<char>((ipSum >> 8) & 0xFF);
    ipHeader[11] = static_cast<char>(ipSum & 0xFF);

    int checksumOffset = -1;
    if (packet.protocol == 6)
        checksumOffset = 16;
    else if (packet.protocol == 17)
        checksumOffset = 6;

    if (checksumOffset >= 0 && transport.size() >= checksumOffset + 2) {
        transport[checksumOffset] = 0;
        transport[checksumOffset + 1] = 0;
        QByteArray pseudo;
        pseudo.append(ipHeader.constData() + 12, 8);
        pseudo.append(static_cast<char>(0));
        pseudo.append(static_cast<char>(packet.protocol));
        const quint16 transportLength = static_cast<quint16>(transport.size());
        pseudo.append(static_cast<char>((transportLength >> 8) & 0xFF));
        pseudo.append(static_cast<char>(transportLength & 0xFF));
        pseudo.append(transport);
        quint16 sum = computeIpChecksum(reinterpret_cast<const quint8*>(pseudo.constData()), pseudo.size());
        if (packet.protocol == 17 && sum == 0)
            sum = 0xFFFF;
        transport[checksumOffset] = static_cast<char>((sum >> 8) & 0xFF);
        transport[checksumOffset + 1] = static_cast<char>(sum & 0xFF);
    }

    result.packet = ipHeader + transport;
    if (!send) {
        result.ok = true;
        result.message = QStringLiteral("已重算校验和：载荷 %1 字节，报文 %2 字节（未发送）。")
                             .arg(newPayload.size())
                             .arg(result.packet.size());
        return result;
    }

    WSADATA wsa{};
    const int wsaResult = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (wsaResult != 0) {
        result.message = QStringLiteral("WSAStartup 失败：%1").arg(winError(wsaResult));
        return result;
    }

    SOCKET handle = socket(AF_INET, SOCK_RAW, IPPROTO_RAW);
    if (handle == INVALID_SOCKET) {
        const int code = WSAGetLastError();
        WSACleanup();
        result.message = QStringLiteral("创建发送 RAW socket 失败：%1（需要管理员权限）。").arg(winError(code));
        return result;
    }

    BOOL includeHeader = TRUE;
    if (setsockopt(handle, IPPROTO_IP, IP_HDRINCL, reinterpret_cast<const char*>(&includeHeader),
                   sizeof(includeHeader)) == SOCKET_ERROR) {
        const int code = WSAGetLastError();
        closesocket(handle);
        WSACleanup();
        result.message = QStringLiteral("设置 IP_HDRINCL 失败：%1").arg(winError(code));
        return result;
    }

    QString bindText = localAddress.trimmed();
    if (bindText.isEmpty())
        bindText = packet.sourceAddress;
    QHostAddress bindAddress;
    if (bindAddress.setAddress(bindText) && bindAddress.protocol() == QAbstractSocket::IPv4Protocol) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = 0;
        local.sin_addr.s_addr = htonl(bindAddress.toIPv4Address());
        bind(handle, reinterpret_cast<sockaddr*>(&local), sizeof(local));
    }

    QHostAddress destination;
    if (!destination.setAddress(packet.destinationAddress)
        || destination.protocol() != QAbstractSocket::IPv4Protocol) {
        closesocket(handle);
        WSACleanup();
        result.message = QStringLiteral("目标地址无效：%1").arg(packet.destinationAddress);
        return result;
    }

    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = 0;
    remote.sin_addr.s_addr = htonl(destination.toIPv4Address());

    const int sent = sendto(handle, result.packet.constData(), result.packet.size(), 0,
                            reinterpret_cast<const sockaddr*>(&remote), sizeof(remote));
    const int lastError = WSAGetLastError();
    closesocket(handle);
    WSACleanup();

    if (sent == SOCKET_ERROR) {
        result.message = QStringLiteral("发送失败：%1").arg(winError(lastError));
        return result;
    }

    result.ok = true;
    result.message = QStringLiteral("已发送 %1 字节到 %2。对端是否接受取决于会话状态（序号 / 窗口），"
                                    "本机防火墙或安全软件也可能丢弃伪造报文。")
                         .arg(sent)
                         .arg(packet.destinationAddress);
    return result;
}

} // namespace Sn
