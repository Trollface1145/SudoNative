#include "UI/MemoryEditorDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <windows.h>

#include "Core/AuditLog.h"
#include "Core/RemoteHook.h"
#include "Core/Types.h"
#include "UI/HexEditView.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

constexpr quint64 kMaxViewBytes = 16384;

QString hexOffset(quint64 value, int width)
{
    return QStringLiteral("%1").arg(value, width, 16, QLatin1Char('0')).toUpper();
}

} // namespace

MemoryEditorDialog::MemoryEditorDialog(quint32 pid, const QString& processName, bool fullMode, QWidget* parent)
    : QDialog(parent)
    , m_pid(pid)
    , m_processName(processName)
    , m_fullMode(fullMode)
{
    setWindowTitle(QStringLiteral("内存编辑 · %1（PID %2）").arg(processName).arg(pid));
    resize(1040, 680);
    buildUi();
    openTarget();
    enumerateRegions();
}

MemoryEditorDialog::~MemoryEditorDialog()
{
    if (m_handle)
        CloseHandle(static_cast<HANDLE>(m_handle));
}

void MemoryEditorDialog::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 12);
    root->setSpacing(9);

    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    m_targetLabel = new QLabel(this);
    m_targetLabel->setObjectName(QStringLiteral("CardTitle"));
    header->addWidget(m_targetLabel);
    header->addStretch(1);

    auto* enumButton = new QPushButton(QStringLiteral("枚举区域"), this);
    enumButton->setCursor(Qt::PointingHandCursor);
    header->addWidget(enumButton);

    auto* reloadButton = new QPushButton(QStringLiteral("重载当前区域"), this);
    reloadButton->setCursor(Qt::PointingHandCursor);
    header->addWidget(reloadButton);
    root->addLayout(header);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("HintText"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setText(QStringLiteral("%1 · 纯用户态访问（VirtualQueryEx / ReadProcessMemory / WriteProcessMemory），不改内核。")
                               .arg(m_fullMode ? QStringLiteral("完全模式：可直接在十六进制视图上改字节")
                                               : QStringLiteral("保护模式：只读，写入被拒绝")));
    root->addWidget(m_statusLabel);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    m_regionTable = new QTableWidget(splitter);
    m_regionTable->setColumnCount(5);
    m_regionTable->setHorizontalHeaderLabels({ QStringLiteral("基址"), QStringLiteral("大小"),
                                               QStringLiteral("类型"), QStringLiteral("状态"),
                                               QStringLiteral("保护") });
    m_regionTable->verticalHeader()->setVisible(false);
    m_regionTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_regionTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_regionTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_regionTable->setAlternatingRowColors(true);
    m_regionTable->setShowGrid(false);
    m_regionTable->horizontalHeader()->setStretchLastSection(true);
    m_regionTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_regionTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_regionTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_regionTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    m_regionTable->setColumnWidth(2, 64);
    m_regionTable->setColumnWidth(3, 62);
    m_regionTable->setMinimumWidth(400);
    splitter->addWidget(m_regionTable);

    auto* right = new QWidget(splitter);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(7);

    auto* tools = new QHBoxLayout;
    tools->setSpacing(8);
    auto* offsetEdit = new QLineEdit(right);
    offsetEdit->setObjectName(QStringLiteral("offsetEdit"));
    offsetEdit->setPlaceholderText(QStringLiteral("偏移（十进制或 0x...）"));
    offsetEdit->setMaximumWidth(190);
    tools->addWidget(offsetEdit);
    auto* jumpButton = new QPushButton(QStringLiteral("跳转"), right);
    jumpButton->setCursor(Qt::PointingHandCursor);
    tools->addWidget(jumpButton);
    tools->addStretch(1);

    m_pendingLabel = new QLabel(QStringLiteral("改动 0 字节"), right);
    m_pendingLabel->setToolTip(QStringLiteral("改过的字节在视图里显示为黄色，写盘前只存在于本窗口"));
    tools->addWidget(m_pendingLabel);

    m_saveButton = new QPushButton(QStringLiteral("保存副本…"), right);
    m_saveButton->setCursor(Qt::PointingHandCursor);
    m_saveButton->setToolTip(QStringLiteral("把当前页导出成本地 .bin（不写目标进程）"));
    tools->addWidget(m_saveButton);

    m_applyButton = new QPushButton(QStringLiteral("保存并重载"), right);
    m_applyButton->setCursor(Qt::PointingHandCursor);
    m_applyButton->setToolTip(QStringLiteral("把改动写入目标进程，成功后立即回读并刷新视图"));
    tools->addWidget(m_applyButton);
    rightLayout->addLayout(tools);

    // 模块枚举 + 内存查找
    auto* tools2 = new QHBoxLayout;
    tools2->setSpacing(8);
    m_moduleBox = new QComboBox(right);
    m_moduleBox->setMinimumWidth(220);
    m_moduleBox->setToolTip(QStringLiteral("目标进程已加载的模块，选中后跳到该模块基址"));
    tools2->addWidget(m_moduleBox);
    auto* moduleJump = new QPushButton(QStringLiteral("跳到模块"), right);
    moduleJump->setCursor(Qt::PointingHandCursor);
    tools2->addWidget(moduleJump);

    m_searchEdit = new QLineEdit(right);
    m_searchEdit->setPlaceholderText(QStringLiteral("查找：十六进制（48 65 6C）或文本"));
    tools2->addWidget(m_searchEdit, 1);

    m_searchType = new QComboBox(right);
    m_searchType->addItem(QStringLiteral("Hex"), QStringLiteral("hex"));
    m_searchType->addItem(QStringLiteral("文本 UTF-8"), QStringLiteral("text"));
    m_searchType->addItem(QStringLiteral("文本 UTF-16LE"), QStringLiteral("utf16"));
    tools2->addWidget(m_searchType);

    auto* findButton = new QPushButton(QStringLiteral("查找下一个"), right);
    findButton->setCursor(Qt::PointingHandCursor);
    tools2->addWidget(findButton);
    rightLayout->addLayout(tools2);

    m_hexView = new HexEditView(right);
    rightLayout->addWidget(m_hexView, 1);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 5);
    root->addWidget(splitter, 1);

    auto* buttons = new QDialogButtonBox(this);
    auto* copyButton = buttons->addButton(QStringLiteral("复制当前页"), QDialogButtonBox::ActionRole);
    copyButton->setCursor(Qt::PointingHandCursor);
    auto* closeButton = buttons->addButton(QStringLiteral("关闭"), QDialogButtonBox::AcceptRole);
    closeButton->setProperty("accent", true);
    root->addWidget(buttons);

    connect(enumButton, &QPushButton::clicked, this, &MemoryEditorDialog::enumerateRegions);
    connect(moduleJump, &QPushButton::clicked, this, &MemoryEditorDialog::jumpToModule);
    connect(findButton, &QPushButton::clicked, this, &MemoryEditorDialog::searchMemory);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &MemoryEditorDialog::searchMemory);
    connect(reloadButton, &QPushButton::clicked, this, &MemoryEditorDialog::refreshHexView);
    connect(jumpButton, &QPushButton::clicked, this, &MemoryEditorDialog::jumpToOffset);
    connect(offsetEdit, &QLineEdit::returnPressed, this, &MemoryEditorDialog::jumpToOffset);
    connect(m_applyButton, &QPushButton::clicked, this, &MemoryEditorDialog::applyPendingEdits);
    connect(m_saveButton, &QPushButton::clicked, this, &MemoryEditorDialog::saveDump);
    connect(copyButton, &QPushButton::clicked, this, &MemoryEditorDialog::copyPage);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_hexView, &HexEditView::pendingChanged, this, &MemoryEditorDialog::updatePendingState);
    connect(m_regionTable, &QTableWidget::currentCellChanged, this, [this](int row, int, int, int) {
        if (row < 0 || row >= m_regions.size())
            return;
        if (m_selectedRegion == row)
            return;
        if (m_hexView->pendingCount() > 0) {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("有未写入的改动"),
                QStringLiteral("当前页面还有 %1 个改过的字节没有写入目标进程。\n切换区域会丢弃这些改动，继续？")
                    .arg(m_hexView->pendingCount()),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) {
                m_regionTable->blockSignals(true);
                m_regionTable->setCurrentCell(m_selectedRegion, 0);
                m_regionTable->blockSignals(false);
                return;
            }
            m_hexView->revertAll();
        }
        m_selectedRegion = row;
        m_viewBase = m_regions.at(row).base;
        reloadFromTarget();
    });

    m_applyButton->setEnabled(m_fullMode);
    updatePendingState(0);
}

