#include "UI/ProcessPage.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <algorithm>

#include <windows.h>

#include "Core/AuditLog.h"
#include "Core/FileActions.h"
#include "Core/IntegrityActions.h"
#include "Core/KernelLink.h"
#include "Core/NativeApi.h"
#include "Core/ProcessActions.h"
#include "Core/ProcessSampler.h"
#include "Core/Settings.h"
#include "UI/ChartWidget.h"
#include "UI/DangerDialogs.h"
#include "UI/Dialogs.h"
#include "UI/MemoryEditorDialog.h"
#include "UI/ProcessDetailDialog.h"
#include "UI/ProcessFilterProxy.h"
#include "UI/ProcessGroupModel.h"
#include "UI/ProcessTableModel.h"
#include "UI/Theme.h"

namespace Sn {

ProcessPage::ProcessPage(ProcessSampler* sampler, QWidget* parent)
    : QWidget(parent)
    , m_sampler(sampler)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();

    connect(m_sampler, &ProcessSampler::snapshotReady, this,
            [this](const QVector<Sn::ProcessSample>& processes, const Sn::SystemSample& system,
                   bool firstSample) {
                // 离屏冒烟会注入假样本：此时必须忽略仍在途的真实快照，否则注入数据被覆盖，
                // 选中/身份断言就成了随机结果。
                if (m_ignoreLiveSnapshots)
                    return;
                handleSnapshot(processes, system, firstSample);
            });
    connect(m_sampler, &ProcessSampler::samplingError, this, [this](const QString& message) {
        emit userMessage(message);
    });
}

void ProcessPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    // ---------------- 工具栏 ----------------
    auto* toolbar = new QWidget(this);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(8);

    m_search = new QLineEdit(toolbar);
    m_search->setPlaceholderText(QStringLiteral("搜索进程名 / PID / 路径 / 命令行"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(260);
    toolbarLayout->addWidget(m_search);

    auto* pauseButton = new QPushButton(QStringLiteral("暂停刷新"), toolbar);
    pauseButton->setCheckable(true);
    pauseButton->setCursor(Qt::PointingHandCursor);
    pauseButton->setToolTip(QStringLiteral("暂停后保留历史曲线，继续后从当前时刻接着画"));
    m_pauseButton = pauseButton;
    toolbarLayout->addWidget(pauseButton);

    auto* refreshButton = new QPushButton(QStringLiteral("立即刷新"), toolbar);
    refreshButton->setCursor(Qt::PointingHandCursor);
    refreshButton->setToolTip(QStringLiteral("不等下一个采样周期，马上采集一次并重画列表与曲线"));
    toolbarLayout->addWidget(refreshButton);

    m_intervalBox = new QComboBox(toolbar);
    m_intervalBox->addItem(QStringLiteral("1 秒"), 1000);
    m_intervalBox->addItem(QStringLiteral("2 秒"), 2000);
    m_intervalBox->addItem(QStringLiteral("5 秒"), 5000);
    // 以前用 setMaximumWidth(104) 把「1 秒」挤成半截，这里按内容给宽度
    m_intervalBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_intervalBox->setMinimumWidth(96);
    toolbarLayout->addWidget(m_intervalBox);

    m_categoryBox = new QComboBox(toolbar);
    m_categoryBox->addItem(QStringLiteral("全部分类"), -1);
    for (int index = 0; index < 5; ++index) {
        m_categoryBox->addItem(processCategoryText(static_cast<ProcessCategory>(index)), index);
    }
    m_categoryBox->setMaximumWidth(150);
    m_categoryBox->setToolTip(QStringLiteral("按系统 / 活跃 / 后台 / 挂起 / 运行分类筛选"));
    toolbarLayout->addWidget(m_categoryBox);

    toolbarLayout->addStretch(1);

    m_readOnlyChip = new QLabel(QStringLiteral("仅只读模式"), toolbar);
    m_readOnlyChip->setObjectName(QStringLiteral("ChipWarn"));
    m_readOnlyChip->setVisible(false);
    toolbarLayout->addWidget(m_readOnlyChip);

    m_crosshairButton = new QPushButton(QStringLiteral("应用瞄准镜"), toolbar);
    m_crosshairButton->setCursor(Qt::PointingHandCursor);
    m_crosshairButton->setToolTip(QStringLiteral("点击后进入透明准星拾取模式，左键确认目标窗口，Esc 取消"));
    toolbarLayout->addWidget(m_crosshairButton);

    m_detailsButton = new QPushButton(QStringLiteral("详细信息"), toolbar);
    m_detailsButton->setCursor(Qt::PointingHandCursor);
    m_detailsButton->setToolTip(QStringLiteral("查看选中进程的 CPU / 磁盘 / 内存 / 网络 / 签名明细（只读）"));
    toolbarLayout->addWidget(m_detailsButton);

    m_dangerButton = new QToolButton(toolbar);
    m_dangerButton->setText(QStringLiteral("危险操作"));
    m_dangerButton->setPopupMode(QToolButton::InstantPopup);
    m_dangerButton->setCursor(Qt::PointingHandCursor);
    m_dangerButton->setProperty("danger", true);
    toolbarLayout->addWidget(m_dangerButton);

    auto* killButton = new QPushButton(QStringLiteral("结束进程"), toolbar);
    killButton->setProperty("danger", true);
    killButton->setCursor(Qt::PointingHandCursor);
    m_killButton = killButton;
    toolbarLayout->addWidget(killButton);

    auto* killTreeButton = new QPushButton(QStringLiteral("结束进程树"), toolbar);
    killTreeButton->setProperty("danger", true);
    killTreeButton->setCursor(Qt::PointingHandCursor);
    m_killTreeButton = killTreeButton;
    toolbarLayout->addWidget(killTreeButton);

    root->addWidget(toolbar);

    // ---------------- 表格（分类折叠树） ----------------
    m_model = new ProcessTableModel(this);
    m_proxy = new ProcessFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setDynamicSortFilter(false);

    m_groupModel = new ProcessGroupModel(m_proxy, this);

    m_table = new QTreeView(this);
    m_table->setModel(m_groupModel);
    m_table->setRootIsDecorated(true);
    m_table->setItemsExpandable(true);
    m_table->setIndentation(16);
    m_table->setUniformRowHeights(true);
    m_table->setAllColumnsShowFocus(false);
    m_table->setExpandsOnDoubleClick(false);  // 双击留给“查看详细信息”
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(ProcessTableModel::PidColumn, Qt::AscendingOrder);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideRight);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->setTabKeyNavigation(false);
    m_table->setMinimumHeight(170);
    root->addWidget(m_table, 1);

    const QVector<int> widths = { 60, 60, 100, 190, 134, 210, 168, 72, 44, 88, 44, 200, 138,
                                  46, 52, 46, 46, 82, 82, 82, 82, 68, 48, 56, 180, 140, 168 };
    m_table->header()->setHighlightSections(false);
    m_table->header()->setSectionsClickable(true);
    m_table->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->header()->setStretchLastSection(true);
    for (int column = 0; column < ProcessTableModel::ColumnCount && column < widths.size(); ++column)
        m_table->setColumnWidth(column, widths.at(column));

    // 第 0 列既是 PID 又是树列：宽度必须自己算，要额外留出缩进、分支箭头和单元格内边距，
    // 否则子行的 PID 会被省略成“123…”。这里按 7 位数字的实际字宽来定。
    const int pidTextWidth = m_table->fontMetrics().horizontalAdvance(QStringLiteral("8888888"));
    const int pidColumnWidth = pidTextWidth + m_table->indentation() + 30;
    m_table->setColumnWidth(ProcessTableModel::PidColumn, pidColumnWidth);

    // ---------------- 曲线 ----------------
    auto* chartArea = new QWidget(this);
    auto* chartGrid = new QGridLayout(chartArea);
    chartGrid->setContentsMargins(0, 0, 0, 0);
    chartGrid->setHorizontalSpacing(10);
    chartGrid->setVerticalSpacing(8);

    m_systemCpuChart = new TrendChart(chartArea);
    m_systemCpuChart->setTitle(QStringLiteral("整机 CPU"));
    m_systemCpuChart->setSeriesColor(Theme::accentStart());
    m_systemCpuChart->setUnit(TrendChart::Unit::Percent);

    m_systemMemoryChart = new TrendChart(chartArea);
    m_systemMemoryChart->setTitle(QStringLiteral("整机内存"));
    m_systemMemoryChart->setSeriesColor(Theme::accentEnd());
    m_systemMemoryChart->setUnit(TrendChart::Unit::Percent);

    m_processCpuChart = new TrendChart(chartArea);
    m_processCpuChart->setTitle(QStringLiteral("选中进程 CPU"));
    m_processCpuChart->setSeriesColor(Theme::accentStart());
    m_processCpuChart->setUnit(TrendChart::Unit::Percent);
    m_processCpuChart->setSubtitle(QStringLiteral("未选中"));

    m_processMemoryChart = new TrendChart(chartArea);
    m_processMemoryChart->setTitle(QStringLiteral("选中进程内存"));
    m_processMemoryChart->setSeriesColor(Theme::accentEnd());
    m_processMemoryChart->setUnit(TrendChart::Unit::Megabytes);
    m_processMemoryChart->setSubtitle(QStringLiteral("未选中"));

    // 磁盘视图：整机读写合计 + 选中进程自身的读写速率
    m_systemDiskChart = new TrendChart(chartArea);
    m_systemDiskChart->setTitle(QStringLiteral("整机磁盘"));
    m_systemDiskChart->setSeriesColor(Theme::accentStart());
    m_systemDiskChart->setUnit(TrendChart::Unit::Megabytes);
    m_systemDiskChart->setSubtitle(QStringLiteral("读 + 写"));

    m_processDiskChart = new TrendChart(chartArea);
    m_processDiskChart->setTitle(QStringLiteral("选中进程磁盘"));
    m_processDiskChart->setSeriesColor(Theme::accentEnd());
    m_processDiskChart->setUnit(TrendChart::Unit::Megabytes);
    m_processDiskChart->setSubtitle(QStringLiteral("未选中"));

    chartGrid->addWidget(m_systemCpuChart, 0, 0);
    chartGrid->addWidget(m_systemMemoryChart, 0, 1);
    chartGrid->addWidget(m_systemDiskChart, 0, 2);
    chartGrid->addWidget(m_processCpuChart, 1, 0);
    chartGrid->addWidget(m_processMemoryChart, 1, 1);
    chartGrid->addWidget(m_processDiskChart, 1, 2);
    for (int column = 0; column < 3; ++column)
        chartGrid->setColumnStretch(column, 1);

    applyAccentTheme();

    // 两行卡片：不允许再写死 196/206 那种单行时代的高度。容器比 QGridLayout 的最小高度还矮时，
    // 网格会把第二行往上挪、卡片却保持 132 的最小高度，结果就是"选中进程"那行压住"整机"那行。
    constexpr int chartRows = 2;
    const int chartMinHeight = chartRows * TrendChart::MinimumCardHeight
                               + (chartRows - 1) * chartGrid->verticalSpacing();
    chartArea->setMinimumHeight(chartMinHeight);
    chartArea->setMaximumHeight(chartMinHeight + 24);
    root->addWidget(chartArea);

    // ---------------- 状态行 ----------------
    auto* statusRow = new QWidget(this);
    auto* statusLayout = new QHBoxLayout(statusRow);
    statusLayout->setContentsMargins(2, 0, 2, 0);
    statusLayout->setSpacing(12);
    m_countLabel = new QLabel(statusRow);
    m_countLabel->setObjectName(QStringLiteral("HintText"));
    m_selectionLabel = new QLabel(statusRow);
    m_selectionLabel->setObjectName(QStringLiteral("HintText"));
    statusLayout->addWidget(m_countLabel);
    statusLayout->addStretch(1);
    statusLayout->addWidget(m_selectionLabel);
    root->addWidget(statusRow);

    // ---------------- 交互 ----------------
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_proxy->setFilterText(text);
        m_groupModel->rebuild();
        updateStatusLine();
    });

    connect(pauseButton, &QPushButton::toggled, this, [this](bool checked) {
        m_paused = checked;
        m_pauseButton->setText(checked ? QStringLiteral("继续刷新") : QStringLiteral("暂停刷新"));
        m_sampler->setPaused(checked);
        m_systemCpuChart->setPaused(checked);
        m_systemMemoryChart->setPaused(checked);
        m_systemDiskChart->setPaused(checked);
        m_processCpuChart->setPaused(checked);
        m_processMemoryChart->setPaused(checked);
        m_processDiskChart->setPaused(checked);
    });

    connect(refreshButton, &QPushButton::clicked, this, [this]() {
        m_sampler->requestRefresh();
    });

    connect(m_intervalBox, &QComboBox::currentIndexChanged, this, [this](int index) {
        const int ms = m_intervalBox->itemData(index).toInt();
        m_sampler->setInterval(ms);
    });

    connect(m_categoryBox, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_proxy->setCategoryFilter(m_categoryBox->itemData(index).toInt());
        m_groupModel->rebuild();
        updateStatusLine();
    });

    connect(killButton, &QPushButton::clicked, this, [this]() { killSelected(false); });
    connect(killTreeButton, &QPushButton::clicked, this, [this]() { killSelected(true); });
    connect(m_detailsButton, &QPushButton::clicked, this, &ProcessPage::showDetails);

    connect(m_crosshairButton, &QPushButton::clicked, this, [this]() {
        if (!m_policy.allowCrosshair) {
            QMessageBox::information(this, QStringLiteral("应用瞄准镜"),
                                     QStringLiteral("当前策略禁止瞄准拾取。"));
            return;
        }
        emit userMessage(QStringLiteral("应用瞄准镜：把光标移到目标窗口上，左键确认，Esc 取消。"));
        emit crosshairRequested();
    });

    buildDangerMenu();

    connect(m_table, &QTreeView::customContextMenuRequested, this, &ProcessPage::showContextMenu);
    connect(m_table, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        if (index.isValid() && index.parent().isValid())
            showDetails();
    });

    connect(m_groupModel, &ProcessGroupModel::rebuilt, this, &ProcessPage::restoreGroupState);

    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        // 装填模型 / 重建分组树时，Qt 会先清空再恢复选中：这不是用户取消选择，
        // 不能在这里丢掉跟踪身份，否则 PID 复用就检测不到了。
        if (m_modelUpdating) {
            updateActionButtons();
            return;
        }
        const ProcessSample* sample = selectedSample();
        if (!sample) {
            // 选中被清掉（用户取消选择 / 行消失）：停止跟踪，让曲线回到“未选中”
            if (m_tracked.pid != 0) {
                m_tracked = ProcessIdentity();
                m_missingTicks = 0;
                m_processCpuChart->clear();
                m_processMemoryChart->clear();
                m_processDiskChart->clear();
                m_ioPid = 0;
                updateSelectionCharts(true);
                updateStatusLine();
            }
            updateActionButtons();
            return;
        }
        if (m_tracked.pid != sample->pid) {
            beginTracking(*sample);
        } else if (!identityOf(*sample).sameProcess(m_tracked)) {
            // 同一个 PID 但创建时间/映像名变了：这不是原来那个进程，绝不能接着画
            beginTracking(*sample);
        }
        updateActionButtons();
    });

    updateActionButtons();
    updateStatusLine();
}

