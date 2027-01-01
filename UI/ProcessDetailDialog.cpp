#include "UI/ProcessDetailDialog.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <windows.h>

#include "Core/AuditLog.h"
#include "Core/ProcessActions.h"
#include "Core/ProcessIntrospect.h"
#include "Core/HardwareInfo.h"
#include "Core/Privilege.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/RemoteHook.h"
#include "Core/SignatureCheck.h"
#include "UI/MemoryEditorDialog.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QString yesNo(bool value, const QString& yes = QStringLiteral("是"), const QString& no = QStringLiteral("否"))
{
    return value ? yes : no;
}

QTableWidget* makeTable(QWidget* parent, const QStringList& headers)
{
    auto* table = new QTableWidget(parent);
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(24);
    table->horizontalHeader()->setStretchLastSection(true);
    return table;
}

} // namespace

ProcessDetailDialog::ProcessDetailDialog(const ProcessSample& sample, QWidget* parent)
    : QDialog(parent)
    , m_sample(sample)
{
    setWindowTitle(QStringLiteral("进程详细信息 · %1（PID %2）").arg(sample.name).arg(sample.pid));
    resize(860, 620);

    const quint32 selfPid = GetCurrentProcessId();
    m_protectionReason = protectionReason(sample, selfPid);
    m_critical = isProcessCritical(sample.pid);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 14);
    root->setSpacing(10);

    auto* title = new QLabel(windowTitle(), this);
    title->setObjectName(QStringLiteral("CardTitle"));
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.0);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    root->addWidget(title);

    auto* summary = new QLabel(this);
    summary->setObjectName(QStringLiteral("HintText"));
    summary->setWordWrap(true);
    QStringList tags;
    tags << (m_protectionReason.isEmpty() ? QStringLiteral("可操作：通过保护规则检查")
                                        : QStringLiteral("受保护：%1").arg(m_protectionReason));
    if (m_critical)
        tags << QStringLiteral("系统关键进程（IsProcessCritical）");
    if (sample.accessDenied)
        tags << QStringLiteral("部分字段拒绝访问");
    if (sample.isProtected)
        tags << QStringLiteral("PPL 受保护进程");
    summary->setText(tags.join(QStringLiteral(" · ")));
    root->addWidget(summary);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("ResourceTabs"));
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(buildOverviewPage(), QStringLiteral("概要"));
    m_tabs->addTab(buildModulePage(), QStringLiteral("模块"));
    m_tabs->addTab(buildTokenPage(), QStringLiteral("令牌"));
    m_tabs->addTab(buildPebPage(), QStringLiteral("PEB"));
    root->addWidget(m_tabs, 1);

    auto* buttons = new QDialogButtonBox(this);
    auto* copyButton = buttons->addButton(QStringLiteral("复制全部"), QDialogButtonBox::ActionRole);
    auto* closeButton = buttons->addButton(QStringLiteral("关闭"), QDialogButtonBox::AcceptRole);
    copyButton->setCursor(Qt::PointingHandCursor);
    closeButton->setProperty("accent", true);
    root->addWidget(buttons);

    connect(copyButton, &QPushButton::clicked, this, [this]() {
        QGuiApplication::clipboard()->setText(buildPlainText());
    });
    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
}