void MemoryEditorDialog::openTarget()
{
    if (m_handle) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
    const DWORD access = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION;
    m_handle = OpenProcess(access, FALSE, m_pid);
    if (!m_handle)
        m_handle = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, m_pid);

    m_targetLabel->setText(QStringLiteral("%1（PID %2）· %3")
                               .arg(m_processName)
                               .arg(m_pid)
                               .arg(m_handle ? QStringLiteral("句柄已打开")
                                             : QStringLiteral("无法打开进程：")
                                                   + win32ErrorText(GetLastError())));
}

bool MemoryEditorDialog::ensureReadable()
{
    if (!m_handle) {
        openTarget();
        return m_handle != nullptr;
    }
    return true;
}

bool MemoryEditorDialog::ensureWritable()
{
    if (!m_fullMode) {
        QMessageBox::warning(this, QStringLiteral("保护模式"),
                             QStringLiteral("当前是保护模式（只读），内存写入已拒绝。\n"
                                            "需要写入请在菜单里切换到完全模式后重开本窗口。"));
        return false;
    }
    if (!m_handle)
        openTarget();
    return m_handle != nullptr;
}

void MemoryEditorDialog::enumerateRegions()
{
    if (m_hexView->pendingCount() > 0) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("有未写入的改动"),
            QStringLiteral("重新枚举会丢弃 %1 个未写入的改动，继续？").arg(m_hexView->pendingCount()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        m_hexView->revertAll();
    }

    m_regions.clear();
    m_regionTable->setRowCount(0);
    if (!ensureReadable()) {
        m_statusLabel->setText(QStringLiteral("无法打开进程，内存枚举失败：%1").arg(win32ErrorText(GetLastError())));
        AuditLog::instance().record(QStringLiteral("mem-enum"), m_pid, m_processName, false, GetLastError());
        return;
    }

    MEMORY_BASIC_INFORMATION info{};
    quint64 address = 0;
    const quint64 limit = sizeof(void*) >= 8 ? 0x00007FFFFFFE0000ULL : 0x7FFF0000ULL;
    int guard = 0;
    int scanned = 0;
    while (address < limit && guard++ < 200000) {
        const SIZE_T result = VirtualQueryEx(static_cast<HANDLE>(m_handle),
                                             reinterpret_cast<LPCVOID>(static_cast<ULONG_PTR>(address)),
                                             &info, sizeof(info));
        if (result == 0)
            break;
        Region region;
        region.base = reinterpret_cast<quint64>(info.BaseAddress);
        region.size = static_cast<quint64>(info.RegionSize);
        region.protect = info.Protect;
        region.state = info.State;
        region.type = info.Type;
        if (region.size == 0)
            break;
        ++scanned;
        // 空闲区没有可读内容，跳过（64 位进程的空闲块数量极多，全列会把窗口拖死）
        if (region.state != MEM_FREE && m_regions.size() < 20000)
            m_regions.append(region);
        const quint64 next = region.base + region.size;
        if (next <= address)
            break;
        address = next;
    }

    m_regionTable->setRowCount(m_regions.size());
    for (int row = 0; row < m_regions.size(); ++row) {
        const Region& region = m_regions.at(row);
        auto setItem = [this, row](int column, const QString& text, Qt::Alignment align) {
            auto* item = new QTableWidgetItem(text);
            item->setTextAlignment(align | Qt::AlignVCenter);
            m_regionTable->setItem(row, column, item);
        };
        setItem(0, QStringLiteral("0x") + hexOffset(region.base, 12), Qt::AlignLeft);
        setItem(1, formatBytes(region.size), Qt::AlignRight);
        setItem(2, typeText(region.type), Qt::AlignLeft);
        setItem(3, stateText(region.state), Qt::AlignLeft);
        setItem(4, protectionText(region.protect), Qt::AlignLeft);
    }

    m_statusLabel->setText(QStringLiteral("扫描 %1 个区域，列出 %2 个已提交/保留区域（空闲区已跳过）。选中一行读取前 16 KB，可直接在上面改字节。")
                               .arg(scanned)
                               .arg(m_regions.size()));
    AuditLog::instance().record(QStringLiteral("mem-enum"), m_pid, m_processName, true, 0,
                                QStringLiteral("regions=%1 scanned=%2").arg(m_regions.size()).arg(scanned));

    m_selectedRegion = -1;
    if (!m_regions.isEmpty())
        m_regionTable->selectRow(0);

    refreshModuleList();
}

