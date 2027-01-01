#include "UI/NmfPage.h"

#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <QSysInfo>

#include "Core/AuditLog.h"
#include "Core/Privilege.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* nmfHint(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

QString defaultExportPath()
{
    const QString dir = defaultNmfDirectory();
    QDir().mkpath(dir);
    return dir + QStringLiteral("/nmf-report-")
           + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
           + QStringLiteral(".html");
}

} // namespace

NmfPage::NmfPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

NmfPage::~NmfPage()
{
    m_cancel.store(true);
    if (m_worker.joinable())
        m_worker.join();
}

void NmfPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);
    auto* title = new QLabel(QStringLiteral("故障闭环（Not my fault）"), header);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    title->setFont(titleFont);
    headerLayout->addWidget(title);

    m_runSelectedButton = new QPushButton(QStringLiteral("运行选中故障"), header);
    m_runAllButton = new QPushButton(QStringLiteral("运行全部"), header);
    m_cancelButton = new QPushButton(QStringLiteral("取消"), header);
    m_cancelButton->setEnabled(false);
    m_exportButton = new QPushButton(QStringLiteral("导出报告…"), header);
    m_exportButton->setEnabled(false);
    for (QPushButton* button : { m_runSelectedButton, m_runAllButton, m_cancelButton, m_exportButton }) {
        button->setCursor(Qt::PointingHandCursor);
        headerLayout->addWidget(button);
    }
    headerLayout->addStretch(1);
    root->addWidget(header);

    root->addWidget(nmfHint(QStringLiteral(
                                "这些故障是故意注入的，不代表 SudoNative 自身崩溃：每种故障都在独立子进程 "
                                "(SnFaultChild.exe) 与独立任务目录里执行，宿主只观测 CPU / 内存 / 句柄 / 线程并"
                                "记录退出码、异常码、模块偏移与转储。宿主的 UI 不会跟着崩。"),
                            this));

    auto* splitter = new QSplitter(Qt::Vertical, this);

    auto* faultBox = new QWidget(splitter);
    auto* faultLayout = new QVBoxLayout(faultBox);
    faultLayout->setContentsMargins(0, 0, 0, 0);
    faultLayout->setSpacing(6);
    faultLayout->addWidget(new QLabel(QStringLiteral("故障类型（勾选后点「运行选中故障」）"), faultBox));
    m_faultTable = new QTableWidget(faultBox);
    m_faultTable->setColumnCount(3);
    m_faultTable->setHorizontalHeaderLabels(
        { QStringLiteral("故障类型"), QStringLiteral("预期现象"), QStringLiteral("最近结果") });
    m_faultTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_faultTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_faultTable->setAlternatingRowColors(true);
    m_faultTable->setShowGrid(false);
    m_faultTable->verticalHeader()->setVisible(false);
    m_faultTable->horizontalHeader()->setHighlightSections(false);
    m_faultTable->horizontalHeader()->setStretchLastSection(true);
    m_faultTable->setColumnWidth(0, 210);
    m_faultTable->setColumnWidth(1, 430);
    const QVector<FaultKind> kinds = allFaultKinds();
    m_faultTable->setRowCount(kinds.size());
    for (int row = 0; row < kinds.size(); ++row) {
        auto* kindItem = new QTableWidgetItem(faultKindText(kinds.at(row)));
        kindItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        kindItem->setCheckState(row < 2 ? Qt::Checked : Qt::Unchecked);
        kindItem->setData(Qt::UserRole, int(kinds.at(row)));
        auto* expectation = new QTableWidgetItem(faultKindExpectation(kinds.at(row)));
        expectation->setToolTip(expectation->text());
        m_faultTable->setItem(row, 0, kindItem);
        m_faultTable->setItem(row, 1, expectation);
        m_faultTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("未运行")));
    }
    faultLayout->addWidget(m_faultTable, 1);
    splitter->addWidget(faultBox);

    auto* resultBox = new QWidget(splitter);
    auto* resultLayout = new QVBoxLayout(resultBox);
    resultLayout->setContentsMargins(0, 0, 0, 0);
    resultLayout->setSpacing(6);
    resultLayout->addWidget(new QLabel(QStringLiteral("观测结果（退出码 · 异常码 · 模块偏移 · 峰值资源）"),
                                       resultBox));
    m_resultTable = new QTableWidget(resultBox);
    m_resultTable->setColumnCount(8);
    m_resultTable->setHorizontalHeaderLabels({ QStringLiteral("故障"), QStringLiteral("结论"),
                                               QStringLiteral("退出码"), QStringLiteral("异常码"),
                                               QStringLiteral("模块 + 偏移"), QStringLiteral("峰值内存"),
                                               QStringLiteral("句柄 / 线程"), QStringLiteral("转储") });
    m_resultTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_resultTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_resultTable->setAlternatingRowColors(true);
    m_resultTable->setShowGrid(false);
    m_resultTable->setWordWrap(false);
    m_resultTable->verticalHeader()->setVisible(false);
    m_resultTable->verticalHeader()->setDefaultSectionSize(24);
    m_resultTable->horizontalHeader()->setHighlightSections(false);
    m_resultTable->horizontalHeader()->setStretchLastSection(false);
    for (int column = 0; column < m_resultTable->columnCount(); ++column)
        m_resultTable->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Interactive);
    // 结论与「模块 + 偏移」是长文本，吃掉剩余宽度，避免「按预期崩溃：访问冲突…」被省略成一句半
    m_resultTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_resultTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    m_resultTable->setColumnWidth(0, 170);
    m_resultTable->setColumnWidth(2, 100);
    m_resultTable->setColumnWidth(3, 120);
    m_resultTable->setColumnWidth(5, 100);
    m_resultTable->setColumnWidth(6, 110);
    m_resultTable->setColumnWidth(7, 140);
    resultLayout->addWidget(m_resultTable, 1);
    splitter->addWidget(resultBox);
    // 故障表固定按“全部故障 + 表头”留足高度，避免最后一行被切开
    const int faultRowHeight = m_faultTable->verticalHeader()->defaultSectionSize();
    faultBox->setMinimumHeight(m_faultTable->rowCount() * faultRowHeight + 96);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setSizes({ faultBox->minimumHeight() + 40, 320 });
    root->addWidget(splitter, 1);

    m_status = nmfHint(QStringLiteral("未运行。故障子进程：%1").arg(faultChildExecutablePath()), this);
    root->addWidget(m_status);

    connect(m_runSelectedButton, &QPushButton::clicked, this, &NmfPage::runSelected);
    connect(m_runAllButton, &QPushButton::clicked, this, &NmfPage::runAll);
    connect(m_cancelButton, &QPushButton::clicked, this, &NmfPage::cancel);
    connect(m_exportButton, &QPushButton::clicked, this, &NmfPage::exportReport);

    if (!faultChildAvailable()) {
        m_status->setText(QStringLiteral("故障子进程缺失：%1（先构建目标 SnFaultChild）")
                              .arg(faultChildExecutablePath()));
        m_runSelectedButton->setEnabled(false);
        m_runAllButton->setEnabled(false);
    }
}

