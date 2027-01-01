#include "UI/InspectorPage.h"

#include <QDateTime>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "Core/Types.h"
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

} // namespace

InspectorPage::InspectorPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
    clearCard(QStringLiteral("还没有检查目标。点「瞄准窗口」用准星拾取，或在进程表里右键「用检查器查看」。"));
}

void InspectorPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("应用检查器"), header);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    title->setFont(titleFont);
    headerLayout->addWidget(title);

    m_pickButton = new QPushButton(QStringLiteral("瞄准窗口"), header);
    m_pickButton->setCursor(Qt::PointingHandCursor);
    m_pickButton->setToolTip(QStringLiteral("透明准星：点击任意窗口把它交给检查器（Esc 取消）"));
    headerLayout->addWidget(m_pickButton);

    m_jumpButton = new QPushButton(QStringLiteral("在进程表选中"), header);
    m_detailButton = new QPushButton(QStringLiteral("打开进程详情"), header);
    m_traceButton = new QPushButton(QStringLiteral("加入时间线"), header);
    for (QPushButton* button : { m_jumpButton, m_detailButton, m_traceButton }) {
        button->setCursor(Qt::PointingHandCursor);
        button->setEnabled(false);
        headerLayout->addWidget(button);
    }
    headerLayout->addStretch(1);
    root->addWidget(header);

    m_headline = hintLabel(QStringLiteral("尚未检查。"), this);
    root->addWidget(m_headline);

    auto* splitterRow = new QWidget(this);
    auto* splitLayout = new QHBoxLayout(splitterRow);
    splitLayout->setContentsMargins(0, 0, 0, 0);
    splitLayout->setSpacing(10);

    auto* cardBox = new QGroupBox(QStringLiteral("检查结果（只读）"), splitterRow);
    auto* cardLayout = new QVBoxLayout(cardBox);
    cardLayout->setContentsMargins(8, 8, 8, 8);
    cardLayout->setSpacing(6);

    m_card = new QTableWidget(cardBox);
    m_card->setColumnCount(2);
    m_card->setHorizontalHeaderLabels({ QStringLiteral("项目"), QStringLiteral("值") });
    m_card->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_card->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_card->setWordWrap(false);
    m_card->setShowGrid(false);
    m_card->verticalHeader()->setVisible(false);
    m_card->verticalHeader()->setDefaultSectionSize(24);
    m_card->horizontalHeader()->setHighlightSections(false);
    m_card->horizontalHeader()->setStretchLastSection(true);
    m_card->setColumnWidth(0, 150);
    cardLayout->addWidget(m_card, 1);
    m_footnote = hintLabel(QStringLiteral("本页只读：不结束进程、不改权限、不注入。需要动手请用跳转按钮到对应页面。"),
                          cardBox);
    cardLayout->addWidget(m_footnote);
    splitLayout->addWidget(cardBox, 3);

    auto* historyBox = new QGroupBox(QStringLiteral("历史记录"), splitterRow);
    auto* historyLayout = new QVBoxLayout(historyBox);
    historyLayout->setContentsMargins(8, 8, 8, 8);
    historyLayout->setSpacing(6);
    m_history = new QListWidget(historyBox);
    m_history->setAlternatingRowColors(true);
    historyLayout->addWidget(m_history, 1);
    historyLayout->addWidget(hintLabel(QStringLiteral("双击历史项重新检查；最多保留最近 30 条。"), historyBox));
    splitLayout->addWidget(historyBox, 2);

    root->addWidget(splitterRow, 1);

    connect(m_pickButton, &QPushButton::clicked, this, &InspectorPage::pickRequested);
    connect(m_jumpButton, &QPushButton::clicked, this, [this]() {
        if (m_report.ok && m_report.pid)
            emit jumpToProcess(m_report.pid);
    });
    connect(m_detailButton, &QPushButton::clicked, this, [this]() {
        if (m_report.ok && m_report.pid)
            emit openProcessDetail(m_report.pid);
    });
    connect(m_traceButton, &QPushButton::clicked, this, [this]() {
        if (m_report.ok && m_report.pid)
            emit traceTarget(m_report.pid);
    });
    connect(m_history, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item)
            return;
        const quint32 pid = quint32(item->data(Qt::UserRole).toUInt());
        if (pid)
            showPid(pid);
    });
}

void InspectorPage::clearCard(const QString& reason)
{
    m_card->setRowCount(0);
    m_headline->setText(reason);
    m_jumpButton->setEnabled(false);
    m_detailButton->setEnabled(false);
    m_traceButton->setEnabled(false);
}

