#include "UI/ShadowDiffPage.h"

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStandardPaths>
#include <QTableView>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <thread>

#include "Core/AuditLog.h"
#include "Core/Settings.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* hintLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

// 单行说明条：只占一行高度，长说明进 tooltip。窄面板里折行会把下方的表挤扁甚至叠字。
QLabel* inlineHint(const QString& text, const QString& tooltip, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(false);
    label->setToolTip(tooltip.isEmpty() ? text : tooltip);
    QSizePolicy policy = label->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored); // 不把长文本算进最小宽度
    policy.setVerticalPolicy(QSizePolicy::Fixed);
    label->setSizePolicy(policy);
    return label;
}

QLabel* sectionTitle(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() + 0.5);
    label->setFont(font);
    return label;
}

// ---------------------------------------------------------------- 进程模型（虚拟化：只取可见行的 data）
class ProcessSnapshotModel : public QAbstractTableModel
{
public:
    explicit ProcessSnapshotModel(QObject* parent = nullptr)
        : QAbstractTableModel(parent)
    {
    }

    void setProcesses(QVector<SnapshotProcess> items)
    {
        beginResetModel();
        m_items = std::move(items);
        endResetModel();
    }

    const SnapshotProcess* processAt(int row) const
    {
        if (row < 0 || row >= m_items.size())
            return nullptr;
        return &m_items.at(row);
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_items.size();
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : ColumnCount;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
            return QVariant();
        static const QStringList headers = {
            QStringLiteral("PID"), QStringLiteral("名称"), QStringLiteral("父 PID"),
            QStringLiteral("路径"), QStringLiteral("用户"), QStringLiteral("完整性"),
            QStringLiteral("保护"), QStringLiteral("线程"), QStringLiteral("句柄"),
            QStringLiteral("签名")
        };
        return headers.value(section);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_items.size())
            return QVariant();
        const SnapshotProcess& process = m_items.at(index.row());
        switch (role) {
        case Qt::DisplayRole:
            switch (index.column()) {
            case 0: return process.pid;
            case 1: return process.name;
            case 2: return process.ppid;
            case 3: return process.path;
            case 4: return process.user;
            case 5: return process.integrity;
            case 6: return process.protection;
            case 7: return process.threadCount;
            case 8: return process.handleCountKnown ? QString::number(process.handleCount) : QStringLiteral("拒绝访问");
            case 9: return process.signature;
            default: return QVariant();
            }
        case Qt::TextAlignmentRole:
            if (index.column() == 0 || index.column() == 2 || index.column() == 7 || index.column() == 8)
                return int(Qt::AlignRight | Qt::AlignVCenter);
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        case Qt::ForegroundRole:
            if (process.accessDenied)
                return QBrush(Theme::warning());
            return QVariant();
        case Qt::ToolTipRole:
            if (process.commandLine.isEmpty())
                return process.path;
            return QStringLiteral("%1\n命令行：%2").arg(process.path, process.commandLine);
        default:
            return QVariant();
        }
    }

    enum Column { PidColumn = 0, ColumnCount = 10 };

private:
    QVector<SnapshotProcess> m_items;
};

// ---------------------------------------------------------------- 内核进程模型
class KernelProcessModel : public QAbstractTableModel
{
public:
    explicit KernelProcessModel(QObject* parent = nullptr)
        : QAbstractTableModel(parent)
    {
    }

    void setProcesses(QVector<KernelProcessViewEntry> items)
    {
        beginResetModel();
        m_items = std::move(items);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_items.size();
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : 7;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
            return QVariant();
        static const QStringList headers = {
            QStringLiteral("PID"), QStringLiteral("父 PID"), QStringLiteral("映像"),
            QStringLiteral("线程"), QStringLiteral("句柄"), QStringLiteral("会话"),
            QStringLiteral("保护")
        };
        return headers.value(section);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_items.size())
            return QVariant();
        const KernelProcessViewEntry& entry = m_items.at(index.row());
        if (role == Qt::DisplayRole) {
            switch (index.column()) {
            case 0: return entry.pid;
            case 1: return entry.parentPid;
            case 2: return entry.imageName.isEmpty() ? QStringLiteral("PID %1").arg(entry.pid) : entry.imageName;
            case 3: return entry.threadCount;
            case 4: return entry.handleCount;
            case 5: return entry.sessionId;
            case 6:
                if (entry.protectedProcess)
                    return QStringLiteral("PPL");
                if (entry.protectedLight)
                    return QStringLiteral("PPL-轻量级");
                return QStringLiteral("—");
            default: return QVariant();
            }
        }
        if (role == Qt::TextAlignmentRole && (index.column() == 0 || index.column() == 1
                                              || index.column() == 3 || index.column() == 4
                                              || index.column() == 5))
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return QVariant();
    }

