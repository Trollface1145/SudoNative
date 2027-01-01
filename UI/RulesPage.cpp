#include "UI/RulesPage.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* rulesHint(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

QString latestBaselineFile()
{
    QDir dir(defaultSnapshotDirectory());
    if (!dir.exists())
        return QString();
    const QFileInfoList files = dir.entryInfoList({ QStringLiteral("*.jsonl") }, QDir::Files, QDir::Time);
    return files.isEmpty() ? QString() : files.first().absoluteFilePath();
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

} // namespace

RulesPage::RulesPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
    m_rules = loadRuleSet();
    fillRuleTable();
}

RulesPage::~RulesPage()
{
    m_cancel.store(true);
    if (m_worker.joinable())
        m_worker.join();
}

void RulesPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);
    auto* title = new QLabel(QStringLiteral("只读规则"), header);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    title->setFont(titleFont);
    headerLayout->addWidget(title);

    m_evaluateButton = new QPushButton(QStringLiteral("立即评估"), header);
    m_saveButton = new QPushButton(QStringLiteral("保存规则"), header);
    m_defaultsButton = new QPushButton(QStringLiteral("恢复默认规则"), header);
    for (QPushButton* button : { m_evaluateButton, m_saveButton, m_defaultsButton }) {
        button->setCursor(Qt::PointingHandCursor);
        headerLayout->addWidget(button);
    }
    headerLayout->addStretch(1);
    root->addWidget(header);

    root->addWidget(rulesHint(QStringLiteral(
                                  "规则只做告警 / 高亮 / 记录：不杀进程、不禁用服务、不改配置。"
                                  "命中结果同时写进系统体检报告。规则保存在 %1。")
                              .arg(rulesFilePath()),
                          this));

    auto* ruleBox = new QWidget(this);
    auto* ruleLayout = new QVBoxLayout(ruleBox);
    ruleLayout->setContentsMargins(0, 0, 0, 0);
    ruleLayout->setSpacing(6);
    ruleLayout->addWidget(new QLabel(QStringLiteral("规则列表（勾选 = 启用；双击阈值列可改）"), ruleBox));
    m_ruleTable = new QTableWidget(ruleBox);
    m_ruleTable->setColumnCount(5);
    m_ruleTable->setHorizontalHeaderLabels({ QStringLiteral("启用"), QStringLiteral("规则"),
                                              QStringLiteral("说明"), QStringLiteral("阈值"),
                                              QStringLiteral("级别") });
    m_ruleTable->setEditTriggers(QAbstractItemView::DoubleClicked);
    m_ruleTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ruleTable->setAlternatingRowColors(true);
    m_ruleTable->setShowGrid(false);
    m_ruleTable->verticalHeader()->setVisible(false);
    m_ruleTable->horizontalHeader()->setHighlightSections(false);
    m_ruleTable->horizontalHeader()->setStretchLastSection(true);
    m_ruleTable->setColumnWidth(0, 60);
    m_ruleTable->setColumnWidth(1, 190);
    m_ruleTable->setColumnWidth(2, 520);
    m_ruleTable->setColumnWidth(3, 90);
    ruleLayout->addWidget(m_ruleTable, 1);
    root->addWidget(ruleBox, 2);

    auto* hitBox = new QWidget(this);
    auto* hitLayout = new QVBoxLayout(hitBox);
    hitLayout->setContentsMargins(0, 0, 0, 0);
    hitLayout->setSpacing(6);
    hitLayout->addWidget(new QLabel(QStringLiteral("命中（只告警，不处置）"), hitBox));
    m_hitTable = new QTableWidget(hitBox);
    m_hitTable->setColumnCount(4);
    m_hitTable->setHorizontalHeaderLabels({ QStringLiteral("级别"), QStringLiteral("规则"),
                                             QStringLiteral("对象"), QStringLiteral("证据") });
    m_hitTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_hitTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_hitTable->setAlternatingRowColors(true);
    m_hitTable->setWordWrap(false);
    m_hitTable->setShowGrid(false);
    m_hitTable->verticalHeader()->setVisible(false);
    m_hitTable->verticalHeader()->setDefaultSectionSize(24);
    m_hitTable->horizontalHeader()->setHighlightSections(false);
    m_hitTable->horizontalHeader()->setStretchLastSection(true);
    m_hitTable->setColumnWidth(0, 70);
    m_hitTable->setColumnWidth(1, 180);
    m_hitTable->setColumnWidth(2, 260);
    hitLayout->addWidget(m_hitTable, 1);
    root->addWidget(hitBox, 3);

    m_status = rulesHint(QStringLiteral("未评估。基线与规则文件：%1").arg(rulesFilePath()), this);
    root->addWidget(m_status);

    connect(m_saveButton, &QPushButton::clicked, this, &RulesPage::saveRules);
    connect(m_defaultsButton, &QPushButton::clicked, this, &RulesPage::restoreDefaults);
    connect(m_evaluateButton, &QPushButton::clicked, this, &RulesPage::evaluateNow);
    connect(m_ruleTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (item == nullptr)
            return;
        const QString id = item->data(Qt::UserRole).toString();
        if (item->column() == 0) {
            m_rules.setEnabled(id, item->checkState() == Qt::Checked);
            return;
        }
        if (item->column() != 3)
            return;
        bool ok = false;
        const int threshold = item->text().trimmed().toInt(&ok);
        if (!ok || threshold < 0) {
            m_ruleTable->blockSignals(true);
            item->setText(QStringLiteral("0"));
            m_ruleTable->blockSignals(false);
            return;
        }
        m_rules.setThreshold(id, threshold);
    });
}

