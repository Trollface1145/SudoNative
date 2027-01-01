#include "UI/ReadOnlyPages.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <memory>

#include "Core/AuditLog.h"
#include "Core/DriverHost.h"
#include "Core/Injection.h"
#include "Core/DebugSession.h"
#include "Core/KernelLink.h"
#include "Core/KernelMonitor.h"
#include "Core/NetExtra.h"
#include "Core/Privilege.h"
#include "Core/ProcessDebug.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/RemoteHook.h"
#include "UI/DangerDialogs.h"
#include "UI/Dialogs.h"
#include "UI/GearboxDialog.h"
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

QTableWidget* createTable(QWidget* parent, const QStringList& headers)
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
    table->verticalHeader()->setDefaultSectionSize(26);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setHighlightSections(false);
    table->horizontalHeader()->setStretchLastSection(false);
    table->horizontalHeader()->setSectionsClickable(false);
    table->setSortingEnabled(false);
    return table;
}

// 明确的列宽：避免 resizeColumnToContents 在缩放/字体变化后把长文本压成省略号
void applyColumnWidths(QTableWidget* table, const QVector<int>& widths, int stretchColumn)
{
    for (int column = 0; column < table->columnCount() && column < widths.size(); ++column) {
        table->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Interactive);
        table->setColumnWidth(column, widths.at(column));
    }
    if (stretchColumn >= 0 && stretchColumn < table->columnCount())
        table->horizontalHeader()->setSectionResizeMode(stretchColumn, QHeaderView::Stretch);
}

// Toolhelp32 进程列表（PID + 映像名），用于调试页的目标选择
QVector<QPair<quint32, QString>> enumerateProcessList(QString* error)
{
    QVector<QPair<quint32, QString>> processes;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error)
            *error = QStringLiteral("CreateToolhelp32Snapshot 失败：%1").arg(win32ErrorText(GetLastError()));
        return processes;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            // PID 0 是 Idle/System Process 占位，不能作为调试目标
            if (entry.th32ProcessID == 0)
                continue;
            processes.append({ static_cast<quint32>(entry.th32ProcessID),
                               QString::fromWCharArray(entry.szExeFile) });
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    std::sort(processes.begin(), processes.end(),
              [](const QPair<quint32, QString>& left, const QPair<quint32, QString>& right) {
                  return QString::compare(left.second, right.second, Qt::CaseInsensitive) < 0;
              });
    return processes;
}

void fillDriverTable(QTableWidget* table, QLabel* summary)
{
    QString error;
    const QVector<KernelModuleEntry> modules = queryKernelModules(&error);

    table->setRowCount(modules.size());
    for (int row = 0; row < modules.size(); ++row) {
        const KernelModuleEntry& module = modules.at(row);
        auto* nameItem = new QTableWidgetItem(module.baseName.isEmpty() ? QStringLiteral("—") : module.baseName);
        auto* pathItem = new QTableWidgetItem(module.fullPath.isEmpty() ? QStringLiteral("拒绝访问 / 不可用")
                                                                       : module.fullPath);
        auto* baseItem = new QTableWidgetItem(QStringLiteral("0x%1").arg(module.baseAddress, 0, 16));
        table->setItem(row, 0, nameItem);
        table->setItem(row, 1, pathItem);
        table->setItem(row, 2, baseItem);
    }
    applyColumnWidths(table, { 220, 520, 190 }, 1);

    if (!error.isEmpty())
        summary->setText(error);
    else
        summary->setText(QStringLiteral("已枚举 %1 个内核模块（只读，仅基址与名称）").arg(modules.size()));
}

// 明确告知“只有代码、没有测试、本版不加载”的统一说明
void showCodeOnlyNotice(QWidget* parent, const QString& feature, const QString& detail)
{
    AuditLog::instance().record(QStringLiteral("driver-code-only"), 0, QString(), true, 0,
                                QStringLiteral("%1：仅代码规划，未测试、未加载").arg(feature));
    QMessageBox box(parent);
    box.setWindowTitle(feature);
    box.setIcon(QMessageBox::Information);
    box.setText(QStringLiteral("%1（v0.3.1-Assessment）").arg(feature));
    box.setInformativeText(detail + QStringLiteral("\n\n本版只写代码与接口，不做加载测试；已记入审计日志。"));
    box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    box.exec();
}

} // namespace

// ---------------------------------------------------------------------------
// 系统调试
// ---------------------------------------------------------------------------
SystemDebugPage::SystemDebugPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("系统调试"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("真调试 · 可操作"), header);
    chip->setObjectName(QStringLiteral("ChipDanger"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);

    auto* reload = new QPushButton(QStringLiteral("刷新进程列表"), header);
    reload->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(reload);
    root->addWidget(header);

    root->addWidget(hintLabel(
        QStringLiteral("本页走真实的 Windows 调试通路：DebugActiveProcess 之后由后台线程持续 WaitForDebugEvent，"
                       "逐条事件回传（进程/线程创建、模块加载卸载、异常、调试输出），点「分离调试器」才 "
                       "DebugActiveProcessStop 放行；线程来自 Toolhelp32，句柄来自 "
                       "NtQuerySystemInformation(SystemExtendedHandleInformation)；寄存器与 Dr0-Dr3 硬件断点"
                       "（执行/读写）都可读写。挂起/恢复走 NtSuspendProcess / NtResumeProcess，"
                       "需要管理员与 SeDebugPrivilege。"),
        this));

    // ---------------- 目标进程与操作 ----------------
    auto* targetRow = new QWidget(this);
    auto* targetLayout = new QHBoxLayout(targetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    targetLayout->setSpacing(8);

    targetLayout->addWidget(new QLabel(QStringLiteral("目标进程"), targetRow));
    m_pidCombo = new QComboBox(targetRow);
    m_pidCombo->setMinimumWidth(320);
    m_pidCombo->setEditable(false);
    targetLayout->addWidget(m_pidCombo);
    targetLayout->addStretch(1);
    root->addWidget(targetRow);

    auto* actions = new QWidget(this);
    auto* actionLayout = new QHBoxLayout(actions);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(8);

    auto* attach = new QPushButton(QStringLiteral("附加调试器（持续会话）"), actions);
    attach->setProperty("danger", true);
    attach->setCursor(Qt::PointingHandCursor);
    m_liveDebugButton = attach;
    auto* threads = new QPushButton(QStringLiteral("枚举线程"), actions);
    threads->setCursor(Qt::PointingHandCursor);
    auto* handles = new QPushButton(QStringLiteral("枚举系统句柄"), actions);
    handles->setCursor(Qt::PointingHandCursor);
    auto* suspend = new QPushButton(QStringLiteral("挂起进程"), actions);
    suspend->setCursor(Qt::PointingHandCursor);
    auto* resume = new QPushButton(QStringLiteral("恢复进程"), actions);
    resume->setCursor(Qt::PointingHandCursor);
    auto* registers = new QPushButton(QStringLiteral("读取寄存器"), actions);
    registers->setCursor(Qt::PointingHandCursor);
    auto* breakpoint = new QPushButton(QStringLiteral("设置硬件断点…"), actions);
    breakpoint->setCursor(Qt::PointingHandCursor);
    auto* clearBreakpoint = new QPushButton(QStringLiteral("清除硬件断点"), actions);
    clearBreakpoint->setCursor(Qt::PointingHandCursor);

    actionLayout->addWidget(attach);
    actionLayout->addWidget(threads);
    actionLayout->addWidget(handles);
    actionLayout->addWidget(suspend);
    actionLayout->addWidget(resume);
    actionLayout->addWidget(registers);
    actionLayout->addWidget(breakpoint);
    actionLayout->addWidget(clearBreakpoint);
    actionLayout->addStretch(1);
    root->addWidget(actions);

    // ---------------- 结果页 ----------------
    auto* tabs = new QTabWidget(this);

    auto* processTab = new QWidget(tabs);
    auto* processLayout = new QVBoxLayout(processTab);
    processLayout->setContentsMargins(0, 8, 0, 0);
    processLayout->setSpacing(8);
    m_summary = hintLabel(QStringLiteral("尚未附加。"), processTab);
    processLayout->addWidget(m_summary);
    m_table = createTable(processTab, { QStringLiteral("类型"), QStringLiteral("对象"), QStringLiteral("详情") });
    processLayout->addWidget(m_table, 2);

    auto* registerLabel = new QLabel(QStringLiteral("线程寄存器 / 硬件断点（选中一行线程后读取，或直接填 TID）"), processTab);
    registerLabel->setObjectName(QStringLiteral("FieldLabel"));
    processLayout->addWidget(registerLabel);

    m_registers = new QPlainTextEdit(processTab);
    m_registers->setReadOnly(true);
    m_registers->setMaximumHeight(120);
    QFont mono = m_registers->font();
    mono.setFamily(QStringLiteral("Consolas"));
    m_registers->setFont(mono);
    m_registers->setPlaceholderText(QStringLiteral("读取寄存器后显示 RAX…RIP、EFLAGS 与 DR0-Dr7"));
    processLayout->addWidget(m_registers, 1);
    tabs->addTab(processTab, QStringLiteral("进程调试"));

    auto* kernelTab = new QWidget(tabs);
    auto* kernelLayout = new QVBoxLayout(kernelTab);
    kernelLayout->setContentsMargins(0, 8, 0, 0);
    kernelLayout->setSpacing(8);
    m_kernelSummary = hintLabel(QStringLiteral("尚未枚举。"), kernelTab);
    kernelLayout->addWidget(m_kernelSummary);
    m_kernelTable = createTable(kernelTab, { QStringLiteral("模块名"), QStringLiteral("类型"),
                                             QStringLiteral("基址"), QStringLiteral("大小"),
                                             QStringLiteral("路径") });
    kernelLayout->addWidget(m_kernelTable, 1);

    auto* kernelRow = new QWidget(kernelTab);
    auto* kernelRowLayout = new QHBoxLayout(kernelRow);
    kernelRowLayout->setContentsMargins(0, 0, 0, 0);
    kernelRowLayout->setSpacing(8);
    auto* kernelRefresh = new QPushButton(QStringLiteral("枚举内核模块"), kernelRow);
    kernelRefresh->setCursor(Qt::PointingHandCursor);
    kernelRowLayout->addWidget(kernelRefresh);
    kernelRowLayout->addStretch(1);
    kernelLayout->addWidget(kernelRow);
    tabs->addTab(kernelTab, QStringLiteral("内核模块与类型"));

    tabs->addTab(buildWmiTab(), QStringLiteral("WMI 系统监控"));
    tabs->addTab(buildEtwTab(), QStringLiteral("ETW 会话"));

    root->addWidget(tabs, 1);

    connect(reload, &QPushButton::clicked, this, &SystemDebugPage::reloadProcessList);
    connect(attach, &QPushButton::clicked, this, &SystemDebugPage::toggleLiveDebug);
    connect(threads, &QPushButton::clicked, this, &SystemDebugPage::enumerateTargetThreads);
    connect(handles, &QPushButton::clicked, this, &SystemDebugPage::enumerateSystemHandles);
    connect(suspend, &QPushButton::clicked, this, &SystemDebugPage::suspendTarget);
    connect(resume, &QPushButton::clicked, this, &SystemDebugPage::resumeTarget);
    connect(registers, &QPushButton::clicked, this, &SystemDebugPage::readRegisters);
    connect(breakpoint, &QPushButton::clicked, this, &SystemDebugPage::installHardwareBreakpoint);
    connect(clearBreakpoint, &QPushButton::clicked, this, &SystemDebugPage::clearHardwareBreakpoint);
    connect(kernelRefresh, &QPushButton::clicked, this, &SystemDebugPage::refreshKernelModules);

    m_session = new DebugSession(this);
    connect(m_session, &DebugSession::debugEventEmitted, this,
            [this](const QString& type, quint32 pid, quint32 tid, const QString& detail, bool isException) {
                ++m_eventCount;
                appendRow(type, QStringLiteral("PID %1 · TID %2").arg(pid).arg(tid), detail);
                if (m_eventCount <= 400 && m_table->rowCount() > 0)
                    m_table->scrollToBottom();
                if (isException)
                    m_summary->setText(QStringLiteral("捕获异常事件（第 %1 个事件）：%2").arg(m_eventCount).arg(detail));
            });
    connect(m_session, &DebugSession::sessionEnded, this, [this](const QString& reason) {
        m_liveDebugButton->setText(QStringLiteral("附加调试器（持续会话）"));
        m_summary->setText(reason);
    });

    reloadProcessList();
    refresh();
    refreshKernelModules();
}

QWidget* SystemDebugPage::buildWmiTab()
{
    auto* tab = new QWidget(this);
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(tab);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto* refreshButton = new QPushButton(QStringLiteral("刷新 WMI 快照"), row);
    refreshButton->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(refreshButton);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    m_wmiSummary = hintLabel(QStringLiteral("通过 WMI（ROOT\\CIMV2）读取操作系统、处理器、内存条与磁盘属性。"), tab);
    layout->addWidget(m_wmiSummary);

    m_wmiText = new QPlainTextEdit(tab);
    m_wmiText->setReadOnly(true);
    QFont mono = m_wmiText->font();
    mono.setFamily(QStringLiteral("Consolas"));
    m_wmiText->setFont(mono);
    layout->addWidget(m_wmiText, 1);

    connect(refreshButton, &QPushButton::clicked, this, &SystemDebugPage::refreshWmi);
    refreshWmi();
    return tab;
}

QWidget* SystemDebugPage::buildEtwTab()
{
    auto* tab = new QWidget(this);
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(tab);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto* refreshButton = new QPushButton(QStringLiteral("刷新 ETW 会话"), row);
    refreshButton->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(refreshButton);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    m_etwSummary = hintLabel(QStringLiteral("QueryAllTraces 列出当前活动的 ETW 跟踪会话（内核会话 + 用户会话）。"), tab);
    layout->addWidget(m_etwSummary);

    m_etwTable = createTable(tab, { QStringLiteral("会话"), QStringLiteral("时钟 / 模式"),
                                    QStringLiteral("缓冲区"), QStringLiteral("空闲缓冲区"),
                                    QStringLiteral("已写缓冲区"), QStringLiteral("丢失事件"),
                                    QStringLiteral("EnableFlags") });
    layout->addWidget(m_etwTable, 1);

    connect(refreshButton, &QPushButton::clicked, this, &SystemDebugPage::refreshEtw);
    refreshEtw();
    return tab;
}

void SystemDebugPage::refreshKernelModules()
{
    QString error;
    const QVector<KernelModuleDetail> modules = queryKernelModuleDetails(&error);
    m_kernelTable->setRowCount(modules.size());
    for (int row = 0; row < modules.size(); ++row) {
        const KernelModuleDetail& module = modules.at(row);
        m_kernelTable->setItem(row, 0, new QTableWidgetItem(module.name));
        m_kernelTable->setItem(row, 1, new QTableWidgetItem(module.typeText));
        m_kernelTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("0x%1").arg(module.base, 0, 16)));
        m_kernelTable->setItem(row, 3, new QTableWidgetItem(formatBytes(module.size)));
        m_kernelTable->setItem(row, 4, new QTableWidgetItem(module.path));
    }
    m_kernelTable->setColumnWidth(0, 160);
    m_kernelTable->setColumnWidth(1, 120);
    m_kernelTable->setColumnWidth(2, 130);
    m_kernelTable->setColumnWidth(3, 90);

    if (!error.isEmpty())
        m_kernelSummary->setText(error);
    else
        m_kernelSummary->setText(QStringLiteral("共 %1 个内核映像 / 驱动（EnumDeviceDrivers）。类型按路径判别："
                                                "ntoskrnl/hal 为内核映像，system32\\drivers 为驱动。")
                                     .arg(modules.size()));
}