private:
    QVector<KernelProcessViewEntry> m_items;
};

// ---------------------------------------------------------------- 内核模块模型
class KernelModuleModel : public QAbstractTableModel
{
public:
    explicit KernelModuleModel(QObject* parent = nullptr)
        : QAbstractTableModel(parent)
    {
    }

    void setModules(QVector<KernelModuleViewEntry> items)
    {
        beginResetModel();
        m_items = std::move(items);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_items.size();
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : 3;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole || orientation != Qt::Horizontal)
            return QVariant();
        static const QStringList headers = { QStringLiteral("模块"), QStringLiteral("基址"),
                                             QStringLiteral("大小") };
        return headers.value(section);
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_items.size())
            return QVariant();
        const KernelModuleViewEntry& entry = m_items.at(index.row());
        if (role == Qt::DisplayRole) {
            switch (index.column()) {
            case 0: return entry.name;
            case 1: return QStringLiteral("0x%1").arg(entry.baseAddress, 0, 16);
            case 2: return formatBytes(entry.imageSize);
            default: return QVariant();
            }
        }
        if (role == Qt::TextAlignmentRole && index.column() > 0)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return QVariant();
    }

private:
    QVector<KernelModuleViewEntry> m_items;
};

} // namespace

// ============================================================ 页面骨架
ShadowDiffPage::ShadowDiffPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

ShadowDiffPage::~ShadowDiffPage()
{
    // 让可能还在跑的采集线程尽快退出；线程持有 shared_ptr，页面析构后也不会碰野指针
    if (m_cancelFlag)
        m_cancelFlag->store(true);
}

void ShadowDiffPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    // ---------------- 标题行
    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    headerLayout->addWidget(sectionTitle(QStringLiteral("影子对比"), header));
    m_captureButton = new QPushButton(QStringLiteral("立即采集"), header);
    m_captureButton->setCursor(Qt::PointingHandCursor);
    m_captureButton->setToolTip(QStringLiteral("只读采集一次当前快照（进程/服务/驱动/启动项/端口/窗口）"));
    headerLayout->addWidget(m_captureButton);

    m_saveBaselineButton = new QPushButton(QStringLiteral("保存基线快照…"), header);
    m_saveBaselineButton->setCursor(Qt::PointingHandCursor);
    m_saveBaselineButton->setToolTip(QStringLiteral("把当前快照存成基线文件，之后的采集都会和它对比"));
    headerLayout->addWidget(m_saveBaselineButton);

    m_saveCurrentButton = new QPushButton(QStringLiteral("保存当前快照…"), header);
    m_saveCurrentButton->setCursor(Qt::PointingHandCursor);
    m_saveCurrentButton->setToolTip(QStringLiteral("只保存快照文件，不改变基线"));
    headerLayout->addWidget(m_saveCurrentButton);

    m_loadBaselineButton = new QPushButton(QStringLiteral("载入基线…"), header);
    m_loadBaselineButton->setCursor(Qt::PointingHandCursor);
    m_loadBaselineButton->setToolTip(QStringLiteral("从 .jsonl 快照文件载入基线"));
    headerLayout->addWidget(m_loadBaselineButton);

    m_cancelButton = new QPushButton(QStringLiteral("取消采集"), header);
    m_cancelButton->setCursor(Qt::PointingHandCursor);
    m_cancelButton->setEnabled(false);
    headerLayout->addWidget(m_cancelButton);

    m_redactBox = new QCheckBox(QStringLiteral("脱敏（路径 / 用户名 / 窗口标题打码）"), header);
    m_redactBox->setToolTip(QStringLiteral("脱敏后导出的快照不包含可识别的目录与用户名"));
    headerLayout->addWidget(m_redactBox);
    headerLayout->addStretch(1);

    root->addWidget(header);

    m_statusLabel = hintLabel(QStringLiteral("尚未采集。点「立即采集」得到当前快照；保存为基线后即可做「当前 vs 基线」对比。"), this);
    root->addWidget(m_statusLabel);

    m_baselineLabel = hintLabel(QStringLiteral("基线：未载入"), this);
    root->addWidget(m_baselineLabel);

    // ---------------- 对比项
    auto* optionsRow = new QWidget(this);
    auto* optionsLayout = new QHBoxLayout(optionsRow);
    optionsLayout->setContentsMargins(0, 0, 0, 0);
    optionsLayout->setSpacing(12);
    optionsLayout->addWidget(hintLabel(QStringLiteral("对比项："), optionsRow));
    m_processesBox = new QCheckBox(QStringLiteral("进程"), optionsRow);
    m_processesBox->setChecked(true);
    m_servicesBox = new QCheckBox(QStringLiteral("服务"), optionsRow);
    m_servicesBox->setChecked(true);
    m_startupBox = new QCheckBox(QStringLiteral("启动项"), optionsRow);
    m_startupBox->setChecked(true);
    m_listenersBox = new QCheckBox(QStringLiteral("监听端口"), optionsRow);
    m_listenersBox->setChecked(true);
    m_driversBox = new QCheckBox(QStringLiteral("驱动"), optionsRow);
    m_driversBox->setChecked(true);
    for (QCheckBox* box : { m_processesBox, m_servicesBox, m_startupBox, m_listenersBox, m_driversBox })
        optionsLayout->addWidget(box);
    optionsLayout->addStretch(1);
    root->addWidget(optionsRow);

    // ---------------- 左右视图
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    auto* userPanel = new QGroupBox(QStringLiteral("用户态视图（只读采集）"), splitter);
    auto* userLayout = new QVBoxLayout(userPanel);
    userLayout->setContentsMargins(8, 8, 8, 8);
    userLayout->setSpacing(6);
    userLayout->addWidget(inlineHint(QStringLiteral("用户态只读采集"),
                                     QStringLiteral("Toolhelp + OpenProcess + 令牌查询。打不开的进程标「拒绝访问」，不填 0。"),
                                     userPanel));

    m_processView = new QTableView(userPanel);
    m_processModel = new ProcessSnapshotModel(m_processView);
    m_processView->setModel(m_processModel);
    m_processView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_processView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_processView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_processView->setAlternatingRowColors(true);
    m_processView->setWordWrap(false);
    m_processView->setTextElideMode(Qt::ElideRight);
    m_processView->setSortingEnabled(false);
    m_processView->verticalHeader()->setVisible(false);
    m_processView->verticalHeader()->setDefaultSectionSize(24);
    // 列宽策略：固定的给表头留够宽度（表头被压成「大」就是没留够），文本列用 Stretch 自适应，
    // 不用 stretchLastSection —— 面板一窄它会把最后一列（表头）压扁。
    auto* processHeader = m_processView->horizontalHeader();
    processHeader->setHighlightSections(false);
    processHeader->setStretchLastSection(false);
    processHeader->setSectionResizeMode(0, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(1, QHeaderView::Stretch);
    processHeader->setSectionResizeMode(2, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(3, QHeaderView::Stretch);
    processHeader->setSectionResizeMode(4, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(5, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(6, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(7, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(8, QHeaderView::Fixed);
    processHeader->setSectionResizeMode(9, QHeaderView::Fixed);
    m_processView->setColumnWidth(0, 60);
    m_processView->setColumnWidth(2, 60);
    m_processView->setColumnWidth(4, 96);
    m_processView->setColumnWidth(5, 76);
    m_processView->setColumnWidth(6, 96);
    m_processView->setColumnWidth(7, 52);
    m_processView->setColumnWidth(8, 56);
    m_processView->setColumnWidth(9, 60);
    userLayout->addWidget(m_processView, 1);
    splitter->addWidget(userPanel);

    auto* kernelPanel = new QGroupBox(QStringLiteral("内核视图"), splitter);
    auto* kernelLayout = new QVBoxLayout(kernelPanel);
    kernelLayout->setContentsMargins(8, 8, 8, 8);
    kernelLayout->setSpacing(6);

    m_kernelHint = inlineHint(QStringLiteral("正在查询内核组件状态…"), QString(), kernelPanel);
    kernelLayout->addWidget(m_kernelHint);

    auto* kernelSplitter = new QSplitter(Qt::Vertical, kernelPanel);
    kernelSplitter->setChildrenCollapsible(false);

    m_kernelProcessView = new QTableView(kernelSplitter);
    m_kernelProcessModel = new KernelProcessModel(m_kernelProcessView);
    m_kernelProcessView->setModel(m_kernelProcessModel);
    m_kernelProcessView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_kernelProcessView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_kernelProcessView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_kernelProcessView->setAlternatingRowColors(true);
    m_kernelProcessView->setWordWrap(false);
    m_kernelProcessView->verticalHeader()->setVisible(false);
    m_kernelProcessView->verticalHeader()->setDefaultSectionSize(24);
    auto* kernelHeader = m_kernelProcessView->horizontalHeader();
    kernelHeader->setHighlightSections(false);
    kernelHeader->setStretchLastSection(false);
    kernelHeader->setSectionResizeMode(0, QHeaderView::Fixed);
    kernelHeader->setSectionResizeMode(1, QHeaderView::Fixed);
    kernelHeader->setSectionResizeMode(2, QHeaderView::Stretch);
    kernelHeader->setSectionResizeMode(3, QHeaderView::Fixed);
    kernelHeader->setSectionResizeMode(4, QHeaderView::Fixed);
    kernelHeader->setSectionResizeMode(5, QHeaderView::Fixed);
    m_kernelProcessView->setColumnWidth(0, 60);
    m_kernelProcessView->setColumnWidth(1, 60);
    m_kernelProcessView->setColumnWidth(3, 56);
    m_kernelProcessView->setColumnWidth(4, 56);
    m_kernelProcessView->setColumnWidth(5, 56);
    kernelSplitter->addWidget(m_kernelProcessView);

    m_moduleView = new QTableView(kernelSplitter);
    m_moduleModel = new KernelModuleModel(m_moduleView);
    m_moduleView->setModel(m_moduleModel);
    m_moduleView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_moduleView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_moduleView->setAlternatingRowColors(true);
    m_moduleView->verticalHeader()->setVisible(false);
    m_moduleView->verticalHeader()->setDefaultSectionSize(24);
    auto* moduleHeader = m_moduleView->horizontalHeader();
    moduleHeader->setHighlightSections(false);
    moduleHeader->setStretchLastSection(false);
    moduleHeader->setSectionResizeMode(0, QHeaderView::Stretch);
    moduleHeader->setSectionResizeMode(1, QHeaderView::Fixed);
    moduleHeader->setSectionResizeMode(2, QHeaderView::Fixed);
    m_moduleView->setColumnWidth(1, 150);
    m_moduleView->setColumnWidth(2, 76);
    kernelSplitter->addWidget(m_moduleView);
    kernelSplitter->setStretchFactor(0, 3);
    kernelSplitter->setStretchFactor(1, 2);
    kernelSplitter->setSizes({ 240, 160 });
    kernelSplitter->setMinimumHeight(150);
    kernelLayout->addWidget(kernelSplitter, 1);
    kernelLayout->addWidget(inlineHint(QStringLiteral("上表：IOCTL_SN_ENUM_PROCESS 真实返回；下表：EnumDeviceDrivers"),
                                       QStringLiteral("上方内核进程表来自 IOCTL_SN_ENUM_PROCESS"
                                                      "（NtQuerySystemInformation 的真实返回），下方是 EnumDeviceDrivers 返回的内核模块。"
                                                      "驱动不可用时整块不显示数据，也不伪造。"),
                                       kernelPanel));
    splitter->addWidget(kernelPanel);
    // 左 3 : 右 2 只作为初始比例；两侧都给最小宽度，窄屏下可拖动，不会把某一侧压成一条缝
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({ 620, 420 });
    userPanel->setMinimumWidth(340);
    kernelPanel->setMinimumWidth(300);
    splitter->setMinimumHeight(200);
    root->addWidget(splitter, 3);

    // ---------------- 差异列表
    auto* diffPanel = new QGroupBox(QStringLiteral("差异列表（当前 vs 基线）"), this);
    auto* diffLayout = new QVBoxLayout(diffPanel);
    diffLayout->setContentsMargins(8, 8, 8, 8);
    diffLayout->setSpacing(6);

    m_diffSummary = hintLabel(QStringLiteral("尚未载入基线，差异列表为空。"), diffPanel);
    diffLayout->addWidget(m_diffSummary);

    m_diffTable = new QTableWidget(diffPanel);
    m_diffTable->setColumnCount(6);
    m_diffTable->setHorizontalHeaderLabels({ QStringLiteral("类别"), QStringLiteral("变化"),
                                             QStringLiteral("对象"), QStringLiteral("基线"),
                                             QStringLiteral("当前"), QStringLiteral("证据") });
    m_diffTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_diffTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_diffTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_diffTable->setAlternatingRowColors(true);
    m_diffTable->setWordWrap(false);
    m_diffTable->setShowGrid(false);
    m_diffTable->verticalHeader()->setVisible(false);
    m_diffTable->verticalHeader()->setDefaultSectionSize(24);
    auto* diffHeader = m_diffTable->horizontalHeader();
    diffHeader->setHighlightSections(false);
    diffHeader->setStretchLastSection(false);
    diffHeader->setSectionResizeMode(0, QHeaderView::Fixed);
    diffHeader->setSectionResizeMode(1, QHeaderView::Fixed);
    diffHeader->setSectionResizeMode(2, QHeaderView::Stretch);
    diffHeader->setSectionResizeMode(3, QHeaderView::Stretch);
    diffHeader->setSectionResizeMode(4, QHeaderView::Stretch);
    diffHeader->setSectionResizeMode(5, QHeaderView::Fixed);
    m_diffTable->setColumnWidth(0, 76);
    m_diffTable->setColumnWidth(1, 88);
    m_diffTable->setColumnWidth(5, 210);
    diffLayout->addWidget(m_diffTable, 1);

    m_evidenceLabel = hintLabel(QStringLiteral("选中一行看证据；双击带 PID 的行会跳到进程表选中该进程。差异不等于恶意。"),
                                diffPanel);
    diffLayout->addWidget(m_evidenceLabel);
    root->addWidget(diffPanel, 2);

    // ---------------- 交互
    connect(m_captureButton, &QPushButton::clicked, this, &ShadowDiffPage::startCapture);
    connect(m_saveBaselineButton, &QPushButton::clicked, this, &ShadowDiffPage::saveBaseline);
    connect(m_saveCurrentButton, &QPushButton::clicked, this, &ShadowDiffPage::saveCurrent);
    connect(m_loadBaselineButton, &QPushButton::clicked, this, &ShadowDiffPage::loadBaseline);
    connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
        if (m_cancelFlag)
            m_cancelFlag->store(true);
        m_statusLabel->setText(QStringLiteral("正在取消采集…（已采集的部分会丢弃）"));
    });
    for (QCheckBox* box : { m_processesBox, m_servicesBox, m_startupBox, m_listenersBox, m_driversBox })
        connect(box, &QCheckBox::toggled, this, &ShadowDiffPage::recomputeDiff);

    connect(m_diffTable, &QTableWidget::itemSelectionChanged, this, [this]() {
        const int row = m_diffTable->currentRow();
        if (row < 0)
            return;
        QTableWidgetItem* item = m_diffTable->item(row, 5);
        if (item)
            m_evidenceLabel->setText(QStringLiteral("证据：%1").arg(item->text()));
    });
    connect(m_diffTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        QTableWidgetItem* kindItem = m_diffTable->item(row, 1);
        const quint32 pid = kindItem ? kindItem->data(Qt::UserRole).toUInt() : 0;
        if (pid > 0)
            emit jumpToProcess(pid);
    });

    setBusy(false);
    updateBaselineLabel();
}

void ShadowDiffPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (m_loading)
        return;
    m_loading = true;
    refreshKernelView();
}

// ============================================================ 采集
SnapshotOptions ShadowDiffPage::currentOptions() const
{
    SnapshotOptions options;
    options.redact = m_redactBox->isChecked();
    options.includeSignatures = true;
    return options;
}

void ShadowDiffPage::startCapture()
{
    if (m_capturing)
        return;
    m_capturing = true;
    m_captureStartedMs = QDateTime::currentMSecsSinceEpoch();
    auto flag = std::make_shared<std::atomic<bool>>(false);
    m_cancelFlag = flag;
    setBusy(true);
    m_statusLabel->setText(QStringLiteral("正在采集快照…（可随时取消）"));

    const SnapshotOptions options = currentOptions();
    QPointer<ShadowDiffPage> guard(this);
    std::thread([guard, flag, options]() {
        QString error;
        const auto progress = [guard](int percent, const QString& stage) {
            if (!guard)
                return;
            QMetaObject::invokeMethod(guard, [guard, percent, stage]() {
                if (guard)
                    guard->m_statusLabel->setText(QStringLiteral("采集 %1% · %2").arg(percent).arg(stage));
            }, Qt::QueuedConnection);
        };
        const Snapshot snapshot = captureSnapshot(options, progress, flag.get(), &error);
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, snapshot, error]() {
            if (guard)
                guard->applyCapture(snapshot, error);
        }, Qt::QueuedConnection);
    }).detach();
}

