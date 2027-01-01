#pragma once

#include <QByteArray>
#include <QSet>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;
class QTimer;
class QPlainTextEdit;

class QNetworkAccessManager;
class QNetworkReply;

namespace Sn {

class DebugSession;

// 系统调试：真调试（调试事件探针、线程/句柄枚举、进程挂起恢复）+ 内核模块列表
class SystemDebugPage : public QWidget
{
    Q_OBJECT

public:
    explicit SystemDebugPage(QWidget* parent = nullptr);
    void refresh();

private:
    QWidget* buildKernelTab();
    QWidget* buildWmiTab();
    QWidget* buildEtwTab();
    void refreshKernelModules();
    void refreshWmi();
    void refreshEtw();
    void reloadProcessList();
    void attachDebugger();
    void enumerateTargetThreads();
    void enumerateSystemHandles();
    void suspendTarget();
    void resumeTarget();
    void toggleLiveDebug();
    void readRegisters();
    void installHardwareBreakpoint();
    void clearHardwareBreakpoint();
    quint32 selectedThreadId() const;
    quint32 selectedPid() const;
    void appendRow(const QString& kind, const QString& object, const QString& detail);

    QComboBox* m_pidCombo = nullptr;
    QTableWidget* m_table = nullptr;
    QLabel* m_summary = nullptr;
    QTableWidget* m_kernelTable = nullptr;
    QLabel* m_kernelSummary = nullptr;
    QPlainTextEdit* m_wmiText = nullptr;
    QLabel* m_wmiSummary = nullptr;
    QTableWidget* m_etwTable = nullptr;
    QLabel* m_etwSummary = nullptr;
    QPlainTextEdit* m_registers = nullptr;
    QPushButton* m_liveDebugButton = nullptr;
    DebugSession* m_session = nullptr;
    int m_eventCount = 0;
};

// 稳定性（旧称“实验性”）：故障注入入口 + 驱动管理（只写代码、不测试）
class StabilityPage : public QWidget
{
    Q_OBJECT

public:
    explicit StabilityPage(QWidget* parent = nullptr);
};

// 网络：TCP 连接摘要 + 用户态抓包采集 + HTTP 请求构建
class NetworkPage : public QWidget
{
    Q_OBJECT

public:
    explicit NetworkPage(QWidget* parent = nullptr);
    void refresh();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    QWidget* buildConnectionTab();
    QWidget* buildCaptureTab();
    QWidget* buildRequestTab();
    QWidget* buildArpTab();
    QWidget* buildDnsTab();
    QWidget* buildIcmpTab();
    void refreshArp();
    void refreshDns();
    void runPing();
    void showConnectionDetail(int row);
    void showCaptureDetail(int row);
    void captureTick();
    void sendRequest();
    void finishRequest(QNetworkReply* reply);

    QTabWidget* m_tabs = nullptr;
    QTimer* m_timer = nullptr;

    // 连接列表
    QTableWidget* m_table = nullptr;
    QLabel* m_summary = nullptr;

    // 抓包采集（用户态连接快照差分）
    QTableWidget* m_captureTable = nullptr;
    QLabel* m_captureSummary = nullptr;
    QPushButton* m_captureButton = nullptr;
    QTimer* m_captureTimer = nullptr;
    QSet<QString> m_seenConnections;

    // ARP / DNS / ICMP
    QTableWidget* m_arpTable = nullptr;
    QLabel* m_arpSummary = nullptr;
    QTableWidget* m_dnsTable = nullptr;
    QLabel* m_dnsSummary = nullptr;
    QLineEdit* m_pingHost = nullptr;
    QLabel* m_pingSummary = nullptr;
    QTableWidget* m_pingTable = nullptr;

    // 请求构建
    QComboBox* m_method = nullptr;
    QLineEdit* m_url = nullptr;
    QPlainTextEdit* m_headers = nullptr;
    QPlainTextEdit* m_body = nullptr;
    QPlainTextEdit* m_response = nullptr;
    QPushButton* m_sendButton = nullptr;
    QNetworkAccessManager* m_manager = nullptr;
};

// 内存Hook与驱动：内核组件状态 + 只读驱动列表 + 真实注入 / Hook / 超频入口
class HookDriverPage : public QWidget
{
    Q_OBJECT

public:
    explicit HookDriverPage(QWidget* parent = nullptr);
    void refresh();

    // 是否允许操作内核组件（完全模式 + 允许内核组件 + 管理员）
    void setKernelAllowed(bool allowed);
    void refreshKernelStatus();

private:
    void handleKernelEnable();
    void handleKernelDisable();
    void injectDllInto();
    void installInlineHook();
    void rollbackHook();
    quint32 targetPid() const;

    QSpinBox* m_targetPid = nullptr;
    QTableWidget* m_table = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_kernelState = nullptr;
    QLabel* m_kernelDetail = nullptr;
    QPushButton* m_kernelEnableButton = nullptr;
    QPushButton* m_kernelStopButton = nullptr;
    QPushButton* m_hookRollbackButton = nullptr;
    bool m_kernelAllowed = false;

    quint32 m_patchPid = 0;
    quint64 m_patchAddress = 0;
    QByteArray m_patchOriginal;
};

} // namespace Sn

