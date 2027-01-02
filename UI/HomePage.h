#pragma once

#include <QWidget>

#include "Core/Privilege.h"
#include "Core/SystemInfo.h"
#include "Core/SystemMetrics.h"
#include "Core/Types.h"

class QLabel;
class QPushButton;
class QTimer;

namespace Sn {

class Sparkline;
class HomePage : public QWidget
{
    Q_OBJECT

public:
    explicit HomePage(QWidget* parent = nullptr);

    void refreshPrivilege(const PrivilegeStatus& status, bool readOnlyMode);
    void refreshSystemInfo();
    void refreshQuickStatus(const SystemSample& system, int processCount, int intervalMs, bool paused);
    // 页面可见性：不可见时停掉 1 秒概览轮询，避免后台白烧 CPU
    void setPageActive(bool active);
    // 主题色变更后重给首页迷你曲线着色
    void applyAccentTheme();

signals:
    void elevateRequested();

private:
    QWidget* buildOverviewBand();
    void refreshOverview();

    QLabel* m_osProduct = nullptr;
    QLabel* m_osVersion = nullptr;
    QLabel* m_arch = nullptr;
    QLabel* m_computer = nullptr;
    QLabel* m_user = nullptr;
    QLabel* m_screen = nullptr;
    QLabel* m_systemRoot = nullptr;
    QLabel* m_installTime = nullptr;

    QLabel* m_cpuName = nullptr;
    QLabel* m_cores = nullptr;
    QLabel* m_memory = nullptr;
    QLabel* m_commit = nullptr;
    QLabel* m_virtualMem = nullptr;
    QLabel* m_pageSize = nullptr;
    QLabel* m_cpuMhz = nullptr;
    QLabel* m_uptime = nullptr;
    QLabel* m_bootTime = nullptr;

    QLabel* m_permission = nullptr;
    QLabel* m_integrity = nullptr;
    QLabel* m_debugPrivilege = nullptr;
    QLabel* m_readOnly = nullptr;
    QLabel* m_glass = nullptr;

    QLabel* m_processCount = nullptr;
    QLabel* m_systemCpu = nullptr;
    QLabel* m_systemMemory = nullptr;
    QLabel* m_sampling = nullptr;
    QLabel* m_auditPath = nullptr;
    QLabel* m_privacyNote = nullptr;

    // 本机全貌（存储 / 处理器详情 / 网络）
    QLabel* m_volumeSummary = nullptr;
    QLabel* m_diskSummary = nullptr;
    QLabel* m_cpuDetail = nullptr;
    QLabel* m_adapterSummary = nullptr;
    QLabel* m_storageSummary = nullptr;

    QWidget* m_elevateRow = nullptr;
    QLabel* m_privilegeNote = nullptr;

    // 顶部合一资源视图
    QLabel* m_ovCpuValue = nullptr;
    QLabel* m_ovMemValue = nullptr;
    QLabel* m_ovStorageValue = nullptr;
    QLabel* m_ovDiskValue = nullptr;
    QLabel* m_ovNetValue = nullptr;
    QLabel* m_ovCountsValue = nullptr;
    QLabel* m_ovUpdated = nullptr;
    Sparkline* m_ovCpuTrend = nullptr;
    Sparkline* m_ovMemTrend = nullptr;
    Sparkline* m_ovStorageTrend = nullptr;
    QTimer* m_overviewTimer = nullptr;
    SystemMetrics m_metrics;

    SystemInfoData m_info;
    int m_infoTicks = 0;
    bool m_infoLoaded = false;
};

} // namespace Sn
