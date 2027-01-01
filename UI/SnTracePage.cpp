#include "UI/SnTracePage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "UI/ChartWidget.h"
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

QString defaultTraceDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return base.isEmpty() ? QStringLiteral(".") : base + QStringLiteral("/traces");
}

} // namespace

SnTracePage::SnTracePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();

    m_uiTimer = new QTimer(this);
    m_uiTimer->setInterval(500);
    connect(m_uiTimer, &QTimer::timeout, this, [this]() {
        if (m_recorder.isRunning())
            refreshLive();
    });
    m_uiTimer->start();
}

SnTracePage::~SnTracePage()
{
    m_recorder.stop();
}

void SnTracePage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(8);

    // ---------------- 控制行
    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("时间线 / 回放"), header);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    title->setFont(titleFont);
    headerLayout->addWidget(title);

    headerLayout->addWidget(new QLabel(QStringLiteral("目标 PID："), header));
    m_pidEdit = new QLineEdit(header);
    m_pidEdit->setPlaceholderText(QStringLiteral("从进程表右键「加入时间线」或直接填 PID"));
    m_pidEdit->setFixedWidth(240);
    headerLayout->addWidget(m_pidEdit);

    m_treeBox = new QCheckBox(QStringLiteral("包含子进程"), header);
    m_treeBox->setChecked(true);
    headerLayout->addWidget(m_treeBox);

    headerLayout->addWidget(new QLabel(QStringLiteral("间隔："), header));
    m_intervalBox = new QSpinBox(header);
    m_intervalBox->setRange(100, 5000);
    m_intervalBox->setSingleStep(100);
    m_intervalBox->setValue(500);
    m_intervalBox->setSuffix(QStringLiteral(" ms"));
    m_intervalBox->setFixedWidth(96);
    headerLayout->addWidget(m_intervalBox);

    m_startButton = new QPushButton(QStringLiteral("开始录制"), header);
    m_stopButton = new QPushButton(QStringLiteral("停止"), header);
    m_stopButton->setEnabled(false);
    m_saveButton = new QPushButton(QStringLiteral("保存…"), header);
    m_openButton = new QPushButton(QStringLiteral("打开回放…"), header);
    for (QPushButton* button : { m_startButton, m_stopButton, m_saveButton, m_openButton }) {
        button->setCursor(Qt::PointingHandCursor);
        headerLayout->addWidget(button);
    }
    headerLayout->addStretch(1);
    root->addWidget(header);

    m_statusLabel = hintLabel(QStringLiteral("未录制。采样型时间线：每个间隔做一次只读快照，把出现/消失/变化记成事件"
                                            "（不是 ETW 内核事件流，异常与调试事件需要单独附加调试器）。"),
                              this);
    root->addWidget(m_statusLabel);

    // ---------------- 曲线
    auto* chartRow = new QWidget(this);
    auto* chartLayout = new QHBoxLayout(chartRow);
    chartLayout->setContentsMargins(0, 0, 0, 0);
    chartLayout->setSpacing(8);
    m_cpuChart = new TrendChart(chartRow);
    m_cpuChart->setTitle(QStringLiteral("CPU"));
    m_cpuChart->setUnit(TrendChart::Unit::Percent);
    m_cpuChart->setCapacity(240);
    m_memoryChart = new TrendChart(chartRow);
    m_memoryChart->setTitle(QStringLiteral("工作集"));
    m_memoryChart->setUnit(TrendChart::Unit::Megabytes);
    m_memoryChart->setCapacity(240);
    m_handleChart = new TrendChart(chartRow);
    m_handleChart->setTitle(QStringLiteral("句柄"));
    m_handleChart->setUnit(TrendChart::Unit::Count);
    m_handleChart->setCapacity(240);
    for (TrendChart* chart : { m_cpuChart, m_memoryChart, m_handleChart })
        chartLayout->addWidget(chart, 1);
    root->addWidget(chartRow, 1);

    // ---------------- 时间轴缩放
    auto* axisRow = new QWidget(this);
    auto* axisLayout = new QHBoxLayout(axisRow);
    axisLayout->setContentsMargins(0, 0, 0, 0);
    axisLayout->setSpacing(8);
    axisLayout->addWidget(new QLabel(QStringLiteral("缩放"), axisRow));
    m_zoomSlider = new QSlider(Qt::Horizontal, axisRow);
    m_zoomSlider->setRange(1, 30);
    m_zoomSlider->setValue(1);
    m_zoomSlider->setFixedWidth(220);
    m_zoomSlider->setToolTip(QStringLiteral("放大 = 只看更短的一段；回放时配合位置滑块浏览"));
    axisLayout->addWidget(m_zoomSlider);
    axisLayout->addWidget(new QLabel(QStringLiteral("位置"), axisRow));
    m_offsetSlider = new QSlider(Qt::Horizontal, axisRow);
    m_offsetSlider->setRange(0, 1000);
    m_offsetSlider->setValue(1000);
    m_offsetSlider->setFixedWidth(220);
    m_offsetSlider->setToolTip(QStringLiteral("查看位置，最右 = 最新"));
    axisLayout->addWidget(m_offsetSlider);
    m_windowLabel = new QLabel(QStringLiteral("区间 —"), axisRow);
    m_windowLabel->setObjectName(QStringLiteral("HintText"));
    m_windowLabel->setMinimumWidth(230);
    axisLayout->addWidget(m_windowLabel);
    axisLayout->addStretch(1);
    root->addWidget(axisRow);

    // ---------------- 事件表
    auto* eventBox = new QGroupBox(QStringLiteral("事件（环形缓冲，最多保留最新 4000 条）"), this);
    auto* eventLayout = new QVBoxLayout(eventBox);
    eventLayout->setContentsMargins(8, 8, 8, 8);
    eventLayout->setSpacing(6);

    auto* filterRow = new QWidget(eventBox);
    auto* filterLayout = new QHBoxLayout(filterRow);
    filterLayout->setContentsMargins(0, 0, 0, 0);
    filterLayout->setSpacing(8);
    filterLayout->addWidget(new QLabel(QStringLiteral("事件类型："), filterRow));
    m_kindBox = new QComboBox(filterRow);
    m_kindBox->addItem(QStringLiteral("全部"), -1);
    for (SnTraceKind kind : { SnTraceKind::ProcessStart, SnTraceKind::ProcessExit, SnTraceKind::ThreadChange,
                             SnTraceKind::ModuleLoad, SnTraceKind::ModuleUnload, SnTraceKind::ConnectionAdd,
                             SnTraceKind::ConnectionRemove, SnTraceKind::SessionStart, SnTraceKind::SessionStop }) {
        m_kindBox->addItem(snTraceKindText(kind), int(kind));
    }
    filterLayout->addWidget(m_kindBox);
    filterLayout->addWidget(hintLabel(QStringLiteral("采样 = 推断值"), filterRow));
    filterLayout->addStretch(1);
    eventLayout->addWidget(filterRow);

    m_eventTable = new QTableWidget(eventBox);
    m_eventTable->setColumnCount(6);
    m_eventTable->setHorizontalHeaderLabels({ QStringLiteral("时间 (ms)"), QStringLiteral("类型"),
                                              QStringLiteral("PID"), QStringLiteral("对象"),
                                              QStringLiteral("详情"), QStringLiteral("来源") });
    m_eventTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_eventTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_eventTable->setAlternatingRowColors(true);
    m_eventTable->setWordWrap(false);
    m_eventTable->setShowGrid(false);
    m_eventTable->verticalHeader()->setVisible(false);
    m_eventTable->verticalHeader()->setDefaultSectionSize(24);
    m_eventTable->horizontalHeader()->setHighlightSections(false);
    m_eventTable->horizontalHeader()->setStretchLastSection(true);
    m_eventTable->setColumnWidth(0, 90);
    m_eventTable->setColumnWidth(1, 110);
    m_eventTable->setColumnWidth(2, 70);
    m_eventTable->setColumnWidth(3, 240);
    m_eventTable->setColumnWidth(4, 280);
    eventLayout->addWidget(m_eventTable, 1);
    root->addWidget(eventBox, 3);

    connect(m_startButton, &QPushButton::clicked, this, &SnTracePage::startRecording);
    connect(m_stopButton, &QPushButton::clicked, this, &SnTracePage::stopRecording);
    connect(m_saveButton, &QPushButton::clicked, this, &SnTracePage::saveRecording);
    connect(m_openButton, &QPushButton::clicked, this, &SnTracePage::openDocument);
    connect(m_kindBox, &QComboBox::currentIndexChanged, this, [this]() {
        if (m_playingBack)
            refreshPlayback();
        else if (m_recorder.isRunning())
            refreshLive();
    });
    connect(m_zoomSlider, &QSlider::valueChanged, this, [this]() {
        if (m_playingBack)
            refreshPlayback();
        else if (m_recorder.isRunning())
            refreshLive();
    });
    connect(m_offsetSlider, &QSlider::valueChanged, this, [this]() {
        if (m_playingBack)
            refreshPlayback();
        else if (m_recorder.isRunning())
            refreshLive();
    });
}

