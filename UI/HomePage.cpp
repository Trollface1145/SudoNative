#include "UI/HomePage.h"

#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "Core/HardwareInfo.h"
#include "UI/GlassHelper.h"
#include "UI/Sparkline.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QFrame* makeCard(const QString& title, QWidget* parent, QGridLayout** gridOut)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("Card"));
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);

    auto* titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("CardTitle"));
    layout->addWidget(titleLabel);

    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 4, 0, 0);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(7);
    grid->setColumnMinimumWidth(0, 88);
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
    layout->addStretch(1);   // 内容贴顶，卡片被等高拉伸时不会把标题挤到中间

    *gridOut = grid;
    return card;
}

QLabel* addField(QGridLayout* grid, int row, const QString& label, QWidget* parent)
{
    auto* name = new QLabel(label, parent);
    name->setObjectName(QStringLiteral("FieldLabel"));
    auto* value = new QLabel(QStringLiteral("—"), parent);
    value->setObjectName(QStringLiteral("FieldValue"));
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    value->setWordWrap(true);
    grid->addWidget(name, row, 0, Qt::AlignLeft | Qt::AlignTop);
    grid->addWidget(value, row, 1);
    return value;
}

} // namespace

HomePage::HomePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 14, 16, 14);
    outer->setSpacing(0);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    outer->addWidget(scroll);

    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("PageRoot"));
    auto* pageLayout = new QVBoxLayout(content);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(14);

    pageLayout->addWidget(buildOverviewBand());

    auto* columnsHost = new QWidget(content);
    auto* columns = new QHBoxLayout(columnsHost);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(14);

    auto* columnA = new QVBoxLayout;
    auto* columnB = new QVBoxLayout;
    auto* columnC = new QVBoxLayout;
    for (QVBoxLayout* column : { columnA, columnB, columnC }) {
        column->setSpacing(14);
        column->setContentsMargins(0, 0, 0, 0);
        columns->addLayout(column, 1);
    }
    pageLayout->addWidget(columnsHost, 1);

    // --- 系统 ---
    QGridLayout* systemGrid = nullptr;
    auto* systemCard = makeCard(QStringLiteral("系统"), content, &systemGrid);
    m_osProduct = addField(systemGrid, 0, QStringLiteral("操作系统"), systemCard);
    m_osVersion = addField(systemGrid, 1, QStringLiteral("版本"), systemCard);
    m_arch = addField(systemGrid, 2, QStringLiteral("架构"), systemCard);
    m_computer = addField(systemGrid, 3, QStringLiteral("计算机名"), systemCard);
    m_user = addField(systemGrid, 4, QStringLiteral("当前用户"), systemCard);
    m_screen = addField(systemGrid, 5, QStringLiteral("屏幕"), systemCard);
    m_systemRoot = addField(systemGrid, 6, QStringLiteral("系统目录"), systemCard);
    m_installTime = addField(systemGrid, 7, QStringLiteral("安装时间"), systemCard);
    columnA->addWidget(systemCard);

    // --- 权限与安全 ---
    QGridLayout* privGrid = nullptr;
    auto* privCard = makeCard(QStringLiteral("权限与安全"), content, &privGrid);
    m_permission = addField(privGrid, 0, QStringLiteral("权限状态"), privCard);
    m_integrity = addField(privGrid, 1, QStringLiteral("完整性级别"), privCard);
    m_debugPrivilege = addField(privGrid, 2, QStringLiteral("SeDebugPrivilege"), privCard);
    m_readOnly = addField(privGrid, 3, QStringLiteral("运行模式"), privCard);
    m_glass = addField(privGrid, 4, QStringLiteral("毛玻璃后端"), privCard);

    auto* elevateRow = new QWidget(privCard);
    auto* elevateLayout = new QHBoxLayout(elevateRow);
    elevateLayout->setContentsMargins(0, 8, 0, 0);
    elevateLayout->setSpacing(8);
    auto* elevateButton = new QPushButton(QStringLiteral("以管理员重启"), elevateRow);
    elevateButton->setProperty("accent", true);
    elevateButton->setCursor(Qt::PointingHandCursor);
    elevateLayout->addWidget(elevateButton);
    elevateLayout->addStretch(1);
    connect(elevateButton, &QPushButton::clicked, this, &HomePage::elevateRequested);
    privGrid->addWidget(elevateRow, 5, 0, 1, 2);
    m_elevateRow = elevateRow;

    m_privilegeNote = new QLabel(
        QStringLiteral("非管理员也能查看进程、CPU 与内存；读取更多命令行与内存统计需管理员 + SeDebugPrivilege。"),
        privCard);
    m_privilegeNote->setObjectName(QStringLiteral("HintText"));
    m_privilegeNote->setWordWrap(true);
    privGrid->addWidget(m_privilegeNote, 6, 0, 1, 2);

    columnA->addWidget(privCard);
    columnA->addStretch(1);

    // --- 硬件 ---
    QGridLayout* hwGrid = nullptr;
    auto* hwCard = makeCard(QStringLiteral("硬件"), content, &hwGrid);
    m_cpuName = addField(hwGrid, 0, QStringLiteral("处理器"), hwCard);
    m_cores = addField(hwGrid, 1, QStringLiteral("核心"), hwCard);
    m_memory = addField(hwGrid, 2, QStringLiteral("物理内存"), hwCard);
    m_commit = addField(hwGrid, 3, QStringLiteral("提交内存"), hwCard);
    m_virtualMem = addField(hwGrid, 4, QStringLiteral("虚拟地址空间"), hwCard);
    m_pageSize = addField(hwGrid, 5, QStringLiteral("页面 / 分配粒度"), hwCard);
    m_cpuMhz = addField(hwGrid, 6, QStringLiteral("处理器频率"), hwCard);
    m_uptime = addField(hwGrid, 7, QStringLiteral("运行时间"), hwCard);
    m_bootTime = addField(hwGrid, 8, QStringLiteral("启动时间"), hwCard);
    columnB->addWidget(hwCard);

    // --- 处理器详情 ---
    QGridLayout* cpuGrid = nullptr;
    auto* cpuCard = makeCard(QStringLiteral("处理器详情"), content, &cpuGrid);
    m_cpuDetail = addField(cpuGrid, 0, QStringLiteral("规格"), cpuCard);
    columnB->addWidget(cpuCard);

    // --- 网络适配器 ---
    QGridLayout* netGrid = nullptr;
    auto* netCard = makeCard(QStringLiteral("网络适配器"), content, &netGrid);
    m_adapterSummary = addField(netGrid, 0, QStringLiteral("适配器"), netCard);
    columnC->addWidget(netCard);

    // --- 快速状态 ---
    QGridLayout* quickGrid = nullptr;
    auto* quickCard = makeCard(QStringLiteral("快速状态"), content, &quickGrid);
    m_processCount = addField(quickGrid, 0, QStringLiteral("进程数"), quickCard);
    m_systemCpu = addField(quickGrid, 1, QStringLiteral("整机 CPU"), quickCard);
    m_systemMemory = addField(quickGrid, 2, QStringLiteral("内存占用"), quickCard);
    m_sampling = addField(quickGrid, 3, QStringLiteral("采样"), quickCard);
    m_auditPath = addField(quickGrid, 4, QStringLiteral("审计日志"), quickCard);
    m_privacyNote = new QLabel(QStringLiteral("审计日志仅记录时间、操作、PID/路径、结果与错误码，不记录密码与令牌。"),
                               quickCard);
    m_privacyNote->setObjectName(QStringLiteral("HintText"));
    m_privacyNote->setWordWrap(true);
    quickGrid->addWidget(m_privacyNote, 5, 0, 1, 2);
    columnC->addWidget(quickCard);
    columnC->addStretch(1);

    // --- 存储（卷 + 物理磁盘 + SMART）：横跨整行 ---
    QGridLayout* storageGrid = nullptr;
    auto* storageCard = makeCard(QStringLiteral("存储"), content, &storageGrid);
    m_storageSummary = addField(storageGrid, 0, QStringLiteral("容量"), storageCard);
    m_volumeSummary = addField(storageGrid, 1, QStringLiteral("卷"), storageCard);
    m_diskSummary = addField(storageGrid, 2, QStringLiteral("磁盘"), storageCard);
    columnB->addWidget(storageCard);
    columnB->addStretch(1);

    scroll->setWidget(content);

    m_auditPath->setText(AuditLog::instance().filePath());
    m_glass->setText(Glass::backendDescription());

    refreshSystemInfo();
    refreshPrivilege(queryPrivilegeStatus(), false);
    refreshQuickStatus(SystemSample(), 0, 1000, false);

    m_overviewTimer = new QTimer(this);
    m_overviewTimer->setInterval(1000);
    connect(m_overviewTimer, &QTimer::timeout, this, &HomePage::refreshOverview);
    m_overviewTimer->start();
    refreshOverview();
}