void SystemDebugPage::refreshWmi()
{
    m_wmiSummary->setText(QStringLiteral("正在查询 WMI…"));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const QString report = queryWmiSnapshot(&error);
    QApplication::restoreOverrideCursor();

    if (report.isEmpty()) {
        m_wmiSummary->setText(error.isEmpty() ? QStringLiteral("WMI 没有返回数据。") : error);
        m_wmiText->clear();
        return;
    }
    m_wmiText->setPlainText(report);
    m_wmiSummary->setText(QStringLiteral("WMI 快照已更新（%1）")
                              .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
}

void SystemDebugPage::refreshEtw()
{
    QString error;
    const QVector<EtwSessionInfo> sessions = queryEtwSessions(&error);
    m_etwTable->setRowCount(sessions.size());
    for (int row = 0; row < sessions.size(); ++row) {
        const EtwSessionInfo& session = sessions.at(row);
        m_etwTable->setItem(row, 0, new QTableWidgetItem(session.name));
        m_etwTable->setItem(row, 1, new QTableWidgetItem(session.stateText));
        m_etwTable->setItem(row, 2, new QTableWidgetItem(QString::number(session.buffers)));
        m_etwTable->setItem(row, 3, new QTableWidgetItem(QString::number(session.freeBuffers)));
        m_etwTable->setItem(row, 4, new QTableWidgetItem(QString::number(session.buffersWritten)));
        m_etwTable->setItem(row, 5, new QTableWidgetItem(QString::number(session.eventsLost)));
        m_etwTable->setItem(row, 6, new QTableWidgetItem(QStringLiteral("0x%1").arg(session.enableFlags, 0, 16)));
    }
    m_etwSummary->setText(error.isEmpty() ? QStringLiteral("活动 ETW 会话 %1 个").arg(sessions.size()) : error);
}

quint32 SystemDebugPage::selectedPid() const
{
    if (!m_pidCombo)
        return 0;
    return m_pidCombo->currentData().toUInt();
}

void SystemDebugPage::reloadProcessList()
{
    if (!m_pidCombo)
        return;

    const quint32 previous = selectedPid();
    m_pidCombo->clear();

    QString error;
    const QVector<QPair<quint32, QString>> processes = enumerateProcessList(&error);
    for (const auto& entry : processes) {
        m_pidCombo->addItem(QStringLiteral("%1  [PID %2]").arg(entry.second).arg(entry.first), entry.first);
        if (previous != 0 && entry.first == previous)
            m_pidCombo->setCurrentIndex(m_pidCombo->count() - 1);
    }

    if (m_pidCombo->count() == 0 && !error.isEmpty() && m_summary)
        m_summary->setText(error);
}

void SystemDebugPage::appendRow(const QString& kind, const QString& object, const QString& detail)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    m_table->setItem(row, 0, new QTableWidgetItem(kind));
    m_table->setItem(row, 1, new QTableWidgetItem(object));
    m_table->setItem(row, 2, new QTableWidgetItem(detail));
    applyColumnWidths(m_table, { 130, 300, 620 }, 2);
}

void SystemDebugPage::attachDebugger()
{
    toggleLiveDebug();
}

void SystemDebugPage::toggleLiveDebug()
{
    if (m_session->isAttached()) {
        const quint32 pid = m_session->targetPid();
        m_session->detach();
        m_liveDebugButton->setText(QStringLiteral("附加调试器（持续会话）"));
        m_summary->setText(QStringLiteral("已从 PID %1 分离，进程继续运行；本次共收 %2 个调试事件。")
                               .arg(pid)
                               .arg(m_eventCount));
        AuditLog::instance().record(QStringLiteral("debug-detach"), pid, QString(), true, 0,
                                    QStringLiteral("分离，事件 %1 个").arg(m_eventCount));
        return;
    }

    const quint32 pid = selectedPid();
    if (pid == 0) {
        m_summary->setText(QStringLiteral("先选一个目标进程。"));
        return;
    }

    QString error;
    enableDebugPrivilege(&error);
    if (!m_session->attach(pid, &error)) {
        QMessageBox::warning(this, QStringLiteral("附加失败"), error);
        m_summary->setText(QStringLiteral("附加失败：%1").arg(error));
        return;
    }

    m_eventCount = 0;
    m_table->setRowCount(0);
    m_liveDebugButton->setText(QStringLiteral("分离调试器"));
    m_summary->setText(QStringLiteral("已持续附加到 PID %1：调试事件实时进来，点「分离调试器」结束，"
                                      "或者目标自己退出。附加期间目标会因每个事件短暂停顿。")
                           .arg(pid));
    AuditLog::instance().record(QStringLiteral("debug-attach"), pid, QString(), true, 0,
                                QStringLiteral("持续附加"));
}

quint32 SystemDebugPage::selectedThreadId() const
{
    const int row = m_table->currentRow();
    if (row >= 0) {
        if (QTableWidgetItem* item = m_table->item(row, 1)) {
            const QString text = item->text();
            const int index = text.indexOf(QStringLiteral("TID "));
            if (index >= 0) {
                bool ok = false;
                const quint32 tid = text.mid(index + 4).section(QLatin1Char(' '), 0, 0).toUInt(&ok);
                if (ok)
                    return tid;
            }
        }
    }
    return 0;
}