void MemoryEditorDialog::refreshModuleList()
{
    m_moduleBox->clear();
    QString error;
    const QVector<RemoteModule> modules = enumerateRemoteModules(m_pid, &error);
    if (modules.isEmpty()) {
        m_moduleBox->addItem(QStringLiteral("（枚举失败：%1）").arg(error.isEmpty() ? QStringLiteral("无模块")
                                                                                  : error), 0);
        return;
    }
    for (const RemoteModule& module : modules) {
        m_moduleBox->addItem(QStringLiteral("%1 @ 0x%2").arg(module.name).arg(module.base, 0, 16), module.base);
    }
}

void MemoryEditorDialog::jumpToModule()
{
    const quint64 base = m_moduleBox->currentData().toULongLong();
    if (base == 0) {
        m_statusLabel->setText(QStringLiteral("没有可跳转的模块。"));
        return;
    }
    locateAddress(base);
}

void MemoryEditorDialog::locateAddress(quint64 address)
{
    int index = -1;
    for (int i = 0; i < m_regions.size(); ++i) {
        const Region& region = m_regions.at(i);
        if (address >= region.base && address < region.base + region.size) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        m_statusLabel->setText(QStringLiteral("地址 0x%1 不在已提交区域里（可能未映射）。")
                                   .arg(hexOffset(address, 12)));
        return;
    }
    if (m_hexView->pendingCount() > 0)
        m_hexView->revertAll();

    m_regionTable->blockSignals(true);
    m_regionTable->setCurrentCell(index, 0);
    m_regionTable->blockSignals(false);
    m_selectedRegion = index;
    m_viewBase = address;
    reloadFromTarget();
}