void ProcessPage::updateActionButtons()
{
    const bool hasSelection = selectedPid() != 0;
    m_killButton->setEnabled(m_policy.allowTerminate && hasSelection);
    m_killTreeButton->setEnabled(m_policy.allowTerminate && hasSelection);
    m_crosshairButton->setEnabled(m_policy.allowCrosshair);
    m_crosshairButton->setToolTip(m_policy.allowCrosshair
                                      ? QStringLiteral("点击后进入透明准星拾取模式，左键确认目标窗口，Esc 取消")
                                      : QStringLiteral("当前策略禁止瞄准拾取"));

    m_killButton->setToolTip(m_policy.allowTerminate
                                 ? QString()
                                 : (m_policy.terminateHint.isEmpty() ? QStringLiteral("当前模式禁用结束进程")
                                                                     : m_policy.terminateHint));
    m_killTreeButton->setToolTip(m_killButton->toolTip());
}

void ProcessPage::buildDangerMenu()
{
    auto* menu = new QMenu(m_dangerButton);
    menu->setToolTipsVisible(true);

    // 这里只放真正的“危险操作”：查看详情、内存查看属于只读入口，已移到工具栏与右键菜单顶部
    QAction* header = menu->addAction(QStringLiteral("危险操作（均需二次确认）"));
    header->setEnabled(false);

    m_integrityAction = menu->addAction(QStringLiteral("降低完整性级别…"));
    m_removeImageAction = menu->addAction(QStringLiteral("删除主程序…"));
    menu->addSeparator();
    m_kernelAction = menu->addAction(QStringLiteral("Ring 0 结束进程…"));

    m_integrityAction->setToolTip(m_policy.integrityHint);
    m_removeImageAction->setToolTip(m_policy.imageHint);
    m_kernelAction->setToolTip(m_policy.kernelHint);

    m_integrityAction->setEnabled(m_policy.allowIntegrityChange);
    m_removeImageAction->setEnabled(m_policy.allowImageDelete);
    m_kernelAction->setEnabled(m_policy.allowKernelTerminate);

    connect(m_integrityAction, &QAction::triggered, this, &ProcessPage::changeIntegrity);
    connect(m_removeImageAction, &QAction::triggered, this, &ProcessPage::deleteImage);
    connect(m_kernelAction, &QAction::triggered, this, &ProcessPage::kernelTerminate);

    m_dangerButton->setMenu(menu);
    updateActionButtons();
}

void ProcessPage::setPolicy(const ActionPolicy& policy)
{
    m_policy = policy;

    if (m_integrityAction) {
        m_integrityAction->setEnabled(policy.allowIntegrityChange);
        m_integrityAction->setToolTip(policy.integrityHint);
    }
    if (m_removeImageAction) {
        m_removeImageAction->setEnabled(policy.allowImageDelete);
        m_removeImageAction->setToolTip(policy.imageHint);
    }
    if (m_kernelAction) {
        m_kernelAction->setEnabled(policy.allowKernelTerminate);
        m_kernelAction->setToolTip(policy.kernelHint);
    }

    m_dangerButton->setToolTip(policy.safeMode
                                   ? QStringLiteral("安全模式：危险操作全部禁用（可在横幅或设置中切换）")
                                   : QStringLiteral("危险操作：降低完整性级别 / 删除主程序 / Ring 0 结束进程"));
    updateActionButtons();
}

void ProcessPage::previewSnapshot(const QVector<ProcessSample>& processes)
{
    SystemSample system;
    handleSnapshot(processes, system, true);
}

void ProcessPage::setLiveSnapshotsIgnored(bool ignored)
{
    m_ignoreLiveSnapshots = ignored;
}

void ProcessPage::applyCrosshairTarget(const WindowTarget& target)
{
    if (!target.valid || target.pid == 0) {
        QMessageBox::information(this, QStringLiteral("应用瞄准镜"),
                                 QStringLiteral("没有命中可用窗口。"));
        return;
    }

    selectPid(target.pid);

    QStringList lines;
    lines << QStringLiteral("窗口标题：%1").arg(target.title);
    lines << QStringLiteral("窗口类名：%1").arg(target.className);
    lines << QStringLiteral("进程：%1（PID %2）").arg(target.processName, QString::number(target.pid));
    lines << QStringLiteral("完整性级别：%1").arg(integrityLevelText(target.integrity));
    lines << QStringLiteral("路径：%1").arg(target.path.isEmpty() ? QStringLiteral("拒绝访问") : target.path);
    if (target.viaUwpHost)
        lines << QStringLiteral("UWP：已从 ApplicationFrameHost 代理解析到实际进程");
    if (!target.note.isEmpty())
        lines << QStringLiteral("说明：%1").arg(target.note);
    lines << QStringLiteral("");
    lines << QStringLiteral("已在进程表中选中该 PID，未执行任何危险操作。");

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("应用瞄准镜结果"));
    box.setIcon(QMessageBox::Information);
    box.setText(QStringLiteral("已选中 %1（PID %2）").arg(target.processName, QString::number(target.pid)));
    box.setInformativeText(lines.join(QLatin1Char('\n')));
    box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    box.exec();
}

void ProcessPage::restoreGroupState()
{
    if (!m_table || !m_groupModel)
        return;
    // 分组行的标题必须横跨整行，否则会被挤在 PID 窄列里显示成“活…”
    const int groups = m_groupModel->rowCount();
    for (int row = 0; row < groups; ++row) {
        const QModelIndex index = m_groupModel->index(row, 0);
        const int category = m_groupModel->groupCategory(index);
        if (category < 0)
            continue;
        m_table->setFirstColumnSpanned(row, QModelIndex(), true);
        m_table->setExpanded(index, !m_groupModel->isCollapsed(category));
    }

    // 重置会清掉选中：按当前跟踪的身份重新选回来（PID 复用时不选，免得选到别的进程）
    if (m_tracked.pid != 0) {
        const ProcessSample* tracked = m_model->sampleForPid(m_tracked.pid);
        if (!tracked || !identityOf(*tracked).sameProcess(m_tracked))
            return;
        const QModelIndex target = m_groupModel->indexForPid(m_tracked.pid);
        if (target.isValid()) {
            if (const QModelIndex groupIndex = target.parent(); groupIndex.isValid())
                m_table->setExpanded(groupIndex, true);
            m_table->selectionModel()->select(target, QItemSelectionModel::ClearAndSelect
                                                          | QItemSelectionModel::Rows);
        }
    }
}