QVector<FaultKind> NmfPage::selectedKinds() const
{
    QVector<FaultKind> kinds;
    for (int row = 0; row < m_faultTable->rowCount(); ++row) {
        QTableWidgetItem* item = m_faultTable->item(row, 0);
        if (item == nullptr || item->checkState() != Qt::Checked)
            continue;
        kinds.push_back(FaultKind(item->data(Qt::UserRole).toInt()));
    }
    return kinds;
}

void NmfPage::runSelected()
{
    const QVector<FaultKind> kinds = selectedKinds();
    if (kinds.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("故障闭环"),
                                 QStringLiteral("先在列表里勾选至少一种故障。"));
        return;
    }
    if (m_running)
        return;

    if (m_worker.joinable())
        m_worker.join();

    m_cancel.store(false);
    setRunning(true);
    m_report = NmfReport();
    m_report.workRoot = defaultNmfDirectory();
    m_report.generatedAtIso = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_report.machine = QSysInfo::machineHostName();
    m_report.elevated = queryPrivilegeStatus().isElevated;
    m_resultTable->setRowCount(0);

    m_worker = std::thread([this, kinds]() {
        for (FaultKind kind : kinds) {
            if (m_cancel.load())
                break;
            NmfOptions options;
            options.kind = kind;
            options.timeoutMs = (kind == FaultKind::DeadlockWait) ? 4000 : 8000;
            options.captureDump = true;
            const NmfRunResult result = runFaultIsolated(options, &m_cancel);

            QMetaObject::invokeMethod(
                this,
                [this, result]() {
                    m_report.runs.push_back(result);
                    appendResult(result);
                },
                Qt::QueuedConnection);
        }

        QMetaObject::invokeMethod(
            this,
            [this]() {
                m_report.ok = !m_report.runs.isEmpty();
                setRunning(false);
                m_exportButton->setEnabled(m_report.ok);
                m_status->setText(QStringLiteral("已完成 %1 种故障：崩溃 %2 · 泄漏/正常退出 %3 · 超时 %4。"
                                                 "隔离目录：%5")
                                      .arg(m_report.runs.size())
                                      .arg(m_report.crashedCount())
                                      .arg(m_report.leakedCount())
                                      .arg(m_report.timeoutCount())
                                      .arg(m_report.workRoot));
                emit userMessage(QStringLiteral("故障闭环完成：%1 种").arg(m_report.runs.size()));
            },
            Qt::QueuedConnection);
    });
}

void NmfPage::runAll()
{
    for (int row = 0; row < m_faultTable->rowCount(); ++row) {
        if (QTableWidgetItem* item = m_faultTable->item(row, 0))
            item->setCheckState(Qt::Checked);
    }
    runSelected();
}

void NmfPage::cancel()
{
    m_cancel.store(true);
    m_cancelButton->setEnabled(false);
    m_status->setText(QStringLiteral("正在取消：当前子进程会被终止，已完成的结保留在报告里。"));
}