void MemoryEditorDialog::searchMemory()
{
    const QString text = m_searchEdit->text().trimmed();
    if (text.isEmpty()) {
        m_statusLabel->setText(QStringLiteral("请先输入要查找的内容。"));
        return;
    }

    const QString kind = m_searchType->currentData().toString();
    QByteArray needle;
    if (kind == QStringLiteral("text"))
        needle = text.toUtf8();
    else if (kind == QStringLiteral("utf16"))
        needle = text.toUtf8().isEmpty() ? QByteArray()
                                          : QByteArray(reinterpret_cast<const char*>(text.utf16()),
                                                       text.size() * 2);
    else {
        needle = parseHexBytes(text, nullptr);
        if (needle.isEmpty()) {
            m_statusLabel->setText(QStringLiteral("十六进制格式无效：%1").arg(text));
            return;
        }
    }
    if (needle.isEmpty())
        return;

    if (!ensureReadable())
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const quint64 start = m_lastSearchHit;
    quint64 found = 0;
    int scannedRegions = 0;
    const quint64 maxScanBytes = 256ULL * 1024 * 1024;
    quint64 scannedBytes = 0;

    for (const Region& region : m_regions) {
        if (scannedBytes > maxScanBytes)
            break;
        if (region.state != MEM_COMMIT)
            continue;
        if (region.protect & (PAGE_NOACCESS | PAGE_GUARD))
            continue;
        if (region.size == 0 || region.size > 64ULL * 1024 * 1024)
            continue;

        QByteArray buffer(static_cast<int>(region.size), 0);
        SIZE_T read = 0;
        if (!ReadProcessMemory(static_cast<HANDLE>(m_handle),
                               reinterpret_cast<LPCVOID>(static_cast<ULONG_PTR>(region.base)), buffer.data(),
                               static_cast<SIZE_T>(region.size), &read)
            || read == 0)
            continue;
        buffer.resize(static_cast<int>(read));
        scannedBytes += read;
        ++scannedRegions;

        int from = 0;
        if (start > region.base && start < region.base + region.size)
            from = static_cast<int>(start - region.base);
        const int hit = buffer.indexOf(needle, from);
        if (hit >= 0) {
            found = region.base + static_cast<quint64>(hit);
            break;
        }
    }
    QApplication::restoreOverrideCursor();

    if (found == 0 && start != 0) {
        // 从上次命中之后继续没找到，回头从 0 再扫一次（环形查找）
        m_lastSearchHit = 0;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        for (const Region& region : m_regions) {
            if (region.state != MEM_COMMIT || (region.protect & (PAGE_NOACCESS | PAGE_GUARD)))
                continue;
            if (region.size == 0 || region.size > 64ULL * 1024 * 1024)
                continue;
            QByteArray buffer(static_cast<int>(region.size), 0);
            SIZE_T read = 0;
            if (!ReadProcessMemory(static_cast<HANDLE>(m_handle),
                                   reinterpret_cast<LPCVOID>(static_cast<ULONG_PTR>(region.base)), buffer.data(),
                                   static_cast<SIZE_T>(region.size), &read)
                || read == 0)
                continue;
            buffer.resize(static_cast<int>(read));
            const int hit = buffer.indexOf(needle, 0);
            if (hit >= 0) {
                found = region.base + static_cast<quint64>(hit);
                break;
            }
        }
        QApplication::restoreOverrideCursor();
    }

    if (found == 0) {
        m_statusLabel->setText(QStringLiteral("没有找到（扫描 %1 个区域、%2 MB，单区域上限 64 MB）。")
                                   .arg(scannedRegions)
                                   .arg(scannedBytes / (1024 * 1024)));
        AuditLog::instance().record(QStringLiteral("mem-search"), m_pid, m_processName, false, 0,
                                    QStringLiteral("needle=%1").arg(text));
        return;
    }

    m_lastSearchHit = found + 1;
    m_statusLabel->setText(QStringLiteral("命中 0x%1（%2 字节）。").arg(hexOffset(found, 12)).arg(needle.size()));
    AuditLog::instance().record(QStringLiteral("mem-search"), m_pid, m_processName, true, 0,
                                QStringLiteral("hit=0x%1").arg(hexOffset(found, 12)));
    locateAddress(found);
}