void HomePage::setPageActive(bool active)
{
    if (!m_overviewTimer)
        return;
    if (active) {
        if (!m_overviewTimer->isActive()) {
            m_overviewTimer->start();
            refreshOverview();
        }
    } else if (m_overviewTimer->isActive()) {
        m_overviewTimer->stop();
    }
}

QWidget* HomePage::buildOverviewBand()
{
    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("Card"));
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(10);

    auto* headerRow = new QWidget(card);
    auto* headerLayout = new QHBoxLayout(headerRow);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("本机概览"), headerRow);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("硬件资源合一视图"), headerRow);
    chip->setObjectName(QStringLiteral("ChipOk"));
    headerLayout->addWidget(chip);

    m_ovUpdated = new QLabel(QStringLiteral("—"), headerRow);
    m_ovUpdated->setObjectName(QStringLiteral("HintText"));
    headerLayout->addWidget(m_ovUpdated);
    headerLayout->addStretch(1);

    auto* refreshButton = new QPushButton(QStringLiteral("立即刷新"), headerRow);
    refreshButton->setProperty("accent", true);
    refreshButton->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(refreshButton);
    layout->addWidget(headerRow);

    auto* tiles = new QWidget(card);
    auto* grid = new QGridLayout(tiles);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(10);

    const auto makeTile = [tiles, grid](int column, int row, const QString& name, QLabel** value,
                                        Sparkline** trend, const QColor& color) -> QWidget* {
        auto* tile = new QWidget(tiles);
        auto* tileLayout = new QVBoxLayout(tile);
        tileLayout->setContentsMargins(0, 0, 0, 0);
        tileLayout->setSpacing(4);

        auto* label = new QLabel(name, tile);
        label->setObjectName(QStringLiteral("FieldLabel"));
        tileLayout->addWidget(label);

        auto* number = new QLabel(QStringLiteral("—"), tile);
        number->setObjectName(QStringLiteral("FieldValue"));
        tileLayout->addWidget(number);
        *value = number;

        if (trend) {
            auto* chart = new Sparkline(tile);
            chart->setColor(color);
            chart->setCapacity(60);
            chart->setFixedRange(100.0);
            tileLayout->addWidget(chart);
            *trend = chart;
        }
        grid->addWidget(tile, row, column);
        return tile;
    };

    makeTile(0, 0, QStringLiteral("CPU 占用趋势"), &m_ovCpuValue, &m_ovCpuTrend,
             QColor(0x25, 0x63, 0xEB));
    makeTile(1, 0, QStringLiteral("内存占用趋势"), &m_ovMemValue, &m_ovMemTrend,
             QColor(0x08, 0x91, 0xB2));
    makeTile(2, 0, QStringLiteral("存储占用趋势"), &m_ovStorageValue, &m_ovStorageTrend,
             QColor(0x7C, 0x3A, 0xED));
    makeTile(3, 0, QStringLiteral("磁盘 I/O"), &m_ovDiskValue, nullptr, QColor());
    makeTile(4, 0, QStringLiteral("网络吞吐"), &m_ovNetValue, nullptr, QColor());
    makeTile(0, 1, QStringLiteral("进程 / 线程 / 句柄"), &m_ovCountsValue, nullptr, QColor());
    for (int column = 0; column < 5; ++column)
        grid->setColumnStretch(column, 1);

    layout->addWidget(tiles);

    connect(refreshButton, &QPushButton::clicked, this, &HomePage::refreshOverview);
    return card;
}

