#include "UI/ResourcePage.h"

#include <QColor>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "Core/HardwareInfo.h"
#include "Core/Types.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QFrame* makeCard(QWidget* parent, const QString& title, QLabel** valueOut, QLabel** subtitleOut)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("Card"));

    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(4);

    auto* titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("FieldLabel"));
    layout->addWidget(titleLabel);

    auto* value = new QLabel(QStringLiteral("—"), card);
    value->setObjectName(QStringLiteral("MetricValue"));
    layout->addWidget(value);

    auto* subtitle = new QLabel(QStringLiteral("等待采样…"), card);
    subtitle->setObjectName(QStringLiteral("HintText"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    if (valueOut)
        *valueOut = value;
    if (subtitleOut)
        *subtitleOut = subtitle;
    return card;
}

QWidget* makeDetailRow(QWidget* parent, const QString& label, QLabel** valueOut)
{
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* name = new QLabel(label, row);
    name->setObjectName(QStringLiteral("FieldLabel"));
    name->setMinimumWidth(96);
    layout->addWidget(name);

    auto* value = new QLabel(QStringLiteral("—"), row);
    value->setObjectName(QStringLiteral("FieldValue"));
    value->setWordWrap(true);
    layout->addWidget(value, 1);

    if (valueOut)
        *valueOut = value;
    return row;
}

QProgressBar* makeBar(QWidget* parent, bool danger = false)
{
    auto* bar = new QProgressBar(parent);
    bar->setRange(0, 1000);
    bar->setValue(0);
    bar->setTextVisible(false);
    bar->setFixedHeight(9);
    if (danger)
        bar->setProperty("danger", true);
    return bar;
}

QWidget* pageHost(QWidget* parent)
{
    auto* host = new QWidget(parent);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    return host;
}

QVBoxLayout* hostLayout(QWidget* host)
{
    return qobject_cast<QVBoxLayout*>(host->layout());
}

// 折线图宿主：固定高度的水平条，避免挤压详细信息
QWidget* chartRow(QWidget* parent)
{
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    row->setMinimumHeight(132);
    row->setMaximumHeight(142);
    return row;
}

// 明细表：只读、无网格、固定行高
QTableWidget* makeTable(QWidget* parent, const QStringList& headers, int minimumHeight)
{
    auto* table = new QTableWidget(parent);
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(25);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setStretchLastSection(false);
    table->horizontalHeader()->setSectionsClickable(false);
    table->setSortingEnabled(false);
    table->setMinimumHeight(minimumHeight);
    return table;
}

void applyWidths(QTableWidget* table, const QVector<int>& widths, int stretchColumn)
{
    for (int column = 0; column < table->columnCount() && column < widths.size(); ++column) {
        table->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Interactive);
        table->setColumnWidth(column, widths.at(column));
    }
    if (stretchColumn >= 0 && stretchColumn < table->columnCount())
        table->horizontalHeader()->setSectionResizeMode(stretchColumn, QHeaderView::Stretch);
}

} // namespace

ResourcePage::ResourcePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();

    m_timer = new QTimer(this);
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &ResourcePage::refreshNow);
    m_timer->start();
    refreshNow();
}

void ResourcePage::setPageActive(bool active)
{
    if (!m_timer)
        return;
    if (active) {
        if (!m_timer->isActive()) {
            m_timer->start();
            refreshNow();
        }
    } else if (m_timer->isActive()) {
        // 资源页不可见时停表：CPU/磁盘/网络计数器采样本身要进内核，白跑没意义
        m_timer->stop();
    }
}

void ResourcePage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("系统资源"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("只读采样"), header);
    chip->setObjectName(QStringLiteral("ChipOk"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);

    m_hint = new QLabel(QStringLiteral("CPU / 内存 / 磁盘 / 网络每 1 秒采样，GPU 每 3 秒读取 DXGI 显存预算"),
                        header);
    m_hint->setObjectName(QStringLiteral("HintText"));
    headerLayout->addWidget(m_hint);

    auto* rescan = new QPushButton(QStringLiteral("重新扫描硬件"), header);
    rescan->setCursor(Qt::PointingHandCursor);
    rescan->setToolTip(QStringLiteral("重新枚举卷、物理磁盘、SMART 与网卡"));
    headerLayout->addWidget(rescan);

    auto* refreshNowButton = new QPushButton(QStringLiteral("立即刷新"), header);
    refreshNowButton->setCursor(Qt::PointingHandCursor);
    refreshNowButton->setToolTip(QStringLiteral("不等下一个采样周期，马上采一次 CPU / 内存 / 磁盘 / 网络"));
    headerLayout->addWidget(refreshNowButton);
    root->addWidget(header);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("ResourceTabs"));
    m_tabs->setDocumentMode(true);
    // 每个子页套一层滚动区：内容再多也不会把窗口最小高度顶大（1280×768 小屏必需）
    auto wrapPage = [this](QWidget* page) {
        auto* scroll = new QScrollArea(m_tabs);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scroll->setWidget(page);
        return scroll;
    };
    m_tabs->addTab(wrapPage(buildCpuPage()), QStringLiteral("CPU"));
    m_tabs->addTab(wrapPage(buildGpuPage()), QStringLiteral("GPU"));
    m_tabs->addTab(wrapPage(buildMemoryPage()), QStringLiteral("内存"));
    m_tabs->addTab(wrapPage(buildDiskPage()), QStringLiteral("磁盘"));
    m_tabs->addTab(wrapPage(buildNetworkPage()), QStringLiteral("网络"));
    root->addWidget(m_tabs, 1);

    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == 1)
            applyGpuSamples();
    });

    connect(rescan, &QPushButton::clicked, this, &ResourcePage::refreshHardwareDetails);
    connect(refreshNowButton, &QPushButton::clicked, this, &ResourcePage::refreshNow);
    refreshHardwareDetails();
}

