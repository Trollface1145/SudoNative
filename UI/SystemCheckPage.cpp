#include "UI/SystemCheckPage.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "Core/Rules.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* checkHint(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

QColor severityColor(CheckSeverity severity)
{
    switch (severity) {
    case CheckSeverity::High: return Theme::danger();
    case CheckSeverity::Warning: return Theme::warning();
    case CheckSeverity::Info: return Theme::accentStart();
    }
    return Theme::accentStart();
}

QString defaultReportPath(bool redact)
{
    const QString dir = defaultCheckDirectory();
    QDir().mkpath(dir);
    return dir + QStringLiteral("/system-check-")
           + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
           + (redact ? QStringLiteral("-redacted") : QString()) + QStringLiteral(".html");
}

} // namespace

SystemCheckPage::SystemCheckPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

SystemCheckPage::~SystemCheckPage()
{
    m_cancel.store(true);
    if (m_worker.joinable())
        m_worker.join();
}

void SystemCheckPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);
    auto* title = new QLabel(QStringLiteral("系统体检 / 一键诊断"), header);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    title->setFont(titleFont);
    headerLayout->addWidget(title);

    m_checkButton = new QPushButton(QStringLiteral("开始体检"), header);
    m_cancelButton = new QPushButton(QStringLiteral("取消"), header);
    m_cancelButton->setEnabled(false);
    m_exportButton = new QPushButton(QStringLiteral("导出报告…"), header);
    m_exportButton->setEnabled(false);
    m_redactBox = new QCheckBox(QStringLiteral("脱敏（路径 / 用户名打码）"), header);
    for (QPushButton* button : { m_checkButton, m_cancelButton, m_exportButton }) {
        button->setCursor(Qt::PointingHandCursor);
        headerLayout->addWidget(button);
    }
    headerLayout->addWidget(m_redactBox);
    headerLayout->addStretch(1);
    root->addWidget(header);

    root->addWidget(checkHint(QStringLiteral(
                                  "只读体检：启动项 / 服务 / 驱动签名 / 计划任务 / 监听端口 / 代理与 Hosts / "
                                  "非系统模块 / 异常权限 / 孤儿进程 / 句柄线程趋势，加上只读规则命中。"
                                  "全部只输出提示，不自动清理、不杀进程、不改配置。"),
                              this));

    m_summary = checkHint(QStringLiteral("未体检。"), this);
    root->addWidget(m_summary);

    m_findingTable = new QTableWidget(this);
    m_findingTable->setColumnCount(5);
    m_findingTable->setHorizontalHeaderLabels({ QStringLiteral("级别"), QStringLiteral("类别"),
                                                QStringLiteral("问题"), QStringLiteral("证据"),
                                                QStringLiteral("建议") });
    m_findingTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_findingTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_findingTable->setAlternatingRowColors(true);
    m_findingTable->setWordWrap(false);
    m_findingTable->setShowGrid(false);
    m_findingTable->verticalHeader()->setVisible(false);
    m_findingTable->verticalHeader()->setDefaultSectionSize(24);
    m_findingTable->horizontalHeader()->setHighlightSections(false);
    m_findingTable->horizontalHeader()->setStretchLastSection(false);
    for (int column = 0; column < m_findingTable->columnCount(); ++column)
        m_findingTable->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Interactive);
    // 问题与证据是长文本，占弹性宽度；建议给固定宽度，避免「127.0.0.1 steamcdn-…」被裁成半句
    m_findingTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_findingTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_findingTable->setColumnWidth(0, 70);
    m_findingTable->setColumnWidth(1, 90);
    m_findingTable->setColumnWidth(4, 340);
    root->addWidget(m_findingTable, 1);

    m_notes = checkHint(QStringLiteral("能力边界会写在这里（扫了多少、跳过了什么）。"), this);
    root->addWidget(m_notes);

    connect(m_checkButton, &QPushButton::clicked, this, &SystemCheckPage::startCheck);
    connect(m_cancelButton, &QPushButton::clicked, this, &SystemCheckPage::cancelCheck);
    connect(m_exportButton, &QPushButton::clicked, this, &SystemCheckPage::exportReport);
}

void SystemCheckPage::startCheck()
{
    if (m_running)
        return;
    if (m_worker.joinable())
        m_worker.join();

    m_cancel.store(false);
    setRunning(true);
    m_summary->setText(QStringLiteral("体检中：采集快照、核对签名与端口，可能需要几秒…"));

    const bool redact = m_redactBox->isChecked();
    m_worker = std::thread([this, redact]() {
        SystemCheckOptions options;
        options.redact = redact;
        SystemCheckResult result = runSystemCheck(options, &m_cancel);
        QMetaObject::invokeMethod(
            this, [this, result]() { applyResult(result); }, Qt::QueuedConnection);
    });
}

void SystemCheckPage::cancelCheck()
{
    m_cancel.store(true);
    m_cancelButton->setEnabled(false);
    m_summary->setText(QStringLiteral("正在取消体检…"));
}

