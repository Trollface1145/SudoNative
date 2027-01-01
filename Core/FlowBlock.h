#pragma once

#include <QString>
#include <QVector>

namespace Sn {

// 用户态 WFP 阻断：不依赖自签驱动，动态会话（解除 / 程序退出即撤销）。
// 只做「协议 + 远端端口」粒度的阻断 —— 这是抓包页能拿到的、且能真正落地的最小条件。
class WfpBlocker
{
public:
    WfpBlocker();
    ~WfpBlocker();
    WfpBlocker(const WfpBlocker&) = delete;
    WfpBlocker& operator=(const WfpBlocker&) = delete;

    bool ensureOpen(QString* error);
    bool isOpen() const { return m_engine != nullptr; }

    // protocol: 6 TCP / 17 UDP（其他协议没有端口，直接拒绝）
    bool addRule(quint8 protocol, quint16 remotePort, QString* error);
    int ruleCount() const { return m_rules; }
    void clear();
    QString lastError() const { return m_lastError; }

private:
    void* m_engine = nullptr;
    bool m_subLayerAdded = false;
    int m_rules = 0;
    QString m_lastError;
    QVector<quint64> m_filterIds;
};

} // namespace Sn