void SystemDebugPage::readRegisters()
{
    const quint32 pid = selectedPid();
    const quint32 tid = selectedThreadId();
    if (tid == 0) {
        QMessageBox::information(this, QStringLiteral("读取寄存器"),
                                 QStringLiteral("先在「进程调试」表里选中一行线程（枚举线程后点某一行）。"));
        return;
    }

    QString error;
    const ThreadRegisters registers = readThreadRegisters(pid, tid, &error);
    if (!registers.valid) {
        m_registers->setPlainText(error);
        QMessageBox::warning(this, QStringLiteral("读取寄存器失败"), error);
        return;
    }
    m_registers->setPlainText(QStringLiteral("TID %1\n%2").arg(tid).arg(registers.text));
    m_summary->setText(QStringLiteral("已读取 TID %1 的寄存器（含 DR0-Dr7）。").arg(tid));
    AuditLog::instance().record(QStringLiteral("debug-registers"), pid, QString(), true, 0,
                                QStringLiteral("TID %1").arg(tid));
}

void SystemDebugPage::installHardwareBreakpoint()
{
    const quint32 pid = selectedPid();
    const quint32 tid = selectedThreadId();
    if (tid == 0) {
        QMessageBox::information(this, QStringLiteral("设置硬件断点"),
                                 QStringLiteral("先在表里选中一行线程，硬件断点是线程级的（Dr0-Dr3）。"));
        return;
    }

    bool ok = false;
    const QString slotText = QInputDialog::getText(this, QStringLiteral("设置硬件断点"),
                                                   QStringLiteral("槽位（0-3）"), QLineEdit::Normal,
                                                   QStringLiteral("0"), &ok);
    if (!ok)
        return;
    const int slot = slotText.toInt(&ok);
    if (!ok || slot < 0 || slot > 3) {
        QMessageBox::warning(this, QStringLiteral("设置硬件断点"), QStringLiteral("槽位必须是 0-3。"));
        return;
    }

    const QString addressText = QInputDialog::getText(this, QStringLiteral("设置硬件断点"),
                                                      QStringLiteral("地址（0x 开头十六进制）"),
                                                      QLineEdit::Normal, QStringLiteral("0x"), &ok);
    if (!ok)
        return;
    bool addressOk = false;
    const quint64 address = addressText.trimmed().toULongLong(&addressOk, 16);
    if (!addressOk) {
        QMessageBox::warning(this, QStringLiteral("设置硬件断点"), QStringLiteral("地址格式无效。"));
        return;
    }

    const QString modeText = QInputDialog::getItem(this, QStringLiteral("设置硬件断点"),
                                                   QStringLiteral("类型 / 长度"), 
                                                   { QStringLiteral("执行（1 字节）"), QStringLiteral("读写 1 字节"),
                                                     QStringLiteral("读写 2 字节"), QStringLiteral("读写 4 字节"),
                                                     QStringLiteral("读写 8 字节") },
                                                   0, false, &ok);
    if (!ok)
        return;
    const bool execute = modeText.startsWith(QStringLiteral("执行"));
    const int size = modeText.contains(QStringLiteral("8"))     ? 8
                     : modeText.contains(QStringLiteral("4 字节")) ? 4
                     : modeText.contains(QStringLiteral("2"))     ? 2
                                                                  : 1;

    QString error;
    if (!setHardwareBreakpoint(pid, tid, slot, address, size, execute, &error)) {
        QMessageBox::warning(this, QStringLiteral("设置硬件断点失败"), error);
        return;
    }
    m_summary->setText(QStringLiteral("已在 TID %1 的 Dr%2 上设置%3断点：0x%4（%5 字节）。命中后会在事件表里出现"
                                      "「异常 · 单步/硬件断点命中」。")
                           .arg(tid)
                           .arg(slot)
                           .arg(execute ? QStringLiteral("执行") : QStringLiteral("数据"))
                           .arg(address, 0, 16)
                           .arg(size));
    AuditLog::instance().record(QStringLiteral("debug-hwbreak"), pid, QString(), true, 0,
                                QStringLiteral("TID %1 Dr%2 addr=0x%3 size=%4 exec=%5")
                                    .arg(tid).arg(slot).arg(address, 0, 16).arg(size).arg(execute));
    readRegisters();
}

void SystemDebugPage::clearHardwareBreakpoint()
{
    const quint32 pid = selectedPid();
    const quint32 tid = selectedThreadId();
    if (tid == 0) {
        QMessageBox::information(this, QStringLiteral("清除硬件断点"),
                                 QStringLiteral("先选中一行线程。"));
        return;
    }
    QString error;
    if (!clearHardwareBreakpoints(pid, tid, &error)) {
        QMessageBox::warning(this, QStringLiteral("清除硬件断点失败"), error);
        return;
    }
    m_summary->setText(QStringLiteral("已清除 TID %1 的 Dr0-Dr3 与 Dr7。").arg(tid));
    AuditLog::instance().record(QStringLiteral("debug-hwbreak-clear"), pid, QString(), true, 0,
                                QStringLiteral("TID %1").arg(tid));
    readRegisters();
}

void SystemDebugPage::enumerateTargetThreads()
{
    const quint32 pid = selectedPid();
    if (pid == 0) {
        m_summary->setText(QStringLiteral("先选一个目标进程。"));
        return;
    }

    QString error;
    const QVector<ThreadEntry> threads = enumerateThreads(pid, &error);

    m_table->setRowCount(0);
    for (const ThreadEntry& thread : threads) {
        appendRow(QStringLiteral("线程"),
                  QStringLiteral("TID %1").arg(thread.tid),
                  QStringLiteral("状态 %1 · 优先级 %2（基础 %3）· 起始地址 %4%5")
                      .arg(thread.state)
                      .arg(thread.priority)
                      .arg(thread.basePriority)
                      .arg(thread.startAddress)
                      .arg(thread.viaKernel ? QStringLiteral(" · 内核栈可取") : QString()));
    }

    m_summary->setText(error.isEmpty()
                           ? QStringLiteral("PID %1 共 %2 个线程。").arg(pid).arg(threads.size())
                           : QStringLiteral("枚举线程失败：%1").arg(error));
}

void SystemDebugPage::enumerateSystemHandles()
{
    QString error;
    const QVector<HandleEntry> handles = enumerateHandles(0, 400, &error);

    m_table->setRowCount(0);
    for (const HandleEntry& handle : handles) {
        appendRow(QStringLiteral("句柄"),
                  QStringLiteral("%1 · 0x%2").arg(handle.typeName).arg(handle.handleValue, 0, 16),
                  QStringLiteral("进程 %1 · 访问 0x%2 · %3")
                      .arg(handle.processId)
                      .arg(handle.grantedAccess, 0, 16)
                      .arg(handle.objectNameDenied ? QStringLiteral("名称拒绝访问")
                                                   : (handle.objectName.isEmpty() ? QStringLiteral("未命名对象")
                                                                                  : handle.objectName)));
    }

    m_summary->setText(error.isEmpty()
                           ? QStringLiteral("已枚举 %1 个系统句柄（上限 400 条，按进程顺序）。").arg(handles.size())
                           : QStringLiteral("枚举句柄失败：%1").arg(error));
}

void SystemDebugPage::suspendTarget()
{
    const quint32 pid = selectedPid();
    if (pid == 0)
        return;

    QString error;
    const bool ok = suspendProcess(pid, &error);
    AuditLog::instance().record(QStringLiteral("debug-suspend"), pid, QString(), ok, 0, error);
    m_summary->setText(ok ? QStringLiteral("PID %1 所有线程已挂起（点“恢复进程”继续）。").arg(pid)
                          : QStringLiteral("挂起失败：%1").arg(error));
}

void SystemDebugPage::resumeTarget()
{
    const quint32 pid = selectedPid();
    if (pid == 0)
        return;

    QString error;
    const bool ok = resumeProcess(pid, &error);
    AuditLog::instance().record(QStringLiteral("debug-resume"), pid, QString(), ok, 0, error);
    m_summary->setText(ok ? QStringLiteral("PID %1 已恢复运行。").arg(pid)
                          : QStringLiteral("恢复失败：%1").arg(error));
}

void SystemDebugPage::refresh()
{
    fillDriverTable(m_kernelTable, m_kernelSummary);
}

// ---------------------------------------------------------------------------
// 稳定性（旧称“实验性”）：真实内核压力源（SnStable.sys）+ 三个可选驱动管理
// ---------------------------------------------------------------------------
namespace {

QString sideStateText(SideDriverState state)
{
    switch (state) {
    case SideDriverState::Missing: return QStringLiteral("未构建 / 缺少 .sys");
    case SideDriverState::NotInstalled: return QStringLiteral("已就位 · 未注册");
    case SideDriverState::Stopped: return QStringLiteral("已注册 · 未运行");
    case SideDriverState::Running: return QStringLiteral("运行中");
    }
    return QStringLiteral("未知");
}

} // namespace