void ShadowDiffPage::applyCapture(const Snapshot& snapshot, const QString& error)
{
    m_capturing = false;
    setBusy(false);

    if (snapshot.isEmpty()) {
        m_statusLabel->setText(error.isEmpty() ? QStringLiteral("采集结果为空。") : error);
        return;
    }

    m_current = snapshot;
    // 模型在匿名命名空间中定义，没有 Q_OBJECT（不需要信号），这里按构造类型直接向下转型
    if (auto* model = static_cast<ProcessSnapshotModel*>(m_processModel))
        model->setProcesses(snapshot.processes);

    const double seconds = (QDateTime::currentMSecsSinceEpoch() - m_captureStartedMs) / 1000.0;
    QString status = QStringLiteral("%1 · 耗时 %2 秒").arg(snapshotSummaryText(snapshot)).arg(seconds, 0, 'f', 1);
    if (!error.isEmpty())
        status = QStringLiteral("%1　%2").arg(error, status);
    m_statusLabel->setText(status);

    refreshKernelView();
    if (m_baselineLoaded)
        recomputeDiff();
    else
        m_diffSummary->setText(QStringLiteral("当前快照已就绪；还没有基线。点「保存基线快照…」把当前状态存成基线，"
                                              "或者「载入基线…」选一个旧快照。"));
}