QWidget* ResourcePage::buildCpuPage()
{
    auto* host = pageHost(this);
    auto* layout = hostLayout(host);

    auto* chartHost = chartRow(host);
    m_cpuChart = addChart(chartHost, QStringLiteral("CPU 总占用趋势"),
                          QStringLiteral("最近 120 秒，1 秒一点"), TrendChart::Unit::Percent, true);
    qobject_cast<QHBoxLayout*>(chartHost->layout())->addWidget(m_cpuChart);
    layout->addWidget(chartHost);

    auto* stats = new QWidget(host);
    auto* statsGrid = new QGridLayout(stats);
    statsGrid->setContentsMargins(0, 0, 0, 0);
    statsGrid->setHorizontalSpacing(10);
    statsGrid->setVerticalSpacing(10);
    statsGrid->addWidget(makeCard(stats, QStringLiteral("CPU 总占用"), &m_cpuValue, &m_cpuSubtitle), 0, 0, 1, 2);
    statsGrid->setColumnStretch(0, 1);
    statsGrid->setColumnStretch(1, 1);
    stats->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    layout->addWidget(stats);

    auto* coreCard = new QFrame(host);
    coreCard->setObjectName(QStringLiteral("Card"));
    auto* coreLayout = new QVBoxLayout(coreCard);
    coreLayout->setContentsMargins(14, 12, 14, 12);
    coreLayout->setSpacing(8);

    auto* coreTitle = new QLabel(QStringLiteral("逻辑处理器逐核占用"), coreCard);
    coreTitle->setObjectName(QStringLiteral("CardTitle"));
    coreLayout->addWidget(coreTitle);

    auto* coreScroll = new QScrollArea(coreCard);
    coreScroll->setWidgetResizable(true);
    coreScroll->setFrameShape(QFrame::NoFrame);

    auto* coreHost = new QWidget(coreScroll);
    m_coreGrid = new QGridLayout(coreHost);
    m_coreGrid->setContentsMargins(0, 0, 8, 0);
    m_coreGrid->setHorizontalSpacing(14);
    m_coreGrid->setVerticalSpacing(6);
    coreScroll->setWidget(coreHost);
    coreScroll->setMinimumHeight(92);
    coreScroll->setMaximumHeight(170);
    coreLayout->addWidget(coreScroll, 1);
    coreCard->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    layout->addWidget(coreCard, 0);

    // 处理器详细信息（一次性读取，静态信息）
    auto* detailCard = new QFrame(host);
    detailCard->setObjectName(QStringLiteral("Card"));
    auto* detailLayout = new QVBoxLayout(detailCard);
    detailLayout->setContentsMargins(14, 12, 14, 12);
    detailLayout->setSpacing(6);

    auto* detailTitle = new QLabel(QStringLiteral("处理器详细信息"), detailCard);
    detailTitle->setObjectName(QStringLiteral("CardTitle"));
    detailLayout->addWidget(detailTitle);

    m_cpuDetailLabel = new QLabel(QStringLiteral("正在读取…"), detailCard);
    m_cpuDetailLabel->setObjectName(QStringLiteral("FieldValue"));
    m_cpuDetailLabel->setWordWrap(true);
    m_cpuDetailLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailLayout->addWidget(m_cpuDetailLabel);
    layout->addWidget(detailCard);
    layout->addStretch(1);

    auto* note = new QLabel(QStringLiteral("数据来源：GetSystemTimes 汇总 + NtQuerySystemInformation(SystemProcessorPerformanceInformation) "
                                          "逐核时间差；占用百分比为两次采样之间的平均值。"),
                            host);
    note->setObjectName(QStringLiteral("HintText"));
    note->setWordWrap(true);
    layout->addWidget(note);
    return host;
}