StabilityPage::StabilityPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 12, 16, 12);
    outer->setSpacing(8);

    // ---------------- 标题 ----------------
    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("稳定性（旧称实验性）"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("内核压力源已接"), header);
    chip->setObjectName(QStringLiteral("ChipDanger"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);
    outer->addWidget(header);

    // ---------------- 二级菜单栏 ----------------
    auto* menu = new QTabBar(this);
    menu->setObjectName(QStringLiteral("EditorMenu"));
    menu->setDrawBase(false);
    menu->setExpanding(false);
    menu->addTab(QStringLiteral("压力源与驱动"));
    menu->addTab(QStringLiteral("行星齿轮变速箱"));
    outer->addWidget(menu);

    auto* stack = new QStackedWidget(this);
    outer->addWidget(stack, 1);

    auto* stressPage = new QWidget(stack);
    auto* stressOuter = new QVBoxLayout(stressPage);
    stressOuter->setContentsMargins(0, 0, 0, 0);
    stressOuter->setSpacing(0);

    // 页面内容进滚动区：窗口再矮也只会滚动，不会把文字压扁
    auto* stressScroll = new QScrollArea(stressPage);
    stressScroll->setWidgetResizable(true);
    stressScroll->setFrameShape(QFrame::NoFrame);
    stressScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    stressScroll->viewport()->setAutoFillBackground(false);
    auto* stressContent = new QWidget(stressScroll);
    stressContent->setObjectName(QStringLiteral("PageRoot"));
    auto* root = new QVBoxLayout(stressContent);
    root->setContentsMargins(0, 8, 0, 8);
    root->setSpacing(12);
    stressScroll->setWidget(stressContent);
    stressOuter->addWidget(stressScroll);

    // 变速箱页：内容本体直接嵌进二级菜单，不再只是一个按钮
    auto* gearPage = new QWidget(stack);
    auto* gearLayout = new QVBoxLayout(gearPage);
    gearLayout->setContentsMargins(0, 8, 0, 0);
    gearLayout->setSpacing(8);
    gearLayout->addWidget(hintLabel(
        QStringLiteral("行星齿轮变速箱：经 SudoNativeCore.sys 的白名单 MSR 通道读写 IA32_PERF_CTL / "
                       "IA32_HWP_REQUEST，内核身份调高或调低系统时钟。写入前有警告确认，随时可恢复默认。"),
        gearPage));
    auto* gearPanel = new GearboxPanel(gearPage);
    gearLayout->addWidget(gearPanel, 1);

    stack->addWidget(stressPage);
    stack->addWidget(gearPage);
    connect(menu, &QTabBar::currentChanged, this, [stack](int index) {
        if (index >= 0 && index < stack->count())
            stack->setCurrentIndex(index);
    });
    menu->setCurrentIndex(0);

    root->addWidget(hintLabel(
        QStringLiteral("压力源全部跑在 SnStable.sys 的内核上下文里：① 非分页池批量分配/填充/释放，"
                       "用来观察池曲线与分配失败率；② 多个系统线程在 DISPATCH_LEVEL 抢同一把自旋锁，"
                       "统计真实竞争次数。抓包 / 规则阻断分别由 SnCapture.sys、SnFlow.sys 提供。"),
        this));

    // ---------------- 内核压力源 ----------------
    auto* stressCard = new QFrame(this);
    stressCard->setObjectName(QStringLiteral("Card"));
    auto* stressLayout = new QVBoxLayout(stressCard);
    stressLayout->setContentsMargins(16, 14, 16, 14);
    stressLayout->setSpacing(8);

    auto* stressTitle = new QLabel(QStringLiteral("内核压力源 SnStable.sys"), stressCard);
    stressTitle->setObjectName(QStringLiteral("CardTitle"));
    stressLayout->addWidget(stressTitle);

    auto* stressState = new QLabel(stressCard);
    stressState->setObjectName(QStringLiteral("FieldValue"));
    stressLayout->addWidget(stressState);

    auto* stressResult = hintLabel(QStringLiteral("尚未运行。"), stressCard);
    stressLayout->addWidget(stressResult);

    auto* stressParams = new QWidget(stressCard);
    auto* stressParamLayout = new QGridLayout(stressParams);
    stressParamLayout->setContentsMargins(0, 0, 0, 0);
    stressParamLayout->setHorizontalSpacing(8);
    stressParamLayout->setVerticalSpacing(8);

    const auto addSpin = [stressParams, stressParamLayout](int column, const QString& title, QSpinBox* spin) {
        auto* name = new QLabel(title, stressParams);
        name->setObjectName(QStringLiteral("FieldLabel"));
        auto* box = new QWidget(stressParams);
        auto* boxLayout = new QHBoxLayout(box);
        boxLayout->setContentsMargins(0, 0, 0, 0);
        boxLayout->setSpacing(6);
        boxLayout->addWidget(name);
        spin->setMinimumWidth(96);
        spin->setMaximumWidth(140);
        boxLayout->addWidget(spin);
        boxLayout->addStretch(1);
        stressParamLayout->addWidget(box, 0, column);
    };

    auto* duration = new QSpinBox(stressParams);
    duration->setRange(200, 60000);
    duration->setValue(3000);
    duration->setSingleStep(500);
    addSpin(0, QStringLiteral("时长(ms)"), duration);

    auto* chunks = new QSpinBox(stressParams);
    chunks->setRange(1, 4096);
    chunks->setValue(512);
    addSpin(1, QStringLiteral("块数"), chunks);

    auto* chunkSize = new QSpinBox(stressParams);
    chunkSize->setRange(16, 1024 * 1024);
    chunkSize->setValue(4096);
    chunkSize->setSingleStep(1024);
    addSpin(2, QStringLiteral("块大小(B)"), chunkSize);

    auto* buttonRow = new QWidget(stressParams);
    auto* buttonLayout = new QHBoxLayout(buttonRow);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(8);

    auto* poolButton = new QPushButton(QStringLiteral("运行内核池压测"), buttonRow);
    poolButton->setProperty("danger", true);
    poolButton->setCursor(Qt::PointingHandCursor);
    buttonLayout->addWidget(poolButton);

    auto* spinButton = new QPushButton(QStringLiteral("运行自旋锁竞争压测"), buttonRow);
    spinButton->setCursor(Qt::PointingHandCursor);
    buttonLayout->addWidget(spinButton);
    buttonLayout->addStretch(1);
    stressParamLayout->addWidget(buttonRow, 1, 0, 1, 3);
    stressLayout->addWidget(stressParams);

    root->addWidget(stressCard);

    // ---------------- 三个可选驱动 ----------------
    auto* driverTitle = new QLabel(QStringLiteral("驱动管理（真实注册 / 启动 / 卸载）"), this);
    driverTitle->setObjectName(QStringLiteral("CardTitle"));
    root->addWidget(driverTitle);

    auto* driverHost = new QWidget(this);
    auto* driverGrid = new QGridLayout(driverHost);
    driverGrid->setContentsMargins(0, 0, 0, 0);
    driverGrid->setHorizontalSpacing(12);
    driverGrid->setVerticalSpacing(12);

    struct DriverCard {
        SideDriverStatus status;
        QLabel* state = nullptr;
        QLabel* detail = nullptr;
        QPushButton* deploy = nullptr;
        QPushButton* remove = nullptr;
    };
    auto cards = std::make_shared<QVector<DriverCard>>();

    for (const QString& id : sideDriverIds()) {
        DriverCard card;
        card.status = querySideDriver(id);

        auto* frame = new QFrame(driverHost);
        frame->setObjectName(QStringLiteral("CardDanger"));
        auto* cardLayout = new QVBoxLayout(frame);
        cardLayout->setContentsMargins(16, 14, 16, 14);
        cardLayout->setSpacing(7);

        auto* name = new QLabel(card.status.displayName, frame);
        name->setObjectName(QStringLiteral("CardTitle"));
        cardLayout->addWidget(name);

        card.state = new QLabel(frame);
        card.state->setObjectName(QStringLiteral("FieldValue"));
        cardLayout->addWidget(card.state);

        card.detail = hintLabel(card.status.capability, frame);
        // 能力说明必须整段可读：按字体度量给足行数，别被纵向挤压裁掉
        const int lineHeight = card.detail->fontMetrics().lineSpacing();
        card.detail->setMinimumHeight(lineHeight * 7 + 4);
        card.detail->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
        cardLayout->addWidget(card.detail);
        cardLayout->addStretch(1);

        frame->setMinimumWidth(300);
        frame->setMinimumHeight(lineHeight * 7 + 132);

        auto* actions = new QWidget(frame);
        auto* actionLayout = new QHBoxLayout(actions);
        actionLayout->setContentsMargins(0, 0, 0, 0);
        actionLayout->setSpacing(8);

        card.deploy = new QPushButton(QStringLiteral("部署驱动"), actions);
        card.deploy->setProperty("danger", true);
        card.deploy->setCursor(Qt::PointingHandCursor);
        card.remove = new QPushButton(QStringLiteral("卸载驱动"), actions);
        card.remove->setCursor(Qt::PointingHandCursor);
        actionLayout->addWidget(card.deploy);
        actionLayout->addWidget(card.remove);
        actionLayout->addStretch(1);
        cardLayout->addWidget(actions);

        driverGrid->addWidget(frame, 0, driverGrid->columnCount() % 3 == 0 ? cards->size() % 3 : cards->size() % 3);
        cards->push_back(card);
    }
    for (int column = 0; column < 3; ++column)
        driverGrid->setColumnStretch(column, 1);
    root->addWidget(driverHost);

    auto* log = new QPlainTextEdit(stressContent);
    log->setReadOnly(true);
    log->setFixedHeight(132);
    log->setPlaceholderText(QStringLiteral("驱动操作 / 压测 / 抓包日志"));
    root->addWidget(log);

    auto appendLog = [log](const QString& line) {
        log->appendPlainText(QStringLiteral("[%1] %2")
                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")), line));
    };

    auto refreshCards = [this, cards, appendLog]() {
        for (DriverCard& card : *cards) {
            card.status = querySideDriver(card.status.id);
            card.state->setText(QStringLiteral("状态：%1").arg(sideStateText(card.status.state)));
            card.detail->setText(QStringLiteral("%1\n%2").arg(card.status.capability, card.status.detail));
            card.deploy->setEnabled(card.status.fileExists && card.status.state != SideDriverState::Running);
            card.remove->setEnabled(card.status.serviceExists);
        }
    };

    connect(poolButton, &QPushButton::clicked, this,
            [duration, chunks, chunkSize, stressResult, appendLog, refreshCards]() {
                QApplication::setOverrideCursor(Qt::WaitCursor);
                const StablePoolResult result = runStablePoolStress(static_cast<quint32>(duration->value()),
                                                                    static_cast<quint32>(chunks->value()),
                                                                    static_cast<quint32>(chunkSize->value()));
                QApplication::restoreOverrideCursor();
                stressResult->setText(result.message);
                appendLog(result.message);
                AuditLog::instance().record(QStringLiteral("stable-pool-stress"), 0, QString(), result.ok, 0,
                                            result.message);
            });

    connect(spinButton, &QPushButton::clicked, this,
            [duration, stressResult, appendLog]() {
                QApplication::setOverrideCursor(Qt::WaitCursor);
                const StableSpinResult result = runStableSpinStress(8, static_cast<quint32>(duration->value()));
                QApplication::restoreOverrideCursor();
                stressResult->setText(result.message);
                appendLog(result.message);
                AuditLog::instance().record(QStringLiteral("stable-spin-stress"), 0, QString(), result.ok, 0,
                                            result.message);
            });

    for (DriverCard& card : *cards) {
        const QString id = card.status.id;
        connect(card.deploy, &QPushButton::clicked, this, [this, id, appendLog, refreshCards]() {
            if (!DangerDialogs::confirmKernelComponent(this, true))
                return;
            const KernelAction action = enableSideDriver(id);
            AuditLog::instance().record(QStringLiteral("side-driver-enable"), 0, id, action.ok,
                                        action.win32Error, action.message);
            appendLog(action.message);
            refreshCards();
            DangerDialogs::showNativeResult(this, QStringLiteral("部署驱动"), action.ok, action.message,
                                            action.win32Error, action.ntstatus);
        });
        connect(card.remove, &QPushButton::clicked, this, [this, id, appendLog, refreshCards]() {
            if (!DangerDialogs::confirmKernelComponent(this, false))
                return;
            const KernelAction action = disableSideDriver(id);
            AuditLog::instance().record(QStringLiteral("side-driver-disable"), 0, id, action.ok,
                                        action.win32Error, action.message);
            appendLog(action.message);
            refreshCards();
            DangerDialogs::showNativeResult(this, QStringLiteral("卸载驱动"), action.ok, action.message,
                                            action.win32Error, action.ntstatus);
        });
    }

    // 抓包 / 规则阻断的能力按钮
    {
        auto* networkActions = new QWidget(this);
        auto* networkLayout = new QHBoxLayout(networkActions);
        networkLayout->setContentsMargins(0, 0, 0, 0);
        networkLayout->setSpacing(8);

        auto* captureStart = new QPushButton(QStringLiteral("开始流级抓包"), networkActions);
        captureStart->setCursor(Qt::PointingHandCursor);
        auto* captureFetch = new QPushButton(QStringLiteral("取回抓包事件"), networkActions);
        captureFetch->setCursor(Qt::PointingHandCursor);
        auto* captureStop = new QPushButton(QStringLiteral("停止抓包"), networkActions);
        captureStop->setCursor(Qt::PointingHandCursor);
        auto* flowTest = new QPushButton(QStringLiteral("下发测试阻断规则（TCP 853）"), networkActions);
        flowTest->setProperty("danger", true);
        flowTest->setCursor(Qt::PointingHandCursor);
        auto* flowClear = new QPushButton(QStringLiteral("清空阻断规则"), networkActions);
        flowClear->setCursor(Qt::PointingHandCursor);
        auto* flowStats = new QPushButton(QStringLiteral("查询阻断统计"), networkActions);
        flowStats->setCursor(Qt::PointingHandCursor);

        for (QPushButton* button : { captureStart, captureFetch, captureStop, flowTest, flowClear, flowStats })
            networkLayout->addWidget(button);
        networkLayout->addStretch(1);
        root->addWidget(networkActions);

        connect(captureStart, &QPushButton::clicked, this, [appendLog]( ) {
            const CaptureStatus status = startCapture();
            appendLog(status.message);
        });
        connect(captureFetch, &QPushButton::clicked, this, [appendLog]() {
            CaptureStatus status;
            const QVector<CaptureEvent> events = fetchCaptureEvents(&status);
            appendLog(status.message);
            for (const CaptureEvent& event : events) {
                appendLog(QStringLiteral("PID %1 · %2:%3 → %4:%5")
                              .arg(event.processId)
                              .arg(event.localAddress)
                              .arg(event.localPort)
                              .arg(event.remoteAddress)
                              .arg(event.remotePort));
            }
        });
        connect(captureStop, &QPushButton::clicked, this, [appendLog]() {
            appendLog(stopCapture().message);
        });
        connect(flowTest, &QPushButton::clicked, this, [this, appendLog]() {
            if (!DangerDialogs::confirmKernelComponent(this, true))
                return;
            QVector<FlowRule> rules;
            FlowRule rule;
            rule.protocol = 6;
            rule.port = 853;
            rule.block = true;
            rules.push_back(rule);
            const FlowStatus status = setFlowRules(rules, true);
            appendLog(status.message);
            AuditLog::instance().record(QStringLiteral("flow-test-rule"), 0, QString(), status.ok, 0,
                                        status.message);
        });
        connect(flowClear, &QPushButton::clicked, this, [appendLog]() {
            appendLog(clearFlowRules().message);
        });
        connect(flowStats, &QPushButton::clicked, this, [appendLog]() {
            appendLog(queryFlowStatus().message);
        });
    }

    // ---------------- 不支持的内核故障注入（如实说明） ----------------
    auto* notice = hintLabel(
        QStringLiteral("内核态空指针解引用 / 栈溢出注入会直接蓝屏并丢失未保存数据，本版不提供；"
                       "需要验证崩溃与转储流程时，用上面的池压测与自旋竞争压测观察，或在用户态受控子进程里做。"),
        this);
    root->addWidget(notice);

    refreshCards();
    const SideDriverStatus stable = querySideDriver(QStringLiteral("stable"));
    stressState->setText(QStringLiteral("状态：%1 · %2").arg(sideStateText(stable.state), stable.sysPath));
    appendLog(QStringLiteral("稳定性页就绪：驱动目录 %1").arg(stable.sysPath));
}

// ---------------------------------------------------------------------------
// 网络：连接摘要 + 用户态抓包采集 + 请求构建
// ---------------------------------------------------------------------------
NetworkPage::NetworkPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("网络"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("连接 / 抓包 / 请求"), header);
    chip->setObjectName(QStringLiteral("ChipOk"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);

    auto* refreshButton = new QPushButton(QStringLiteral("刷新"), header);
    refreshButton->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(refreshButton);
    root->addWidget(header);

    root->addWidget(hintLabel(
        QStringLiteral("连接列表来自 GetExtendedTcpTable（每 3 秒刷新）；"
                       "“抓包采集”是用户态连接快照差分，只记录新建连接，不做数据包级捕获（需要 WFP 驱动）；"
                       "“请求构建”可直接发出 HTTP 请求用于验证接口。"),
        this));

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("ResourceTabs"));
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(buildConnectionTab(), QStringLiteral("连接列表"));
    m_tabs->addTab(buildCaptureTab(), QStringLiteral("抓包采集"));
    m_tabs->addTab(buildArpTab(), QStringLiteral("ARP 缓存"));
    m_tabs->addTab(buildDnsTab(), QStringLiteral("DNS 缓存"));
    m_tabs->addTab(buildIcmpTab(), QStringLiteral("活主机 ICMP"));
    m_tabs->addTab(buildRequestTab(), QStringLiteral("请求构建"));
    root->addWidget(m_tabs, 1);

    connect(refreshButton, &QPushButton::clicked, this, &NetworkPage::refresh);

    m_timer = new QTimer(this);
    m_timer->setInterval(3000);
    connect(m_timer, &QTimer::timeout, this, &NetworkPage::refresh);

    m_captureTimer = new QTimer(this);
    m_captureTimer->setInterval(2000);
    connect(m_captureTimer, &QTimer::timeout, this, &NetworkPage::captureTick);
}