QWidget* ProcessDetailDialog::buildOverviewPage()
{
    auto* page = new QWidget(this);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);

    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* formHost = new QWidget(scroll);
    auto* form = new QFormLayout(formHost);
    form->setContentsMargins(4, 4, 10, 4);
    form->setHorizontalSpacing(18);
    form->setVerticalSpacing(7);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    const ProcessSample& sample = m_sample;
    auto addRow = [this, form](const QString& label, const QString& value, bool mono = false) {
        auto* valueLabel = new QLabel(value, this);
        valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        valueLabel->setWordWrap(true);
        if (mono) {
            QFont monoFont = valueLabel->font();
            monoFont.setFamily(QStringLiteral("Consolas"));
            valueLabel->setFont(monoFont);
        }
        form->addRow(label, valueLabel);
    };

    QString integrityText = integrityLevelText(sample.integrity);
    if (!m_sample.userName.isEmpty())
        integrityText += QStringLiteral(" · %1").arg(m_sample.userName);

    addRow(QStringLiteral("PID"), QString::number(sample.pid));
    addRow(QStringLiteral("父进程"), sample.parentName.isEmpty()
                                        ? QString::number(sample.ppid)
                                        : QStringLiteral("%1（PID %2）").arg(sample.parentName).arg(sample.ppid));
    addRow(QStringLiteral("进程名"), sample.name);
    addRow(QStringLiteral("架构"), sample.architecture);
    addRow(QStringLiteral("会话 ID"),
           sample.sessionKnown ? QString::number(sample.sessionId) : QStringLiteral("未知"));
    addRow(QStringLiteral("完整性级别"), integrityText);
    addRow(QStringLiteral("优先级"), sample.priorityText.isEmpty() ? QStringLiteral("未知") : sample.priorityText);
    addRow(QStringLiteral("文件说明"), sample.description.isEmpty() ? QStringLiteral("—") : sample.description);
    addRow(QStringLiteral("公司"), sample.company.isEmpty() ? QStringLiteral("—") : sample.company);
    addRow(QStringLiteral("路径"),
           sample.pathDenied || sample.path.isEmpty() ? QStringLiteral("拒绝访问") : sample.path, true);
    addRow(QStringLiteral("命令行"),
           sample.commandLineDenied || sample.commandLine.isEmpty() ? QStringLiteral("拒绝访问")
                                                                   : sample.commandLine, true);
    addRow(QStringLiteral("启动时间"),
           sample.startTimeSec > 0 ? formatDateTime(sample.startTimeSec) : QStringLiteral("未知"));
    addRow(QStringLiteral("运行时长"),
           sample.startTimeSec > 0
               ? formatDuration(QDateTime::currentSecsSinceEpoch() - sample.startTimeSec)
               : QStringLiteral("未知"));
    addRow(QStringLiteral("线程数"), QString::number(sample.threadCount));
    addRow(QStringLiteral("句柄数"),
           sample.handleCountKnown ? QString::number(sample.handleCount) : QStringLiteral("未知"));
    addRow(QStringLiteral("GDI / USER 对象"),
           sample.guiResourcesKnown
               ? QStringLiteral("%1 / %2").arg(sample.gdiObjects).arg(sample.userObjects)
               : QStringLiteral("未知"));
    addRow(QStringLiteral("工作集"),
           sample.memoryKnown ? formatBytes(sample.workingSetBytes) : QStringLiteral("未知"));
    addRow(QStringLiteral("峰值工作集"),
           sample.peakWorkingSetBytes > 0 ? formatBytes(sample.peakWorkingSetBytes) : QStringLiteral("未知"));
    addRow(QStringLiteral("私有字节"),
           sample.memoryKnown ? formatBytes(sample.privateBytes) : QStringLiteral("未知"));
    addRow(QStringLiteral("虚拟大小"),
           sample.vmKnown ? formatBytes(sample.virtualSizeBytes) : QStringLiteral("未知"));
    addRow(QStringLiteral("页错误"),
           sample.memoryKnown ? QString::number(sample.pageFaultCount) : QStringLiteral("未知"));
    addRow(QStringLiteral("CPU 占用"),
           sample.cpuKnown ? QStringLiteral("%1%").arg(sample.cpuPercent, 0, 'f', 2) : QStringLiteral("—"));
    addRow(QStringLiteral("进程分类"), processCategoryText(classifyProcess(sample)));
    addRow(QStringLiteral("窗口 / 前台"),
           QStringLiteral("%1 / %2")
               .arg(sample.hasVisibleWindow ? QStringLiteral("有可见窗口") : QStringLiteral("无窗口"),
                    sample.isForeground ? QStringLiteral("前台进程") : QStringLiteral("非前台")));
    addRow(QStringLiteral("线程状态"),
           sample.threadStateKnown
               ? (sample.suspended ? QStringLiteral("全部线程挂起")
                                   : QStringLiteral("正常调度（含 %1 个线程）").arg(sample.threadCount))
               : QStringLiteral("未知"));

    // 磁盘：累计读写 + 具体落在哪个卷 / 物理盘
    addRow(QStringLiteral("磁盘读写（累计）"),
           sample.ioKnown ? QStringLiteral("读 %1 · 写 %2")
                                .arg(formatBytes(sample.ioReadBytes), formatBytes(sample.ioWriteBytes))
                             : QStringLiteral("拒绝访问"));
    addRow(QStringLiteral("磁盘读写速率"),
           sample.ioKnown ? QStringLiteral("累计值；实时速率见进程页“选中进程磁盘”曲线")
                          : QStringLiteral("—"));
    {
        QString location = QStringLiteral("未知");
        if (!sample.path.isEmpty() && !sample.pathDenied) {
            QString root;
            const QString native = QDir::toNativeSeparators(sample.path);
            if (native.size() >= 2 && native.at(1) == QLatin1Char(':'))
                root = native.left(2).toUpper();

            const QVector<VolumeEntry> volumes = queryVolumes();
            for (const VolumeEntry& volume : volumes) {
                if (volume.letter.compare(root, Qt::CaseInsensitive) != 0)
                    continue;
                location = QStringLiteral("%1（%2 · %3 · %4）")
                               .arg(volume.letter,
                                    volume.label.isEmpty() ? QStringLiteral("无卷标") : volume.label,
                                    volume.fileSystem,
                                    volume.driveTypeText);
                if (volume.diskIndex >= 0) {
                    const QVector<PhysicalDiskEntry> disks = queryPhysicalDisks();
                    for (const PhysicalDiskEntry& disk : disks) {
                        if (disk.index != volume.diskIndex)
                            continue;
                        location += QStringLiteral(" · 物理磁盘 #%1 %2（%3）")
                                        .arg(disk.index)
                                        .arg(disk.model, disk.mediaTypeText);
                        break;
                    }
                }
                break;
            }
        }
        addRow(QStringLiteral("镜像所在卷 / 磁盘"), location);
    }

    // 网络：该 PID 的 TCP 连接
    {
        QString error;
        const QVector<TcpConnectionEntry> connections = queryTcpConnections(&error);
        QStringList mine;
        for (const TcpConnectionEntry& entry : connections) {
            if (entry.pid != sample.pid)
                continue;
            mine << QStringLiteral("%1 %2:%3 → %4:%5 [%6]")
                        .arg(entry.protocol)
                        .arg(entry.localAddress)
                        .arg(QString::number(entry.localPort))
                        .arg(entry.remoteAddress)
                        .arg(QString::number(entry.remotePort))
                        .arg(entry.state);
            if (mine.size() >= 6)
                break;
        }
        addRow(QStringLiteral("网络（TCP）"),
               mine.isEmpty() ? QStringLiteral("无连接") : mine.join(QLatin1Char('\n')));
    }

    // 数字签名
    {
        const SignatureResult signature = verifyFileSignature(sample.path);
        QString text = signature.detail;
        if (!signature.signer.isEmpty())
            text += QStringLiteral(" · 签名者：%1").arg(signature.signer);
        addRow(QStringLiteral("数字签名"), text);
    }
    addRow(QStringLiteral("访问权限"), sample.accessDenied ? QStringLiteral("受限制（拒绝访问）")
                                                          : QStringLiteral("可读取精细信息"));
    addRow(QStringLiteral("保护判断"), m_protectionReason.isEmpty() ? QStringLiteral("未命中保护规则")
                                                                   : m_protectionReason);
    addRow(QStringLiteral("系统关键"), yesNo(m_critical));
    addRow(QStringLiteral("PPL"), yesNo(sample.isProtected));
    addRow(QStringLiteral("会话进程"), sample.pid == GetCurrentProcessId() ? QStringLiteral("是（本程序）")
                                                                          : QStringLiteral("否"));

    formHost->setLayout(form);
    scroll->setWidget(formHost);
    pageLayout->addWidget(scroll, 1);
    return page;
}