void ProcessPage::selectPid(quint32 pid)
{
    if (pid == 0 || !m_groupModel)
        return;

    const QModelIndex index = m_groupModel->indexForPid(pid);
    if (index.isValid()) {
        if (const QModelIndex groupIndex = index.parent(); groupIndex.isValid())
            m_table->setExpanded(groupIndex, true);
        m_table->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect
                                                     | QItemSelectionModel::Rows);
        m_table->scrollTo(index, QAbstractItemView::PositionAtCenter);
        m_table->setFocus();
        updateStatusLine();
        return;
    }

    emit userMessage(QStringLiteral("进程表中没有 PID %1（可能已退出，或被搜索条件过滤）").arg(pid));
}

void ProcessPage::showProcessDetail(quint32 pid)
{
    if (pid == 0)
        return;
    selectPid(pid);
    const ProcessSample* sample = selectedSample();
    if (!sample || sample->pid != pid) {
        emit userMessage(QStringLiteral("无法打开 PID %1 的详情（进程已退出或被过滤）").arg(pid));
        return;
    }
    showDetails();
}

void ProcessPage::showDetails()
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("进程详细信息"),
                                 QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    ProcessDetailDialog dialog(*sample, this);
    dialog.exec();
}

void ProcessPage::showMemoryEditor()
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("内存查看 / 编辑"),
                                 QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    MemoryEditorDialog dialog(sample->pid, sample->name, m_policy.fullMode, this);
    dialog.exec();
}

void ProcessPage::changeIntegrity()
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("降低完整性级别"),
                                 QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    if (!m_policy.allowIntegrityChange) {
        QMessageBox::information(this, QStringLiteral("降低完整性级别"),
                                 QStringLiteral("当前策略未开放该能力。\n\n%1")
                                     .arg(m_policy.integrityHint));
        return;
    }

    const quint32 selfPid = GetCurrentProcessId();
    const QString reason = protectionReason(*sample, selfPid);
    if (!reason.isEmpty()) {
        AuditLog::instance().record(QStringLiteral("integrity-refused"), sample->pid, sample->path, false, 0,
                                    reason);
        QMessageBox::warning(this, QStringLiteral("已拒绝"), reason);
        return;
    }

    if (!NativeApi::debugPrivilegeEnabled()) {
        QMessageBox::warning(this, QStringLiteral("缺少 SeDebugPrivilege"),
                             QStringLiteral("降低完整性级别需要先启用 SeDebugPrivilege。"
                                            "请在主界面横幅中启用后重试。"));
        return;
    }

    IntegrityLevel target = IntegrityLevel::Unknown;
    if (!DangerDialogs::chooseIntegrityTarget(this, sample->integrity, &target))
        return;

    if (!DangerDialogs::confirmIntegrityDowngrade(this, sample->name, sample->pid, sample->path,
                                                  sample->integrity, target))
        return;

    const IntegrityChangeResult result = changeIntegrityLevel(sample->pid, target);
    AuditLog::instance().record(QStringLiteral("integrity-downgrade"), sample->pid, sample->path, result.ok,
                                result.win32Error,
                                QStringLiteral("from=%1 to=%2 %3")
                                    .arg(integrityLevelText(result.from), integrityLevelText(result.to),
                                         result.message));
    DangerDialogs::showNativeResult(this, QStringLiteral("降低完整性级别"), result.ok, result.message,
                                    result.win32Error, result.ntstatus);
    m_sampler->requestRefresh();
}

void ProcessPage::deleteImage()
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("删除主程序"),
                                 QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    if (!m_policy.allowImageDelete) {
        QMessageBox::information(this, QStringLiteral("删除主程序"),
                                 QStringLiteral("当前策略未开放该能力。\n\n%1").arg(m_policy.imageHint));
        return;
    }

    const quint32 selfPid = GetCurrentProcessId();
    const KernelStatus kernelStatus = queryKernelStatus();
    const bool kernelAvailable = kernelStatus.state == KernelComponentState::Running
                                 && kernelStatus.deviceOpen;
    const QString reason = imageDeleteProtectionReason(*sample, selfPid, kernelAvailable);
    if (!reason.isEmpty()) {
        AuditLog::instance().record(QStringLiteral("image-delete-refused"), sample->pid, sample->path, false, 0,
                                    reason);
        QMessageBox::warning(this, QStringLiteral("已拒绝"), reason);
        return;
    }

    if (sample->path.isEmpty() || sample->pathDenied) {
        AuditLog::instance().record(QStringLiteral("image-delete-refused"), sample->pid, QString(), false, 0,
                                    QStringLiteral("路径不可用"));
        QMessageBox::warning(this, QStringLiteral("删除主程序"),
                             QStringLiteral("无法读取该进程的可执行文件路径（拒绝访问），已拒绝。"));
        return;
    }

    const QString protectedReason = protectedDirectoryReason(sample->path);
    if (!protectedReason.isEmpty()) {
        AuditLog::instance().record(QStringLiteral("image-delete-refused"), sample->pid, sample->path, false, 0,
                                    protectedReason);
        QMessageBox::warning(this, QStringLiteral("已拒绝"), protectedReason);
        return;
    }

    QString extraRisk;
    if (sample->pid == selfPid) {
        extraRisk = QStringLiteral("目标是 SudoNative 自己：映像正在运行，通常不会立即消失，"
                                   "会落到“重启后删除”；当前会话不受影响，但重启前请不要依赖这个文件。");
    }

    if (!DangerDialogs::confirmImageDelete(this, sample->name, sample->pid, sample->path, extraRisk))
        return;

    FileDeleteResult result = deleteImageFile(sample->path);
    QString channel = QStringLiteral("用户态");
    if (!result.ok && kernelAvailable) {
        // 用户态拿不到 DELETE 权限、或被运行中的映像挡住时，改走内核句柄
        const KernelAction kernelResult = deleteFileAtKernel(sample->path);
        AuditLog::instance().record(QStringLiteral("image-delete-kernel"), sample->pid, sample->path,
                                    kernelResult.ok, kernelResult.win32Error, kernelResult.message);
        if (kernelResult.ok) {
            result.ok = true;
            result.scheduledOnReboot = false;
            result.message = kernelResult.message;
            channel = QStringLiteral("内核句柄");
        } else {
            result.message += QStringLiteral("\n\n内核通道也未成功：%1").arg(kernelResult.message);
            channel = QStringLiteral("用户态 → 内核句柄");
        }
    }

    AuditLog::instance().record(QStringLiteral("image-delete"), sample->pid, sample->path, result.ok,
                                result.win32Error,
                                result.scheduledOnReboot ? QStringLiteral("已排队到重启后删除：%1").arg(result.message)
                                                         : result.message);

    QString message = result.message;
    if (result.ok && result.scheduledOnReboot)
        message += QStringLiteral("\n\n文件当前被占用，已登记为重启后删除（MOVEFILE_DELAY_UNTIL_REBOOT）。");
    if (result.ok)
        message = QStringLiteral("通道：%1\n\n%2").arg(channel, message);
    DangerDialogs::showNativeResult(this, QStringLiteral("删除主程序"), result.ok, message,
                                    result.win32Error, result.ntstatus);
}