QWidget* ResourcePage::buildGpuPage()
{
    auto* host = pageHost(this);
    auto* layout = hostLayout(host);

    m_gpuSummary = new QLabel(QStringLiteral("正在读取 DXGI 适配器信息…"), host);
    m_gpuSummary->setObjectName(QStringLiteral("FieldValue"));
    m_gpuSummary->setWordWrap(true);
    layout->addWidget(m_gpuSummary);

    auto* chartHost = chartRow(host);
    m_gpuChart = addChart(chartHost, QStringLiteral("显存占用趋势"),
                          QStringLiteral("本地内存段用量 / 预算"), TrendChart::Unit::Percent, true);
    qobject_cast<QHBoxLayout*>(chartHost->layout())->addWidget(m_gpuChart);
    layout->addWidget(chartHost);

    m_gpuHost = new QWidget(host);
    m_gpuLayout = new QVBoxLayout(m_gpuHost);
    m_gpuLayout->setContentsMargins(0, 0, 0, 0);
    m_gpuLayout->setSpacing(10);
    layout->addWidget(m_gpuHost, 1);

    auto* note = new QLabel(QStringLiteral("显存预算来自 IDXGIAdapter3::QueryVideoMemoryInfo（本地内存段，进程 0）。"
                                          "无独立显卡时显示集成显卡与共享内存；驱动过旧时只显示静态显存。"),
                            host);
    note->setObjectName(QStringLiteral("HintText"));
    note->setWordWrap(true);
    layout->addWidget(note);
    return host;
}

QWidget* ResourcePage::buildMemoryPage()
{
    auto* host = pageHost(this);
    auto* layout = hostLayout(host);

    auto* chartHost = chartRow(host);
    m_memChart = addChart(chartHost, QStringLiteral("物理内存占用趋势"),
                          QStringLiteral("最近 120 秒，1 秒一点"), TrendChart::Unit::Percent, false);
    qobject_cast<QHBoxLayout*>(chartHost->layout())->addWidget(m_memChart);
    layout->addWidget(chartHost);

    auto* memCard = new QFrame(host);
    memCard->setObjectName(QStringLiteral("DenseCard"));
    auto* memLayout = new QVBoxLayout(memCard);
    memLayout->setContentsMargins(14, 12, 14, 12);
    memLayout->setSpacing(7);

    auto* memTitle = new QLabel(QStringLiteral("物理内存与提交"), memCard);
    memTitle->setObjectName(QStringLiteral("CardTitle"));
    memLayout->addWidget(memTitle);

    m_physText = new QLabel(QStringLiteral("物理内存 —"), memCard);
    m_physText->setObjectName(QStringLiteral("FieldLabel"));
    memLayout->addWidget(m_physText);
    m_physBar = makeBar(memCard);
    memLayout->addWidget(m_physBar);

    m_commitText = new QLabel(QStringLiteral("已提交 —"), memCard);
    m_commitText->setObjectName(QStringLiteral("FieldLabel"));
    memLayout->addWidget(m_commitText);
    m_commitBar = makeBar(memCard);
    memLayout->addWidget(m_commitBar);

    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("利用率与压力"), &m_memUtilLabel));
    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("系统缓存"), &m_cacheText));
    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("内核分页池"), &m_kernelPagedText));
    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("内核非分页池"), &m_kernelNonPagedText));
    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("进程 / 线程 / 句柄"), &m_objectText));
    memLayout->addWidget(makeDetailRow(memCard, QStringLiteral("系统运行时间"), &m_uptimeText));
    layout->addWidget(memCard);
    layout->addStretch(1);
    return host;
}

QWidget* ResourcePage::buildDiskPage()
{
    auto* host = pageHost(this);
    auto* layout = hostLayout(host);

    auto* chartHost = chartRow(host);
    auto* chartLayout = qobject_cast<QHBoxLayout*>(chartHost->layout());
    m_diskReadChart = addChart(chartHost, QStringLiteral("磁盘读取速率"),
                               QStringLiteral("MB/s"), TrendChart::Unit::Megabytes, true);
    m_diskWriteChart = addChart(chartHost, QStringLiteral("磁盘写入速率"),
                                QStringLiteral("MB/s"), TrendChart::Unit::Megabytes, false);
    chartLayout->addWidget(m_diskReadChart);
    chartLayout->addWidget(m_diskWriteChart);
    layout->addWidget(chartHost);

    auto* stats = new QWidget(host);
    auto* grid = new QGridLayout(stats);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->addWidget(makeCard(stats, QStringLiteral("磁盘吞吐合计"), &m_diskValue, &m_diskNote), 0, 0);
    grid->setColumnStretch(0, 1);
    layout->addWidget(stats);

    auto* card = new QFrame(host);
    card->setObjectName(QStringLiteral("DenseCard"));
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(14, 12, 14, 12);
    cardLayout->setSpacing(7);
    auto* cardTitle = new QLabel(QStringLiteral("读写明细"), card);
    cardTitle->setObjectName(QStringLiteral("CardTitle"));
    cardLayout->addWidget(cardTitle);
    cardLayout->addWidget(makeDetailRow(card, QStringLiteral("读取速率"), &m_diskRead));
    cardLayout->addWidget(makeDetailRow(card, QStringLiteral("写入速率"), &m_diskWrite));
    layout->addWidget(card);

    m_diskDetailSummary = new QLabel(QStringLiteral("正在枚举卷与物理磁盘…"), host);
    m_diskDetailSummary->setObjectName(QStringLiteral("HintText"));
    m_diskDetailSummary->setWordWrap(true);
    layout->addWidget(m_diskDetailSummary);

    auto* volTitle = new QLabel(QStringLiteral("卷 / 分区（容量与占用）"), host);
    volTitle->setObjectName(QStringLiteral("CardTitle"));
    layout->addWidget(volTitle);
    m_volumeTable = makeTable(host, { QStringLiteral("卷"), QStringLiteral("卷标"), QStringLiteral("文件系统"),
                                      QStringLiteral("类型"), QStringLiteral("总容量"), QStringLiteral("可用"),
                                      QStringLiteral("占用"), QStringLiteral("物理磁盘") },
                              132);
    layout->addWidget(m_volumeTable);

    auto* diskTitle = new QLabel(QStringLiteral("物理磁盘（型号 / 介质 / SMART 健康）"), host);
    diskTitle->setObjectName(QStringLiteral("CardTitle"));
    layout->addWidget(diskTitle);
    m_diskTable = makeTable(host, { QStringLiteral("#"), QStringLiteral("型号"), QStringLiteral("固件"),
                                    QStringLiteral("总线"), QStringLiteral("介质"), QStringLiteral("容量"),
                                    QStringLiteral("温度"), QStringLiteral("SMART"), QStringLiteral("卷") },
                            112);
    layout->addWidget(m_diskTable);
    layout->addStretch(1);

    auto* note = new QLabel(QStringLiteral("数据来源：\\\\.\\PhysicalDriveX 的 IOCTL_DISK_PERFORMANCE 计数器（各磁盘求和）。"
                                          "该计数器只统计真实读写，不含缓存命中。"),
                            host);
    note->setObjectName(QStringLiteral("HintText"));
    note->setWordWrap(true);
    layout->addWidget(note);
    return host;
}