QWidget* NetworkPage::buildConnectionTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    m_summary = hintLabel(QStringLiteral("尚未刷新。"), host);
    layout->addWidget(m_summary);
    layout->addWidget(hintLabel(QStringLiteral("双击任意一行查看该连接的完整五元组、所属进程与镜像路径。"), host));

    m_table = createTable(host, { QStringLiteral("协议"), QStringLiteral("本地地址"), QStringLiteral("远端地址"),
                                  QStringLiteral("状态"), QStringLiteral("PID"), QStringLiteral("进程") });
    layout->addWidget(m_table, 1);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        showConnectionDetail(row);
    });
    return host;
}

void NetworkPage::showConnectionDetail(int row)
{
    if (row < 0 || !m_table)
        return;
    QStringList lines;
    const QStringList titles = { QStringLiteral("协议"), QStringLiteral("本地地址"), QStringLiteral("远端地址"),
                                 QStringLiteral("状态"), QStringLiteral("PID"), QStringLiteral("进程") };
    for (int column = 0; column < m_table->columnCount() && column < titles.size(); ++column) {
        const QTableWidgetItem* item = m_table->item(row, column);
        lines << QStringLiteral("%1：%2").arg(titles.at(column), item ? item->text() : QStringLiteral("—"));
    }

    const quint32 pid = (m_table->item(row, 4) ? m_table->item(row, 4)->text() : QString()).toUInt();
    if (pid > 0) {
        const QString path = queryProcessName(pid);
        lines << QStringLiteral("镜像：%1").arg(path.isEmpty() ? QStringLiteral("—") : path);
    }
    lines << QStringLiteral("说明：这里是内核返回的连接表项（TCP/UDP 五元组 + 状态 + 所属 PID），"
                            "数据包内容需要 SnCapture.sys 的流级抓包。");

    QMessageBox::information(this, QStringLiteral("连接详情"), lines.join(QLatin1Char('\n')));
}

void NetworkPage::showCaptureDetail(int row)
{
    if (row < 0 || !m_captureTable)
        return;
    QStringList lines;
    const QStringList titles = { QStringLiteral("时间"), QStringLiteral("协议"), QStringLiteral("本地"),
                                 QStringLiteral("远端"), QStringLiteral("状态"), QStringLiteral("PID"),
                                 QStringLiteral("进程") };
    for (int column = 0; column < m_captureTable->columnCount() && column < titles.size(); ++column) {
        const QTableWidgetItem* item = m_captureTable->item(row, column);
        lines << QStringLiteral("%1：%2").arg(titles.at(column), item ? item->text() : QStringLiteral("—"));
    }
    QMessageBox::information(this, QStringLiteral("抓包事件详情"), lines.join(QLatin1Char('\n')));
}

QWidget* NetworkPage::buildArpTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto* refresh = new QPushButton(QStringLiteral("刷新 ARP 缓存"), row);
    refresh->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(refresh);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    m_arpSummary = hintLabel(QStringLiteral("邻居缓存来自 GetIpNetTable2（IPv4 + IPv6）。"), host);
    layout->addWidget(m_arpSummary);

    m_arpTable = createTable(host, { QStringLiteral("地址"), QStringLiteral("物理地址"),
                                     QStringLiteral("状态"), QStringLiteral("接口") });
    layout->addWidget(m_arpTable, 1);

    connect(refresh, &QPushButton::clicked, this, &NetworkPage::refreshArp);
    refreshArp();
    return host;
}

void NetworkPage::refreshArp()
{
    QString error;
    const QVector<ArpEntry> entries = queryArpTable(&error);
    m_arpTable->setRowCount(entries.size());
    for (int row = 0; row < entries.size(); ++row) {
        const ArpEntry& entry = entries.at(row);
        m_arpTable->setItem(row, 0, new QTableWidgetItem(entry.address));
        m_arpTable->setItem(row, 1, new QTableWidgetItem(entry.physical));
        m_arpTable->setItem(row, 2, new QTableWidgetItem(entry.stateText));
        m_arpTable->setItem(row, 3, new QTableWidgetItem(entry.interfaceAlias));
    }
    m_arpSummary->setText(error.isEmpty() ? QStringLiteral("ARP / 邻居缓存共 %1 条").arg(entries.size())
                                          : error);
}