void HomePage::applyAccentTheme()
{
    // 存储曲线保持紫色：它跟一级 CPU/内存不能都用一个色，否则一眼分不出哪条是哪条
    if (m_ovCpuTrend)
        m_ovCpuTrend->setColor(Theme::accentStart());
    if (m_ovMemTrend)
        m_ovMemTrend->setColor(Theme::accentEnd());
}

void HomePage::refreshOverview()
{
    const ResourceSample sample = m_metrics.sample();

    if (sample.cpuKnown) {
        m_ovCpuValue->setText(QStringLiteral("%1% · %2 MHz")
                                  .arg(sample.cpuTotalPercent, 0, 'f', 1)
                                  .arg(m_info.cpuMhz));
        m_ovCpuTrend->push(sample.cpuTotalPercent);
    } else {
        m_ovCpuValue->setText(QStringLiteral("—"));
    }

    if (sample.physTotalBytes > 0) {
        m_ovMemValue->setText(QStringLiteral("%1 / %2（%3%）")
                                  .arg(formatBytes(sample.physUsedBytes), formatBytes(sample.physTotalBytes))
                                  .arg(sample.physPercent, 0, 'f', 0));
        m_ovMemTrend->push(sample.physPercent);
    } else {
        m_ovMemValue->setText(QStringLiteral("—"));
    }

    quint64 totalBytes = 0;
    quint64 usedBytes = 0;
    for (const VolumeEntry& volume : queryVolumes()) {
        if (!volume.ready)
            continue;
        totalBytes += volume.totalBytes;
        usedBytes += volume.totalBytes - volume.freeBytes;
    }
    if (totalBytes > 0) {
        const double percent = 100.0 * static_cast<double>(usedBytes) / static_cast<double>(totalBytes);
        m_ovStorageValue->setText(QStringLiteral("%1 / %2（%3%）")
                                      .arg(formatBytes(usedBytes), formatBytes(totalBytes))
                                      .arg(percent, 0, 'f', 0));
        m_ovStorageTrend->push(percent);
    } else {
        m_ovStorageValue->setText(QStringLiteral("—"));
    }

    m_ovDiskValue->setText(sample.diskKnown
                               ? QStringLiteral("读 %1/s · 写 %2/s")
                                     .arg(formatBytes(sample.diskReadBytesPerSec),
                                          formatBytes(sample.diskWriteBytesPerSec))
                               : QStringLiteral("—"));
    m_ovNetValue->setText(sample.netKnown
                              ? QStringLiteral("收 %1/s · 发 %2/s")
                                    .arg(formatBytes(sample.netRecvBytesPerSec), formatBytes(sample.netSendBytesPerSec))
                              : QStringLiteral("—"));
    m_ovCountsValue->setText(QStringLiteral("%1 / %2 / %3")
                                 .arg(sample.processCount)
                                 .arg(sample.threadCount)
                                 .arg(sample.handleCount));

    m_ovUpdated->setText(QStringLiteral("更新于 %1")
                             .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))));
}