// ============================================================ 基线
void ShadowDiffPage::updateBaselineLabel()
{
    if (m_baselineLoaded) {
        m_baselineLabel->setText(QStringLiteral("基线：%1\n%2")
                                     .arg(m_baselinePath, snapshotSummaryText(m_baseline)));
    } else {
        m_baselineLabel->setText(QStringLiteral("基线：未载入"));
    }
}

void ShadowDiffPage::saveBaseline()
{
    if (m_current.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("保存基线"),
                                 QStringLiteral("请先点「立即采集」得到一份当前快照。"));
        return;
    }
    const QString suggested = QDir(defaultSnapshotDirectory())
                                  .filePath(QStringLiteral("baseline-%1.jsonl")
                                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("保存基线快照"), suggested,
                                                      QStringLiteral("SudoNative 快照 (*.jsonl);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    const bool ok = saveSnapshot(m_current, path, &error);
    AuditLog::instance().record(QStringLiteral("snapshot-baseline-save"), 0, path, ok, 0,
                                snapshotSummaryText(m_current));
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("保存基线"), error);
        return;
    }

    m_baseline = m_current;
    m_baselinePath = path;
    m_baselineLoaded = true;
    updateBaselineLabel();
    recomputeDiff();
    m_statusLabel->setText(QStringLiteral("基线已保存：%1").arg(path));
    emit userMessage(QStringLiteral("基线快照已保存：%1").arg(path));
}