void MemoryEditorDialog::reloadFromTarget()
{
    m_buffer.clear();
    if (m_selectedRegion < 0 || m_selectedRegion >= m_regions.size()) {
        m_hexView->setData(QByteArray(), 0);
        return;
    }
    if (!ensureReadable())
        return;

    const Region& region = m_regions.at(m_selectedRegion);
    if (m_viewBase < region.base || m_viewBase >= region.base + region.size)
        m_viewBase = region.base;
    const quint64 available = region.base + region.size - m_viewBase;
    m_viewSize = qMin<quint64>(available, kMaxViewBytes);
    if (m_viewSize == 0) {
        m_hexView->setData(QByteArray(), m_viewBase);
        return;
    }

    QByteArray buffer;
    buffer.resize(static_cast<int>(m_viewSize));
    SIZE_T read = 0;
    if (!ReadProcessMemory(static_cast<HANDLE>(m_handle),
                           reinterpret_cast<LPCVOID>(static_cast<ULONG_PTR>(m_viewBase)),
                           buffer.data(), static_cast<SIZE_T>(m_viewSize), &read) || read == 0) {
        m_hexView->setData(QByteArray(), m_viewBase);
        m_statusLabel->setText(QStringLiteral("读取失败：%1（该区域可能不可读）").arg(win32ErrorText(GetLastError())));
        AuditLog::instance().record(QStringLiteral("mem-read"), m_pid, m_processName, false, GetLastError(),
                                    QStringLiteral("base=0x%1").arg(hexOffset(m_viewBase, 12)));
        return;
    }
    buffer.resize(static_cast<int>(read));
    m_buffer = buffer;
    m_hexView->setData(m_buffer, m_viewBase);
    AuditLog::instance().record(QStringLiteral("mem-read"), m_pid, m_processName, true, 0,
                                QStringLiteral("base=0x%1 size=%2").arg(hexOffset(m_viewBase, 12)).arg(read));
}