void SystemCheckPage::addRuleFindings(SystemCheckResult* result)
{
    QString error;
    const RuleSet rules = loadRuleSet(&error);
    if (!error.isEmpty())
        result->notes << error;

    QStringList ruleNotes;
    SnapshotOptions options;
    options.redact = result->redacted;
    options.includeSignatures = false;      // 规则自己做签名校验，避免重复
    options.includeWindows = false;
    QString captureError;
    std::atomic<bool> cancel{ false };
    const Snapshot current = captureSnapshot(options, nullptr, &cancel, &captureError);
    if (!current.isEmpty()) {
        Snapshot baseline;
        const bool haveBaseline = !result->baselinePath.isEmpty()
                                  && loadSnapshot(result->baselinePath, &baseline, &error);
        const QVector<RuleHit> hits =
            evaluateRules(rules, current, haveBaseline ? &baseline : nullptr, &ruleNotes);
        // 同一规则可能命中几十个对象：按规则聚合成一行，证据只列前三条，避免把体检表刷成规则流水
        QMap<QString, QVector<RuleHit>> grouped;
        for (const RuleHit& hit : hits)
            grouped[hit.ruleId].push_back(hit);
        for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
            const QVector<RuleHit>& group = it.value();
            const RuleHit& first = group.first();
            QStringList subjects;
            for (int index = 0; index < group.size() && index < 3; ++index)
                subjects << group.at(index).subject;
            QString evidence = subjects.join(QStringLiteral("；"));
            if (group.size() > subjects.size())
                evidence += QStringLiteral("；… 共 %1 项（明细见「只读规则」页）").arg(group.size());
            CheckFinding finding;
            finding.id = it.value().first().ruleId;
            finding.category = QStringLiteral("规则");
            finding.title = QStringLiteral("%1 · 命中 %2 项").arg(first.ruleName).arg(group.size());
            finding.evidence = evidence;
            finding.advice = QStringLiteral("只读规则命中：仅告警并记录，不会自动处置。");
            finding.severity = first.severity;
            result->findings.push_back(finding);
        }
        result->notes << QStringLiteral("只读规则：评估 %1 条已启用规则，命中 %2 条")
                             .arg(rules.rules.size())
                             .arg(hits.size());
    } else {
        result->notes << QStringLiteral("只读规则评估跳过：快照采集失败 %1").arg(captureError);
    }
    for (const QString& note : ruleNotes)
        result->notes << note;
}

void SystemCheckPage::applyResult(SystemCheckResult result)
{
    setRunning(false);
    if (!result.ok) {
        m_summary->setText(QStringLiteral("体检失败：%1").arg(result.error));
        return;
    }
    addRuleFindings(&result);
    m_result = result;

    m_findingTable->setRowCount(0);
    for (const CheckFinding& finding : m_result.findings) {
        const int row = m_findingTable->rowCount();
        m_findingTable->insertRow(row);
        auto* severityItem = new QTableWidgetItem(checkSeverityText(finding.severity));
        severityItem->setForeground(severityColor(finding.severity));
        auto* categoryItem = new QTableWidgetItem(finding.category);
        auto* titleItem = new QTableWidgetItem(finding.title);
        titleItem->setToolTip(finding.title);
        auto* evidenceItem = new QTableWidgetItem(finding.evidence);
        evidenceItem->setToolTip(finding.evidence);
        auto* adviceItem = new QTableWidgetItem(finding.advice);
        adviceItem->setToolTip(finding.advice);
        m_findingTable->setItem(row, 0, severityItem);
        m_findingTable->setItem(row, 1, categoryItem);
        m_findingTable->setItem(row, 2, titleItem);
        m_findingTable->setItem(row, 3, evidenceItem);
        m_findingTable->setItem(row, 4, adviceItem);
    }

    m_summary->setText(QStringLiteral("体检完成：高 %1 · 中 %2 · 提示 %3（共 %4 条）· 进程 %5 · "
                                      "服务 %6 · 计划任务 %7 · 监听端口 %8")
                           .arg(m_result.highCount())
                           .arg(m_result.warningCount())
                           .arg(m_result.infoCount())
                           .arg(m_result.findings.size())
                           .arg(m_result.scannedProcesses)
                           .arg(m_result.scannedServices)
                           .arg(m_result.scannedTasks)
                           .arg(m_result.listenerCount));
    m_notes->setText(m_result.notes.join(QStringLiteral("；")));
    m_exportButton->setEnabled(true);
    emit userMessage(QStringLiteral("系统体检完成，发现 %1 条风险点（高 %2）")
                         .arg(m_result.findings.size())
                         .arg(m_result.highCount()));
}

void SystemCheckPage::exportReport()
{
    if (!m_result.ok) {
        QMessageBox::information(this, QStringLiteral("导出报告"), QStringLiteral("先做一次体检。"));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出体检报告"), defaultReportPath(m_result.redacted),
        QStringLiteral("HTML (*.html);;JSON (*.json);;文本 (*.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    if (!saveSystemCheckReport(m_result, path, &error)) {
        QMessageBox::warning(this, QStringLiteral("导出报告"), error);
        return;
    }
    AuditLog::instance().record(QStringLiteral("system-check-export"), 0, path, true, 0,
                                QStringLiteral("findings=%1").arg(m_result.findings.size()));
    m_summary->setText(QStringLiteral("报告已导出：%1").arg(path));
    emit userMessage(QStringLiteral("体检报告已导出：%1").arg(path));
}

void SystemCheckPage::setRunning(bool running)
{
    m_running = running;
    m_checkButton->setEnabled(!running);
    m_cancelButton->setEnabled(running);
    m_exportButton->setEnabled(!running && m_result.ok);
}

} // namespace Sn