void ProcessPage::kernelTerminate()
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("Ring 0 结束进程"),
                                 QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    if (!m_policy.allowKernelTerminate) {
        QMessageBox::information(this, QStringLiteral("Ring 0 结束进程"),
                                 QStringLiteral("内核组件未就绪或策略未开放。\n\n%1").arg(m_policy.kernelHint));
        return;
    }

    const quint32 selfPid = quint32(GetCurrentProcessId());
    const QString reason = protectionReason(*sample, selfPid);
    if (!reason.isEmpty()) {
        AuditLog::instance().record(QStringLiteral("kernel-terminate-refused"), sample->pid, sample->path, false,
                                    0, reason);
        QMessageBox::warning(this, QStringLiteral("已拒绝"), reason);
        return;
    }

    // Ring 0 也不裸按 PID：必须把界面里看到的创建时间 + 映像名一起下发，驱动按 EPROCESS 核对。
    // 非提权时 OpenProcess 读不到 SYSTEM 进程的创建时间，这里改从内核枚举视图补——
    // 仍然是“先认人再动手”，但不是裸按 PID，也不伪造 0。
    ProcessIdentity target = identityOf(*sample);
    if (target.createTimeQuad <= 0 || target.imageName.isEmpty()) {
        qint64 kernelCreateTime = 0;
        QString kernelName;
        if (kernelProcessIdentity(target.pid, &kernelCreateTime, &kernelName)) {
            if (target.createTimeQuad <= 0)
                target.createTimeQuad = kernelCreateTime;
            if (target.imageName.isEmpty())
                target.imageName = kernelName;
        }
    }
    if (target.createTimeQuad <= 0) {
        const QString message =
            QStringLiteral("无法取得 PID %1 的创建时间（用户态与内核枚举都没给出），"
                           "按红线不裸按 PID 终止。\n请刷新进程表后重试。")
                .arg(target.pid);
        AuditLog::instance().record(QStringLiteral("kernel-terminate-refused"), sample->pid, sample->path,
                                    false, ERROR_NOT_SUPPORTED, message);
        QMessageBox::warning(this, QStringLiteral("Ring 0 结束进程"), message);
        return;
    }

    const KernelStatus status = queryKernelStatus();
    if (!DangerDialogs::confirmKernelTerminate(this, sample->name, sample->pid, sample->path, status.testSigning,
                                               status.secureBoot, status.hvci))
        return;

    KernelTerminateTarget request;
    request.pid = target.pid;
    request.createTimeQuad = target.createTimeQuad;
    request.imageName = target.imageName;
    const KernelAction action = kernelTerminateProcess(request);
    AuditLog::instance().record(QStringLiteral("kernel-terminate"), sample->pid, sample->path, action.ok,
                                action.win32Error, action.message);
    DangerDialogs::showNativeResult(this, QStringLiteral("Ring 0 结束进程"), action.ok, action.message,
                                    action.win32Error, action.ntstatus);
    m_sampler->requestRefresh();
}

void ProcessPage::applyAccentTheme()
{
    if (!m_systemCpuChart)
        return;   // buildUi 之前调用：等控件建好再着色
    const QColor start = Theme::accentStart();
    const QColor end = Theme::accentEnd();
    for (TrendChart* chart : { m_systemCpuChart, m_processCpuChart, m_systemDiskChart })
        chart->setSeriesColor(start);
    for (TrendChart* chart : { m_systemMemoryChart, m_processMemoryChart, m_processDiskChart })
        chart->setSeriesColor(end);
}

void ProcessPage::setReadOnly(bool readOnly)
{
    m_readOnly = readOnly;
    m_readOnlyChip->setVisible(readOnly);
    updateActionButtons();
}

void ProcessPage::setPrivilege(const PrivilegeStatus& status)
{
    if (status.isElevated) {
        m_readOnlyChip->setText(status.debugPrivilegeEnabled ? QStringLiteral("管理员 · SeDebug 已启用")
                                                             : QStringLiteral("管理员 · SeDebug 未启用"));
        m_readOnlyChip->setObjectName(status.debugPrivilegeEnabled ? QStringLiteral("ChipOk")
                                                                   : QStringLiteral("ChipWarn"));
    } else {
        m_readOnlyChip->setText(QStringLiteral("普通权限"));
        m_readOnlyChip->setObjectName(QStringLiteral("ChipWarn"));
    }
    m_readOnlyChip->style()->unpolish(m_readOnlyChip);
    m_readOnlyChip->style()->polish(m_readOnlyChip);
}

void ProcessPage::applyInterval(int intervalMs)
{
    const int index = m_intervalBox->findData(intervalMs);
    if (index >= 0)
        m_intervalBox->setCurrentIndex(index);
}

void ProcessPage::setPausedUi(bool paused)
{
    m_pauseButton->setChecked(paused);
}

bool ProcessPage::isPaused() const
{
    return m_paused;
}

int ProcessPage::processCount() const
{
    return m_totalProcesses;
}

quint32 ProcessPage::selectedPid() const
{
    if (!m_table->selectionModel())
        return 0;
    const QModelIndexList rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return 0;
    return rows.first().data(ProcessTableModel::PidRole).toUInt();
}

const ProcessSample* ProcessPage::selectedSample() const
{
    const quint32 pid = selectedPid();
    if (pid == 0)
        return nullptr;
    return m_model->sampleForPid(pid);
}

void ProcessPage::handleSnapshot(const QVector<ProcessSample>& processes, const SystemSample& system,
                                 bool firstSample)
{
    m_modelUpdating = true;
    m_model->setSamples(processes);
    m_totalProcesses = processes.size();

    // 过滤代理是静态过滤：有搜索词或分类筛选时，新出现的进程要手动重过滤一次
    if (m_proxy->categoryFilter() >= 0 || !m_proxy->filterText().isEmpty())
        m_proxy->invalidate();
    // 分桶：结构没变时内部直接返回，不会打断选中行
    m_groupModel->rebuild();
    m_modelUpdating = false;

    m_systemCpuChart->addSample(system.cpuPercent, system.cpuKnown && !firstSample);
    m_systemMemoryChart->addSample(system.memPercent, system.totalPhysBytes > 0);
    m_systemCpuChart->setSubtitle(QStringLiteral("1 秒采样"));

    // 整机磁盘：所有进程 IO 计数之和的差分（读 + 写）
    quint64 totalIo = 0;
    for (const ProcessSample& sample : processes) {
        if (sample.ioKnown)
            totalIo += sample.ioReadBytes + sample.ioWriteBytes;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_systemIoStampMs > 0 && nowMs > m_systemIoStampMs && totalIo >= m_prevSystemIoBytes) {
        const double seconds = static_cast<double>(nowMs - m_systemIoStampMs) / 1000.0;
        const double mbPerSecond = static_cast<double>(totalIo - m_prevSystemIoBytes) / seconds / (1024.0 * 1024.0);
        m_systemDiskChart->addSample(mbPerSecond, true);
    } else {
        m_systemDiskChart->addSample(0.0, false);
    }
    m_prevSystemIoBytes = totalIo;
    m_systemIoStampMs = nowMs;

    updateSelectionCharts(firstSample);
    updateStatusLine();
    emit snapshotConsumed(system, processes.size());
}