bool SnTracePage::isRecording() const
{
    return m_recorder.isRunning();
}

void SnTracePage::setTargetPid(quint32 pid)
{
    if (pid == 0)
        return;
    m_pidEdit->setText(QString::number(pid));
}

void SnTracePage::startRecordingFor(quint32 pid)
{
    setTargetPid(pid);
    startRecording();
}

void SnTracePage::startRecording()
{
    if (m_recorder.isRunning())
        return;

    const quint32 pid = quint32(m_pidEdit->text().trimmed().toUInt());
    SnTraceOptions options;
    options.rootPid = pid;
    options.includeTree = m_treeBox->isChecked();
    options.intervalMs = m_intervalBox->value();

    QString error;
    if (!m_recorder.start(options, &error)) {
        QMessageBox::warning(this, QStringLiteral("开始录制"), error);
        return;
    }

    m_playingBack = false;
    m_document = SnTraceDocument();
    m_startButton->setEnabled(false);
    m_stopButton->setEnabled(true);
    m_openButton->setEnabled(false);
    m_statusLabel->setText(QStringLiteral("录制中：PID %1（%2，每 %3 ms 采样）")
                               .arg(pid)
                               .arg(options.includeTree ? QStringLiteral("含子进程") : QStringLiteral("仅该进程"))
                               .arg(options.intervalMs));
    AuditLog::instance().record(QStringLiteral("sntrace-start"), pid, QString(), true, 0,
                                QStringLiteral("interval=%1 tree=%2").arg(options.intervalMs).arg(options.includeTree));
    refreshLive();
}