QWidget* ResourcePage::buildNetworkPage()
{
    auto* host = pageHost(this);
    auto* layout = hostLayout(host);

    auto* chartHost = chartRow(host);
    auto* chartLayout = qobject_cast<QHBoxLayout*>(chartHost->layout());
    m_netRecvChart = addChart(chartHost, QStringLiteral("接收速率"),
                              QStringLiteral("MB/s"), TrendChart::Unit::Megabytes, true);
    m_netSendChart = addChart(chartHost, QStringLiteral("发送速率"),
                              QStringLiteral("MB/s"), TrendChart::Unit::Megabytes, false);
    chartLayout->addWidget(m_netRecvChart);
    chartLayout->addWidget(m_netSendChart);
    layout->addWidget(chartHost);

    auto* stats = new QWidget(host);
    auto* grid = new QGridLayout(stats);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->addWidget(makeCard(stats, QStringLiteral("网络接收"), &m_netValue, &m_netNote), 0, 0);
    grid->setColumnStretch(0, 1);
    layout->addWidget(stats);

    auto* card = new QFrame(host);
    card->setObjectName(QStringLiteral("DenseCard"));
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(14, 12, 14, 12);
    cardLayout->setSpacing(7);
    auto* cardTitle = new QLabel(QStringLiteral("收发明细"), card);
    cardTitle->setObjectName(QStringLiteral("CardTitle"));
    cardLayout->addWidget(cardTitle);
    cardLayout->addWidget(makeDetailRow(card, QStringLiteral("接收速率"), &m_netRecv));
    cardLayout->addWidget(makeDetailRow(card, QStringLiteral("发送速率"), &m_netSend));
    layout->addWidget(card);

    auto* nicTitle = new QLabel(QStringLiteral("网卡明细（地址 / 速率 / 累计流量）"), host);
    nicTitle->setObjectName(QStringLiteral("CardTitle"));
    layout->addWidget(nicTitle);
    m_adapterTable = makeTable(host, { QStringLiteral("网卡"), QStringLiteral("描述"), QStringLiteral("MAC"),
                                       QStringLiteral("状态"), QStringLiteral("速率"), QStringLiteral("IPv4"),
                                       QStringLiteral("网关"), QStringLiteral("接收"), QStringLiteral("发送") },
                               132);
    layout->addWidget(m_adapterTable);
    layout->addStretch(1);

    auto* note = new QLabel(QStringLiteral("数据来源：GetIfTable 累计字节数差值（已按 32 位计数器溢出取模修正）。"
                                          "连接明细与端口信息见“网络”页。"),
                            host);
    note->setObjectName(QStringLiteral("HintText"));
    note->setWordWrap(true);
    layout->addWidget(note);
    return host;
}

TrendChart* ResourcePage::addChart(QWidget* parent, const QString& title, const QString& subtitle,
                                   TrendChart::Unit unit, bool accentStart)
{
    auto* chart = new TrendChart(parent);
    chart->setTitle(title);
    chart->setSubtitle(subtitle);
    chart->setUnit(unit);
    chart->setSeriesColor(accentStart ? Theme::accentStart() : Theme::accentEnd());
    chart->setProperty("accentStart", accentStart);
    chart->setCapacity(120);
    return chart;
}

void ResourcePage::applyAccentTheme()
{
    // 建图时按当时主题色着色，这里按创建时记下的 accentStart 标记重刷一遍
    for (TrendChart* chart : findChildren<TrendChart*>()) {
        const bool start = chart->property("accentStart").toBool();
        chart->setSeriesColor(start ? Theme::accentStart() : Theme::accentEnd());
    }
}