void ProcessPage::beginTracking(const ProcessSample& sample)
{
    m_tracked = identityOf(sample);
    m_identityWarning.clear();
    m_missingTicks = 0;

    m_processCpuChart->clear();
    m_processMemoryChart->clear();
    m_processDiskChart->clear();
    m_selectionLabel->setStyleSheet(QString());

    m_ioPid = sample.pid;
    m_prevIoBytes = sample.ioReadBytes + sample.ioWriteBytes;
    m_ioStampMs = QDateTime::currentMSecsSinceEpoch();

    updateSelectionCharts(true);
    updateStatusLine();
}

void ProcessPage::clearSelectionForIdentityLoss(const QString& message)
{
    const quint32 lostPid = m_tracked.pid;
    m_tracked = ProcessIdentity();
    m_missingTicks = 0;
    m_ioPid = 0;

    m_processCpuChart->clear();
    m_processMemoryChart->clear();
    m_processDiskChart->clear();
    m_processCpuChart->setSubtitle(QStringLiteral("未选中"));
    m_processMemoryChart->setSubtitle(QStringLiteral("未选中"));
    m_processDiskChart->setSubtitle(QStringLiteral("未选中"));
    m_processCpuChart->addSample(0.0, false);
    m_processMemoryChart->addSample(0.0, false);
    m_processDiskChart->addSample(0.0, false);

    if (m_table && m_table->selectionModel()) {
        m_table->selectionModel()->clearSelection();
        m_table->setCurrentIndex(QModelIndex());
    }

    m_identityWarning = message;
    m_selectionLabel->setText(message);
    m_selectionLabel->setStyleSheet(QStringLiteral("color:#DC2626;"));
    if (lostPid != 0)
        emit userMessage(message);
    updateActionButtons();
}

void ProcessPage::refreshSelectedCharts()
{
    if (m_tracked.pid == 0)
        return;
    const ProcessSample* sample = m_model->sampleForPid(m_tracked.pid);
    if (!sample || !identityOf(*sample).sameProcess(m_tracked))
        return;

    const QString subtitle = QStringLiteral("%1 (PID %2)").arg(sample->name).arg(sample->pid);
    m_processCpuChart->setSubtitle(subtitle);
    m_processMemoryChart->setSubtitle(subtitle);
    m_processDiskChart->setSubtitle(subtitle);
    if (sample->cpuKnown)
        m_processCpuChart->addSample(sample->cpuPercent, true);
    if (sample->memoryKnown)
        m_processMemoryChart->addSample(static_cast<double>(sample->privateBytes) / (1024.0 * 1024.0), true);
    // 刚切换选中进程时只记录基线，从下一次采样开始画速率
    m_ioPid = sample->pid;
    m_prevIoBytes = sample->ioReadBytes + sample->ioWriteBytes;
    m_ioStampMs = QDateTime::currentMSecsSinceEpoch();
}

void ProcessPage::updateSelectionCharts(bool firstSample)
{
    if (m_tracked.pid == 0) {
        m_processCpuChart->setSubtitle(QStringLiteral("未选中"));
        m_processMemoryChart->setSubtitle(QStringLiteral("未选中"));
        m_processDiskChart->setSubtitle(QStringLiteral("未选中"));
        m_processCpuChart->addSample(0.0, false);
        m_processMemoryChart->addSample(0.0, false);
        m_processDiskChart->addSample(0.0, false);
        m_ioPid = 0;
        return;
    }

    const ProcessSample* sample = m_model->sampleForPid(m_tracked.pid);
    if (!sample) {
        // 一帧没找到可能只是瞬态；连续两帧都找不到才判定“原进程已退出”
        if (++m_missingTicks >= 2) {
            const quint32 lostPid = m_tracked.pid;
            clearSelectionForIdentityLoss(
                QStringLiteral("原进程已退出（PID %1 已不存在），已清空选中与曲线，不会自动切到其它进程。")
                    .arg(lostPid));
            return;
        }
        m_processCpuChart->setSubtitle(QStringLiteral("等待采样…"));
        m_processMemoryChart->setSubtitle(QStringLiteral("等待采样…"));
        m_processDiskChart->setSubtitle(QStringLiteral("等待采样…"));
        m_processCpuChart->addSample(0.0, false);
        m_processMemoryChart->addSample(0.0, false);
        m_processDiskChart->addSample(0.0, false);
        return;
    }
    m_missingTicks = 0;

    // 同一个 PID 但创建时间/映像名变了 → 原进程已退出、PID 已被复用：
    // 必须清空选中与曲线并提示，绝不能把监控“接力”到新进程（例如 svchost.exe）上。
    const ProcessIdentity current = identityOf(*sample);
    if (!current.sameProcess(m_tracked)) {
        clearSelectionForIdentityLoss(
            QStringLiteral("原进程已退出，PID %1 已被复用：现在属于 %2（创建时间/映像名不同），"
                           "已清空选中与曲线，未把监控切到新进程。")
                .arg(current.pid)
                .arg(current.imageName.isEmpty() ? QStringLiteral("其它进程") : current.imageName));
        return;
    }

    m_processCpuChart->setSubtitle(QStringLiteral("%1 (PID %2)").arg(sample->name).arg(sample->pid));
    m_processMemoryChart->setSubtitle(QStringLiteral("%1 (PID %2)").arg(sample->name).arg(sample->pid));
    m_processDiskChart->setSubtitle(QStringLiteral("%1 (PID %2)").arg(sample->name).arg(sample->pid));

    if (firstSample || !sample->cpuKnown)
        m_processCpuChart->addSample(0.0, false);
    else
        m_processCpuChart->addSample(sample->cpuPercent, true);

    if (!sample->memoryKnown)
        m_processMemoryChart->addSample(0.0, false);
    else
        m_processMemoryChart->addSample(static_cast<double>(sample->privateBytes) / (1024.0 * 1024.0), true);

    // 磁盘视图：选中进程累计读写字节的差分
    const quint64 ioTotal = sample->ioReadBytes + sample->ioWriteBytes;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_ioPid != sample->pid) {
        m_ioPid = sample->pid;
        m_prevIoBytes = ioTotal;
        m_ioStampMs = nowMs;
        m_processDiskChart->addSample(0.0, false);
        return;
    }

    if (!sample->ioKnown || m_ioStampMs <= 0 || nowMs <= m_ioStampMs || ioTotal < m_prevIoBytes) {
        m_processDiskChart->addSample(0.0, false);
        m_prevIoBytes = ioTotal;
        m_ioStampMs = nowMs;
        return;
    }

    const double seconds = static_cast<double>(nowMs - m_ioStampMs) / 1000.0;
    const double mbPerSecond = static_cast<double>(ioTotal - m_prevIoBytes) / seconds / (1024.0 * 1024.0);
    m_processDiskChart->addSample(mbPerSecond, true);
    m_prevIoBytes = ioTotal;
    m_ioStampMs = nowMs;
}