QWidget* NetworkPage::buildDnsTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto* refresh = new QPushButton(QStringLiteral("刷新 DNS 缓存"), row);
    refresh->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(refresh);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    m_dnsSummary = hintLabel(QStringLiteral("读取本机 DNS 客户端缓存（DnsGetCacheDataTable），只列出 A / AAAA / CNAME。"),
                             host);
    layout->addWidget(m_dnsSummary);

    m_dnsTable = createTable(host, { QStringLiteral("名称"), QStringLiteral("类型"),
                                     QStringLiteral("数据"), QStringLiteral("TTL") });
    layout->addWidget(m_dnsTable, 1);

    connect(refresh, &QPushButton::clicked, this, &NetworkPage::refreshDns);
    refreshDns();
    return host;
}

void NetworkPage::refreshDns()
{
    QString error;
    const QVector<DnsCacheEntry> entries = queryDnsCache(&error);
    m_dnsTable->setRowCount(entries.size());
    for (int row = 0; row < entries.size(); ++row) {
        const DnsCacheEntry& entry = entries.at(row);
        m_dnsTable->setItem(row, 0, new QTableWidgetItem(entry.name));
        m_dnsTable->setItem(row, 1, new QTableWidgetItem(entry.typeText));
        m_dnsTable->setItem(row, 2, new QTableWidgetItem(entry.data));
        m_dnsTable->setItem(row, 3, new QTableWidgetItem(QString::number(entry.ttl)));
    }
    m_dnsSummary->setText(error.isEmpty() ? QStringLiteral("DNS 缓存共 %1 条").arg(entries.size()) : error);
}

QWidget* NetworkPage::buildIcmpTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    m_pingHost = new QLineEdit(row);
    m_pingHost->setPlaceholderText(QStringLiteral("目标 IPv4 / IPv6（例如 8.8.8.8）"));
    rowLayout->addWidget(m_pingHost, 1);
    auto* ping = new QPushButton(QStringLiteral("发送 ICMP 回显"), row);
    ping->setProperty("accent", true);
    ping->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(ping);
    layout->addWidget(row);

    m_pingSummary = hintLabel(QStringLiteral("IcmpSendEcho 单次回显：显示往返时间、TTL 与目的地址。地址必须是字面量，"
                                             "不做 DNS 解析（避免额外流量）。"),
                              host);
    layout->addWidget(m_pingSummary);

    m_pingTable = createTable(host, { QStringLiteral("时间"), QStringLiteral("目标"),
                                      QStringLiteral("结果"), QStringLiteral("往返"), QStringLiteral("TTL") });
    layout->addWidget(m_pingTable, 1);

    connect(ping, &QPushButton::clicked, this, &NetworkPage::runPing);
    connect(m_pingHost, &QLineEdit::returnPressed, this, &NetworkPage::runPing);
    return host;
}

void NetworkPage::runPing()
{
    const QString host = m_pingHost->text().trimmed();
    if (host.isEmpty()) {
        m_pingSummary->setText(QStringLiteral("请输入目标地址。"));
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const IcmpEchoResult result = pingHost(host);
    QApplication::restoreOverrideCursor();

    const int row = m_pingTable->rowCount();
    m_pingTable->insertRow(row);
    m_pingTable->setItem(row, 0, new QTableWidgetItem(QDateTime::currentDateTime().toString(
                                                         QStringLiteral("HH:mm:ss"))));
    m_pingTable->setItem(row, 1, new QTableWidgetItem(host));
    m_pingTable->setItem(row, 2, new QTableWidgetItem(result.ok ? QStringLiteral("回显成功")
                                                                : QStringLiteral("失败：%1").arg(result.message)));
    m_pingTable->setItem(row, 3, new QTableWidgetItem(result.ok ? QStringLiteral("%1 ms").arg(result.roundTripMs)
                                                                : QStringLiteral("—")));
    m_pingTable->setItem(row, 4, new QTableWidgetItem(result.ttl ? QString::number(result.ttl)
                                                                 : QStringLiteral("—")));
    m_pingTable->scrollToBottom();

    m_pingSummary->setText(result.ok ? QStringLiteral("%1（%2）：往返 %3 ms · TTL %4")
                                           .arg(host, result.address)
                                           .arg(result.roundTripMs)
                                           .arg(result.ttl)
                                     : QStringLiteral("%1：%2").arg(host, result.message));
    AuditLog::instance().record(QStringLiteral("icmp-echo"), 0, host, result.ok, 0,
                                result.ok ? QStringLiteral("%1 ms").arg(result.roundTripMs) : result.message);
}

QWidget* NetworkPage::buildCaptureTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* row = new QWidget(host);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    m_captureButton = new QPushButton(QStringLiteral("开始采集"), row);
    m_captureButton->setCheckable(true);
    m_captureButton->setCursor(Qt::PointingHandCursor);
    auto* clearButton = new QPushButton(QStringLiteral("清空"), row);
    clearButton->setCursor(Qt::PointingHandCursor);
    rowLayout->addWidget(m_captureButton);
    rowLayout->addWidget(clearButton);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    m_captureSummary = hintLabel(QStringLiteral("未开始采集。每 2 秒取一次连接快照，只记录新出现的连接。"), host);
    layout->addWidget(m_captureSummary);

    m_captureTable = createTable(host, { QStringLiteral("时间"), QStringLiteral("协议"), QStringLiteral("本地"),
                                         QStringLiteral("远端"), QStringLiteral("状态"), QStringLiteral("PID"),
                                         QStringLiteral("进程") });
    layout->addWidget(m_captureTable, 1);
    connect(m_captureTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        showCaptureDetail(row);
    });

    connect(m_captureButton, &QPushButton::toggled, this, [this](bool checked) {
        m_captureButton->setText(checked ? QStringLiteral("停止采集") : QStringLiteral("开始采集"));
        if (checked) {
            m_captureTimer->start();
            captureTick();
        } else {
            m_captureTimer->stop();
        }
    });

    connect(clearButton, &QPushButton::clicked, this, [this]() {
        m_captureTable->setRowCount(0);
        m_seenConnections.clear();
        m_captureSummary->setText(QStringLiteral("已清空，采集基线同时重置。"));
    });
    return host;
}

QWidget* NetworkPage::buildRequestTab()
{
    auto* host = new QWidget(this);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* topRow = new QWidget(host);
    auto* topLayout = new QHBoxLayout(topRow);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(8);

    m_method = new QComboBox(topRow);
    m_method->addItems({ QStringLiteral("GET"), QStringLiteral("POST"), QStringLiteral("PUT"),
                         QStringLiteral("DELETE"), QStringLiteral("HEAD") });
    m_method->setMaximumWidth(110);
    topLayout->addWidget(m_method);

    m_url = new QLineEdit(topRow);
    m_url->setPlaceholderText(QStringLiteral("https://example.com/api"));
    topLayout->addWidget(m_url, 1);

    m_sendButton = new QPushButton(QStringLiteral("发送请求"), topRow);
    m_sendButton->setProperty("accent", true);
    m_sendButton->setCursor(Qt::PointingHandCursor);
    topLayout->addWidget(m_sendButton);
    layout->addWidget(topRow);

    auto* split = new QWidget(host);
    auto* splitLayout = new QHBoxLayout(split);
    splitLayout->setContentsMargins(0, 0, 0, 0);
    splitLayout->setSpacing(10);

    auto* left = new QWidget(split);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);
    leftLayout->addWidget(hintLabel(QStringLiteral("请求头（每行一个 Key: Value）"), left));
    m_headers = new QPlainTextEdit(left);
    m_headers->setPlainText(QStringLiteral("User-Agent: SudoNative/0.3.1\nAccept: */*"));
    leftLayout->addWidget(m_headers, 1);
    leftLayout->addWidget(hintLabel(QStringLiteral("请求体（GET/HEAD 忽略）"), left));
    m_body = new QPlainTextEdit(left);
    m_body->setMaximumHeight(110);
    leftLayout->addWidget(m_body);
    splitLayout->addWidget(left, 1);

    auto* right = new QWidget(split);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(6);
    rightLayout->addWidget(hintLabel(QStringLiteral("响应"), right));
    m_response = new QPlainTextEdit(right);
    m_response->setReadOnly(true);
    rightLayout->addWidget(m_response, 1);
    splitLayout->addWidget(right, 1);

    layout->addWidget(split, 1);

    m_manager = new QNetworkAccessManager(this);
    connect(m_manager, &QNetworkAccessManager::finished, this, &NetworkPage::finishRequest);
    connect(m_sendButton, &QPushButton::clicked, this, &NetworkPage::sendRequest);
    return host;
}

void NetworkPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refresh();
    m_timer->start();
}

void NetworkPage::hideEvent(QHideEvent* event)
{
    m_timer->stop();
    QWidget::hideEvent(event);
}

void NetworkPage::refresh()
{
    QString error;
    const QVector<TcpConnectionEntry> connections = queryTcpConnections(&error);

    m_table->setRowCount(connections.size());
    for (int row = 0; row < connections.size(); ++row) {
        const TcpConnectionEntry& entry = connections.at(row);
        m_table->setItem(row, 0, new QTableWidgetItem(entry.protocol));
        m_table->setItem(row, 1, new QTableWidgetItem(QStringLiteral("%1:%2").arg(entry.localAddress).arg(entry.localPort)));
        m_table->setItem(row, 2, new QTableWidgetItem(QStringLiteral("%1:%2").arg(entry.remoteAddress).arg(entry.remotePort)));
        m_table->setItem(row, 3, new QTableWidgetItem(entry.state));
        m_table->setItem(row, 4, new QTableWidgetItem(QString::number(entry.pid)));
        m_table->setItem(row, 5, new QTableWidgetItem(entry.processName.isEmpty() ? QStringLiteral("—")
                                                                                 : entry.processName));
    }

    applyColumnWidths(m_table, { 80, 200, 200, 96, 72, 220 }, 5);

    if (!error.isEmpty() && connections.isEmpty())
        m_summary->setText(error);
    else
        m_summary->setText(QStringLiteral("共 %1 条 TCP 连接").arg(connections.size()));
}