QWidget* ProcessDetailDialog::buildModulePage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* bar = new QWidget(page);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(8);

    auto* refresh = new QPushButton(QStringLiteral("重新枚举模块"), bar);
    refresh->setCursor(Qt::PointingHandCursor);
    auto* unload = new QPushButton(QStringLiteral("卸载选中模块"), bar);
    unload->setProperty("danger", true);
    unload->setCursor(Qt::PointingHandCursor);
    auto* dump = new QPushButton(QStringLiteral("复制模块列表"), bar);
    dump->setCursor(Qt::PointingHandCursor);
    barLayout->addWidget(refresh);
    barLayout->addWidget(unload);
    barLayout->addWidget(dump);
    barLayout->addStretch(1);
    layout->addWidget(bar);

    m_moduleSummary = new QLabel(QStringLiteral("尚未枚举。"), page);
    m_moduleSummary->setObjectName(QStringLiteral("HintText"));
    m_moduleSummary->setWordWrap(true);
    layout->addWidget(m_moduleSummary);

    m_modules = makeTable(page, { QStringLiteral("模块"), QStringLiteral("基址"), QStringLiteral("大小"),
                                  QStringLiteral("路径") });
    layout->addWidget(m_modules, 1);

    layout->addWidget(new QLabel(QStringLiteral("卸载走 CreateRemoteThread → 目标进程 kernel32!FreeLibrary(base)："
                                                "被系统或其他模块引用的模块不会被真正卸载，返回值会如实显示。"),
                                 page));

    connect(refresh, &QPushButton::clicked, this, &ProcessDetailDialog::refreshModules);
    connect(unload, &QPushButton::clicked, this, &ProcessDetailDialog::unloadSelectedModule);
    connect(dump, &QPushButton::clicked, this, [this]() {
        QStringList lines;
        for (int row = 0; row < m_modules->rowCount(); ++row) {
            lines << QStringLiteral("%1 | %2 | %3")
                         .arg(m_modules->item(row, 0) ? m_modules->item(row, 0)->text() : QString(),
                              m_modules->item(row, 1) ? m_modules->item(row, 1)->text() : QString(),
                              m_modules->item(row, 3) ? m_modules->item(row, 3)->text() : QString());
        }
        QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    });

    refreshModules();
    return page;
}