void ProcessPage::updateStatusLine()
{
    const int visible = m_groupModel ? m_groupModel->processRowCount() : 0;
    const int groups = m_groupModel ? m_groupModel->rowCount() : 0;
    m_countLabel->setText(QStringLiteral("共 %1 个进程 · 当前显示 %2 个 · %3 个分类 · 每 %4 秒采样")
                              .arg(m_totalProcesses)
                              .arg(visible)
                              .arg(groups)
                              .arg(m_sampler->interval() / 1000));

    const ProcessSample* sample = selectedSample();
    if (!sample) {
        if (!m_identityWarning.isEmpty()) {
            m_selectionLabel->setText(m_identityWarning);
            m_selectionLabel->setStyleSheet(QStringLiteral("color:#DC2626;"));
            return;
        }
        m_selectionLabel->setText(QStringLiteral("未选中进程"));
        m_selectionLabel->setStyleSheet(QString());
        return;
    }

    m_identityWarning.clear();
    m_selectionLabel->setStyleSheet(QString());

    QString suffix;
    if (sample->accessDenied)
        suffix = QStringLiteral(" · 拒绝访问（无法读取精细信息）");
    else if (m_readOnly)
        suffix = QStringLiteral(" · 仅只读");

    m_selectionLabel->setText(QStringLiteral("已选：%1（PID %2）%3").arg(sample->name).arg(sample->pid).arg(suffix));
}

void ProcessPage::killSelected(bool wholeTree)
{
    const ProcessSample* sample = selectedSample();
    if (!sample) {
        QMessageBox::information(this, QStringLiteral("结束进程"), QStringLiteral("请先在列表中选择一个进程。"));
        return;
    }
    if (!m_policy.allowTerminate) {
        QMessageBox::information(this, QStringLiteral("结束进程"),
                                 QStringLiteral("当前模式禁用结束进程。\n\n%1").arg(m_policy.terminateHint));
        return;
    }

    const quint32 selfPid = quint32(GetCurrentProcessId());
    const QString reason = protectionReason(*sample, selfPid);
    if (!reason.isEmpty()) {
        AuditLog::instance().record(wholeTree ? QStringLiteral("terminate-tree-refused")
                                              : QStringLiteral("terminate-refused"),
                                    sample->pid, sample->path, false, 0, reason);
        QMessageBox::warning(this, QStringLiteral("已拒绝"), reason);
        return;
    }

    // 选中实例的唯一键：{pid, createTime, imageName, instanceId}
    const ProcessIdentity target = identityOf(*sample);

    QVector<quint32> order;
    if (wholeTree) {
        order = buildKillOrder(m_model->samples(), sample->pid);
        if (order.isEmpty())
            order.append(sample->pid);
    } else {
        order.append(sample->pid);
    }

    QStringList targets;
    for (quint32 pid : order) {
        const ProcessSample* item = m_model->sampleForPid(pid);
        if (item)
            targets << QStringLiteral("%1（PID %2）").arg(item->name).arg(pid);
        else
            targets << QStringLiteral("PID %1").arg(pid);
    }
    QString preview = targets.mid(0, 8).join(QStringLiteral("\n"));
    if (targets.size() > 8)
        preview += QStringLiteral("\n… 另有 %1 个进程").arg(targets.size() - 8);
    preview += QStringLiteral("\n\n目标身份：%1").arg(target.instanceId());

    const QString title = wholeTree ? QStringLiteral("结束进程树") : QStringLiteral("结束进程");
    const QString text =
        wholeTree ? QStringLiteral("将按“先子后父”顺序结束 %1 个进程（执行前会重新采样整棵树并逐节点复核创建时间），"
                                   "操作不可撤销。")
                        .arg(order.size())
                  : QStringLiteral("将结束进程 %1（PID %2，实例 %3），操作不可撤销。")
                        .arg(sample->name)
                        .arg(sample->pid)
                        .arg(target.instanceId());

    if (!Dialogs::confirmDangerous(this, title, text, title, preview))
        return;

    if (wholeTree) {
        const TerminateTreeReport report = terminateTreeChecked(target, selfPid);
        for (const TerminateNodeResult& node : report.nodes) {
            AuditLog::instance().record(
                QStringLiteral("terminate-tree"), node.identity.pid, node.identity.imagePath,
                node.result.status == TerminateStatus::Terminated, node.result.errorCode,
                QStringLiteral("[%1] %2").arg(terminateStatusText(node.result.status), node.result.message));
        }

        QStringList lines;
        for (const TerminateNodeResult& node : report.nodes) {
            const QString name = node.identity.imageName.isEmpty() ? QStringLiteral("未知进程")
                                                                   : node.identity.imageName;
            lines << QStringLiteral("%1（PID %2）· %3\n    %4")
                         .arg(name)
                         .arg(node.identity.pid)
                         .arg(terminateStatusText(node.result.status), node.result.message);
        }

        QMessageBox box(this);
        box.setWindowTitle(title);
        const bool anyFailure = report.failed() > 0;
        box.setIcon(anyFailure ? QMessageBox::Warning : QMessageBox::Information);
        box.setText(report.summary());
        QString informative;
        if (report.pidReused() > 0) {
            informative += QStringLiteral(
                "PID 已复用：界面里的原进程已退出，该 PID 现在属于别的进程，已取消，未误杀。\n");
        }
        if (report.alreadyExited() > 0)
            informative += QStringLiteral("其中 %1 个在操作时已经退出，按“已退出（跳过）”处理，不计入失败。\n")
                               .arg(report.alreadyExited());
        if (anyFailure)
            informative += QStringLiteral("真正失败 %1 个（详见下方逐节点结果与错误码）。\n").arg(report.failed());
        if (report.accessDenied() > 0)
            informative += QStringLiteral("其中 %1 个被拒绝访问 / 保护锁定：结束树只走用户态通道，"
                                          "需要对单个目标用“Ring 0 结束进程”再试。\n")
                               .arg(report.accessDenied());
        informative += QStringLiteral("审计日志：%1").arg(AuditLog::instance().filePath());
        box.setInformativeText(informative);
        box.setDetailedText(lines.join(QStringLiteral("\n\n")));
        box.addButton(QStringLiteral("关闭"), QMessageBox::AcceptRole);
        box.exec();

        if (report.pidReused() > 0 || report.alreadyExited() == report.nodes.size())
            clearSelectionForIdentityLoss(QStringLiteral("原进程已退出，PID 已被复用（或已不存在），已清空选中与曲线。"));
    } else {
        // 用户态优先，被“拒绝访问”挡住且内核组件可用时自动升级 Ring 0。
        // 任务管理器之所以能结束 SYSTEM 进程，是因为它已提权且启用了 SeDebugPrivilege；
        // SudoNative 没有提权时只有内核通道能到同一个目标，这条回退必须存在。
        const KernelStatus kernelStatus = queryKernelStatus();
        const bool kernelAllowed =
            m_policy.allowKernelTerminate && kernelStatus.state == KernelComponentState::Running
            && kernelStatus.deviceOpen;
        const ActionResult result = terminateWithFallback(target, selfPid, kernelAllowed);
        AuditLog::instance().record(QStringLiteral("terminate"), target.pid, target.imagePath, result.ok,
                                    result.errorCode, result.message);

        QMessageBox box(this);
        box.setWindowTitle(title);
        box.setIcon(terminateStatusIsFailure(result.status) ? QMessageBox::Warning : QMessageBox::Information);
        box.setText(QStringLiteral("%1 · %2").arg(sample->name, terminateStatusText(result.status)));
        QString informative = QStringLiteral("PID %1（实例 %2）\n通道：%3\n\n%4\n\n审计日志：%5")
                                 .arg(target.pid)
                                 .arg(target.instanceId())
                                 .arg(result.channel.isEmpty() ? QStringLiteral("用户态") : result.channel,
                                      result.message, AuditLog::instance().filePath());
        if (result.status == TerminateStatus::AccessDenied && !kernelAllowed)
            informative += QStringLiteral(
                "\n\n说明：没有内核通道时，结束 SYSTEM 进程依赖“以管理员运行 + SeDebugPrivilege”，"
                "与任务管理器同一个前提；也可以在“稳定性 / 内核组件”里部署 Ring 0 后再试。");
        box.setInformativeText(informative);
        box.addButton(QStringLiteral("关闭"), QMessageBox::AcceptRole);
        box.exec();

        if (result.status == TerminateStatus::PidReused
            || result.status == TerminateStatus::AlreadyExited) {
            clearSelectionForIdentityLoss(
                result.status == TerminateStatus::PidReused
                    ? QStringLiteral("原进程已退出，PID 已被复用：本次结束已取消，未误杀。")
                    : QStringLiteral("原进程已退出（操作时已不存在），已清空选中与曲线。"));
        }
    }

    m_sampler->requestRefresh();
}