void SnTracePage::stopRecording()
{
    if (!m_recorder.isRunning())
        return;

    const SnTraceOptions options = m_recorder.options();
    m_recorder.stop();
    m_startButton->setEnabled(true);
    m_stopButton->setEnabled(false);
    m_openButton->setEnabled(true);

    const int eventCount = m_recorder.events().size();
    m_statusLabel->setText(QStringLiteral("已停止：PID %1，%2 条事件，时长 %3 ms。可保存成 .sntrace 文件。")
                               .arg(options.rootPid)
                               .arg(eventCount)
                               .arg(m_recorder.elapsedMs()));
    AuditLog::instance().record(QStringLiteral("sntrace-stop"), options.rootPid, QString(), true, 0,
                                QStringLiteral("events=%1").arg(eventCount));
    refreshLive();
}

void SnTracePage::saveRecording()
{
    if (m_recorder.isRunning()) {
        QMessageBox::information(this, QStringLiteral("保存"), QStringLiteral("先停止录制再保存。"));
        return;
    }
    const QVector<SnTraceEvent> events = m_recorder.events();
    if (events.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("保存"), QStringLiteral("还没有录制到任何事件。"));
        return;
    }

    QDir().mkpath(defaultTraceDirectory());
    const QString suggested = QDir(defaultTraceDirectory())
                                  .filePath(QStringLiteral("trace-%1.sntrace")
                                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("保存 SnTrace"), suggested,
                                                      QStringLiteral("SnTrace (*.sntrace);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    if (!m_recorder.save(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("保存 SnTrace"), error);
        return;
    }
    m_currentPath = path;
    m_statusLabel->setText(QStringLiteral("已保存：%1（%2 条事件）").arg(path).arg(events.size()));
    AuditLog::instance().record(QStringLiteral("sntrace-save"), m_recorder.options().rootPid, path, true, 0,
                                QStringLiteral("events=%1").arg(events.size()));
    emit userMessage(QStringLiteral("SnTrace 已保存：%1").arg(path));
}