void RulesPage::fillRuleTable()
{
    // 填充时 itemChanged 会被逐格触发，把「—」当成非法阈值改写成 0，这里整体屏蔽信号
    const QSignalBlocker blocker(m_ruleTable);
    m_ruleTable->setRowCount(m_rules.rules.size());
    for (int row = 0; row < m_rules.rules.size(); ++row) {
        const RuleDefinition& rule = m_rules.rules.at(row);
        auto* enabledItem = new QTableWidgetItem();
        enabledItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        enabledItem->setCheckState(rule.enabled ? Qt::Checked : Qt::Unchecked);
        enabledItem->setData(Qt::UserRole, rule.id);
        auto* nameItem = new QTableWidgetItem(rule.name);
        nameItem->setToolTip(rule.id);
        nameItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        auto* descriptionItem = new QTableWidgetItem(rule.description);
        descriptionItem->setToolTip(rule.description);
        descriptionItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        auto* thresholdItem = new QTableWidgetItem(rule.threshold > 0 ? QString::number(rule.threshold)
                                                                     : QStringLiteral("—"));
        thresholdItem->setData(Qt::UserRole, rule.id);
        if (rule.threshold <= 0)
            thresholdItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        auto* severityItem = new QTableWidgetItem(checkSeverityText(rule.severity));
        severityItem->setForeground(severityColor(rule.severity));
        severityItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);

        m_ruleTable->setItem(row, 0, enabledItem);
        m_ruleTable->setItem(row, 1, nameItem);
        m_ruleTable->setItem(row, 2, descriptionItem);
        m_ruleTable->setItem(row, 3, thresholdItem);
        m_ruleTable->setItem(row, 4, severityItem);
    }
}

void RulesPage::saveRules()
{
    QString error;
    if (!saveRuleSet(m_rules, &error)) {
        QMessageBox::warning(this, QStringLiteral("保存规则"), error);
        return;
    }
    m_status->setText(QStringLiteral("规则已保存：%1").arg(rulesFilePath()));
    emit userMessage(QStringLiteral("规则已保存"));
}

void RulesPage::restoreDefaults()
{
    if (QMessageBox::question(this, QStringLiteral("恢复默认规则"),
                              QStringLiteral("把规则列表恢复成默认的 6 条（不影响任何系统配置）？"))
        != QMessageBox::Yes) {
        return;
    }
    m_rules = defaultRuleSet();
    fillRuleTable();
    saveRules();
}

void RulesPage::evaluateNow()
{
    if (m_running)
        return;
    if (m_worker.joinable())
        m_worker.join();

    m_cancel.store(false);
    setRunning(true);
    m_status->setText(QStringLiteral("评估中：采集当前快照并与基线对比…"));

    const RuleSet rules = m_rules;
    m_worker = std::thread([this, rules]() {
        SnapshotOptions options;
        options.includeSignatures = false;
        options.includeWindows = false;
        QString error;
        std::atomic<bool> cancel{ false };
        const Snapshot current = captureSnapshot(options, nullptr, &cancel, &error);
        Snapshot baseline;
        const QString baselinePath = latestBaselineFile();
        const bool haveBaseline = !baselinePath.isEmpty() && loadSnapshot(baselinePath, &baseline, &error);

        QStringList notes;
        if (error.isEmpty())
            notes << QStringLiteral("基线：%1").arg(haveBaseline ? baselinePath : QStringLiteral("无"));
        if (current.isEmpty())
            notes << QStringLiteral("快照采集失败：%1").arg(error);
        const QVector<RuleHit> hits =
            current.isEmpty() ? QVector<RuleHit>()
                              : evaluateRules(rules, current, haveBaseline ? &baseline : nullptr, &notes);

        QMetaObject::invokeMethod(
            this, [this, hits, notes]() { fillHits(hits, notes); }, Qt::QueuedConnection);
    });
}

void RulesPage::fillHits(const QVector<RuleHit>& hits, const QStringList& notes)
{
    setRunning(false);
    m_hitTable->setRowCount(0);
    for (const RuleHit& hit : hits) {
        const int row = m_hitTable->rowCount();
        m_hitTable->insertRow(row);
        auto* severityItem = new QTableWidgetItem(checkSeverityText(hit.severity));
        severityItem->setForeground(severityColor(hit.severity));
        auto* nameItem = new QTableWidgetItem(hit.ruleName);
        nameItem->setToolTip(hit.ruleId);
        auto* subjectItem = new QTableWidgetItem(hit.subject);
        subjectItem->setToolTip(hit.subject);
        auto* evidenceItem = new QTableWidgetItem(hit.evidence);
        evidenceItem->setToolTip(hit.evidence);
        m_hitTable->setItem(row, 0, severityItem);
        m_hitTable->setItem(row, 1, nameItem);
        m_hitTable->setItem(row, 2, subjectItem);
        m_hitTable->setItem(row, 3, evidenceItem);
    }

    QStringList status = notes;
    status.prepend(QStringLiteral("评估完成：%1 条命中（%2）")
                       .arg(hits.size())
                       .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
    m_status->setText(status.join(QStringLiteral("；")));
    emit userMessage(QStringLiteral("只读规则评估完成：%1 条命中（只告警，不处置）").arg(hits.size()));
}

void RulesPage::setRunning(bool running)
{
    m_running = running;
    m_evaluateButton->setEnabled(!running);
    m_saveButton->setEnabled(!running);
    m_defaultsButton->setEnabled(!running);
}

} // namespace Sn