void ProcessDetailDialog::refreshModules()
{
    QString error;
    const QVector<RemoteModule> modules = enumerateRemoteModules(m_sample.pid, &error);

    m_modules->setRowCount(modules.size());
    for (int row = 0; row < modules.size(); ++row) {
        const RemoteModule& module = modules.at(row);
        m_modules->setItem(row, 0, new QTableWidgetItem(module.name));
        m_modules->setItem(row, 1, new QTableWidgetItem(QStringLiteral("0x%1").arg(module.base, 0, 16)));
        m_modules->setItem(row, 2, new QTableWidgetItem(formatBytes(module.size)));
        m_modules->setItem(row, 3, new QTableWidgetItem(module.path));
    }
    m_modules->setColumnWidth(0, 200);
    m_modules->setColumnWidth(1, 130);
    m_modules->setColumnWidth(2, 90);

    m_moduleSummary->setText(error.isEmpty()
                                 ? QStringLiteral("共 %1 个模块（含系统 DLL）").arg(modules.size())
                                 : QStringLiteral("枚举失败：%1").arg(error));
}

void ProcessDetailDialog::unloadSelectedModule()
{
    const int row = m_modules->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("卸载模块"), QStringLiteral("请先选择一个模块。"));
        return;
    }
    const QString name = m_modules->item(row, 0) ? m_modules->item(row, 0)->text() : QString();
    bool ok = false;
    const quint64 base = m_modules->item(row, 1)
                             ? m_modules->item(row, 1)->text().mid(2).toULongLong(&ok, 16)
                             : 0;
    if (!ok || base == 0)
        return;

    if (QMessageBox::question(this, QStringLiteral("卸载模块"),
                              QStringLiteral("将在 PID %1 里调用 FreeLibrary 卸载 %2（基址 0x%3）。\n"
                                             "卸载正在使用的 DLL 会让目标进程崩溃。继续？")
                                  .arg(m_sample.pid)
                                  .arg(name)
                                  .arg(base, 0, 16))
        != QMessageBox::Yes)
        return;

    QString error;
    const bool success = unloadRemoteModule(m_sample.pid, base, &error);
    AuditLog::instance().record(QStringLiteral("process-unload-module"), m_sample.pid, name, success, 0,
                                success ? QStringLiteral("FreeLibrary 成功") : error);
    if (success)
        m_moduleSummary->setText(QStringLiteral("已卸载 %1").arg(name));
    else
        QMessageBox::warning(this, QStringLiteral("卸载模块"), error);
    refreshModules();
}

QWidget* ProcessDetailDialog::buildTokenPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* bar = new QWidget(page);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(8);
    auto* refresh = new QPushButton(QStringLiteral("重新读取令牌"), bar);
    refresh->setCursor(Qt::PointingHandCursor);
    barLayout->addWidget(refresh);
    barLayout->addStretch(1);
    layout->addWidget(bar);

    m_tokenSummary = new QLabel(QStringLiteral("尚未读取。"), page);
    m_tokenSummary->setObjectName(QStringLiteral("HintText"));
    m_tokenSummary->setWordWrap(true);
    layout->addWidget(m_tokenSummary);

    m_tokenText = new QPlainTextEdit(page);
    m_tokenText->setReadOnly(true);
    m_tokenText->setMaximumHeight(150);
    QFont mono = m_tokenText->font();
    mono.setFamily(QStringLiteral("Consolas"));
    m_tokenText->setFont(mono);
    layout->addWidget(m_tokenText);

    m_privileges = makeTable(page, { QStringLiteral("特权"), QStringLiteral("状态") });
    layout->addWidget(m_privileges, 1);

    connect(refresh, &QPushButton::clicked, this, &ProcessDetailDialog::refreshToken);
    refreshToken();
    return page;
}