void SnTracePage::openDocument()
{
    if (m_recorder.isRunning()) {
        QMessageBox::information(this, QStringLiteral("打开回放"), QStringLiteral("先停止录制再打开文件。"));
        return;
    }

    QDir().mkpath(defaultTraceDirectory());
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("打开 SnTrace"), defaultTraceDirectory(),
                                                      QStringLiteral("SnTrace (*.sntrace);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    QString error;
    const SnTraceDocument document = loadSnTrace(path, &error);
    if (!document.ok) {
        QMessageBox::warning(this, QStringLiteral("打开 SnTrace"), error);
        return;
    }

    m_document = document;
    m_playingBack = true;
    m_currentPath = path;
    m_pidEdit->setText(QString::number(document.options.rootPid));
    m_zoomSlider->setValue(1);
    m_offsetSlider->setValue(1000);
    m_statusLabel->setText(QStringLiteral("回放：%1（%2 条事件 / %3 个采样点 / 时长 %4 ms）%5")
                               .arg(path)
                               .arg(document.events.size())
                               .arg(document.samples.size())
                               .arg(document.durationMs)
                               .arg(error.isEmpty() ? QString() : QStringLiteral(" · ") + error));
    refreshPlayback();
}

QVector<SnTraceEvent> SnTracePage::filteredEvents(const QVector<SnTraceEvent>& events) const
{
    const int wanted = m_kindBox->currentData().toInt();
    if (wanted < 0)
        return events;

    QVector<SnTraceEvent> filtered;
    for (const SnTraceEvent& event : events) {
        if (int(event.kind) == wanted)
            filtered.push_back(event);
    }
    return filtered;
}

void SnTracePage::refreshLive()
{
    if (m_recorder.isRunning()) {
        m_statusLabel->setText(QStringLiteral("录制中：PID %1 · 已 %2 ms · %3 条事件 / %4 个采样点")
                                   .arg(m_recorder.options().rootPid)
                                   .arg(m_recorder.elapsedMs())
                                   .arg(m_recorder.events().size())
                                   .arg(m_recorder.samples().size()));
    }

    const qint64 duration = qMax<qint64>(1, m_recorder.elapsedMs());
    const qint64 window = qMax<qint64>(1000, duration / qMax(1, m_zoomSlider->value()));
    const qint64 offsetRatio = m_offsetSlider->value();   // 0..1000
    const qint64 end = qMin(duration, qMax(window, duration * offsetRatio / 1000));
    const qint64 start = qMax<qint64>(0, end - window);

    m_windowLabel->setText(QStringLiteral("区间 %1 – %2 ms").arg(start).arg(end));
    fillEventTable(m_recorder.events(), start, end);
    fillCharts(m_recorder.samples(), start, end);
}

void SnTracePage::refreshPlayback()
{
    if (!m_playingBack)
        return;

    const qint64 duration = qMax<qint64>(1, m_document.durationMs);
    const qint64 window = qMax<qint64>(1000, duration / qMax(1, m_zoomSlider->value()));
    const qint64 end = qMin(duration, qMax(window, duration * m_offsetSlider->value() / 1000));
    const qint64 start = qMax<qint64>(0, end - window);

    m_windowLabel->setText(QStringLiteral("区间 %1 – %2 ms / 共 %3 ms").arg(start).arg(end).arg(duration));
    fillEventTable(m_document.events, start, end);
    fillCharts(m_document.samples, start, end);
}

void SnTracePage::fillEventTable(const QVector<SnTraceEvent>& events, qint64 windowStartMs, qint64 windowEndMs)
{
    const QVector<SnTraceEvent> filtered = filteredEvents(events);

    // 只取可见区间，避免把几千行都塞进表格
    QVector<const SnTraceEvent*> visible;
    for (const SnTraceEvent& event : filtered) {
        if (event.ms < windowStartMs || event.ms > windowEndMs)
            continue;
        visible.push_back(&event);
    }
    const int limit = 800;
    const int startIndex = qMax(0, visible.size() - limit);

    m_eventTable->setRowCount(visible.size() - startIndex);
    for (int row = 0; row < m_eventTable->rowCount(); ++row) {
        const SnTraceEvent& event = *visible.at(startIndex + row);
        auto* timeItem = new QTableWidgetItem(QString::number(event.ms));
        auto* kindItem = new QTableWidgetItem(snTraceKindText(event.kind));
        auto* pidItem = new QTableWidgetItem(QString::number(event.pid));
        auto* objectItem = new QTableWidgetItem(event.object);
        objectItem->setToolTip(event.object);
        auto* detailItem = new QTableWidgetItem(event.detail);
        detailItem->setToolTip(event.detail);
        auto* sourceItem = new QTableWidgetItem(event.source);

        switch (event.kind) {
        case SnTraceKind::ProcessStart:
        case SnTraceKind::ConnectionAdd:
        case SnTraceKind::ModuleLoad:
        case SnTraceKind::SessionStart:
            kindItem->setForeground(Theme::accentStart());
            break;
        case SnTraceKind::ProcessExit:
        case SnTraceKind::ConnectionRemove:
        case SnTraceKind::SessionStop:
            kindItem->setForeground(Theme::danger());
            break;
        case SnTraceKind::ModuleUnload:
        case SnTraceKind::ThreadChange:
            kindItem->setForeground(Theme::warning());
            break;
        default:
            break;
        }

        m_eventTable->setItem(row, 0, timeItem);
        m_eventTable->setItem(row, 1, kindItem);
        m_eventTable->setItem(row, 2, pidItem);
        m_eventTable->setItem(row, 3, objectItem);
        m_eventTable->setItem(row, 4, detailItem);
        m_eventTable->setItem(row, 5, sourceItem);
    }
}

void SnTracePage::fillCharts(const QVector<SnTraceSample>& samples, qint64 windowStartMs, qint64 windowEndMs)
{
    m_cpuChart->clear();
    m_memoryChart->clear();
    m_handleChart->clear();

    if (samples.isEmpty())
        return;

    // 把可见区间重采样到不超过 240 点，图表容量固定
    int first = 0;
    while (first < samples.size() && samples.at(first).ms < windowStartMs)
        ++first;
    int last = samples.size() - 1;
    while (last > first && samples.at(last).ms > windowEndMs)
        --last;
    const int count = last - first + 1;
    if (count <= 0)
        return;
    const int step = qMax(1, count / 240);

    for (int index = first; index <= last; index += step) {
        const SnTraceSample& sample = samples.at(index);
        m_cpuChart->addSample(sample.cpuPercent, true);
        m_memoryChart->addSample(double(sample.workingSetBytes) / (1024.0 * 1024.0), true);
        m_handleChart->addSample(double(sample.handleCount), true);
    }

    m_handleChart->setSubtitle(QStringLiteral("线程合计 %1").arg(samples.at(last).threadCount));
}

} // namespace Sn
