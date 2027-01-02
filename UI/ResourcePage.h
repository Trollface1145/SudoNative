#pragma once

#include <QVector>
#include <QWidget>

#include "Core/GpuMetrics.h"
#include "Core/SystemMetrics.h"
#include "UI/ChartWidget.h"

class QGridLayout;
class QLabel;
class QProgressBar;
class QTabWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;

namespace Sn {


// 系统资源：细分为 CPU / GPU / 内存 / 磁盘 / 网络 五个子页，每页显示该维度的详细数据
class ResourcePage : public QWidget
{
    Q_OBJECT

public:
    explicit ResourcePage(QWidget* parent = nullptr);
    void setRefreshInterval(int intervalMs);
    void refreshNow();
    // 页面可见性：不可见时停掉轮询
    void setPageActive(bool active);
    // 主题色变更后重新给曲线着色
    void applyAccentTheme();

private:
    void buildUi();
    QWidget* buildCpuPage();
    QWidget* buildGpuPage();
    QWidget* buildMemoryPage();
    QWidget* buildDiskPage();
    QWidget* buildNetworkPage();
    TrendChart* addChart(QWidget* parent, const QString& title, const QString& subtitle,
                         TrendChart::Unit unit, bool accentStart);
    void ensureCoreRows(int count);
    void applySample(const ResourceSample& sample);
    void applyGpuSamples();
    void rebuildGpuCards(const QVector<GpuSample>& samples);
    void refreshHardwareDetails();

    SystemMetrics m_metrics;
    QTimer* m_timer = nullptr;
    QTabWidget* m_tabs = nullptr;
    QLabel* m_hint = nullptr;

    // CPU
    QLabel* m_cpuValue = nullptr;
    QLabel* m_cpuSubtitle = nullptr;
    QLabel* m_cpuKernelNote = nullptr;
    QGridLayout* m_coreGrid = nullptr;
    QVector<QLabel*> m_coreLabels;
    QVector<QProgressBar*> m_coreBars;

    // GPU
    QWidget* m_gpuHost = nullptr;
    QVBoxLayout* m_gpuLayout = nullptr;
    QLabel* m_gpuSummary = nullptr;
    QVector<QLabel*> m_gpuUsageTexts;
    QVector<QProgressBar*> m_gpuBars;

    // 内存
    QProgressBar* m_physBar = nullptr;
    QProgressBar* m_commitBar = nullptr;
    QLabel* m_physText = nullptr;
    QLabel* m_commitText = nullptr;
    QLabel* m_cacheText = nullptr;
    QLabel* m_kernelPagedText = nullptr;
    QLabel* m_kernelNonPagedText = nullptr;
    QLabel* m_objectText = nullptr;
    QLabel* m_uptimeText = nullptr;

    // 磁盘 / 网络
    QLabel* m_diskValue = nullptr;    QLabel* m_diskRead = nullptr;
    QLabel* m_diskWrite = nullptr;
    QLabel* m_diskNote = nullptr;
    QLabel* m_netValue = nullptr;
    QLabel* m_netRecv = nullptr;
    QLabel* m_netSend = nullptr;
    QLabel* m_netNote = nullptr;

    // 折线图历史曲线
    TrendChart* m_cpuChart = nullptr;
    TrendChart* m_memChart = nullptr;
    TrendChart* m_diskReadChart = nullptr;
    TrendChart* m_diskWriteChart = nullptr;
    TrendChart* m_netRecvChart = nullptr;
    TrendChart* m_netSendChart = nullptr;
    TrendChart* m_gpuChart = nullptr;

    // 硬件明细（一次性枚举，可手动刷新）
    QTableWidget* m_volumeTable = nullptr;
    QTableWidget* m_diskTable = nullptr;
    QTableWidget* m_adapterTable = nullptr;
    QLabel* m_cpuDetailLabel = nullptr;
    QLabel* m_memUtilLabel = nullptr;
    QLabel* m_diskDetailSummary = nullptr;

    int m_gpuTick = 0;
};

} // namespace Sn