void NmfPage::exportReport()
{
    if (m_report.runs.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("导出报告"), QStringLiteral("先跑至少一种故障。"));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出 Not my fault 报告"), defaultExportPath(),
        QStringLiteral("HTML (*.html);;JSON (*.json);;文本 (*.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    if (!saveNmfReport(m_report, path, false, &error)) {
        QMessageBox::warning(this, QStringLiteral("导出报告"), error);
        return;
    }
    AuditLog::instance().record(QStringLiteral("nmf-export"), 0, path, true, 0,
                                QStringLiteral("runs=%1").arg(m_report.runs.size()));
    m_status->setText(QStringLiteral("报告已导出：%1").arg(path));
    emit userMessage(QStringLiteral("Not my fault 报告已导出：%1").arg(path));
}

void NmfPage::appendResult(const NmfRunResult& run)
{
    const int row = m_resultTable->rowCount();
    m_resultTable->insertRow(row);

    auto* kindItem = new QTableWidgetItem(faultKindText(run.kind));
    // 「模块 + 偏移」已经单独成列，结论里再去掉重复的 “@ SnFaultChild.exe+0x…” 尾巴，避免被省略号吃掉关键信息
    QString conclusion = run.ok ? run.message : run.error;
    const int moduleTail = conclusion.indexOf(QStringLiteral(" @ "));
    if (moduleTail > 0)
        conclusion = conclusion.left(moduleTail);
    auto* messageItem = new QTableWidgetItem(conclusion);
    messageItem->setToolTip(QStringList({ run.ok ? run.message : run.error, run.evidence.join(QStringLiteral("\n")) })
                                .join(QStringLiteral("\n")));
    auto* exitItem = new QTableWidgetItem(
        QStringLiteral("0x%1").arg(QString::number(run.exitCode, 16).toUpper().rightJustified(8, QLatin1Char('0'))));
    auto* exceptionItem = new QTableWidgetItem(
        run.crashed ? QStringLiteral("0x%1").arg(
                          QString::number(run.exceptionCode, 16).toUpper().rightJustified(8, QLatin1Char('0')))
                    : QStringLiteral("—"));
    QString moduleText = QStringLiteral("—");
    if (!run.exceptionModule.isEmpty()) {
        moduleText = QStringLiteral("%1 + 0x%2")
                         .arg(QFileInfo(run.exceptionModule).fileName())
                         .arg(run.exceptionModuleOffset, 0, 16);
    }
    auto* moduleItem = new QTableWidgetItem(moduleText);
    moduleItem->setToolTip(run.exceptionModule);
    auto* memoryItem = new QTableWidgetItem(
        QStringLiteral("%1 MB").arg(run.peakWorkingSetBytes / (1024.0 * 1024.0), 0, 'f', 1));
    auto* countsItem = new QTableWidgetItem(
        QStringLiteral("%1 / %2").arg(run.peakHandleCount).arg(run.peakThreadCount));
    auto* dumpItem = new QTableWidgetItem(run.dumpPath.isEmpty() ? QStringLiteral("—")
                                                                 : QFileInfo(run.dumpPath).fileName());
    dumpItem->setToolTip(run.dumpPath);

    if (run.crashed)
        kindItem->setForeground(Theme::danger());
    else if (run.timedOut)
        kindItem->setForeground(Theme::warning());
    else
        kindItem->setForeground(Theme::accentStart());

    m_resultTable->setItem(row, 0, kindItem);
    m_resultTable->setItem(row, 1, messageItem);
    m_resultTable->setItem(row, 2, exitItem);
    m_resultTable->setItem(row, 3, exceptionItem);
    m_resultTable->setItem(row, 4, moduleItem);
    m_resultTable->setItem(row, 5, memoryItem);
    m_resultTable->setItem(row, 6, countsItem);
    m_resultTable->setItem(row, 7, dumpItem);
    m_resultTable->scrollToBottom();

    for (int faultRow = 0; faultRow < m_faultTable->rowCount(); ++faultRow) {
        QTableWidgetItem* item = m_faultTable->item(faultRow, 0);
        if (item == nullptr || FaultKind(item->data(Qt::UserRole).toInt()) != run.kind)
            continue;
        if (QTableWidgetItem* resultCell = m_faultTable->item(faultRow, 2)) {
            resultCell->setText(
                run.crashed ? QStringLiteral("崩溃 · 0x%1").arg(
                                  QString::number(run.exceptionCode, 16).toUpper().rightJustified(8, QLatin1Char('0')))
                            : (run.timedOut ? QStringLiteral("超时（已终止）")
                                            : QStringLiteral("泄漏 · 正常退出")));
        }
    }
}

void NmfPage::setRunning(bool running)
{
    m_running = running;
    m_runSelectedButton->setEnabled(!running && faultChildAvailable());
    m_runAllButton->setEnabled(!running && faultChildAvailable());
    m_exportButton->setEnabled(!running && !m_report.runs.isEmpty());
    m_cancelButton->setEnabled(running);
    if (running)
        m_status->setText(QStringLiteral("运行中：每种故障一个独立子进程，完成后自动记录证据…"));
}

} // namespace Sn