void NetworkPage::captureTick()
{
    QString error;
    const QVector<TcpConnectionEntry> connections = queryTcpConnections(&error);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));

    int added = 0;
    for (const TcpConnectionEntry& entry : connections) {
        const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6")
                                .arg(entry.pid)
                                .arg(entry.protocol)
                                .arg(entry.localAddress)
                                .arg(entry.localPort)
                                .arg(entry.remoteAddress)
                                .arg(entry.remotePort);
        if (m_seenConnections.contains(key))
            continue;
        m_seenConnections.insert(key);

        const int row = m_captureTable->rowCount();
        m_captureTable->insertRow(row);
        m_captureTable->setItem(row, 0, new QTableWidgetItem(stamp));
        m_captureTable->setItem(row, 1, new QTableWidgetItem(entry.protocol));
        m_captureTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("%1:%2")
                                                                 .arg(entry.localAddress)
                                                                 .arg(entry.localPort)));
        m_captureTable->setItem(row, 3, new QTableWidgetItem(QStringLiteral("%1:%2")
                                                                 .arg(entry.remoteAddress)
                                                                 .arg(entry.remotePort)));
        m_captureTable->setItem(row, 4, new QTableWidgetItem(entry.state));
        m_captureTable->setItem(row, 5, new QTableWidgetItem(QString::number(entry.pid)));
        m_captureTable->setItem(row, 6, new QTableWidgetItem(entry.processName));
        ++added;

        // 表格上限 500 行，超出丢最旧
        while (m_captureTable->rowCount() > 500)
            m_captureTable->removeRow(0);
    }
    applyColumnWidths(m_captureTable, { 90, 70, 190, 190, 100, 72, 200 }, 6);

    if (!error.isEmpty() && connections.isEmpty())
        m_captureSummary->setText(error);
    else
        m_captureSummary->setText(QStringLiteral("本次新增 %1 条 · 已记录 %2 条 · 当前连接 %3 条")
                                      .arg(added)
                                      .arg(m_captureTable->rowCount())
                                      .arg(connections.size()));
}

void NetworkPage::sendRequest()
{
    const QString urlText = m_url->text().trimmed();
    if (urlText.isEmpty()) {
        m_response->setPlainText(QStringLiteral("请先填写 URL。"));
        return;
    }

    QUrl url(urlText);
    if (!url.isValid() || url.scheme().isEmpty())
        url = QUrl(QStringLiteral("https://") + urlText);
    if (!url.isValid()) {
        m_response->setPlainText(QStringLiteral("URL 无效：%1").arg(urlText));
        return;
    }

    QNetworkRequest request(url);
    const QString headerText = m_headers->toPlainText();
    for (const QString& line : headerText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0)
            continue;
        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1).trimmed();
        if (!key.isEmpty())
            request.setRawHeader(key.toUtf8(), value.toUtf8());
    }

    const QByteArray method = m_method->currentText().toUtf8();
    const QByteArray body = (method == "GET" || method == "HEAD") ? QByteArray() : m_body->toPlainText().toUtf8();

    m_response->setPlainText(QStringLiteral("正在发送 %1 %2 …").arg(m_method->currentText(), url.toString()));
    m_sendButton->setEnabled(false);

    if (body.isEmpty())
        m_manager->sendCustomRequest(request, method);
    else
        m_manager->sendCustomRequest(request, method, body);

    AuditLog::instance().record(QStringLiteral("http-request"), 0, url.toString(), true, 0,
                                QStringLiteral("%1 %2").arg(m_method->currentText(), url.toString()));
}

void NetworkPage::finishRequest(QNetworkReply* reply)
{
    m_sendButton->setEnabled(true);
    if (!reply)
        return;

    QStringList lines;
    const QVariant status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    if (status.isValid())
        lines << QStringLiteral("%1 %2").arg(status.toInt()).arg(reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString());
    else
        lines << QStringLiteral("请求失败：%1").arg(reply->errorString());

    lines << QString();
    for (const QPair<QByteArray, QByteArray>& header : reply->rawHeaderPairs())
        lines << QStringLiteral("%1: %2").arg(QString::fromUtf8(header.first), QString::fromUtf8(header.second));

    lines << QString();
    const QByteArray body = reply->readAll();
    const QByteArray head = body.left(64 * 1024);
    lines << QString::fromUtf8(head);
    if (body.size() > head.size())
        lines << QStringLiteral("…（还有 %1 字节未显示）").arg(body.size() - head.size());

    m_response->setPlainText(lines.join(QLatin1Char('\n')));
    reply->deleteLater();
}

// ---------------------------------------------------------------------------
// 内存Hook与驱动
// ---------------------------------------------------------------------------
HookDriverPage::HookDriverPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("内存 Hook 与驱动"), header);
    title->setObjectName(QStringLiteral("CardTitle"));
    headerLayout->addWidget(title);

    auto* chip = new QLabel(QStringLiteral("注入 / Hook / 超频已接线"), header);
    chip->setObjectName(QStringLiteral("ChipDanger"));
    headerLayout->addWidget(chip);
    headerLayout->addStretch(1);

    auto* refreshButton = new QPushButton(QStringLiteral("重新枚举驱动"), header);
    refreshButton->setCursor(Qt::PointingHandCursor);
    headerLayout->addWidget(refreshButton);
    root->addWidget(header);

    root->addWidget(hintLabel(
        QStringLiteral("DLL 注入走 VirtualAllocEx + WriteProcessMemory + CreateRemoteThread(LoadLibraryW)；"
                       "内存 Hook 走 VirtualProtectEx 打 14 字节 FF 25 00 00 00 00 跳转补丁，并保留原字节用于回滚；"
                       "超频写入走 SudoNativeCore.sys 的 MSR 白名单。全部需要管理员权限，"
                       "目标位数必须与宿主一致（x64 程序只能注入/Hook x64 进程）。"),
        this));

    // ---------------- 内核组件（可选且默认不加载） ----------------
    auto* kernelCard = new QFrame(this);
    kernelCard->setObjectName(QStringLiteral("CardDanger"));
    auto* kernelLayout = new QVBoxLayout(kernelCard);
    kernelLayout->setContentsMargins(14, 12, 14, 12);
    kernelLayout->setSpacing(7);

    auto* kernelTitle = new QLabel(QStringLiteral("内核组件 SudoNativeCore.sys（可选 · 默认不加载）"), kernelCard);
    kernelTitle->setObjectName(QStringLiteral("CardTitle"));
    kernelLayout->addWidget(kernelTitle);

    m_kernelState = new QLabel(kernelCard);
    m_kernelState->setObjectName(QStringLiteral("FieldValue"));
    kernelLayout->addWidget(m_kernelState);

    m_kernelDetail = hintLabel(QStringLiteral("尚未查询。"), kernelCard);
    kernelLayout->addWidget(m_kernelDetail);

    auto* kernelActions = new QWidget(kernelCard);
    auto* kernelActionLayout = new QHBoxLayout(kernelActions);
    kernelActionLayout->setContentsMargins(0, 0, 0, 0);
    kernelActionLayout->setSpacing(8);

    m_kernelEnableButton = new QPushButton(QStringLiteral("部署并启动内核组件"), kernelActions);
    m_kernelEnableButton->setProperty("danger", true);
    m_kernelEnableButton->setCursor(Qt::PointingHandCursor);
    m_kernelEnableButton->setEnabled(false);

    m_kernelStopButton = new QPushButton(QStringLiteral("停止并删除服务"), kernelActions);
    m_kernelStopButton->setCursor(Qt::PointingHandCursor);
    m_kernelStopButton->setEnabled(false);

    auto* kernelRefresh = new QPushButton(QStringLiteral("刷新状态"), kernelActions);
    kernelRefresh->setCursor(Qt::PointingHandCursor);

    kernelActionLayout->addWidget(m_kernelEnableButton);
    kernelActionLayout->addWidget(m_kernelStopButton);
    kernelActionLayout->addWidget(kernelRefresh);
    kernelActionLayout->addStretch(1);
    kernelLayout->addWidget(kernelActions);

    kernelLayout->addWidget(hintLabel(
        QStringLiteral("接口白名单：IOCTL_SN_TERMINATE_PROCESS 只接受 PID，驱动侧再次校验 PID 0/4、受保护进程与"
                       "系统关键镜像名；不提供任意内核内存读写、隐藏进程、绕过 PatchGuard/DSE。"
                       "未签名的驱动需要开启测试签名，HVCI / Secure Boot 开启时会拒绝加载。"),
        kernelCard));

    root->addWidget(kernelCard);

    connect(m_kernelEnableButton, &QPushButton::clicked, this, &HookDriverPage::handleKernelEnable);
    connect(m_kernelStopButton, &QPushButton::clicked, this, &HookDriverPage::handleKernelDisable);
    connect(kernelRefresh, &QPushButton::clicked, this, &HookDriverPage::refreshKernelStatus);

    // ---------------- 目标进程 ----------------
    auto* targetRow = new QWidget(this);
    auto* targetLayout = new QHBoxLayout(targetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    targetLayout->setSpacing(8);
    targetLayout->addWidget(new QLabel(QStringLiteral("目标 PID"), targetRow));
    m_targetPid = new QSpinBox(targetRow);
    m_targetPid->setRange(1, 2000000000);
    m_targetPid->setValue(static_cast<int>(GetCurrentProcessId()));
    targetLayout->addWidget(m_targetPid);
    targetLayout->addWidget(hintLabel(
        QStringLiteral("注入与 Hook 都作用在这个 PID 上；默认是本程序自身，建议先改成一个测试用的记事本 / 计算器进程。"),
        targetRow));
    targetLayout->addStretch(1);
    root->addWidget(targetRow);

    // ---------------- 三个真按钮 ----------------
    auto* actions = new QWidget(this);
    auto* actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(8);

    auto* injectButton = new QPushButton(QStringLiteral("注入 DLL"), actions);
    injectButton->setProperty("danger", true);
    injectButton->setCursor(Qt::PointingHandCursor);
    auto* hookButton = new QPushButton(QStringLiteral("内存 Hook"), actions);
    hookButton->setProperty("danger", true);
    hookButton->setCursor(Qt::PointingHandCursor);
    m_hookRollbackButton = new QPushButton(QStringLiteral("回滚上一个补丁"), actions);
    m_hookRollbackButton->setCursor(Qt::PointingHandCursor);
    m_hookRollbackButton->setEnabled(false);

    actionsLayout->addWidget(injectButton);
    actionsLayout->addWidget(hookButton);
    actionsLayout->addWidget(m_hookRollbackButton);
    actionsLayout->addStretch(1);
    root->addWidget(actions);

    connect(injectButton, &QPushButton::clicked, this, &HookDriverPage::injectDllInto);
    connect(hookButton, &QPushButton::clicked, this, &HookDriverPage::installInlineHook);
    connect(m_hookRollbackButton, &QPushButton::clicked, this, &HookDriverPage::rollbackHook);

    m_summary = hintLabel(QStringLiteral("尚未枚举。"), this);
    root->addWidget(m_summary);

    m_table = createTable(this, { QStringLiteral("模块名"), QStringLiteral("路径"), QStringLiteral("基址") });
    root->addWidget(m_table, 1);

    connect(refreshButton, &QPushButton::clicked, this, &HookDriverPage::refresh);
    refresh();
    refreshKernelStatus();
}