void InspectorPage::applyReport(const InspectorReport& report)
{
    m_report = report;

    if (!report.ok && !report.pid) {
        clearCard(QStringLiteral("检查失败：%1").arg(report.error));
        return;
    }

    const QString headline = QStringLiteral("%1（PID %2）· %3%4")
                                 .arg(report.processName.isEmpty() ? QStringLiteral("未知进程") : report.processName)
                                 .arg(report.pid)
                                 .arg(report.operable ? QStringLiteral("可操作") : QStringLiteral("只读锁定"))
                                 .arg(report.error.isEmpty() ? QString() : QStringLiteral(" · ") + report.error);
    m_headline->setText(headline);

    struct Row {
        QString name;
        QString value;
    };
    QVector<Row> rows;
    if (report.window) {
        rows.push_back({ QStringLiteral("窗口标题"), report.windowTitle.isEmpty() ? QStringLiteral("（无标题）") : report.windowTitle });
        rows.push_back({ QStringLiteral("窗口类名"), report.className });
        rows.push_back({ QStringLiteral("窗口句柄"), QStringLiteral("0x%1").arg(report.window, 0, 16) });
    }
    rows.push_back({ QStringLiteral("进程名"), report.processName });
    rows.push_back({ QStringLiteral("PID / 父 PID"), QStringLiteral("%1 / %2%3")
                                                         .arg(report.pid)
                                                         .arg(report.ppid)
                                                         .arg(report.parentName.isEmpty()
                                                                  ? QString()
                                                                  : QStringLiteral("（%1）").arg(report.parentName)) });
    rows.push_back({ QStringLiteral("路径"), report.processPath });
    rows.push_back({ QStringLiteral("命令行"), report.commandLine.isEmpty() ? QStringLiteral("（读不到）") : report.commandLine });
    rows.push_back({ QStringLiteral("用户"), report.user });
    rows.push_back({ QStringLiteral("完整性"), report.integrity });
    rows.push_back({ QStringLiteral("保护分类"), report.protection });
    rows.push_back({ QStringLiteral("架构"), report.architecture.isEmpty() ? QStringLiteral("未知") : report.architecture });
    rows.push_back({ QStringLiteral("数字签名"), report.signature });
    rows.push_back({ QStringLiteral("线程 / 句柄"), QStringLiteral("%1 / %2")
                                                        .arg(report.threadCount)
                                                        .arg(report.handleCountKnown ? QString::number(report.handleCount)
                                                                                     : QStringLiteral("拒绝访问")) });
    rows.push_back({ QStringLiteral("工作集"), formatBytes(report.workingSetBytes) });
    rows.push_back({ QStringLiteral("模块数"), QString::number(report.moduleCount) });
    rows.push_back({ QStringLiteral("模块摘要"),
                    report.topModules.isEmpty() ? QStringLiteral("（读不到）")
                                                : report.topModules.join(QStringLiteral(", ")) });

    QStringList networkLines;
    for (const InspectorConnection& connection : report.connections)
        networkLines << QStringLiteral("%1 %2 ↔ %3 %4")
                            .arg(connection.protocol, connection.local, connection.remote, connection.state);
    rows.push_back({ QStringLiteral("网络连接"),
                    networkLines.isEmpty() ? QStringLiteral("（无 TCP 连接）") : networkLines.join(QStringLiteral("\n")) });

    QStringList childLines;
    for (const InspectorChild& child : report.children)
        childLines << QStringLiteral("%1（PID %2）").arg(child.name).arg(child.pid);
    rows.push_back({ QStringLiteral("子进程"),
                    childLines.isEmpty() ? QStringLiteral("（无）") : childLines.join(QStringLiteral(", ")) });

    rows.push_back({ QStringLiteral("可操作性"),
                    report.operable ? QStringLiteral("允许（仍需在对应页面二次确认）") : report.operableReason });
    if (!report.riskNote.isEmpty())
        rows.push_back({ QStringLiteral("风险提示"), report.riskNote });

    m_card->setRowCount(rows.size());
    for (int index = 0; index < rows.size(); ++index) {
        auto* nameItem = new QTableWidgetItem(rows.at(index).name);
        nameItem->setForeground(Theme::isDarkMode() ? QColor(0xA8, 0xB6, 0xC8) : QColor(0x4A, 0x55, 0x68));
        auto* valueItem = new QTableWidgetItem(rows.at(index).value);
        valueItem->setToolTip(rows.at(index).value);
        m_card->setItem(index, 0, nameItem);
        m_card->setItem(index, 1, valueItem);
    }

    m_jumpButton->setEnabled(report.pid != 0);
    m_detailButton->setEnabled(report.pid != 0);
    m_traceButton->setEnabled(report.pid != 0);
}

void InspectorPage::addHistory(const InspectorReport& report)
{
    if (!report.pid)
        return;

    auto* item = new QListWidgetItem(QStringLiteral("%1 · %2 · PID %3")
                                         .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")),
                                              report.processName.isEmpty() ? QStringLiteral("未知进程")
                                                                           : report.processName)
                                         .arg(report.pid));
    item->setData(Qt::UserRole, report.pid);
    item->setToolTip(report.processPath);
    m_history->insertItem(0, item);
    while (m_history->count() > 30)
        delete m_history->takeItem(m_history->count() - 1);
}

void InspectorPage::showPid(quint32 pid)
{
    if (pid == 0)
        return;
    const InspectorReport report = inspectProcess(pid);
    applyReport(report);
    if (report.ok)
        addHistory(report);
    emit userMessage(QStringLiteral("检查器：PID %1 %2")
                         .arg(pid)
                         .arg(report.ok ? QStringLiteral("已检查") : report.error));
}

void InspectorPage::showWindowHandle(quintptr window)
{
    if (!window)
        return;
    const InspectorReport report = inspectWindow(window);
    applyReport(report);
    if (report.ok)
        addHistory(report);
}

} // namespace Sn