void ResourcePage::ensureCoreRows(int count)
{
    if (!m_coreGrid)
        return;
    while (m_coreLabels.size() < count) {
        const int index = m_coreLabels.size();
        auto* rowHost = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(rowHost);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(6);

        auto* label = new QLabel(QStringLiteral("CPU %1").arg(index), rowHost);
        label->setObjectName(QStringLiteral("FieldLabel"));
        label->setMinimumWidth(48);
        rowLayout->addWidget(label);

        auto* bar = makeBar(rowHost);
        rowLayout->addWidget(bar, 1);

        auto* percent = new QLabel(QStringLiteral("—"), rowHost);
        percent->setObjectName(QStringLiteral("FieldValue"));
        percent->setMinimumWidth(42);
        percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        rowLayout->addWidget(percent);

        const int columns = 4;
        m_coreGrid->addWidget(rowHost, index / columns, index % columns);
        m_coreLabels.push_back(percent);
        m_coreBars.push_back(bar);
    }
    for (int column = 0; column < 4; ++column)
        m_coreGrid->setColumnStretch(column, 1);
}

void ResourcePage::setRefreshInterval(int intervalMs)
{
    if (m_timer)
        m_timer->setInterval(qBound(500, intervalMs, 10000));
}

void ResourcePage::refreshNow()
{
    applySample(m_metrics.sample());
    if (m_tabs && m_tabs->currentIndex() == 1 && (++m_gpuTick % 3 == 1 || m_gpuTick == 1))
        applyGpuSamples();
}

void ResourcePage::applySample(const ResourceSample& sample)
{
    if (!sample.valid) {
        if (m_cpuSubtitle)
            m_cpuSubtitle->setText(QStringLiteral("采样失败"));
        return;
    }

    if (m_cpuValue) {
        m_cpuValue->setText(sample.cpuKnown ? QStringLiteral("%1%").arg(sample.cpuTotalPercent, 0, 'f', 1)
                                            : QStringLiteral("—"));
        m_cpuSubtitle->setText(QStringLiteral("%1 个逻辑核 · 间隔 %2 秒 · 整机平均占用")
                                   .arg(sample.corePercents.size())
                                   .arg(QString::number((m_timer ? m_timer->interval() : 1000) / 1000.0, 'f', 1)));
    }

    ensureCoreRows(sample.corePercents.size());
    for (int index = 0; index < m_coreBars.size(); ++index) {
        const double value = index < sample.corePercents.size() ? sample.corePercents.at(index) : -1.0;
        if (value < 0.0) {
            m_coreBars.at(index)->setValue(0);
            m_coreLabels.at(index)->setText(QStringLiteral("—"));
        } else {
            m_coreBars.at(index)->setValue(static_cast<int>(qBound(0.0, value, 100.0) * 10));
            m_coreLabels.at(index)->setText(QStringLiteral("%1%").arg(value, 0, 'f', 0));
        }
    }

    if (m_physText) {
        m_physText->setText(QStringLiteral("物理内存 %1 / %2（%3%）")
                                .arg(formatBytes(sample.physUsedBytes), formatBytes(sample.physTotalBytes))
                                .arg(sample.physPercent, 0, 'f', 1));
        m_physBar->setValue(static_cast<int>(qBound(0.0, sample.physPercent, 100.0) * 10));

        const double commitPercent = sample.commitLimitBytes > 0
                                         ? 100.0 * static_cast<double>(sample.commitTotalBytes) /
                                               static_cast<double>(sample.commitLimitBytes)
                                         : 0.0;
        m_commitText->setText(QStringLiteral("已提交 %1 / 上限 %2（%3%）")
                                  .arg(formatBytes(sample.commitTotalBytes), formatBytes(sample.commitLimitBytes))
                                  .arg(commitPercent, 0, 'f', 1));
        m_commitBar->setValue(static_cast<int>(qBound(0.0, commitPercent, 100.0) * 10));

        m_cacheText->setText(formatBytes(sample.cacheBytes));
        if (m_memUtilLabel) {
            const double pressure = sample.commitLimitBytes > 0
                                        ? 100.0 * static_cast<double>(sample.commitTotalBytes) /
                                              static_cast<double>(sample.commitLimitBytes)
                                        : 0.0;
            m_memUtilLabel->setText(QStringLiteral("已用 %1% · 可用 %2 · 提交压力 %3%")
                                        .arg(sample.physPercent, 0, 'f', 1)
                                        .arg(formatBytes(sample.physAvailBytes))
                                        .arg(pressure, 0, 'f', 1));
        }
        m_kernelPagedText->setText(formatBytes(sample.kernelPagedBytes));
        m_kernelNonPagedText->setText(formatBytes(sample.kernelNonPagedBytes));
        m_objectText->setText(QStringLiteral("%1 个进程 · %2 线程 · %3 句柄")
                                  .arg(sample.processCount)
                                  .arg(sample.threadCount)
                                  .arg(sample.handleCount));
        m_uptimeText->setText(formatDuration(sample.uptimeSec));
    }

    if (m_diskValue) {
        m_diskValue->setText(sample.diskKnown
                                 ? QStringLiteral("%1/s")
                                       .arg(formatBytes(sample.diskReadBytesPerSec + sample.diskWriteBytesPerSec))
                                 : QStringLiteral("—"));
        m_diskNote->setText(sample.diskKnown ? QStringLiteral("读 + 写合计") : QStringLiteral("磁盘采样不可用"));
        m_diskRead->setText(sample.diskKnown ? QStringLiteral("%1/s").arg(formatBytes(sample.diskReadBytesPerSec))
                                             : QStringLiteral("—"));
        m_diskWrite->setText(sample.diskKnown ? QStringLiteral("%1/s").arg(formatBytes(sample.diskWriteBytesPerSec))
                                              : QStringLiteral("—"));
    }

    if (m_netValue) {
        m_netValue->setText(sample.netKnown ? QStringLiteral("%1/s").arg(formatBytes(sample.netRecvBytesPerSec))
                                            : QStringLiteral("—"));
        m_netNote->setText(sample.netKnown ? QStringLiteral("每秒接收字节数") : QStringLiteral("网络采样不可用"));
        m_netRecv->setText(sample.netKnown ? QStringLiteral("%1/s").arg(formatBytes(sample.netRecvBytesPerSec))
                                           : QStringLiteral("—"));
        m_netSend->setText(sample.netKnown ? QStringLiteral("%1/s").arg(formatBytes(sample.netSendBytesPerSec))
                                           : QStringLiteral("—"));
    }

    constexpr double kMb = 1024.0 * 1024.0;
    if (m_cpuChart)
        m_cpuChart->addSample(sample.cpuTotalPercent, sample.cpuKnown);
    if (m_memChart)
        m_memChart->addSample(sample.physPercent, sample.physTotalBytes > 0);
    if (m_diskReadChart)
        m_diskReadChart->addSample(static_cast<double>(sample.diskReadBytesPerSec) / kMb, sample.diskKnown);
    if (m_diskWriteChart)
        m_diskWriteChart->addSample(static_cast<double>(sample.diskWriteBytesPerSec) / kMb, sample.diskKnown);
    if (m_netRecvChart)
        m_netRecvChart->addSample(static_cast<double>(sample.netRecvBytesPerSec) / kMb, sample.netKnown);
    if (m_netSendChart)
        m_netSendChart->addSample(static_cast<double>(sample.netSendBytesPerSec) / kMb, sample.netKnown);
}