void HomePage::refreshSystemInfo()
{
    m_info = collectSystemInfo();

    // 静态信息（卷、物理磁盘 SMART、处理器详情、网卡）不需要每 2 秒重采：
    // SMART 要发 IOCTL、网卡要枚举适配器，而这两类值分钟级才有变化。
    // 首次全采，之后每 15 次（默认间隔 30 秒）才重采一次。
    const bool fullRefresh = !m_infoLoaded || ((++m_infoTicks % 15) == 0);

    m_osProduct->setText(m_info.osProductName.isEmpty() ? QStringLiteral("—") : m_info.osProductName);
    m_osVersion->setText(QStringLiteral("%1（%2）").arg(m_info.osVersion, m_info.displayVersion.isEmpty()
                                                                          ? QStringLiteral("未知版本")
                                                                          : m_info.displayVersion));
    m_arch->setText(m_info.architecture);
    m_computer->setText(m_info.computerName.isEmpty() ? QStringLiteral("—") : m_info.computerName);
    m_user->setText(m_info.userName.isEmpty() ? QStringLiteral("—") : m_info.userName);

    m_cpuName->setText(m_info.cpuName.isEmpty() ? QStringLiteral("—") : m_info.cpuName);
    m_cores->setText(QStringLiteral("物理 %1 / 逻辑 %2").arg(m_info.physicalCores).arg(m_info.logicalCores));

    const quint64 usedBytes = m_info.totalPhysBytes - m_info.availPhysBytes;
    const double percent = m_info.totalPhysBytes > 0
                               ? static_cast<double>(usedBytes) * 100.0 / static_cast<double>(m_info.totalPhysBytes)
                               : 0.0;
    m_memory->setText(QStringLiteral("%1 / %2（%3%）")
                          .arg(formatBytes(usedBytes), formatBytes(m_info.totalPhysBytes))
                          .arg(percent, 0, 'f', 0));
    m_uptime->setText(formatDuration(m_info.uptimeSec));
    m_bootTime->setText(formatDateTime(m_info.bootTimeSec));

    if (QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect geometry = screen->geometry();
        const qreal dpr = screen->devicePixelRatio();
        m_screen->setText(QStringLiteral("%1×%2 · DPI %3% · 缩放 %4x")
                              .arg(geometry.width())
                              .arg(geometry.height())
                              .arg(qRound(screen->logicalDotsPerInch() / 96.0 * 100.0))
                              .arg(dpr, 0, 'f', 2));
    }
    m_systemRoot->setText(m_info.systemRoot.isEmpty() ? QStringLiteral("—") : m_info.systemRoot);
    m_installTime->setText(m_info.installTimeSec > 0 ? formatDateTime(m_info.installTimeSec)
                                                     : QStringLiteral("未知"));

    const quint64 commitUsed = m_info.totalPageFileBytes - m_info.availPageFileBytes;
    const double commitPercent = m_info.totalPageFileBytes > 0
                                     ? 100.0 * static_cast<double>(commitUsed)
                                           / static_cast<double>(m_info.totalPageFileBytes)
                                     : 0.0;
    m_commit->setText(QStringLiteral("%1 / %2（%3%）")
                          .arg(formatBytes(commitUsed), formatBytes(m_info.totalPageFileBytes))
                          .arg(commitPercent, 0, 'f', 1));

    const quint64 virtualUsed = m_info.totalVirtualBytes - m_info.availVirtualBytes;
    m_virtualMem->setText(QStringLiteral("已用 %1 / 用户态上限 %2")
                              .arg(formatBytes(virtualUsed), formatBytes(m_info.totalVirtualBytes)));

    m_pageSize->setText(QStringLiteral("%1 B / %2 B")
                            .arg(m_info.pageSize)
                            .arg(m_info.allocationGranularity));
    m_cpuMhz->setText(m_info.cpuMhz > 0 ? QStringLiteral("约 %1 MHz").arg(m_info.cpuMhz)
                                        : QStringLiteral("未知"));

    // ---------------- 存储 ----------------
    if (!fullRefresh) {
        m_infoLoaded = true;
        return;
    }
    m_infoLoaded = true;

    const QVector<VolumeEntry> volumes = queryVolumes();
    quint64 totalBytes = 0;
    quint64 freeBytes = 0;
    QStringList volumeLines;
    for (const VolumeEntry& volume : volumes) {
        if (!volume.ready)
            continue;
        totalBytes += volume.totalBytes;
        freeBytes += volume.freeBytes;
        const double usedPercent = volume.totalBytes > 0
                                       ? 100.0 * static_cast<double>(volume.totalBytes - volume.freeBytes) /
                                             static_cast<double>(volume.totalBytes)
                                       : 0.0;
        volumeLines << QStringLiteral("%1 %2：%3 / %4（占用 %5%）")
                           .arg(volume.letter,
                                volume.label.isEmpty() ? QStringLiteral("本地磁盘") : volume.label,
                                formatBytes(volume.totalBytes - volume.freeBytes),
                                formatBytes(volume.totalBytes))
                           .arg(usedPercent, 0, 'f', 0);
    }
    m_storageSummary->setText(volumes.isEmpty()
                                  ? QStringLiteral("—")
                                  : QStringLiteral("合计 %1 · 可用 %2 · %3 个卷")
                                        .arg(formatBytes(totalBytes), formatBytes(freeBytes))
                                        .arg(volumes.size()));
    m_volumeSummary->setText(volumeLines.isEmpty() ? QStringLiteral("—")
                                                   : volumeLines.join(QLatin1Char('\n')));

    const QVector<PhysicalDiskEntry> disks = queryPhysicalDisks();
    QStringList diskLines;
    for (const PhysicalDiskEntry& disk : disks) {
        QString line = QStringLiteral("磁盘 %1：%2 · %3 · %4")
                           .arg(disk.index)
                           .arg(disk.model.isEmpty() ? QStringLiteral("未知型号") : disk.model,
                                disk.busTypeText, disk.mediaTypeText);
        if (disk.sizeBytes > 0)
            line += QStringLiteral(" · %1").arg(formatBytes(disk.sizeBytes));
        if (disk.smart.queried) {
            line += disk.smart.temperatureC >= 0
                        ? QStringLiteral(" · %1℃").arg(disk.smart.temperatureC)
                        : QStringLiteral(" · 温度不可读");
            line += disk.smart.predictFailure ? QStringLiteral(" · SMART 预警")
                                              : QStringLiteral(" · SMART 正常");
        }
        diskLines << line;
    }
    m_diskSummary->setText(diskLines.isEmpty() ? QStringLiteral("—") : diskLines.join(QLatin1Char('\n')));

    // ---------------- 处理器详情 ----------------
    const CpuDetail cpu = queryCpuDetail();
    m_cpuDetail->setText(QStringLiteral("%1\n%2 物理核 / %3 逻辑核 · 基准 %4 MHz · 最高 %5 MHz\n"
                                        "L2 %6 · L3 %7 · 插槽 %8 · 固件虚拟化 %9")
                             .arg(cpu.brand.isEmpty() ? QStringLiteral("—") : cpu.brand)
                             .arg(cpu.physicalCores)
                             .arg(cpu.logicalCores)
                             .arg(cpu.baseMHz)
                             .arg(cpu.maxMHz)
                             .arg(formatBytes(cpu.l2Bytes), formatBytes(cpu.l3Bytes),
                                  cpu.socket.isEmpty() ? QStringLiteral("—") : cpu.socket,
                                  cpu.virtualizationFirmware ? QStringLiteral("支持")
                                                             : QStringLiteral("未开启/不支持")));

    // ---------------- 网络适配器 ----------------
    const QVector<NetAdapterEntry> adapters = queryNetAdapters();
    QStringList adapterLines;
    for (const NetAdapterEntry& adapter : adapters) {
        QString line = QStringLiteral("%1（%2）· %3 · %4")
                           .arg(adapter.alias,
                                adapter.description.isEmpty() ? QStringLiteral("未知硬件") : adapter.description,
                                adapter.operUp ? QStringLiteral("已连接") : QStringLiteral("断开"),
                                adapter.speedText.isEmpty() ? QStringLiteral("速率未知") : adapter.speedText);
        if (!adapter.ipv4.isEmpty())
            line += QStringLiteral(" · %1").arg(adapter.ipv4.join(QStringLiteral(", ")));
        if (!adapter.gateway.isEmpty())
            line += QStringLiteral(" · 网关 %1").arg(adapter.gateway);
        adapterLines << line;
    }
    m_adapterSummary->setText(adapterLines.isEmpty() ? QStringLiteral("—") : adapterLines.join(QLatin1Char('\n')));
}