void MemoryEditorDialog::refreshHexView()
{
    if (m_hexView->pendingCount() > 0) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("有未写入的改动"),
            QStringLiteral("重载会丢弃 %1 个未写入的改动，继续？").arg(m_hexView->pendingCount()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        m_hexView->revertAll();
    }
    reloadFromTarget();
    if (!m_buffer.isEmpty())
        m_statusLabel->setText(QStringLiteral("已重载当前区域 %1 字节（基址 0x%2）。")
                                   .arg(m_buffer.size())
                                   .arg(hexOffset(m_viewBase, 12)));
}

void MemoryEditorDialog::jumpToOffset()
{
    if (m_selectedRegion < 0 || m_selectedRegion >= m_regions.size())
        return;
    auto* edit = findChild<QLineEdit*>(QStringLiteral("offsetEdit"));
    if (!edit)
        return;
    bool ok = false;
    const QString text = edit->text().trimmed();
    const quint64 value = text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
                              ? text.mid(2).toULongLong(&ok, 16)
                              : text.toULongLong(&ok, 10);
    if (!ok) {
        m_statusLabel->setText(QStringLiteral("偏移格式无效：%1").arg(text));
        return;
    }
    const Region& region = m_regions.at(m_selectedRegion);
    if (value >= region.size) {
        m_statusLabel->setText(QStringLiteral("偏移超出该区域大小（%1 字节）").arg(region.size));
        return;
    }
    if (m_hexView->pendingCount() > 0)
        m_hexView->revertAll();
    m_viewBase = region.base + value;
    reloadFromTarget();
}

void MemoryEditorDialog::updatePendingState(int count)
{
    m_pendingLabel->setText(count > 0 ? QStringLiteral("改动 %1 字节（未写入）").arg(count)
                                      : QStringLiteral("改动 0 字节"));
    const QString color = count > 0 ? Theme::warning().name() : Theme::textSecondary().name();
    m_pendingLabel->setStyleSheet(QStringLiteral("color:%1;").arg(color));
    if (m_applyButton) {
        m_applyButton->setEnabled(m_fullMode && m_selectedRegion >= 0);
        // 没改动时按钮走普通样式（等价于“重载并校验”），有改动才标成危险动作
        if (m_applyButton->property("danger").toBool() != (count > 0)) {
            m_applyButton->setProperty("danger", count > 0);
            m_applyButton->style()->unpolish(m_applyButton);
            m_applyButton->style()->polish(m_applyButton);
            m_applyButton->update();
        }
    }
}