void ProcessDetailDialog::refreshToken()
{
    const TokenInfo info = queryProcessToken(m_sample.pid);
    m_tokenSummary->setText(info.ok ? info.message : QStringLiteral("读取失败：%1").arg(info.message));
    if (!info.ok) {
        m_tokenText->clear();
        m_privileges->setRowCount(0);
        return;
    }

    m_tokenText->setPlainText(QStringLiteral("用户：%1\nSID：%2\n完整性级别：%3\n提升状态：%4（%5）\n"
                                             "令牌类型：%6\n会话 ID：%7\n用户组：%8")
                                  .arg(info.user, info.sid, info.integrity, info.elevation, info.elevationType,
                                       info.tokenType, info.sessionId)
                                  .arg(info.groupCount));

    m_privileges->setRowCount(info.privileges.size());
    for (int row = 0; row < info.privileges.size(); ++row) {
        const QString entry = info.privileges.at(row);
        const int index = entry.lastIndexOf(QStringLiteral("（"));
        const QString name = index > 0 ? entry.left(index) : entry;
        const QString state = index > 0 ? entry.mid(index + 1).chopped(1) : QStringLiteral("—");
        m_privileges->setItem(row, 0, new QTableWidgetItem(name));
        m_privileges->setItem(row, 1, new QTableWidgetItem(state));
    }
    m_privileges->setColumnWidth(0, 320);
}

QWidget* ProcessDetailDialog::buildPebPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 8, 0, 0);
    layout->setSpacing(8);

    auto* bar = new QWidget(page);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(8);
    auto* refresh = new QPushButton(QStringLiteral("重新读取 PEB"), bar);
    refresh->setCursor(Qt::PointingHandCursor);
    auto* debugOn = new QPushButton(QStringLiteral("置 BeingDebugged = 1"), bar);
    debugOn->setProperty("danger", true);
    debugOn->setCursor(Qt::PointingHandCursor);
    auto* debugOff = new QPushButton(QStringLiteral("清 BeingDebugged = 0"), bar);
    debugOff->setCursor(Qt::PointingHandCursor);
    auto* memory = new QPushButton(QStringLiteral("在内存编辑器打开 PEB"), bar);
    memory->setCursor(Qt::PointingHandCursor);
    barLayout->addWidget(refresh);
    barLayout->addWidget(debugOn);
    barLayout->addWidget(debugOff);
    barLayout->addWidget(memory);
    barLayout->addStretch(1);
    layout->addWidget(bar);

    m_pebSummary = new QLabel(QStringLiteral("尚未读取。"), page);
    m_pebSummary->setObjectName(QStringLiteral("HintText"));
    m_pebSummary->setWordWrap(true);
    layout->addWidget(m_pebSummary);

    m_pebText = new QPlainTextEdit(page);
    m_pebText->setReadOnly(true);
    QFont mono = m_pebText->font();
    mono.setFamily(QStringLiteral("Consolas"));
    m_pebText->setFont(mono);
    layout->addWidget(m_pebText, 1);
    layout->addWidget(new QLabel(QStringLiteral("PEB 字段读的是 x64 布局（BeingDebugged +0x02、ImageBaseAddress +0x10、"
                                                "Ldr +0x18、ProcessParameters +0x20、CommandLine +0x70）。"
                                                "写入需要 PROCESS_VM_WRITE，受保护进程会被拒绝。"),
                                 page));

    connect(refresh, &QPushButton::clicked, this, &ProcessDetailDialog::refreshPeb);
    connect(debugOn, &QPushButton::clicked, this, [this]() { toggleBeingDebugged(); });
    connect(debugOff, &QPushButton::clicked, this, [this]() { toggleBeingDebugged(); });
    connect(memory, &QPushButton::clicked, this, &ProcessDetailDialog::openPebInMemoryEditor);

    refreshPeb();
    return page;
}