void ProcessPage::showContextMenu(const QPoint& position)
{
    const QModelIndex index = m_table->indexAt(position);
    if (!index.isValid())
        return;

    // 右键分组行：只提供展开/折叠，不弹进程菜单
    if (!index.parent().isValid()) {
        const int category = m_groupModel->groupCategory(index);
        if (category < 0)
            return;
        const bool expanded = m_table->isExpanded(index);
        QMenu menu(this);
        QAction* toggle = menu.addAction(expanded ? QStringLiteral("折叠该分类")
                                                 : QStringLiteral("展开该分类"));
        QAction* chosen = menu.exec(m_table->viewport()->mapToGlobal(position));
        if (chosen == toggle) {
            m_groupModel->setCollapsed(category, expanded);
            m_table->setExpanded(index, !expanded);
        }
        return;
    }

    m_table->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    const ProcessSample* sample = selectedSample();
    if (!sample)
        return;

    QMenu menu(this);
    menu.setToolTipsVisible(true);

    // 只读入口在前：查看详情、内存查看、复制、打开目录都不是危险操作
    QAction* details = menu.addAction(QStringLiteral("查看进程详细信息"));
    QAction* inspector = menu.addAction(QStringLiteral("用应用检查器查看"));
    QAction* trace = menu.addAction(QStringLiteral("加入时间线（SnTrace）"));
    QAction* memory = menu.addAction(QStringLiteral("内存查看 / 编辑…"));
    menu.addSeparator();
    QAction* copyPid = menu.addAction(QStringLiteral("复制 PID"));
    QAction* copyPath = menu.addAction(QStringLiteral("复制路径"));
    QAction* copyCommandLine = menu.addAction(QStringLiteral("复制命令行"));
    QAction* openFolder = menu.addAction(QStringLiteral("打开所在目录"));
    openFolder->setEnabled(!sample->path.isEmpty());
    menu.addSeparator();
    QAction* crosshair = menu.addAction(QStringLiteral("应用瞄准镜"));
    crosshair->setEnabled(m_policy.allowCrosshair);
    menu.addSeparator();

    // 危险操作统一收进子菜单，避免与只读入口混在同一层
    QMenu* dangerMenu = menu.addMenu(QStringLiteral("危险操作"));
    dangerMenu->setToolTipsVisible(true);
    QAction* kill = dangerMenu->addAction(QStringLiteral("结束进程"));
    QAction* killTree = dangerMenu->addAction(QStringLiteral("结束进程树"));
    dangerMenu->addSeparator();
    QAction* integrity = dangerMenu->addAction(QStringLiteral("降低完整性级别…"));
    QAction* removeImage = dangerMenu->addAction(QStringLiteral("删除主程序…"));
    QAction* kernel = dangerMenu->addAction(QStringLiteral("Ring 0 结束进程…"));
    kill->setEnabled(m_policy.allowTerminate);
    killTree->setEnabled(m_policy.allowTerminate);
    kill->setToolTip(m_policy.terminateHint);
    killTree->setToolTip(m_policy.terminateHint);
    integrity->setEnabled(m_policy.allowIntegrityChange);
    removeImage->setEnabled(m_policy.allowImageDelete);
    kernel->setEnabled(m_policy.allowKernelTerminate);
    integrity->setToolTip(m_policy.integrityHint);
    removeImage->setToolTip(m_policy.imageHint);
    kernel->setToolTip(m_policy.kernelHint);

    QAction* chosen = menu.exec(m_table->viewport()->mapToGlobal(position));
    if (!chosen)
        return;

    if (chosen == details) {
        showDetails();
    } else if (chosen == inspector) {
        emit inspectorRequested(sample->pid);
    } else if (chosen == trace) {
        emit traceRequested(sample->pid);
    } else if (chosen == copyPid) {
        QGuiApplication::clipboard()->setText(QString::number(sample->pid));
    } else if (chosen == copyPath) {
        QGuiApplication::clipboard()->setText(sample->pathDenied ? QStringLiteral("拒绝访问") : sample->path);
    } else if (chosen == copyCommandLine) {
        QGuiApplication::clipboard()->setText(sample->commandLine.isEmpty() ? QStringLiteral("拒绝访问")
                                                                            : sample->commandLine);
    } else if (chosen == openFolder) {
        if (sample->path.isEmpty()) {
            QMessageBox::information(this, QStringLiteral("打开所在目录"), QStringLiteral("路径不可用。"));
            return;
        }
        const QString nativePath = QDir::toNativeSeparators(sample->path);
        QProcess::startDetached(QStringLiteral("explorer.exe"),
                                QStringList{ QStringLiteral("/select,%1").arg(nativePath) });
    } else if (chosen == crosshair) {
        emit crosshairRequested();
    } else if (chosen == kill) {
        killSelected(false);
    } else if (chosen == killTree) {
        killSelected(true);
    } else if (chosen == integrity) {
        changeIntegrity();
    } else if (chosen == removeImage) {
        deleteImage();
    } else if (chosen == kernel) {
        kernelTerminate();
    } else if (chosen == memory) {
        showMemoryEditor();
    }
}

} // namespace Sn