void HomePage::refreshPrivilege(const PrivilegeStatus& status, bool readOnlyMode)
{
    m_permission->setText(status.isElevated ? QStringLiteral("管理员（已提升）") : QStringLiteral("普通权限"));
    m_integrity->setText(integrityLevelText(status.integrity));

    if (status.debugPrivilegeEnabled)
        m_debugPrivilege->setText(QStringLiteral("已启用"));
    else if (status.debugPrivilegePresent)
        m_debugPrivilege->setText(QStringLiteral("存在但未启用"));
    else
        m_debugPrivilege->setText(QStringLiteral("令牌中不存在"));

    m_readOnly->setText(readOnlyMode ? QStringLiteral("仅只读模式") : QStringLiteral("完整模式（仅含任务管理）"));
    m_elevateRow->setVisible(!status.isElevated);
    m_privilegeNote->setVisible(!status.isElevated);
}

void HomePage::refreshQuickStatus(const SystemSample& system, int processCount, int intervalMs, bool paused)
{
    m_processCount->setText(QString::number(processCount));
    m_systemCpu->setText(system.cpuKnown ? QStringLiteral("%1%").arg(system.cpuPercent, 0, 'f', 1)
                                         : QStringLiteral("—"));
    m_systemMemory->setText(system.totalPhysBytes > 0
                                ? QStringLiteral("%1 / %2（%3%）")
                                      .arg(formatBytes(system.usedPhysBytes), formatBytes(system.totalPhysBytes))
                                      .arg(system.memPercent, 0, 'f', 0)
                                : QStringLiteral("—"));
    m_sampling->setText(QStringLiteral("%1 秒刷新 · %2")
                            .arg(intervalMs / 1000)
                            .arg(paused ? QStringLiteral("已暂停") : QStringLiteral("运行中")));
    m_auditPath->setText(AuditLog::instance().filePath());
}

} // namespace Sn