void MemoryEditorDialog::applyPendingEdits()
{
    if (!ensureWritable())
        return;
    if (m_selectedRegion < 0 || m_selectedRegion >= m_regions.size()) {
        m_statusLabel->setText(QStringLiteral("请先枚举并选中一个内存区域。"));
        return;
    }

    const auto pending = m_hexView->pendingBytes();
    if (pending.isEmpty()) {
        reloadFromTarget();
        m_statusLabel->setText(QStringLiteral("没有改动，已按目标进程最新内容重载当前区域。"));
        return;
    }

    const auto answer = QMessageBox::warning(
        this, QStringLiteral("确认写入内存"),
        QStringLiteral("即将把 %1 个字节写入 %2（PID %3）的地址 0x%4（本页 %5 字节范围内）。\n\n"
                       "这是不可撤销的危险操作：写错位置会让目标进程立刻崩溃，或破坏其数据。\n"
                       "写入成功后立即回读校验。\n\n确认继续？")
            .arg(pending.size())
            .arg(m_processName)
            .arg(m_pid)
            .arg(hexOffset(m_viewBase, 12))
            .arg(m_buffer.size()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        m_statusLabel->setText(QStringLiteral("已取消写入，改动仍留在视图里。"));
        return;
    }

    // 把连续偏移合并成一次 WriteProcessMemory，减少对目标进程的打断次数
    int writtenTotal = 0;
    int failedRuns = 0;
    DWORD lastError = 0;
    int index = 0;
    while (index < pending.size()) {
        const int runStart = pending.at(index).first;
        QByteArray run;
        while (index < pending.size() && pending.at(index).first == runStart + run.size()) {
            run.append(static_cast<char>(pending.at(index).second));
            ++index;
        }
        SIZE_T written = 0;
        const quint64 address = m_viewBase + static_cast<quint64>(runStart);
        const BOOL okWrite = WriteProcessMemory(static_cast<HANDLE>(m_handle),
                                                reinterpret_cast<LPVOID>(static_cast<ULONG_PTR>(address)),
                                                run.constData(), static_cast<SIZE_T>(run.size()), &written);
        if (!okWrite) {
            lastError = GetLastError();
            ++failedRuns;
        } else {
            writtenTotal += static_cast<int>(written);
        }
        AuditLog::instance().record(QStringLiteral("mem-write"), m_pid, m_processName, okWrite != 0,
                                    okWrite ? 0 : lastError,
                                    QStringLiteral("addr=0x%1 size=%2 written=%3")
                                        .arg(hexOffset(address, 12))
                                        .arg(run.size())
                                        .arg(written));
    }

    // 写入后立刻回读，用真实内存内容刷新视图（而不是把本地改动当成事实）
    reloadFromTarget();

    int mismatched = 0;
    for (const auto& entry : pending) {
        if (entry.first < m_buffer.size()
            && static_cast<unsigned char>(m_buffer.at(entry.first)) != entry.second)
            ++mismatched;
    }

    // 把没生效的字节重新标黄，免得误以为写成功了
    if (failedRuns > 0 || mismatched > 0) {
        for (const auto& entry : pending) {
            if (entry.first >= m_buffer.size()
                || static_cast<unsigned char>(m_buffer.at(entry.first)) != entry.second)
                m_hexView->markPending(entry.first, entry.second);
        }
    }

    if (failedRuns > 0) {
        m_statusLabel->setText(QStringLiteral("写入未完成：%1 段失败（%2，错误码 %3），已写入 %4 字节。"
                                              "视图已按内存实际内容刷新，没生效的字节仍标黄。")
                                   .arg(failedRuns)
                                   .arg(win32ErrorText(lastError))
                                   .arg(lastError)
                                   .arg(writtenTotal));
        return;
    }

    if (mismatched > 0) {
        m_statusLabel->setText(QStringLiteral("已写入 %1 字节，但回读有 %2 个字节与预期不同"
                                              "（可能是只读页 / 写时复制 / 目标进程立刻改回了原值），这部分仍标黄。")
                                   .arg(writtenTotal)
                                   .arg(mismatched));
        return;
    }

    m_statusLabel->setText(QStringLiteral("已写入 %1 个字节并回读校验一致（基址 0x%2）。")
                               .arg(writtenTotal)
                               .arg(hexOffset(m_viewBase, 12)));
}

void MemoryEditorDialog::saveDump()
{
    if (m_buffer.isEmpty()) {
        m_statusLabel->setText(QStringLiteral("当前没有可保存的数据，请先选中区域。"));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存内存副本"),
        QStringLiteral("%1_%2_0x%3.bin").arg(m_processName).arg(m_pid).arg(hexOffset(m_viewBase, 12)),
        QStringLiteral("二进制 (*.bin);;所有文件 (*.*)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        m_statusLabel->setText(QStringLiteral("保存失败：%1").arg(file.errorString()));
        return;
    }
    file.write(m_buffer);
    file.close();
    AuditLog::instance().record(QStringLiteral("mem-save"), m_pid, m_processName, true, 0,
                                QStringLiteral("base=0x%1 size=%2").arg(hexOffset(m_viewBase, 12)).arg(m_buffer.size()));
    m_statusLabel->setText(QStringLiteral("已保存 %1 字节到 %2（黄色改动尚未写入进程）")
                               .arg(m_buffer.size())
                               .arg(path));
}

void MemoryEditorDialog::copyPage()
{
    QApplication::clipboard()->setText(m_hexView->textDump());
    m_statusLabel->setText(QStringLiteral("当前页十六进制文本已复制到剪贴板。"));
}

QString MemoryEditorDialog::protectionText(quint32 protect)
{
    if (protect == 0)
        return QStringLiteral("—");
    QStringList parts;
    const quint32 base = protect & 0xFF;
    switch (base) {
    case PAGE_NOACCESS:          parts << QStringLiteral("NOACCESS"); break;
    case PAGE_READONLY:          parts << QStringLiteral("R"); break;
    case PAGE_READWRITE:         parts << QStringLiteral("RW"); break;
    case PAGE_WRITECOPY:         parts << QStringLiteral("WC"); break;
    case PAGE_EXECUTE:           parts << QStringLiteral("X"); break;
    case PAGE_EXECUTE_READ:      parts << QStringLiteral("RX"); break;
    case PAGE_EXECUTE_READWRITE: parts << QStringLiteral("RWX"); break;
    case PAGE_EXECUTE_WRITECOPY: parts << QStringLiteral("WCX"); break;
    default:                     parts << QStringLiteral("0x%1").arg(base, 2, 16, QLatin1Char('0')); break;
    }
    if (protect & PAGE_GUARD)
        parts << QStringLiteral("GUARD");
    if (protect & PAGE_NOCACHE)
        parts << QStringLiteral("NOCACHE");
    if (protect & PAGE_WRITECOMBINE)
        parts << QStringLiteral("WC");
    return parts.join(QLatin1Char('|'));
}

QString MemoryEditorDialog::typeText(quint32 type)
{
    switch (type) {
    case MEM_IMAGE:   return QStringLiteral("Image");
    case MEM_MAPPED:  return QStringLiteral("Mapped");
    case MEM_PRIVATE: return QStringLiteral("Private");
    default:          return QStringLiteral("—");
    }
}

QString MemoryEditorDialog::stateText(quint32 state)
{
    switch (state) {
    case MEM_COMMIT:  return QStringLiteral("Commit");
    case MEM_RESERVE: return QStringLiteral("Reserve");
    case MEM_FREE:    return QStringLiteral("Free");
    default:          return QStringLiteral("—");
    }
}

} // namespace Sn
