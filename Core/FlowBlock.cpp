#include "Core/FlowBlock.h"

#include <QStringList>

#include <windows.h>
#include <fwpmu.h>

namespace {

// 自定义子层，避免和系统/第三方规则混在一起
const GUID kSubLayerKey = { 0x5f1d3c54, 0x8e0b, 0x4b6d, { 0x9a, 0x21, 0x7c, 0x3e, 0x51, 0x60, 0x8b, 0x14 } };
const wchar_t* const kSubLayerName = L"SudoNative Packet Capture Block";
const wchar_t* const kFilterName = L"SudoNative Capture Block Filter";

QString formatWfpError(DWORD status)
{
    // FWP_E_* 也能被 FormatMessage 解析出可读文本；解不出来就退回十六进制
    wchar_t buffer[512] = {};
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, status, 0, buffer, 512, nullptr);
    QString text;
    if (length > 0) {
        text = QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed();
    }
    if (text.isEmpty())
        text = QStringLiteral("错误码 0x%1").arg(status, 8, 16, QLatin1Char('0'));
    return text;
}

// 在指定层加一条「协议 + 远端端口」的阻断过滤器
DWORD addFilterOnLayer(HANDLE engine, const GUID& layer, quint8 protocol, quint16 remotePort, quint64* idOut)
{
    FWPM_FILTER0 filter = {};
    filter.displayData.name = const_cast<wchar_t*>(kFilterName);
    filter.layerKey = layer;
    filter.action.type = FWP_ACTION_BLOCK;
    filter.subLayerKey = kSubLayerKey;
    filter.weight.type = FWP_EMPTY;   // 交给 WFP 自动分配权重

    FWPM_FILTER_CONDITION0 conditions[2] = {};
    UINT32 count = 0;
    conditions[count].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    conditions[count].matchType = FWP_MATCH_EQUAL;
    conditions[count].conditionValue.type = FWP_UINT8;
    conditions[count].conditionValue.uint8 = protocol;
    ++count;
    conditions[count].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    conditions[count].matchType = FWP_MATCH_EQUAL;
    conditions[count].conditionValue.type = FWP_UINT16;
    conditions[count].conditionValue.uint16 = remotePort;
    ++count;

    filter.numFilterConditions = count;
    filter.filterCondition = conditions;

    quint64 id = 0;
    const DWORD status = FwpmFilterAdd0(engine, &filter, nullptr, &id);
    if (status == ERROR_SUCCESS && idOut)
        *idOut = id;
    return status;
}

} // namespace

namespace Sn {

WfpBlocker::WfpBlocker() = default;

WfpBlocker::~WfpBlocker()
{
    clear();
    if (m_engine) {
        FwpmEngineClose0(static_cast<HANDLE>(m_engine));
        m_engine = nullptr;
    }
}

bool WfpBlocker::ensureOpen(QString* error)
{
    if (m_engine)
        return true;

    FWPM_SESSION0 session = {};
    // 动态会话：句柄一关（解除、退出、崩溃）过滤器自动消失，不会留下永久断网规则
    session.flags = FWPM_SESSION_FLAG_DYNAMIC;

    HANDLE engine = nullptr;
    DWORD status = FwpmEngineOpen0(nullptr, RPC_C_AUTHN_WINNT, nullptr, &session, &engine);
    if (status != ERROR_SUCCESS) {
        m_lastError = QStringLiteral("打开 WFP 引擎失败：%1（阻断需要管理员权限）").arg(formatWfpError(status));
        if (error)
            *error = m_lastError;
        return false;
    }

    FWPM_SUBLAYER0 subLayer = {};
    subLayer.subLayerKey = kSubLayerKey;
    subLayer.displayData.name = const_cast<wchar_t*>(kSubLayerName);
    status = FwpmSubLayerAdd0(engine, &subLayer, nullptr);
    if (status != ERROR_SUCCESS && status != static_cast<DWORD>(FWP_E_ALREADY_EXISTS)) {
        m_lastError = QStringLiteral("注册 WFP 子层失败：%1").arg(formatWfpError(status));
        if (error)
            *error = m_lastError;
        FwpmEngineClose0(engine);
        return false;
    }

    m_engine = engine;
    m_subLayerAdded = true;
    return true;
}

bool WfpBlocker::addRule(quint8 protocol, quint16 remotePort, QString* error)
{
    if (protocol != 6 && protocol != 17) {
        m_lastError = QStringLiteral("只有 TCP / UDP 有端口，协议号 %1 不能按端口阻断。").arg(int(protocol));
        if (error)
            *error = m_lastError;
        return false;
    }

    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 出站方向才按“远端端口”匹配；入站方向的端口语义是本机端口，条件不同，不做混用
    quint64 id = 0;
    const DWORD status = addFilterOnLayer(static_cast<HANDLE>(m_engine), FWPM_LAYER_ALE_AUTH_CONNECT_V4,
                                          protocol, remotePort, &id);
    if (status != ERROR_SUCCESS) {
        m_lastError = QStringLiteral("下发阻断规则失败：%1").arg(formatWfpError(status));
        if (error)
            *error = m_lastError;
        return false;
    }

    m_filterIds.push_back(id);
    ++m_rules;
    const QString portName = (protocol == 6) ? QStringLiteral("TCP") : QStringLiteral("UDP");
    m_lastError = QStringLiteral("已阻断 %1 远端端口 %2（出站方向，动态规则）").arg(portName).arg(remotePort);
    return true;
}

void WfpBlocker::clear()
{
    if (m_engine) {
        HANDLE engine = static_cast<HANDLE>(m_engine);
        for (const quint64 id : m_filterIds)
            FwpmFilterDeleteById0(engine, id);
    }
    m_filterIds.clear();
    m_rules = 0;
}

} // namespace Sn