void ShadowDiffPage::saveCurrent()
{
    if (m_current.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("保存当前快照"),
                                 QStringLiteral("请先点「立即采集」得到一份当前快照。"));
        return;
    }
    const QString suggested = QDir(defaultSnapshotDirectory())
                                  .filePath(QStringLiteral("snapshot-%1.jsonl")
                                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("保存当前快照"), suggested,
                                                      QStringLiteral("SudoNative 快照 (*.jsonl);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    const bool ok = saveSnapshot(m_current, path, &error);
    AuditLog::instance().record(QStringLiteral("snapshot-save"), 0, path, ok, 0, snapshotSummaryText(m_current));
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("保存当前快照"), error);
        return;
    }
    m_statusLabel->setText(QStringLiteral("当前快照已保存：%1（不影响基线）").arg(path));
}

void ShadowDiffPage::loadBaseline()
{
    const QString start = defaultSnapshotDirectory();
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("载入基线快照"), start,
                                                      QStringLiteral("SudoNative 快照 (*.jsonl);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    Snapshot baseline;
    QString error;
    if (!loadSnapshot(path, &baseline, &error)) {
        QMessageBox::warning(this, QStringLiteral("载入基线"), error);
        return;
    }
    m_baseline = baseline;
    m_baselinePath = path;
    m_baselineLoaded = true;
    updateBaselineLabel();
    recomputeDiff();
    m_statusLabel->setText(error.isEmpty() ? QStringLiteral("基线已载入：%1").arg(path)
                                           : QStringLiteral("%1（%2）").arg(path, error));
    if (!error.isEmpty())
        QMessageBox::information(this, QStringLiteral("载入基线"), error);
}

// ============================================================ 差异
void ShadowDiffPage::recomputeDiff()
{
    if (m_current.isEmpty()) {
        m_diffTable->setRowCount(0);
        m_diffSummary->setText(m_baselineLoaded
                                   ? QStringLiteral("基线已载入；点「立即采集」得到当前快照后即可对比。")
                                   : QStringLiteral("尚未载入基线，差异列表为空。"));
        return;
    }

    DiffOptions options;
    options.processes = m_processesBox->isChecked();
    options.services = m_servicesBox->isChecked();
    options.startup = m_startupBox->isChecked();
    options.listeners = m_listenersBox->isChecked();
    options.drivers = m_driversBox->isChecked();

    QVector<DiffEntry> entries;
    if (m_baselineLoaded)
        entries = diffSnapshots(m_baseline, m_current, options);
    // 用户态视图 vs 内核视图的差异（只有驱动可用时才有内容；没有基线也能看）
    if (options.processes) {
        const QVector<DiffEntry> viewDiff = diffProcessViews(m_current, m_kernelView);
        entries += viewDiff;
    }
    if (entries.isEmpty()) {
        m_diffTable->setRowCount(0);
        m_diffSummary->setText(m_baselineLoaded
                                   ? QStringLiteral("按当前勾选的对比项没有差异（基线 %1 → 当前 %2）。")
                                         .arg(m_baseline.meta.takenAtIso, m_current.meta.takenAtIso)
                                   : QStringLiteral("还没有基线；当前只剩下「用户态 vs 内核视图」的对比，此时没有差异。"));
        return;
    }
    m_diffTable->setRowCount(entries.size());

    int added = 0;
    int removed = 0;
    int changed = 0;
    int viewOnly = 0;
    const bool dark = Theme::isDarkMode();
    for (int row = 0; row < entries.size(); ++row) {
        const DiffEntry& entry = entries.at(row);
        QColor color = Theme::accentStart();
        QColor background = dark ? QColor(0x1A, 0x27, 0x40) : QColor(0xEF, 0xF4, 0xFF);
        switch (entry.kind) {
        case DiffKind::Added:
            ++added;
            color = Theme::accentStart();
            background = dark ? QColor(0x14, 0x28, 0x44) : QColor(0xE8, 0xF1, 0xFF);
            break;
        case DiffKind::Removed:
            ++removed;
            color = Theme::danger();
            background = dark ? QColor(0x3A, 0x1E, 0x22) : QColor(0xFD, 0xEC, 0xEC);
            break;
        case DiffKind::Changed:
            ++changed;
            color = Theme::warning();
            background = dark ? QColor(0x38, 0x2C, 0x18) : QColor(0xFD, 0xF5, 0xE6);
            break;
        case DiffKind::OnlyKernel:
        case DiffKind::OnlyUserMode:
            ++viewOnly;
            color = Theme::accentEnd();
            background = dark ? QColor(0x14, 0x2E, 0x33) : QColor(0xE7, 0xF6, 0xF9);
            break;
        default:
            break;
        }

        auto* groupItem = new QTableWidgetItem(entry.group);
        auto* kindItem = new QTableWidgetItem(diffKindText(entry.kind));
        kindItem->setForeground(color);
        kindItem->setData(Qt::UserRole, quint32(entry.pid));
        auto* nameItem = new QTableWidgetItem(entry.name);
        auto* baselineItem = new QTableWidgetItem(entry.baselineText);
        auto* currentItem = new QTableWidgetItem(entry.currentText);
        auto* evidenceItem = new QTableWidgetItem(entry.evidence);
        for (QTableWidgetItem* item : { groupItem, kindItem, nameItem, baselineItem, currentItem, evidenceItem }) {
            item->setBackground(background);
            item->setToolTip(item->text());
        }
        m_diffTable->setItem(row, 0, groupItem);
        m_diffTable->setItem(row, 1, kindItem);
        m_diffTable->setItem(row, 2, nameItem);
        m_diffTable->setItem(row, 3, baselineItem);
        m_diffTable->setItem(row, 4, currentItem);
        m_diffTable->setItem(row, 5, evidenceItem);
    }

    if (entries.isEmpty()) {
        m_diffSummary->setText(QStringLiteral("按当前勾选的对比项没有差异（基线 %1 → 当前 %2）。")
                                   .arg(m_baseline.meta.takenAtIso, m_current.meta.takenAtIso));
    } else {
        m_diffSummary->setText(QStringLiteral("差异 %1 项：新增 %2 / 消失 %3 / 属性变化 %4 / 视图差异 %5。"
                                              "差异不等于恶意，请按证据逐项核对；本页只读，不会杀进程或改配置。")
                                   .arg(entries.size())
                                   .arg(added)
                                   .arg(removed)
                                   .arg(changed)
                                   .arg(viewOnly));
    }
}

// ============================================================ 内核视图
void ShadowDiffPage::refreshKernelView()
{
    m_kernelView = queryKernelView();

    if (auto* model = static_cast<KernelProcessModel*>(m_kernelProcessModel))
        model->setProcesses(m_kernelView.processes);
    if (auto* model = static_cast<KernelModuleModel*>(m_moduleModel))
        model->setModules(m_kernelView.modules);

    // 驱动不可用时整块表不显示数据，只留原因，绝不用用户态数据填空
    m_kernelProcessView->setVisible(m_kernelView.processViewAvailable);
    m_kernelProcessView->setMinimumHeight(m_kernelView.processViewAvailable ? 160 : 0);
    m_moduleView->setVisible(m_kernelView.moduleViewAvailable);

    // 说明只占一行（详细原因进 tooltip），避免长 NTSTATUS 文案折行后把下面的表挤扁
    QString hintText;
    QString hintTip;
    if (m_kernelView.processViewAvailable) {
        hintText = QStringLiteral("内核进程视图可用（只读 IOCTL）");
        hintTip = m_kernelView.processViewReason;
    } else {
        hintText = QStringLiteral("内核进程视图不可用（已禁用，不伪造数据）");
        hintTip = m_kernelView.processViewReason;
    }
    if (!m_kernelView.moduleViewAvailable)
        hintTip += QStringLiteral("\n内核模块列表也不可用（EnumDeviceDrivers 没有返回数据）。");
    m_kernelHint->setText(hintText);
    m_kernelHint->setToolTip(hintTip);

    recomputeDiff();
}

void ShadowDiffPage::setBusy(bool busy)
{
    m_captureButton->setEnabled(!busy);
    m_saveBaselineButton->setEnabled(!busy);
    m_saveCurrentButton->setEnabled(!busy);
    m_loadBaselineButton->setEnabled(!busy);
    m_redactBox->setEnabled(!busy);
    m_cancelButton->setEnabled(busy);
    m_captureButton->setText(busy ? QStringLiteral("采集中…") : QStringLiteral("立即采集"));
}

} // namespace Sn