void ProcessDetailDialog::refreshPeb()
{
    const PebInfo info = queryProcessPeb(m_sample.pid);
    m_pebSummary->setText(info.ok ? info.message : QStringLiteral("读取失败：%1").arg(info.message));
    if (!info.ok) {
        m_pebText->clear();
        m_pebBaseText.clear();
        return;
    }

    m_pebBaseText = QStringLiteral("0x%1").arg(info.pebBase, 0, 16);
    m_pebText->setPlainText(QStringLiteral("PEB 基址：0x%1\n镜像基址：0x%2\nPEB->Ldr：0x%3\n"
                                           "ProcessParameters：0x%4\nCommandLine 缓冲：0x%5（%6 字节）\n"
                                           "BeingDebugged：%7\n\n命令行：%8")
                                .arg(info.pebBase, 0, 16)
                                .arg(info.imageBase, 0, 16)
                                .arg(info.ldr, 0, 16)
                                .arg(info.processParameters, 0, 16)
                                .arg(info.commandLineBuffer, 0, 16)
                                .arg(info.commandLineLength)
                                .arg(info.beingDebugged)
                                .arg(info.commandLine.isEmpty() ? QStringLiteral("（读不到）") : info.commandLine));
}

void ProcessDetailDialog::toggleBeingDebugged()
{
    auto* button = qobject_cast<QPushButton*>(sender());
    const bool want = button && button->text().contains(QStringLiteral("= 1"));
    if (QMessageBox::question(this, QStringLiteral("修改 PEB"),
                              QStringLiteral("%1 目标进程 PEB->BeingDebugged 为 %2？\n"
                                             "这会让目标以为自己在被调试（或反过来），可被反调试逻辑察觉。")
                                  .arg(want ? QStringLiteral("把") : QStringLiteral("把"))
                                  .arg(want ? QStringLiteral("1") : QStringLiteral("0")))
        != QMessageBox::Yes)
        return;

    QString error;
    const bool ok = setProcessPebBeingDebugged(m_sample.pid, want, &error);
    AuditLog::instance().record(QStringLiteral("process-peb-write"), m_sample.pid,
                                QStringLiteral("BeingDebugged=%1").arg(want ? 1 : 0), ok, 0,
                                ok ? QStringLiteral("写入成功") : error);
    if (!ok)
        QMessageBox::warning(this, QStringLiteral("修改 PEB"), error);
    refreshPeb();
}

void ProcessDetailDialog::openPebInMemoryEditor()
{
    if (m_pebBaseText.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("内存编辑器"), QStringLiteral("还没有读到 PEB 地址。"));
        return;
    }
    auto* dialog = new MemoryEditorDialog(m_sample.pid, m_sample.name, true, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

QString ProcessDetailDialog::buildPlainText() const
{
    QStringList lines;
    lines << QStringLiteral("进程：%1（PID %2）").arg(m_sample.name).arg(m_sample.pid);
    lines << QStringLiteral("父进程：%1").arg(m_sample.ppid);
    lines << QStringLiteral("架构：%1").arg(m_sample.architecture);
    lines << QStringLiteral("完整性：%1").arg(integrityLevelText(m_sample.integrity));
    lines << QStringLiteral("用户：%1").arg(m_sample.userName);
    lines << QStringLiteral("路径：%1").arg(m_sample.path);
    lines << QStringLiteral("命令行：%1").arg(m_sample.commandLine);
    lines << QStringLiteral("启动时间：%1").arg(formatDateTime(m_sample.startTimeSec));
    lines << QStringLiteral("线程/句柄：%1 / %2").arg(m_sample.threadCount).arg(m_sample.handleCount);
    lines << QStringLiteral("工作集：%1").arg(formatBytes(m_sample.workingSetBytes));
    lines << QStringLiteral("私有字节：%1").arg(formatBytes(m_sample.privateBytes));
    lines << QStringLiteral("CPU：%1%").arg(m_sample.cpuPercent, 0, 'f', 2);
    lines << QStringLiteral("分类：%1").arg(processCategoryText(classifyProcess(m_sample)));
    lines << QStringLiteral("磁盘累计读/写：%1 / %2")
                 .arg(formatBytes(m_sample.ioReadBytes), formatBytes(m_sample.ioWriteBytes));
    lines << QStringLiteral("保护判断：%1").arg(m_protectionReason.isEmpty() ? QStringLiteral("无")
                                                                           : m_protectionReason);
    lines << QStringLiteral("系统关键：%1").arg(yesNo(m_critical));
    if (m_pebText)
        lines << QStringLiteral("PEB：\n%1").arg(m_pebText->toPlainText());
    if (m_tokenText)
        lines << QStringLiteral("令牌：\n%1").arg(m_tokenText->toPlainText());
    return lines.join(QLatin1Char('\n'));
}

} // namespace Sn