void HookDriverPage::refresh()
{
    fillDriverTable(m_table, m_summary);
}

void HookDriverPage::setKernelAllowed(bool allowed)
{
    m_kernelAllowed = allowed;
    refreshKernelStatus();
}

void HookDriverPage::refreshKernelStatus()
{
    const KernelStatus status = queryKernelStatus();

    QString stateText;
    switch (status.state) {
    case KernelComponentState::Running: stateText = QStringLiteral("运行中"); break;
    case KernelComponentState::Installed: stateText = QStringLiteral("已注册，未运行"); break;
    case KernelComponentState::Unavailable: stateText = QStringLiteral("不可用（未部署）"); break;
    default: stateText = QStringLiteral("未知"); break;
    }
    m_kernelState->setText(QStringLiteral("状态：%1").arg(stateText));

    QStringList details;
    details << QStringLiteral("驱动文件：%1（%2）")
                   .arg(status.sysPath, status.fileExists ? QStringLiteral("存在") : QStringLiteral("缺失"));
    details << QStringLiteral("服务注册：%1 · 服务运行：%2 · 设备可打开：%3")
                   .arg(status.serviceExists ? QStringLiteral("是") : QStringLiteral("否"),
                        status.serviceRunning ? QStringLiteral("是") : QStringLiteral("否"),
                        status.deviceOpen ? QStringLiteral("是") : QStringLiteral("否"));
    details << QStringLiteral("测试签名：%1 · Secure Boot：%2 · HVCI：%3")
                   .arg(status.testSigning ? QStringLiteral("开启") : QStringLiteral("关闭"),
                        status.secureBoot ? QStringLiteral("开启") : QStringLiteral("关闭"),
                        status.hvci ? QStringLiteral("开启") : QStringLiteral("关闭"));
    if (!status.detail.isEmpty())
        details << status.detail;
    m_kernelDetail->setText(details.join(QLatin1Char('\n')));

    m_kernelEnableButton->setEnabled(m_kernelAllowed && status.fileExists && !status.serviceRunning);
    m_kernelStopButton->setEnabled(m_kernelAllowed && status.serviceExists);
    m_kernelEnableButton->setToolTip(
        m_kernelAllowed
            ? (status.fileExists ? QStringLiteral("注册并启动 SudoNativeCore 服务")
                                 : QStringLiteral("缺少 SudoNativeCore.sys：请用 WDK 构建后放入程序目录或 kernel 子目录"))
            : QStringLiteral("需要：管理员 + 完全模式 + 允许内核组件"));

    if (!m_kernelAllowed)
        m_kernelDetail->setText(m_kernelDetail->text()
                                + QStringLiteral("\n\n当前策略未开放内核组件：请在设置中开启“完全模式”并勾选"
                                                 "“允许内核组件”，且以管理员身份运行。"));
}

void HookDriverPage::handleKernelEnable()
{
    if (!m_kernelAllowed) {
        QMessageBox::information(this, QStringLiteral("内核组件"),
                                 QStringLiteral("当前策略未开放内核组件。"));
        return;
    }
    const KernelStatus status = queryKernelStatus();
    if (!status.fileExists) {
        QMessageBox::warning(this, QStringLiteral("内核组件"),
                             QStringLiteral("找不到驱动文件：\n%1\n\n本机未安装 WDK 时无法编译，"
                                            "请用 WDK 构建后放到程序目录或 kernel 子目录。")
                                 .arg(status.sysPath));
        return;
    }
    if (!DangerDialogs::confirmKernelComponent(this, true))
        return;

    const KernelAction action = enableKernelComponent();
    AuditLog::instance().record(QStringLiteral("kernel-enable"), 0, status.sysPath, action.ok,
                                action.win32Error, action.message);
    refreshKernelStatus();
    DangerDialogs::showNativeResult(this, QStringLiteral("部署内核组件"), action.ok, action.message,
                                    action.win32Error, action.ntstatus);
}

void HookDriverPage::handleKernelDisable()
{
    if (!m_kernelAllowed) {
        QMessageBox::information(this, QStringLiteral("内核组件"),
                                 QStringLiteral("当前策略未开放内核组件。"));
        return;
    }
    if (!DangerDialogs::confirmKernelComponent(this, false))
        return;

    const KernelAction action = disableKernelComponent();
    AuditLog::instance().record(QStringLiteral("kernel-disable"), 0, QString(), action.ok, action.win32Error,
                                action.message);
    refreshKernelStatus();
    DangerDialogs::showNativeResult(this, QStringLiteral("停止内核组件"), action.ok, action.message,
                                    action.win32Error, action.ntstatus);
}


quint32 HookDriverPage::targetPid() const
{
    return m_targetPid ? static_cast<quint32>(m_targetPid->value()) : 0;
}

void HookDriverPage::injectDllInto()
{
    const quint32 pid = targetPid();
    if (pid == 0) {
        QMessageBox::information(this, QStringLiteral("注入 DLL"), QStringLiteral("先填写目标 PID。"));
        return;
    }

    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择要注入的 DLL"), QString(),
                                                      QStringLiteral("DLL 文件 (*.dll)"));
    if (path.isEmpty())
        return;

    const QString arch = remoteProcessArchitecture(pid);
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("确认注入 DLL"));
    box.setIcon(QMessageBox::Warning);
    box.setText(QStringLiteral("目标 PID %1（%2）").arg(pid).arg(arch));
    box.setInformativeText(QStringLiteral("注入后目标进程会加载：\n%1\n\n"
                                          "注入是真实的远程线程调用，目标崩溃会导致数据丢失；"
                                          "请确认目标进程可以承受。").arg(path));
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
    box.button(QMessageBox::Yes)->setText(QStringLiteral("注入"));
    box.button(QMessageBox::Cancel)->setText(QStringLiteral("取消"));
    if (box.exec() != QMessageBox::Yes)
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const InjectResult result = injectDll(pid, path);
    QApplication::restoreOverrideCursor();

    AuditLog::instance().record(QStringLiteral("inject-dll"), pid, path, result.ok, 0, result.message);
    m_summary->setText(result.message);
    DangerDialogs::showNativeResult(this, QStringLiteral("注入 DLL"), result.ok, result.message, 0, 0);
}

void HookDriverPage::installInlineHook()
{
    const quint32 pid = targetPid();
    if (pid == 0) {
        QMessageBox::information(this, QStringLiteral("内存 Hook"), QStringLiteral("先填写目标 PID。"));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("安装在内存 Hook（远程补丁）"));
    dialog.setMinimumWidth(520);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);

    auto* form = new QFormLayout();
    auto* module = new QLineEdit(QStringLiteral("user32.dll"), &dialog);
    auto* symbol = new QLineEdit(QStringLiteral("MessageBeep"), &dialog);
    auto* bytes = new QLineEdit(QStringLiteral("90 90 C3"), &dialog);
    auto* resolved = new QLabel(QStringLiteral("尚未解析。"), &dialog);
    resolved->setObjectName(QStringLiteral("FieldValue"));
    resolved->setWordWrap(true);
    form->addRow(QStringLiteral("模块"), module);
    form->addRow(QStringLiteral("导出名"), symbol);
    form->addRow(QStringLiteral("补丁字节"), bytes);
    form->addRow(QStringLiteral("解析结果"), resolved);
    layout->addLayout(form);

    layout->addWidget(hintLabel(
        QStringLiteral("补丁会写到导出函数的第一条指令处，原字节会保存用于“回滚上一个补丁”。"
                       "多字节补丁如果切断了原指令，可能让目标进程立刻崩溃——测试请用 90 90 C3 这类安全字节。"),
        &dialog));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("写入补丁"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);

    quint64 address = 0;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, pid, module, symbol, bytes, resolved, &address]() {
        QString error;
        const QByteArray patch = parseHexBytes(bytes->text(), &error);
        if (patch.isEmpty()) {
            resolved->setText(QStringLiteral("补丁字节无效：%1").arg(error));
            return;
        }
        address = resolveRemoteExport(pid, module->text().trimmed(), symbol->text().trimmed(), &error);
        if (address == 0) {
            resolved->setText(QStringLiteral("解析失败：%1").arg(error));
            return;
        }
        resolved->setText(QStringLiteral("0x%1（%2 字节补丁）").arg(address, 0, 16).arg(patch.size()));
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted || address == 0)
        return;

    QString error;
    const QByteArray patch = parseHexBytes(bytes->text(), &error);
    if (patch.isEmpty())
        return;

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("确认写入内存补丁"));
    box.setIcon(QMessageBox::Warning);
    box.setText(QStringLiteral("将在 PID %1 的 0x%2 写入 %3 字节").arg(pid).arg(address, 0, 16).arg(patch.size()));
    box.setInformativeText(QStringLiteral("目标：%1!%2\n写入后如果目标行为异常，点“回滚上一个补丁”恢复原字节。")
                               .arg(module->text(), symbol->text()));
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
    box.button(QMessageBox::Yes)->setText(QStringLiteral("写入"));
    box.button(QMessageBox::Cancel)->setText(QStringLiteral("取消"));
    if (box.exec() != QMessageBox::Yes)
        return;

    const PatchOutcome outcome = writeRemoteCode(pid, address, patch);
    AuditLog::instance().record(QStringLiteral("remote-patch"), pid, QString(), outcome.ok, 0, outcome.message);
    m_summary->setText(outcome.message);

    if (outcome.ok) {
        m_patchPid = pid;
        m_patchAddress = address;
        m_patchOriginal = outcome.originalBytes;
        m_hookRollbackButton->setEnabled(true);
        DangerDialogs::showNativeResult(this, QStringLiteral("写入内存补丁"), true, outcome.message, 0, 0);
    } else {
        DangerDialogs::showNativeResult(this, QStringLiteral("写入内存补丁"), false, outcome.message, 0, 0);
    }
}

void HookDriverPage::rollbackHook()
{
    if (m_patchAddress == 0 || m_patchOriginal.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("回滚补丁"), QStringLiteral("没有可回滚的补丁。"));
        return;
    }

    QString error;
    const bool ok = restoreRemoteCode(m_patchPid, m_patchAddress, m_patchOriginal, &error);
    AuditLog::instance().record(QStringLiteral("remote-patch-rollback"), m_patchPid, QString(), ok, 0, error);
    m_summary->setText(ok ? QStringLiteral("已把 0x%1 的原字节写回。").arg(m_patchAddress, 0, 16)
                          : QStringLiteral("回滚失败：%1").arg(error));
    if (ok) {
        m_patchAddress = 0;
        m_patchOriginal.clear();
        m_hookRollbackButton->setEnabled(false);
    }
}
} // namespace Sn