void ResourcePage::applyGpuSamples()
{
    if (!m_gpuLayout)
        return;
    rebuildGpuCards(sampleGpus());
}

void ResourcePage::rebuildGpuCards(const QVector<GpuSample>& samples)
{
    // 清理旧卡片
    while (QLayoutItem* item = m_gpuLayout->takeAt(0)) {
        if (QWidget* widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    m_gpuUsageTexts.clear();
    m_gpuBars.clear();

    bool anyValid = false;
    QStringList names;
    for (const GpuSample& sample : samples) {
        auto* card = new QFrame(m_gpuHost);
        card->setObjectName(QStringLiteral("Card"));
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(14, 12, 14, 12);
        cardLayout->setSpacing(6);

        auto* titleLabel = new QLabel(sample.valid
                                          ? QStringLiteral("GPU %1 · %2").arg(sample.index).arg(sample.name)
                                          : QStringLiteral("显示适配器不可用"),
                                      card);
        titleLabel->setObjectName(QStringLiteral("CardTitle"));
        cardLayout->addWidget(titleLabel);

        if (sample.valid) {
            anyValid = true;
            names << sample.name;

            auto* vendorLabel = new QLabel(QStringLiteral("厂商：%1（厂商 ID 0x%2）")
                                               .arg(sample.vendor)
                                               .arg(sample.vendorId, 4, 16, QLatin1Char('0')),
                                           card);
            vendorLabel->setObjectName(QStringLiteral("FieldValue"));
            cardLayout->addWidget(vendorLabel);

            auto* memoryLabel = new QLabel(
                QStringLiteral("专用显存 %1 · 共享系统内存 %2")
                    .arg(formatBytes(sample.dedicatedVideoBytes), formatBytes(sample.sharedSystemBytes)),
                card);
            memoryLabel->setObjectName(QStringLiteral("FieldValue"));
            memoryLabel->setWordWrap(true);
            cardLayout->addWidget(memoryLabel);

            auto* usage = new QLabel(sample.budgetKnown
                                         ? QStringLiteral("本进程显存用量 %1 / 预算 %2")
                                               .arg(formatBytes(sample.usageBytes), formatBytes(sample.budgetBytes))
                                         : QStringLiteral("显存用量不可用"),
                                     card);
            usage->setObjectName(QStringLiteral("FieldLabel"));
            cardLayout->addWidget(usage);

            auto* bar = makeBar(card);
            if (sample.budgetKnown && sample.budgetBytes > 0) {
                bar->setValue(static_cast<int>(qBound(0.0, 1000.0 * static_cast<double>(sample.usageBytes) /
                                                               static_cast<double>(sample.budgetBytes),
                                                      1000.0)));
            }
            cardLayout->addWidget(bar);

            if (!sample.note.isEmpty()) {
                auto* note = new QLabel(sample.note, card);
                note->setObjectName(QStringLiteral("HintText"));
                note->setWordWrap(true);
                cardLayout->addWidget(note);
            }

            m_gpuUsageTexts.push_back(usage);
            m_gpuBars.push_back(bar);
        } else {
            auto* note = new QLabel(sample.note, card);
            note->setObjectName(QStringLiteral("HintText"));
            note->setWordWrap(true);
            cardLayout->addWidget(note);
        }
        m_gpuLayout->addWidget(card);
    }
    m_gpuLayout->addStretch(1);
    m_gpuSummary->setText(anyValid
                              ? QStringLiteral("已枚举 %1 个显示适配器：%2")
                                    .arg(names.size())
                                    .arg(names.join(QStringLiteral("、")))
                              : samples.value(0).note);

    if (m_gpuChart) {
        for (const GpuSample& sample : samples) {
            if (!sample.valid || !sample.budgetKnown || sample.budgetBytes == 0)
                continue;
            const double percent = 100.0 * static_cast<double>(sample.usageBytes)
                                   / static_cast<double>(sample.budgetBytes);
            m_gpuChart->addSample(percent, true);
            m_gpuChart->setSubtitle(QStringLiteral("%1 的用量 / 预算").arg(sample.name));
            break;
        }
    }
}

void ResourcePage::refreshHardwareDetails()
{
    // ---------------- CPU 详情 ----------------
    if (m_cpuDetailLabel) {
        const CpuDetail cpu = queryCpuDetail();
        QStringList parts;
        parts << QStringLiteral("型号：%1").arg(cpu.brand.isEmpty() ? QStringLiteral("—") : cpu.brand);
        parts << QStringLiteral("标识：%1 · 厂商：%2 · 架构：%3")
                     .arg(cpu.identifier, cpu.vendor, cpu.architecture);
        parts << QStringLiteral("核心：%1 物理 / %2 逻辑 · 基准 %3 MHz · 最高 %4 MHz")
                     .arg(cpu.physicalCores)
                     .arg(cpu.logicalCores)
                     .arg(cpu.baseMHz)
                     .arg(cpu.maxMHz);
        parts << QStringLiteral("缓存：L2 %1 · L3 %2")
                     .arg(formatBytes(cpu.l2Bytes), formatBytes(cpu.l3Bytes));
        parts << QStringLiteral("插槽：%1 · 固件虚拟化：%2")
                     .arg(cpu.socket.isEmpty() ? QStringLiteral("—") : cpu.socket,
                          cpu.virtualizationFirmware ? QStringLiteral("支持") : QStringLiteral("未开启/不支持"));
        m_cpuDetailLabel->setText(parts.join(QLatin1Char('\n')));
    }

    // ---------------- 卷 ----------------
    if (m_volumeTable) {
        QString error;
        const QVector<VolumeEntry> volumes = queryVolumes(&error);
        m_volumeTable->setRowCount(volumes.size());
        quint64 totalAll = 0;
        quint64 freeAll = 0;
        for (int row = 0; row < volumes.size(); ++row) {
            const VolumeEntry& volume = volumes.at(row);
            totalAll += volume.totalBytes;
            freeAll += volume.freeBytes;
            const double usedPercent = volume.totalBytes > 0
                                           ? 100.0 * static_cast<double>(volume.totalBytes - volume.freeBytes) /
                                                 static_cast<double>(volume.totalBytes)
                                           : 0.0;
            m_volumeTable->setItem(row, 0, new QTableWidgetItem(volume.letter));
            m_volumeTable->setItem(row, 1, new QTableWidgetItem(volume.label.isEmpty() ? QStringLiteral("—")
                                                                                       : volume.label));
            m_volumeTable->setItem(row, 2, new QTableWidgetItem(volume.fileSystem.isEmpty()
                                                                    ? QStringLiteral("—")
                                                                    : volume.fileSystem));
            m_volumeTable->setItem(row, 3, new QTableWidgetItem(volume.driveTypeText));
            m_volumeTable->setItem(row, 4, new QTableWidgetItem(volume.ready
                                                                    ? formatBytes(volume.totalBytes)
                                                                    : QStringLiteral("不可用")));
            m_volumeTable->setItem(row, 5, new QTableWidgetItem(volume.ready
                                                                    ? formatBytes(volume.freeBytes)
                                                                    : QStringLiteral("—")));
            m_volumeTable->setItem(row, 6, new QTableWidgetItem(volume.ready
                                                                    ? QStringLiteral("%1%")
                                                                          .arg(usedPercent, 0, 'f', 1)
                                                                    : QStringLiteral("—")));
            m_volumeTable->setItem(row, 7, new QTableWidgetItem(volume.diskIndex >= 0
                                                                    ? QStringLiteral("磁盘 %1")
                                                                          .arg(volume.diskIndex)
                                                                    : QStringLiteral("—")));
        }
        applyWidths(m_volumeTable, { 66, 190, 100, 110, 110, 110, 80, 90 }, 1);
        m_volumeTable->setToolTip(error.isEmpty() ? QString()
                                                  : QStringLiteral("部分卷读取失败：%1").arg(error));

        if (m_diskDetailSummary) {
            m_diskDetailSummary->setText(
                error.isEmpty()
                    ? QStringLiteral("共 %1 个卷 · 合计 %2 · 可用 %3")
                          .arg(volumes.size())
                          .arg(formatBytes(totalAll), formatBytes(freeAll))
                    : QStringLiteral("卷枚举：%1").arg(error));
        }
    }

    // ---------------- 物理磁盘 / SMART / 网卡 ----------------
    QString error;

    if (m_diskTable) {
        const QVector<PhysicalDiskEntry> disks = queryPhysicalDisks(&error);
        m_diskTable->setRowCount(disks.size());
        for (int row = 0; row < disks.size(); ++row) {
            const PhysicalDiskEntry& disk = disks.at(row);
            QString smartText = QStringLiteral("未查询");
            if (disk.smart.queried)
                smartText = disk.smart.healthText.isEmpty() ? QStringLiteral("已查询")
                                                            : disk.smart.healthText;
            m_diskTable->setItem(row, 0, new QTableWidgetItem(QString::number(disk.index)));
            m_diskTable->setItem(row, 1, new QTableWidgetItem(disk.model.isEmpty() ? QStringLiteral("—")
                                                                                  : disk.model));
            m_diskTable->setItem(row, 2, new QTableWidgetItem(disk.firmware.isEmpty() ? QStringLiteral("—")
                                                                                      : disk.firmware));
            m_diskTable->setItem(row, 3, new QTableWidgetItem(disk.busTypeText));
            m_diskTable->setItem(row, 4, new QTableWidgetItem(disk.mediaTypeText));
            m_diskTable->setItem(row, 5, new QTableWidgetItem(disk.sizeBytes > 0 ? formatBytes(disk.sizeBytes)
                                                                                  : QStringLiteral("—")));
            m_diskTable->setItem(row, 6, new QTableWidgetItem(disk.smart.temperatureC >= 0
                                                                  ? QStringLiteral("%1 ℃")
                                                                        .arg(disk.smart.temperatureC)
                                                                  : QStringLiteral("—")));
            auto* smartItem = new QTableWidgetItem(smartText);
            if (disk.smart.predictFailure)
                smartItem->setForeground(QColor(QStringLiteral("#ff6b6b")));
            if (disk.smart.queried)
                smartItem->setToolTip(disk.detail.isEmpty() ? smartText : disk.detail);
            m_diskTable->setItem(row, 7, smartItem);
            m_diskTable->setItem(row, 8, new QTableWidgetItem(disk.volumeLetters.isEmpty()
                                                                  ? QStringLiteral("—")
                                                                  : disk.volumeLetters.join(QLatin1Char(' '))));
        }
        applyWidths(m_diskTable, { 40, 250, 100, 90, 70, 100, 76, 200, 110 }, 1);
    }

    if (m_adapterTable) {
        QString nicError;
        const QVector<NetAdapterEntry> adapters = queryNetAdapters(&nicError);
        m_adapterTable->setRowCount(adapters.size());
        for (int row = 0; row < adapters.size(); ++row) {
            const NetAdapterEntry& adapter = adapters.at(row);
            m_adapterTable->setItem(row, 0, new QTableWidgetItem(adapter.alias));
            m_adapterTable->setItem(row, 1, new QTableWidgetItem(adapter.description));
            m_adapterTable->setItem(row, 2, new QTableWidgetItem(adapter.mac));
            auto* stateItem = new QTableWidgetItem(adapter.operUp ? QStringLiteral("已连接")
                                                                 : QStringLiteral("断开"));
            if (!adapter.operUp)
                stateItem->setForeground(QColor(QStringLiteral("#ffb347")));
            m_adapterTable->setItem(row, 3, stateItem);
            m_adapterTable->setItem(row, 4, new QTableWidgetItem(adapter.speedText));
            m_adapterTable->setItem(row, 5, new QTableWidgetItem(adapter.ipv4.isEmpty()
                                                                  ? QStringLiteral("—")
                                                                  : adapter.ipv4.join(QStringLiteral(", "))));
            m_adapterTable->setItem(row, 6, new QTableWidgetItem(adapter.gateway.isEmpty()
                                                                 ? QStringLiteral("—")
                                                                 : adapter.gateway));
            m_adapterTable->setItem(row, 7, new QTableWidgetItem(formatBytes(adapter.recvBytes)));
            m_adapterTable->setItem(row, 8, new QTableWidgetItem(formatBytes(adapter.sentBytes)));
            if (!adapter.ipv6.isEmpty())
                m_adapterTable->item(row, 5)->setToolTip(adapter.ipv6.join(QLatin1Char('\n')));
        }
        applyWidths(m_adapterTable, { 130, 300, 140, 80, 90, 170, 130, 100, 100 }, 1);
    }

    if (m_diskDetailSummary) {
        QStringList parts = m_diskDetailSummary->text().split(QLatin1Char('\n'));
        if (!error.isEmpty())
            parts << QStringLiteral("物理磁盘：%1").arg(error);
        m_diskDetailSummary->setText(parts.join(QLatin1Char('\n')));
    }
}

} // namespace Sn


