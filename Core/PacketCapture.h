#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <atomic>
#include <mutex>
#include <thread>

namespace Sn {

// ---------------------------------------------------------------- 抓包接口
struct CaptureInterface {
    QString name;         // 显示名（网卡描述）
    QString address;      // 绑定用的本机 IPv4 地址
    QString alias;        // 适配器别名
};

// 可用于 RAW 抓包的 IPv4 地址（SIO_RCVALL 只支持 IPv4 单播）
QVector<CaptureInterface> listCaptureInterfaces(QString* error);

// ---------------------------------------------------------------- 单个报文
struct CapturedPacket {
    qint64 timestampMs = 0;
    quint32 serial = 0;
    quint8 protocol = 0;          // 6 TCP / 17 UDP / 1 ICMP / 其他
    QString protocolText;
    QString sourceAddress;
    QString destinationAddress;
    quint16 sourcePort = 0;
    quint16 destinationPort = 0;
    quint8 ttl = 0;
    quint16 ipLength = 0;
    int ipHeaderLength = 20;
    int transportHeaderLength = 0;
    QByteArray raw;               // 整个 IPv4 报文（含 IP 头）
    QByteArray payload;           // 传输层载荷
    QString flagsText;            // TCP 标志 / ICMP 类型
    QString appHint;              // 应用层嗅探结果：HTTP / TLS / DNS / 明文
    QString summary;              // 表格里的一行摘要
    QString analysis;             // 双击后看到的多行分析文本
};

// 解析一个 IPv4 报文（纯函数，便于冒烟测试）
CapturedPacket decodeIpv4Packet(const QByteArray& raw, quint32 serial = 0);
// 标准反码求和校验（IP 头 / 伪首部共用）
quint16 computeIpChecksum(const quint8* data, int length);

// ---------------------------------------------------------------- 抓包会话
// 用 RAW socket + SIO_RCVALL 做真实报文采集：需要管理员，只抓 IPv4，
// 不抓回环与已由 WFP 丢弃的报文。不伪造数据：拿不到的报文就是不出现。
class PacketCapture
{
public:
    PacketCapture();
    ~PacketCapture();
    PacketCapture(const PacketCapture&) = delete;
    PacketCapture& operator=(const PacketCapture&) = delete;

    bool start(const QString& localAddress, QString* error);
    void stop();
    bool isRunning() const { return m_running.load(); }
    QString boundAddress() const { return m_boundAddress; }

    QVector<CapturedPacket> drain(int maxCount = 300);
    quint64 capturedCount() const { return m_captured.load(); }
    quint64 droppedCount() const { return m_dropped.load(); }

private:
    void workerLoop();
    void push(CapturedPacket packet);

    quintptr m_socket = static_cast<quintptr>(~0ull);
    QString m_boundAddress;
    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_stopRequested{ false };
    std::atomic<quint64> m_captured{ 0 };
    std::atomic<quint64> m_dropped{ 0 };
    std::atomic<quint32> m_serial{ 0 };
    std::thread m_thread;
    std::mutex m_mutex;
    QVector<CapturedPacket> m_queue;
};

// ---------------------------------------------------------------- 改写与重放
struct RewriteResult {
    bool ok = false;
    QString message;      // 实际发生了什么（发送字节数 / 失败原因）
    QByteArray packet;    // 重算校验和之后的完整报文
};

// 用新的载荷替换原报文的传输层载荷，重算 IP / TCP / UDP 校验和。
// send=false 时只做改写与校验（导出 .bin），true 时再用 RAW socket 发出去。
RewriteResult rewritePacketPayload(const CapturedPacket& packet, const QByteArray& newPayload,
                                   const QString& localAddress, bool send);

} // namespace Sn
