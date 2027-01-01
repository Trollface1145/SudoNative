#include "UI/ToolsPages.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <windows.h>

#include <thread>

#include "Core/AuditLog.h"
#include "Core/FilePrivilege.h"
#include "Core/LaunchHelper.h"
#include "Core/RegistryBrowser.h"
#include "Core/ShellMenu.h"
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

void applyColumnWidths(QTableWidget* table, const QVector<int>& widths, int stretchColumn)
{
    for (int column = 0; column < table->columnCount() && column < widths.size(); ++column) {
        table->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Interactive);
        table->setColumnWidth(column, widths.at(column));
    }
    if (stretchColumn >= 0 && stretchColumn < table->columnCount())
        table->horizontalHeader()->setSectionResizeMode(stretchColumn, QHeaderView::Stretch);
}

QWidget* headerBar(QWidget* parent, const QString& title, const QString& chipText, bool chipDanger)
{
    auto* header = new QWidget(parent);
    auto* layout = new QHBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* label = new QLabel(title, header);
    label->setObjectName(QStringLiteral("CardTitle"));
    layout->addWidget(label);

    auto* chip = new QLabel(chipText, header);
    chip->setObjectName(chipDanger ? QStringLiteral("ChipDanger") : QStringLiteral("ChipOk"));
    layout->addWidget(chip);
    layout->addStretch(1);
    return header;
}

QHBoxLayout* headerLayout(QWidget* header)
{
    return qobject_cast<QHBoxLayout*>(header->layout());
}

// 32 位顶向下 DIB 画布：像素指针来自 CreateDIBSection，才能安全交给 QImage
namespace {

struct DibSurface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    void* pixels = nullptr;
    int width = 0;
    int height = 0;

    bool create(int w, int h)
    {
        width = qMax(1, w);
        height = qMax(1, h);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;   // 负数 = 顶向下
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (!dc || !bitmap || !pixels)
            return false;
        oldBitmap = SelectObject(dc, bitmap);
        return true;
    }

    QImage toImage() const
    {
        if (!pixels)
            return QImage();
        QImage image(static_cast<const uchar*>(pixels), width, height, width * 4, QImage::Format_RGB32);
        return image.copy();
    }

    ~DibSurface()
    {
        if (dc) {
            if (oldBitmap)
                SelectObject(dc, oldBitmap);
            DeleteDC(dc);
        }
        if (bitmap)
            DeleteObject(bitmap);
    }
};

} // namespace

// 从屏幕直接取窗口所在区域（可见窗口最快、也最不容易卡住），再缩放到 maxWidth
QPixmap captureScreenRegion(const QRect& region, int maxWidth)
{
    if (region.width() < 8 || region.height() < 8)
        return QPixmap();

    const int targetWidth = qMin(region.width(), qMax(64, maxWidth));
    const int targetHeight = qMax(1, region.height() * targetWidth / region.width());

    DibSurface surface;
    if (!surface.create(targetWidth, targetHeight))
        return QPixmap();

    HDC screen = GetDC(nullptr);
    SetStretchBltMode(surface.dc, HALFTONE);
    SetBrushOrgEx(surface.dc, 0, 0, nullptr);
    const BOOL ok = StretchBlt(surface.dc, 0, 0, targetWidth, targetHeight, screen, region.x(), region.y(),
                               region.width(), region.height(), SRCCOPY);
    ReleaseDC(nullptr, screen);
    return ok ? QPixmap::fromImage(surface.toImage()) : QPixmap();
}

// PrintWindow(PW_RENDERFULLCONTENT) 抓隐藏/最小化窗口，失败返回空（绝不拿 HBITMAP 当像素指针）
QPixmap captureWindowPrint(quintptr handle, int maxWidth)
{
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd))
        return QPixmap();

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect))
        return QPixmap();
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width < 8 || height < 8)
        return QPixmap();

    DibSurface surface;
    if (!surface.create(width, height))
        return QPixmap();
    if (!PrintWindow(hwnd, surface.dc, 2 /* PW_RENDERFULLCONTENT */))
        return QPixmap();

    QImage image = surface.toImage();
    if (image.isNull())
        return QPixmap();
    const int targetWidth = qMin(width, qMax(64, maxWidth));
    if (targetWidth < width)
        image = image.scaledToWidth(targetWidth, Qt::SmoothTransformation);
    return QPixmap::fromImage(image);
}

// 画面几乎是纯色（全黑/全白）时判为“没抓到”，换另一种方式再试
bool imageLooksBlank(const QImage& image)
{
    if (image.isNull() || image.width() < 2 || image.height() < 2)
        return true;

    QSet<QRgb> colors;
    int minLight = 255;
    int maxLight = 0;
    const int stepX = qMax(1, image.width() / 24);
    const int stepY = qMax(1, image.height() / 16);
    for (int y = 0; y < image.height(); y += stepY) {
        for (int x = 0; x < image.width(); x += stepX) {
            const QRgb pixel = image.pixel(x, y);
            colors.insert(pixel & 0x00FFFFFFu);
            const int light = qGray(pixel);
            minLight = qMin(minLight, light);
            maxLight = qMax(maxLight, light);
            if (colors.size() > 3)
                return false;
        }
    }
    return (maxLight - minLight) < 6;
}

// 统一入口：可见窗口先 PrintWindow（被遮挡也能抓到），空白或失败再退屏幕区域
QPixmap captureWindowPixmap(quintptr handle, int maxWidth = 640)
{
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd))
        return QPixmap();

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect))
        return QPixmap();
    const QRect region(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
    const bool onScreen = IsWindowVisible(hwnd) && !IsIconic(hwnd) && region.width() >= 8 && region.height() >= 8;

    const QPixmap printed = captureWindowPrint(handle, maxWidth);
    if (!printed.isNull() && !imageLooksBlank(printed.toImage()))
        return printed;

    if (onScreen) {
        const QPixmap shot = captureScreenRegion(region, maxWidth);
        if (!shot.isNull() && !imageLooksBlank(shot.toImage()))
            return shot;
        if (!shot.isNull())
            return shot;
    }
    return printed;   // 可能确实是黑窗口；不是黑就给，是黑也算抓到
}

// 抓不到时用的占位缩略图（别让用户看到空白以为是 bug）
QPixmap placeholderIcon()
{
    QPixmap placeholder(150, 84);
    placeholder.fill(QColor(0xE6, 0xEC, 0xF4));
    QPainter painter(&placeholder);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(0xC3, 0xCE, 0xDD), 1));
    painter.drawRect(placeholder.rect().adjusted(0, 0, -1, -1));
    painter.setPen(QColor(0x8A, 0x9A, 0xB0));
    painter.drawText(placeholder.rect(), Qt::AlignCenter, QStringLiteral("不可抓取"));
    painter.end();
    return placeholder;
}

QString windowStyleText(DWORD style, DWORD exStyle, bool isVisible, bool enabled)
{
    QStringList parts;
    if (style & WS_POPUP)
        parts << QStringLiteral("WS_POPUP");
    if (style & WS_CHILD)
        parts << QStringLiteral("WS_CHILD");
    if (style & WS_CAPTION)
        parts << QStringLiteral("WS_CAPTION");
    if (style & WS_THICKFRAME)
        parts << QStringLiteral("可缩放边框");
    if (style & WS_MINIMIZEBOX)
        parts << QStringLiteral("最小化按钮");
    if (style & WS_MAXIMIZEBOX)
        parts << QStringLiteral("最大化按钮");
    if (exStyle & WS_EX_TOPMOST)
        parts << QStringLiteral("置顶");
    if (exStyle & WS_EX_TOOLWINDOW)
        parts << QStringLiteral("工具窗口");
    if (exStyle & WS_EX_LAYERED)
        parts << QStringLiteral("分层窗口");
    if (exStyle & WS_EX_TRANSPARENT)
        parts << QStringLiteral("鼠标穿透");
    if (!isVisible)
        parts << QStringLiteral("隐藏");
    if (!enabled)
        parts << QStringLiteral("已禁用");
    return parts.join(QStringLiteral(" · "));
}

} // namespace

// ---------------------------------------------------------------------------
// 窗口管理
// ---------------------------------------------------------------------------
WindowManagerPage::WindowManagerPage(QWidget* parent)
    : QWidget(parent)
    , m_listener(new WindowEventListener(this))
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void WindowManagerPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = headerBar(this, QStringLiteral("窗口管理"), QStringLiteral("枚举 + 缩略图 + 类信息 + 属性"), false);
    auto* headerRow = headerLayout(header);

    auto* refreshButton = new QPushButton(QStringLiteral("立即刷新"), header);
    refreshButton->setCursor(Qt::PointingHandCursor);
    refreshButton->setToolTip(QStringLiteral("马上重新枚举一次顶层窗口"));
    // 缩略图按需展开：默认收起，列表独占高度，不再被缩略图条挤掉
    m_thumbToggle = new QPushButton(QStringLiteral("缩略图"), header);
    m_thumbToggle->setCheckable(true);
    m_thumbToggle->setChecked(false);
    m_thumbToggle->setCursor(Qt::PointingHandCursor);
    m_thumbToggle->setToolTip(QStringLiteral("点开才抓窗口缩略图；再点一下收起"));
    m_listenButton = new QPushButton(QStringLiteral("开始监听"), header);
    m_listenButton->setCheckable(true);
    m_listenButton->setCursor(Qt::PointingHandCursor);
    m_listenButton->setToolTip(QStringLiteral("SetWinEventHook 观察窗口创建 / 销毁 / 显示 / 隐藏（不注入）"));
    headerRow->addWidget(m_thumbToggle);
    headerRow->addWidget(refreshButton);
    headerRow->addWidget(m_listenButton);
    root->addWidget(header);

    m_summary = hintLabel(QStringLiteral("枚举当前桌面所有顶层窗口，按 PID 关联进程；缩略图默认收起，"
                                         "点右上角「缩略图」才展开，展开后可随时关掉，列表始终占满高度；"
                                         "“监听”只旁路观察窗口事件，不注入目标进程。"),
                          this);
    root->addWidget(m_summary);

    // ---------------- 窗口列表（主角，占最大高度） ----------------
    m_table = createTable(this, { QStringLiteral("HWND"), QStringLiteral("PID"), QStringLiteral("进程"),
                                  QStringLiteral("窗口标题"), QStringLiteral("类名"), QStringLiteral("状态"),
                                  QStringLiteral("位置") });
    m_table->setMinimumHeight(140);
    root->addWidget(m_table, 3);

    // ---------------- 缩略图条（默认隐藏，展开时才有高度） ----------------
    m_thumbBar = new QWidget(this);
    auto* barLayout = new QVBoxLayout(m_thumbBar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(4);

    auto* barHeader = new QWidget(m_thumbBar);
    auto* barHeaderLayout = new QHBoxLayout(barHeader);
    barHeaderLayout->setContentsMargins(0, 0, 0, 0);
    barHeaderLayout->setSpacing(8);
    auto* barTitle = new QLabel(QStringLiteral("窗口缩略图（真截图，点选即同步列表）"), barHeader);
    barTitle->setObjectName(QStringLiteral("FieldLabel"));
    barHeaderLayout->addWidget(barTitle);
    barHeaderLayout->addStretch(1);
    auto* barClose = new QToolButton(barHeader);
    barClose->setText(QStringLiteral("×"));
    barClose->setAutoRaise(true);
    barClose->setCursor(Qt::PointingHandCursor);
    barClose->setToolTip(QStringLiteral("收起缩略图条"));
    barHeaderLayout->addWidget(barClose);
    barLayout->addWidget(barHeader);

    m_thumbs = new QListWidget(m_thumbBar);
    m_thumbs->setViewMode(QListView::IconMode);
    m_thumbs->setFlow(QListView::LeftToRight);
    m_thumbs->setWrapping(false);
    m_thumbs->setResizeMode(QListView::Adjust);
    m_thumbs->setMovement(QListView::Static);
    m_thumbs->setUniformItemSizes(true);
    m_thumbs->setIconSize(QSize(150, 80));
    m_thumbs->setGridSize(QSize(166, 104));
    m_thumbs->setSpacing(2);
    m_thumbs->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbs->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbs->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_thumbs->setFixedHeight(132);
    m_thumbs->setWordWrap(false);
    m_thumbs->setTextElideMode(Qt::ElideMiddle);
    m_thumbs->setToolTip(QStringLiteral("窗口缩略图：横向滚动，点即选中对应窗口"));
    barLayout->addWidget(m_thumbs);
    m_thumbBar->setVisible(false);
    root->addWidget(m_thumbBar);

    // ---------------- 详情：类信息 / 属性 两个子页（紧凑） ----------------
    auto* detailTabs = new QTabWidget(this);
    detailTabs->setObjectName(QStringLiteral("ResourceTabs"));
    detailTabs->setDocumentMode(true);
    m_classInfo = new QPlainTextEdit(detailTabs);
    m_classInfo->setReadOnly(true);
    m_classInfo->setPlaceholderText(QStringLiteral("类名 / 样式 / 扩展样式 / 线程"));
    detailTabs->addTab(m_classInfo, QStringLiteral("窗口类信息"));
    m_props = createTable(detailTabs, { QStringLiteral("属性"), QStringLiteral("值") });
    detailTabs->addTab(m_props, QStringLiteral("窗口属性"));
    detailTabs->setMinimumHeight(132);
    detailTabs->setMaximumHeight(160);
    root->addWidget(detailTabs, 2);

    auto* actions = new QWidget(this);
    auto* actionLayout = new QHBoxLayout(actions);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(8);

    auto* focusButton = new QPushButton(QStringLiteral("切换到该窗口"), actions);
    auto* minimizeButton = new QPushButton(QStringLiteral("最小化"), actions);
    auto* restoreButton = new QPushButton(QStringLiteral("恢复"), actions);
    auto* closeButton = new QPushButton(QStringLiteral("关闭窗口"), actions);
    closeButton->setProperty("danger", true);
    for (QPushButton* button : { focusButton, minimizeButton, restoreButton, closeButton })
        button->setCursor(Qt::PointingHandCursor);

    actionLayout->addWidget(focusButton);
    actionLayout->addWidget(minimizeButton);
    actionLayout->addWidget(restoreButton);
    actionLayout->addWidget(closeButton);
    actionLayout->addStretch(1);
    root->addWidget(actions);

    root->addWidget(hintLabel(QStringLiteral("事件日志（最近 300 条）"), this));
    m_eventList = new QListWidget(this);
    m_eventList->setMinimumHeight(52);
    m_eventList->setMaximumHeight(78);
    root->addWidget(m_eventList);

    connect(refreshButton, &QPushButton::clicked, this, &WindowManagerPage::refreshWindows);
    connect(m_thumbToggle, &QPushButton::toggled, this, &WindowManagerPage::setThumbnailBarVisible);
    connect(barClose, &QToolButton::clicked, this, [this]() {
        m_thumbToggle->setChecked(false);
    });
    connect(m_table, &QTableWidget::currentCellChanged, this, [this](int, int, int, int) { refreshDetails(); });
    connect(m_thumbs, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= m_thumbHandles.size())
            return;
        const quintptr handle = m_thumbHandles.at(row);
        const int rows = m_table->rowCount();
        for (int index = 0; index < rows; ++index) {
            QTableWidgetItem* item = m_table->item(index, 0);
            if (!item)
                continue;
            bool ok = false;
            if (item->text().toULongLong(&ok, 16) == handle) {
                m_table->setCurrentCell(index, 0);
                break;
            }
        }
        refreshDetails();
    });
    connect(focusButton, &QPushButton::clicked, this, [this]() { handleAction(WindowAction::Focus); });
    connect(minimizeButton, &QPushButton::clicked, this, [this]() { handleAction(WindowAction::Minimize); });
    connect(restoreButton, &QPushButton::clicked, this, [this]() { handleAction(WindowAction::Restore); });
    connect(closeButton, &QPushButton::clicked, this, [this]() { handleAction(WindowAction::Close); });

    connect(m_listenButton, &QPushButton::toggled, this, [this](bool checked) {
        if (checked) {
            m_listener->start();
            m_listenButton->setText(QStringLiteral("停止监听"));
            m_eventList->addItem(QStringLiteral("— 开始监听窗口事件 —"));
        } else {
            m_listener->stop();
            m_listenButton->setText(QStringLiteral("开始监听"));
            m_eventList->addItem(QStringLiteral("— 已停止监听 —"));
        }
    });

    connect(m_listener, &WindowEventListener::windowEvent, this, &WindowManagerPage::appendEvent);

    // 缩略图逐个抓，避免一次性 PrintWindow 113 个窗口卡住界面
    m_thumbTimer = new QTimer(this);
    m_thumbTimer->setInterval(30);
    connect(m_thumbTimer, &QTimer::timeout, this, &WindowManagerPage::captureNextThumbnail);

    refreshWindows();
}

void WindowManagerPage::setThumbnailBarVisible(bool visible)
{
    if (m_thumbToggle->isChecked() != visible) {
        const QSignalBlocker blocker(m_thumbToggle);
        m_thumbToggle->setChecked(visible);
    }
    m_thumbToggle->setText(visible ? QStringLiteral("收起缩略图") : QStringLiteral("缩略图"));
    m_thumbBar->setVisible(visible);

    if (!visible) {
        if (m_thumbTimer)
            m_thumbTimer->stop();
        return;
    }
    if (m_thumbs->count() == 0)
        buildThumbnails();
}

void WindowManagerPage::refreshWindows()
{
    QString error;
    const QVector<WindowEntry> windows = enumerateTopLevelWindows(&error);

    m_table->setRowCount(windows.size());
    for (int row = 0; row < windows.size(); ++row) {
        const WindowEntry& entry = windows.at(row);
        m_table->setItem(row, 0, new QTableWidgetItem(QStringLiteral("0x%1").arg(entry.handle, 0, 16)));
        m_table->setItem(row, 1, new QTableWidgetItem(QString::number(entry.pid)));
        m_table->setItem(row, 2, new QTableWidgetItem(entry.processName.isEmpty() ? QStringLiteral("—")
                                                                                  : entry.processName));
        m_table->setItem(row, 3, new QTableWidgetItem(entry.title.isEmpty() ? QStringLiteral("(无标题)") : entry.title));
        m_table->setItem(row, 4, new QTableWidgetItem(entry.className));
        m_table->setItem(row, 5, new QTableWidgetItem(entry.stateText));
        m_table->setItem(row, 6, new QTableWidgetItem(QStringLiteral("%1,%2 %3×%4")
                                                         .arg(entry.rect.x())
                                                         .arg(entry.rect.y())
                                                         .arg(entry.rect.width())
                                                         .arg(entry.rect.height())));
    }
    applyColumnWidths(m_table, { 110, 64, 130, 340, 200, 130, 130 }, 3);

    if (!error.isEmpty() && windows.isEmpty())
        m_summary->setText(error);
    else
        m_summary->setText(QStringLiteral("共 %1 个顶层窗口 · 缩略图默认收起，点「缩略图」按需展开").arg(windows.size()));

    // 缩略图只在展开时才抓，收起状态下刷新列表不产生任何抓图开销
    if (m_thumbBar && m_thumbBar->isVisible())
        buildThumbnails();
    refreshDetails();
}

// 先摆好条目（灰色占位），再由定时器逐个填真截图
void WindowManagerPage::buildThumbnails()
{
    if (m_thumbTimer)
        m_thumbTimer->stop();

    m_thumbs->clear();
    m_thumbHandles.clear();
    m_thumbCursor = 0;

    constexpr int kMaxThumbnails = 48;
    const int rows = m_table->rowCount();
    for (int row = 0; row < rows && m_thumbHandles.size() < kMaxThumbnails; ++row) {
        QTableWidgetItem* handleItem = m_table->item(row, 0);
        QTableWidgetItem* stateItem = m_table->item(row, 5);
        if (!handleItem)
            continue;
        bool ok = false;
        const quintptr handle = handleItem->text().toULongLong(&ok, 16);
        if (!ok || handle == 0)
            continue;
        // 隐藏 / 最小化窗口也留下，但排在后面，避免占满前几条
        const bool visible = !stateItem || !stateItem->text().contains(QStringLiteral("隐藏"));

        const QString title = m_table->item(row, 3) ? m_table->item(row, 3)->text() : QStringLiteral("(无标题)");
        const QString process = m_table->item(row, 2) ? m_table->item(row, 2)->text() : QStringLiteral("—");
        auto* item = new QListWidgetItem(QStringLiteral("%1 · %2").arg(title, process));
        item->setToolTip(QStringLiteral("%1\n%2 · HWND 0x%3")
                             .arg(title, process)
                             .arg(handle, 0, 16));
        item->setSizeHint(QSize(166, 112));
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        item->setIcon(QIcon(placeholderIcon()));   // 占位，抓完再换
        m_thumbs->addItem(item);
        if (visible)
            m_thumbHandles.append(handle);
        else
            m_thumbHandles.append(handle);
    }

    if (!m_thumbHandles.isEmpty())
        m_thumbTimer->start();
}

void WindowManagerPage::captureNextThumbnail()
{
    if (m_thumbCursor >= m_thumbHandles.size() || m_thumbCursor >= m_thumbs->count()) {
        m_thumbTimer->stop();
        return;
    }

    const int index = m_thumbCursor++;
    const quintptr handle = m_thumbHandles.at(index);
    const QPixmap shot = captureWindowPixmap(handle, 168);
    QListWidgetItem* item = m_thumbs->item(index);
    if (!item)
        return;

    if (shot.isNull()) {
        item->setIcon(QIcon(placeholderIcon()));
        item->setToolTip(item->toolTip() + QStringLiteral("\n（该窗口拒绝 PrintWindow / 屏幕区域不可读）"));
        return;
    }

    const QPixmap fitted = shot.scaled(QSize(150, 84), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    item->setIcon(QIcon(fitted));
}

void WindowManagerPage::refreshDetails()
{
    const quintptr handle = selectedHandle();
    const HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd)) {
        m_classInfo->clear();
        m_props->setRowCount(0);
        return;
    }

    // ---- 窗口缩略图：把选中的那一条滚到可见处（缩略图收起时不做事） ----
    if (m_thumbBar && m_thumbBar->isVisible()) {
        for (int index = 0; index < m_thumbHandles.size() && index < m_thumbs->count(); ++index) {
            if (m_thumbHandles.at(index) == handle) {
                if (m_thumbs->currentRow() != index) {
                    const QSignalBlocker blocker(m_thumbs);
                    m_thumbs->setCurrentRow(index);
                }
                m_thumbs->scrollToItem(m_thumbs->item(index), QAbstractItemView::EnsureVisible);
                break;
            }
        }
    }

    // ---- 类信息 / 属性 ----
    wchar_t className[256] = {};
    GetClassNameW(hwnd, className, 256);
    wchar_t title[512] = {};
    GetWindowTextW(hwnd, title, 512);
    DWORD pid = 0;
    const DWORD threadId = GetWindowThreadProcessId(hwnd, &pid);

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    RECT rect{};
    GetWindowRect(hwnd, &rect);
    RECT client{};
    GetClientRect(hwnd, &client);

    const bool visible = IsWindowVisible(hwnd) != FALSE;
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const HWND owner = GetWindow(hwnd, GW_OWNER);

    m_classInfo->setPlainText(QStringLiteral("类名：%1\n样式：0x%2\n扩展样式：0x%3\n"
                                             "窗口线程：%4\n所属进程：PID %5\n\n%6")
                                  .arg(QString::fromWCharArray(className))
                                  .arg(static_cast<quint32>(style), 8, 16, QLatin1Char('0'))
                                  .arg(static_cast<quint32>(exStyle), 8, 16, QLatin1Char('0'))
                                  .arg(threadId)
                                  .arg(pid)
                                  .arg(windowStyleText(static_cast<DWORD>(style), static_cast<DWORD>(exStyle),
                                                       visible, enabled)));

    struct Prop {
        QString name;
        QString value;
    };
    const QVector<Prop> props = {
        { QStringLiteral("HWND"), QStringLiteral("0x%1").arg(handle, 0, 16) },
        { QStringLiteral("标题"), QString::fromWCharArray(title) },
        { QStringLiteral("父窗口"), QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(GetParent(hwnd)), 0, 16) },
        { QStringLiteral("所有者窗口"),
          owner ? QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(owner), 0, 16) : QStringLiteral("（无）") },
        { QStringLiteral("窗口矩形"), QStringLiteral("%1,%2 %3×%4")
                                         .arg(rect.left)
                                         .arg(rect.top)
                                         .arg(rect.right - rect.left)
                                         .arg(rect.bottom - rect.top) },
        { QStringLiteral("客户区"), QStringLiteral("%1×%2").arg(client.right).arg(client.bottom) },
        { QStringLiteral("可见"), visible ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("可用"), enabled ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("最小化"), IsIconic(hwnd) ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("最大化"), IsZoomed(hwnd) ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("置顶"), (exStyle & WS_EX_TOPMOST) ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("前台窗口"), GetForegroundWindow() == hwnd ? QStringLiteral("是") : QStringLiteral("否") },
        { QStringLiteral("桌面窗口"), GetDesktopWindow() == hwnd ? QStringLiteral("是") : QStringLiteral("否") },
    };

    m_props->setRowCount(props.size());
    for (int row = 0; row < props.size(); ++row) {
        const Prop& prop = props.at(row);
        m_props->setItem(row, 0, new QTableWidgetItem(prop.name));
        m_props->setItem(row, 1, new QTableWidgetItem(prop.value.isEmpty() ? QStringLiteral("—") : prop.value));
    }
    applyColumnWidths(m_props, { 110, 180 }, 1);
}

quintptr WindowManagerPage::selectedHandle() const
{
    const int row = m_table->currentRow();
    if (row < 0)
        return 0;
    const QTableWidgetItem* item = m_table->item(row, 0);
    if (!item)
        return 0;
    bool ok = false;
    const quintptr handle = item->text().toULongLong(&ok, 16);
    return ok ? handle : 0;
}

void WindowManagerPage::handleAction(WindowAction action)
{
    const quintptr handle = selectedHandle();
    if (handle == 0) {
        QMessageBox::information(this, QStringLiteral("窗口管理"), QStringLiteral("请先选择一个窗口。"));
        return;
    }

    if (action == WindowAction::Close
        && QMessageBox::question(this, QStringLiteral("关闭窗口"),
                                 QStringLiteral("向该窗口发送 WM_CLOSE（等同于点它的关闭按钮）。继续？"))
               != QMessageBox::Yes)
        return;

    QString error;
    if (!applyWindowAction(handle, action, &error))
        QMessageBox::warning(this, QStringLiteral("窗口管理"), error);
    else
        refreshWindows();
}

void WindowManagerPage::appendEvent(const QString& kind, quint32 pid, const QString& title)
{
    m_eventList->insertItem(0, QStringLiteral("%1 · PID %2 · %3").arg(kind, QString::number(pid), title));
    while (m_eventList->count() > 300)
        delete m_eventList->takeItem(m_eventList->count() - 1);
}

// ---------------------------------------------------------------------------
// 右键菜单管理
// ---------------------------------------------------------------------------
ShellMenuPage::ShellMenuPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void ShellMenuPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = headerBar(this, QStringLiteral("右键菜单管理"), QStringLiteral("改动写入 HKLM"), true);
    auto* headerRow = headerLayout(header);

    auto* refreshButton = new QPushButton(QStringLiteral("重新扫描"), header);
    refreshButton->setCursor(Qt::PointingHandCursor);
    auto* blockButton = new QPushButton(QStringLiteral("屏蔽选中项"), header);
    blockButton->setProperty("danger", true);
    blockButton->setCursor(Qt::PointingHandCursor);
    auto* unblockButton = new QPushButton(QStringLiteral("恢复选中项"), header);
    unblockButton->setCursor(Qt::PointingHandCursor);

    headerRow->addWidget(refreshButton);
    headerRow->addWidget(blockButton);
    headerRow->addWidget(unblockButton);
    root->addWidget(header);

    root->addWidget(hintLabel(QStringLiteral("读取 HKCR\\<作用域>\\shellex\\ContextMenuHandlers 下的处理器，"
                                            "屏蔽/恢复通过 HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked "
                                            "完成（需要管理员）。改动后重启资源管理器生效。"),
                              this));

    m_summary = hintLabel(QStringLiteral("尚未扫描。"), this);
    root->addWidget(m_summary);

    m_table = createTable(this, { QStringLiteral("作用域"), QStringLiteral("名称"), QStringLiteral("CLSID"),
                                  QStringLiteral("模块"), QStringLiteral("说明"), QStringLiteral("状态") });
    root->addWidget(m_table, 1);

    connect(refreshButton, &QPushButton::clicked, this, &ShellMenuPage::refreshHandlers);
    connect(blockButton, &QPushButton::clicked, this, [this]() { setSelectedBlocked(true); });
    connect(unblockButton, &QPushButton::clicked, this, [this]() { setSelectedBlocked(false); });

    refreshHandlers();
}

void ShellMenuPage::refreshHandlers()
{
    QString error;
    const QVector<ShellMenuEntry> entries = queryShellMenuHandlers(&error);

    m_table->setRowCount(entries.size());
    for (int row = 0; row < entries.size(); ++row) {
        const ShellMenuEntry& entry = entries.at(row);
        m_table->setItem(row, 0, new QTableWidgetItem(entry.scope));
        m_table->setItem(row, 1, new QTableWidgetItem(entry.name));
        m_table->setItem(row, 2, new QTableWidgetItem(entry.clsid));
        m_table->setItem(row, 3, new QTableWidgetItem(entry.moduleName.isEmpty() ? QStringLiteral("—")
                                                                                 : entry.moduleName));
        m_table->setItem(row, 4, new QTableWidgetItem(entry.description));
        m_table->setItem(row, 5, new QTableWidgetItem(entry.blocked ? QStringLiteral("已屏蔽")
                                                                    : QStringLiteral("启用")));
        if (entry.blocked)
            m_table->item(row, 5)->setForeground(Theme::warning());
    }
    applyColumnWidths(m_table, { 160, 200, 300, 200, 220, 80 }, 4);

    if (!error.isEmpty() && entries.isEmpty())
        m_summary->setText(error);
    else
        m_summary->setText(QStringLiteral("共 %1 个右键菜单处理器").arg(entries.size()));
}

void ShellMenuPage::setSelectedBlocked(bool blocked)
{
    const int row = m_table->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("右键菜单管理"), QStringLiteral("请先选择一个处理器。"));
        return;
    }

    const QString clsid = m_table->item(row, 2) ? m_table->item(row, 2)->text() : QString();
    const QString name = m_table->item(row, 1) ? m_table->item(row, 1)->text() : QString();
    if (clsid.isEmpty())
        return;

    const QString question = blocked ? QStringLiteral("屏蔽“%1”（%2）？").arg(name, clsid)
                                     : QStringLiteral("恢复“%1”（%2）？").arg(name, clsid);
    if (QMessageBox::question(this, QStringLiteral("右键菜单管理"), question) != QMessageBox::Yes)
        return;

    QString error;
    if (!setShellMenuBlocked(clsid, blocked, &error)) {
        QMessageBox::warning(this, QStringLiteral("右键菜单管理"),
                             QStringLiteral("%1\n\n写 HKLM 需要管理员权限。").arg(error));
        return;
    }
    refreshHandlers();
}

// ---------------------------------------------------------------------------
// 注册表管理
// ---------------------------------------------------------------------------
RegistryPage::RegistryPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void RegistryPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = headerBar(this, QStringLiteral("注册表管理"), QStringLiteral("浏览 + 改值 + 新建 + 删除"), false);
    auto* headerRow = headerLayout(header);

    auto* upButton = new QPushButton(QStringLiteral("上一级"), header);
    upButton->setCursor(Qt::PointingHandCursor);
    auto* reloadButton = new QPushButton(QStringLiteral("立即刷新"), header);
    reloadButton->setCursor(Qt::PointingHandCursor);
    reloadButton->setToolTip(QStringLiteral("重新读取当前键下的子键与值"));
    auto* newKeyButton = new QPushButton(QStringLiteral("新建键"), header);
    newKeyButton->setCursor(Qt::PointingHandCursor);
    auto* delKeyButton = new QPushButton(QStringLiteral("删除键"), header);
    delKeyButton->setProperty("danger", true);
    delKeyButton->setCursor(Qt::PointingHandCursor);
    auto* exportButton = new QPushButton(QStringLiteral("导出为 .reg"), header);
    exportButton->setCursor(Qt::PointingHandCursor);
    headerRow->addWidget(upButton);
    headerRow->addWidget(reloadButton);
    headerRow->addWidget(newKeyButton);
    headerRow->addWidget(delKeyButton);
    headerRow->addWidget(exportButton);
    root->addWidget(header);

    auto* pathRow = new QWidget(this);
    auto* pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(8);

    m_hive = new QComboBox(pathRow);
    for (const QString& hive : registryHiveNames())
        m_hive->addItem(hive);
    m_hive->setMaximumWidth(190);
    pathLayout->addWidget(m_hive);

    m_path = new QLineEdit(pathRow);
    m_path->setPlaceholderText(QStringLiteral("键路径，例如 SOFTWARE\\Microsoft\\Windows"));
    pathLayout->addWidget(m_path, 1);

    auto* goButton = new QPushButton(QStringLiteral("转到"), pathRow);
    goButton->setCursor(Qt::PointingHandCursor);
    pathLayout->addWidget(goButton);

    m_search = new QLineEdit(pathRow);
    m_search->setPlaceholderText(QStringLiteral("搜索键名"));
    m_search->setMaximumWidth(200);
    pathLayout->addWidget(m_search);

    auto* searchButton = new QPushButton(QStringLiteral("搜索"), pathRow);
    searchButton->setCursor(Qt::PointingHandCursor);
    pathLayout->addWidget(searchButton);
    root->addWidget(pathRow);

    m_summary = hintLabel(QStringLiteral("注册表编辑器默认停在根目录：选根键后浏览子键与值。双击值的“数据”列即可改，"
                                         "也可以新建 / 删除键与值（写 HKLM 需要管理员权限）。"),
                          this);
    root->addWidget(m_summary);

    auto* split = new QWidget(this);
    auto* splitLayout = new QHBoxLayout(split);
    splitLayout->setContentsMargins(0, 0, 0, 0);
    splitLayout->setSpacing(10);

    m_tree = new QTreeWidget(split);
    m_tree->setHeaderLabels({ QStringLiteral("子键") });
    m_tree->setAlternatingRowColors(true);
    m_tree->setRootIsDecorated(false);
    splitLayout->addWidget(m_tree, 1);

    m_values = createTable(split, { QStringLiteral("名称"), QStringLiteral("类型"), QStringLiteral("数据") });
    splitLayout->addWidget(m_values, 2);
    root->addWidget(split, 1);

    connect(goButton, &QPushButton::clicked, this, &RegistryPage::reload);
    connect(reloadButton, &QPushButton::clicked, this, &RegistryPage::reload);
    connect(m_hive, &QComboBox::currentIndexChanged, this, [this](int) { reload(); });
    connect(upButton, &QPushButton::clicked, this, &RegistryPage::goUp);
    connect(exportButton, &QPushButton::clicked, this, &RegistryPage::exportKey);
    connect(newKeyButton, &QPushButton::clicked, this, &RegistryPage::newSubKey);
    connect(delKeyButton, &QPushButton::clicked, this, &RegistryPage::deleteSubKey);
    connect(searchButton, &QPushButton::clicked, this, &RegistryPage::search);
    connect(m_search, &QLineEdit::returnPressed, this, &RegistryPage::search);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (item)
            enterKey(item->text(0));
    });
    connect(m_values, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
        editValue(row, column);
    });

    // 值的右键菜单：改值 / 新建值 / 删除值
    m_values->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_values, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(this);
        QAction* editAction = menu.addAction(QStringLiteral("修改该值…"));
        QAction* newAction = menu.addAction(QStringLiteral("新建值…"));
        QAction* deleteAction = menu.addAction(QStringLiteral("删除该值"));
        QAction* chosen = menu.exec(m_values->viewport()->mapToGlobal(pos));
        if (chosen == editAction)
            editValue(m_values->currentRow(), 2);
        else if (chosen == newAction)
            newValue();
        else if (chosen == deleteAction)
            deleteValue();
    });

    // 默认停在根目录
    m_path->clear();
    reload();
}

QString RegistryPage::currentHive() const
{
    return m_hive->currentText();
}

QString RegistryPage::currentPath() const
{
    return m_path->text().trimmed();
}

void RegistryPage::reload()
{
    const QString hive = currentHive();
    const QString path = currentPath();

    bool accessible = false;
    const QVector<RegKeyEntry> keys = listRegistrySubKeys(hive, path, &accessible);
    const QVector<RegValueEntry> values = listRegistryValues(hive, path, &accessible);

    m_tree->clear();
    for (const RegKeyEntry& key : keys) {
        auto* item = new QTreeWidgetItem(m_tree);
        item->setText(0, key.name);
        if (key.hasChildren)
            item->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
    }

    m_values->setRowCount(values.size());
    for (int row = 0; row < values.size(); ++row) {
        const RegValueEntry& entry = values.at(row);
        m_values->setItem(row, 0, new QTableWidgetItem(entry.name));
        m_values->setItem(row, 1, new QTableWidgetItem(entry.typeName));
        m_values->setItem(row, 2, new QTableWidgetItem(entry.data));
    }
    applyColumnWidths(m_values, { 200, 120, 420 }, 2);

    m_summary->setText(accessible
                           ? QStringLiteral("%1\\%2：%3 个子键 · %4 个值").arg(hive, path).arg(keys.size()).arg(values.size())
                           : QStringLiteral("%1\\%2：无法打开（权限不足或键不存在）").arg(hive, path));
}

QString RegistryPage::selectedValueName() const
{
    const int row = m_values->currentRow();
    if (row < 0)
        return QString();
    const QTableWidgetItem* item = m_values->item(row, 0);
    return item ? item->text() : QString();
}

quint32 RegistryPage::selectedValueType() const
{
    const int row = m_values->currentRow();
    if (row < 0)
        return REG_SZ;
    const QTableWidgetItem* item = m_values->item(row, 1);
    if (!item)
        return REG_SZ;
    const QString name = item->text();
    if (name == QLatin1String("REG_SZ"))
        return REG_SZ;
    if (name == QLatin1String("REG_EXPAND_SZ"))
        return REG_EXPAND_SZ;
    if (name == QLatin1String("REG_MULTI_SZ"))
        return REG_MULTI_SZ;
    if (name == QLatin1String("REG_DWORD"))
        return REG_DWORD;
    if (name == QLatin1String("REG_QWORD"))
        return REG_QWORD;
    if (name == QLatin1String("REG_BINARY"))
        return REG_BINARY;
    return REG_SZ;
}

void RegistryPage::editValue(int row, int column)
{
    if (row < 0 || row >= m_values->rowCount())
        return;
    if (column != 2 && column != 0)
        return;

    QTableWidgetItem* nameItem = m_values->item(row, 0);
    QTableWidgetItem* typeItem = m_values->item(row, 1);
    QTableWidgetItem* dataItem = m_values->item(row, 2);
    if (!nameItem || !typeItem || !dataItem)
        return;

    const QString valueName = nameItem->text();
    const quint32 type = [&typeItem]() {
        const QString name = typeItem->text();
        if (name == QLatin1String("REG_DWORD"))
            return static_cast<quint32>(REG_DWORD);
        if (name == QLatin1String("REG_QWORD"))
            return static_cast<quint32>(REG_QWORD);
        if (name == QLatin1String("REG_BINARY"))
            return static_cast<quint32>(REG_BINARY);
        if (name == QLatin1String("REG_EXPAND_SZ"))
            return static_cast<quint32>(REG_EXPAND_SZ);
        if (name == QLatin1String("REG_MULTI_SZ"))
            return static_cast<quint32>(REG_MULTI_SZ);
        return static_cast<quint32>(REG_SZ);
    }();

    bool ok = false;
    const QString text = QInputDialog::getText(
        this, QStringLiteral("修改注册表值"),
        QStringLiteral("%1\\%2\n值名：%3\n类型：%4\n\nDWORD / QWORD 支持十进制或 0x 十六进制，BINARY 用十六进制串。")
            .arg(currentHive(), currentPath().isEmpty() ? QStringLiteral("(根)") : currentPath())
            .arg(valueName)
            .arg(typeItem->text()),
        QLineEdit::Normal, dataItem->text(), &ok);
    if (!ok)
        return;

    const RegWriteResult result = writeRegistryValue(currentHive(), currentPath(), valueName, type, text);
    AuditLog::instance().record(QStringLiteral("registry-set-value"), 0,
                                QStringLiteral("%1\\%2").arg(currentHive(), currentPath()), result.ok,
                                static_cast<unsigned long>(result.status), result.message);
    m_summary->setText(result.message);
    if (!result.ok)
        QMessageBox::warning(this, QStringLiteral("修改注册表值"), result.message);
    reload();
}

void RegistryPage::newValue()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("新建值"),
                                               QStringLiteral("值名称（留空表示默认值）："), QLineEdit::Normal,
                                               QString(), &ok);
    if (!ok)
        return;

    const QStringList typeNames = { QStringLiteral("REG_SZ"), QStringLiteral("REG_EXPAND_SZ"),
                                    QStringLiteral("REG_DWORD"), QStringLiteral("REG_QWORD"),
                                    QStringLiteral("REG_BINARY") };
    const QString typeName = QInputDialog::getItem(this, QStringLiteral("新建值"), QStringLiteral("类型："),
                                                   typeNames, 0, false, &ok);
    if (!ok)
        return;

    quint32 type = REG_SZ;
    if (typeName == QLatin1String("REG_EXPAND_SZ"))
        type = REG_EXPAND_SZ;
    else if (typeName == QLatin1String("REG_DWORD"))
        type = REG_DWORD;
    else if (typeName == QLatin1String("REG_QWORD"))
        type = REG_QWORD;
    else if (typeName == QLatin1String("REG_BINARY"))
        type = REG_BINARY;

    const QString data = QInputDialog::getText(this, QStringLiteral("新建值"),
                                               QStringLiteral("初始数据："), QLineEdit::Normal, QString(), &ok);
    if (!ok)
        return;

    const RegWriteResult result = writeRegistryValue(currentHive(), currentPath(), name, type, data);
    AuditLog::instance().record(QStringLiteral("registry-new-value"), 0,
                                QStringLiteral("%1\\%2").arg(currentHive(), currentPath()), result.ok,
                                static_cast<unsigned long>(result.status), result.message);
    m_summary->setText(result.message);
    if (!result.ok)
        QMessageBox::warning(this, QStringLiteral("新建值"), result.message);
    reload();
}

void RegistryPage::deleteValue()
{
    const QString name = selectedValueName();
    if (name.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("删除值"), QStringLiteral("请先选择一个值。"));
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("删除值"),
                              QStringLiteral("确认删除 %1 下的值“%2”？此操作不可撤销。").arg(currentPath(), name))
        != QMessageBox::Yes)
        return;

    const RegWriteResult result = deleteRegistryValue(currentHive(), currentPath(), name);
    AuditLog::instance().record(QStringLiteral("registry-delete-value"), 0,
                                QStringLiteral("%1\\%2").arg(currentHive(), currentPath()), result.ok,
                                static_cast<unsigned long>(result.status), result.message);
    m_summary->setText(result.message);
    if (!result.ok)
        QMessageBox::warning(this, QStringLiteral("删除值"), result.message);
    reload();
}

void RegistryPage::newSubKey()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("新建键"), QStringLiteral("子键名称："),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;

    const QString parent = currentPath();
    const QString path = parent.isEmpty() ? name.trimmed() : parent + QLatin1Char('\\') + name.trimmed();
    const RegWriteResult result = createRegistryKey(currentHive(), path);
    AuditLog::instance().record(QStringLiteral("registry-new-key"), 0,
                                QStringLiteral("%1\\%2").arg(currentHive(), path), result.ok,
                                static_cast<unsigned long>(result.status), result.message);
    m_summary->setText(result.message);
    if (!result.ok)
        QMessageBox::warning(this, QStringLiteral("新建键"), result.message);
    reload();
}

void RegistryPage::deleteSubKey()
{
    QString path = currentPath();
    if (path.isEmpty()) {
        const QTreeWidgetItem* item = m_tree->currentItem();
        if (!item) {
            QMessageBox::information(this, QStringLiteral("删除键"),
                                     QStringLiteral("请先在左侧选中一个子键，或进入要删除的键。"));
            return;
        }
        path = item->text(0);
    }

    if (QMessageBox::question(this, QStringLiteral("删除键"),
                              QStringLiteral("确认删除键 %1\\%2 及其所有子键？此操作不可撤销。")
                                  .arg(currentHive(), path))
        != QMessageBox::Yes)
        return;

    const RegWriteResult result = deleteRegistryKey(currentHive(), path);
    AuditLog::instance().record(QStringLiteral("registry-delete-key"), 0,
                                QStringLiteral("%1\\%2").arg(currentHive(), path), result.ok,
                                static_cast<unsigned long>(result.status), result.message);
    m_summary->setText(result.message);
    if (!result.ok)
        QMessageBox::warning(this, QStringLiteral("删除键"), result.message);

    const int index = path.lastIndexOf(QLatin1Char('\\'));
    m_path->setText(index < 0 ? QString() : path.left(index));
    reload();
}

void RegistryPage::enterKey(const QString& name)
{
    const QString path = currentPath();
    m_path->setText(path.isEmpty() ? name : path + QLatin1Char('\\') + name);
    reload();
}

void RegistryPage::goUp()
{
    QString path = currentPath();
    const int index = path.lastIndexOf(QLatin1Char('\\'));
    if (index < 0)
        path.clear();
    else
        path = path.left(index);
    m_path->setText(path);
    reload();
}

void RegistryPage::search()
{
    const QString keyword = m_search->text().trimmed();
    if (keyword.isEmpty()) {
        m_summary->setText(QStringLiteral("请输入要搜索的键名关键字。"));
        return;
    }

    QString error;
    const QStringList results = searchRegistryKeys(currentHive(), currentPath(), keyword, 200, &error);
    if (results.isEmpty()) {
        m_summary->setText(error.isEmpty() ? QStringLiteral("没有匹配的键。") : error);
        return;
    }

    m_tree->clear();
    for (const QString& path : results) {
        auto* item = new QTreeWidgetItem(m_tree);
        item->setText(0, path);
    }
    m_summary->setText(QStringLiteral("匹配 %1 个键（双击进入）").arg(results.size()));
}

void RegistryPage::exportKey()
{
    const QString hive = currentHive();
    const QString path = currentPath();

    QString error;
    const QString text = exportRegistryKey(hive, path, 2, &error);
    if (text.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("导出注册表"), error);
        return;
    }

    const QString target = QFileDialog::getSaveFileName(this, QStringLiteral("导出为 .reg"),
                                                        QStringLiteral("%1.reg").arg(path.isEmpty() ? hive : path.section(QLatin1Char('\\'), -1)),
                                                        QStringLiteral("注册表文件 (*.reg)"));
    if (target.isEmpty())
        return;

    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("导出注册表"),
                             QStringLiteral("无法写入：%1").arg(file.errorString()));
        return;
    }
    file.write(text.toUtf8());
    file.close();

    QMessageBox::information(this, QStringLiteral("导出注册表"),
                             QStringLiteral("已导出当前键（含 2 层子键）到：\n%1").arg(target));
}

// ---------------------------------------------------------------------------
// 文件提权（任意文件 / 文件夹的所有权与 ACL，以及以指定身份启动程序）
// ---------------------------------------------------------------------------
FilePrivilegePage::FilePrivilegePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    buildUi();
}

void FilePrivilegePage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    auto* header = headerBar(this, QStringLiteral("文件提权"), QStringLiteral("文件 / 文件夹 / 程序"), true);
    root->addWidget(header);

    root->addWidget(hintLabel(
        QStringLiteral("提权分两部分：① 对任意文件或文件夹取得所有权、补写“当前用户完全控制”的 ACE、删除拒绝 ACE；"
                       "② 以管理员（UAC runas）/ 当前用户 / 指定账号创建新进程。\n"
                       "取所有权与改 ACL 需要本程序以管理员身份运行（SeTakeOwnershipPrivilege / SeRestorePrivilege）；"
                       "系统保护路径（System32 下受 WRP 保护的文件）仍可能被 Windows 拒绝，这属于系统策略而非本程序限制。"),
        this));

    // ---- 目标路径 ----
    auto* targetRow = new QWidget(this);
    auto* targetLayout = new QHBoxLayout(targetRow);
    targetLayout->setContentsMargins(0, 0, 0, 0);
    targetLayout->setSpacing(8);
    m_target = new QLineEdit(targetRow);
    m_target->setPlaceholderText(QStringLiteral("要提权的文件或文件夹路径"));
    targetLayout->addWidget(m_target, 1);

    auto* browseFile = new QPushButton(QStringLiteral("选文件…"), targetRow);
    browseFile->setCursor(Qt::PointingHandCursor);
    auto* browseDir = new QPushButton(QStringLiteral("选文件夹…"), targetRow);
    browseDir->setCursor(Qt::PointingHandCursor);
    auto* inspect = new QPushButton(QStringLiteral("读取权限"), targetRow);
    inspect->setCursor(Qt::PointingHandCursor);
    auto* takeOwn = new QPushButton(QStringLiteral("取得所有权"), targetRow);
    takeOwn->setProperty("danger", true);
    takeOwn->setCursor(Qt::PointingHandCursor);
    auto* grant = new QPushButton(QStringLiteral("授予完全控制"), targetRow);
    grant->setProperty("danger", true);
    grant->setCursor(Qt::PointingHandCursor);
    auto* deny = new QPushButton(QStringLiteral("删除拒绝项"), targetRow);
    deny->setCursor(Qt::PointingHandCursor);

    for (QPushButton* button : { browseFile, browseDir, inspect, takeOwn, grant, deny })
        targetLayout->addWidget(button);
    root->addWidget(targetRow);

    m_dangerButtons = { takeOwn, grant, deny };

    // 递归开关：默认不勾（默认递归会把整棵子树全走一遍，动辄上万项，界面像死了一样）
    auto* recursiveRow = new QWidget(this);
    auto* recursiveLayout = new QHBoxLayout(recursiveRow);
    recursiveLayout->setContentsMargins(0, 0, 0, 0);
    recursiveLayout->setSpacing(8);
    m_recursive = new QCheckBox(QStringLiteral("递归处理子项（文件夹下所有文件与子目录）"), recursiveRow);
    m_recursive->setChecked(false);
    m_recursive->setCursor(Qt::PointingHandCursor);
    recursiveLayout->addWidget(m_recursive);
    m_recursiveHint = hintLabel(
        QStringLiteral("默认只处理当前这一个对象；勾选递归后最多处理 5000 个对象，遇到目录联接 / 符号链接不跟随。"),
        recursiveRow);
    recursiveLayout->addWidget(m_recursiveHint, 1);
    root->addWidget(recursiveRow);

    m_access = new QPlainTextEdit(this);
    m_access->setReadOnly(true);
    m_access->setMinimumHeight(110);
    m_access->setMaximumHeight(150);
    m_access->setPlaceholderText(QStringLiteral("所有者 / ACE 数量 / 可写状态"));
    root->addWidget(m_access);

    m_result = hintLabel(QStringLiteral("尚未执行任何提权操作。"), this);
    root->addWidget(m_result);

    // ---- 以指定身份启动 ----
    auto* launchCard = new QFrame(this);
    launchCard->setObjectName(QStringLiteral("Card"));
    auto* launchLayout = new QVBoxLayout(launchCard);
    launchLayout->setContentsMargins(14, 12, 14, 12);
    launchLayout->setSpacing(8);

    auto* launchTitle = new QLabel(QStringLiteral("以指定身份启动新程序"), launchCard);
    launchTitle->setObjectName(QStringLiteral("CardTitle"));
    launchLayout->addWidget(launchTitle);
    launchLayout->addWidget(hintLabel(QStringLiteral("凭据只在内存里使用，不写盘、不进日志；本程序自身不提权，只负责创建进程。"),
                                      launchCard));

    auto* programRow = new QWidget(launchCard);
    auto* programLayout = new QHBoxLayout(programRow);
    programLayout->setContentsMargins(0, 0, 0, 0);
    programLayout->setSpacing(8);
    m_program = new QLineEdit(programRow);
    m_program->setPlaceholderText(QStringLiteral("要启动的程序（.exe / .bat / .cmd / 文档）"));
    programLayout->addWidget(m_program, 1);
    auto* browseProgramButton = new QPushButton(QStringLiteral("浏览…"), programRow);
    browseProgramButton->setCursor(Qt::PointingHandCursor);
    programLayout->addWidget(browseProgramButton);
    launchLayout->addWidget(programRow);

    auto* identityRow = new QWidget(launchCard);
    auto* identityLayout = new QHBoxLayout(identityRow);
    identityLayout->setContentsMargins(0, 0, 0, 0);
    identityLayout->setSpacing(8);
    m_arguments = new QLineEdit(identityRow);
    m_arguments->setPlaceholderText(QStringLiteral("命令行参数（可空）"));
    identityLayout->addWidget(m_arguments, 2);

    m_mode = new QComboBox(identityRow);
    m_mode->addItem(QStringLiteral("管理员（UAC）"), 0);
    m_mode->addItem(QStringLiteral("当前用户"), 1);
    m_mode->addItem(QStringLiteral("指定账号"), 2);
    identityLayout->addWidget(m_mode);

    m_accountRow = new QWidget(identityRow);
    auto* accountLayout = new QHBoxLayout(m_accountRow);
    accountLayout->setContentsMargins(0, 0, 0, 0);
    accountLayout->setSpacing(6);
    m_user = new QLineEdit(m_accountRow);
    m_user->setPlaceholderText(QStringLiteral("用户名"));
    m_domain = new QLineEdit(m_accountRow);
    m_domain->setPlaceholderText(QStringLiteral("域（可空）"));
    m_domain->setMaximumWidth(120);
    m_password = new QLineEdit(m_accountRow);
    m_password->setPlaceholderText(QStringLiteral("密码"));
    m_password->setEchoMode(QLineEdit::Password);
    accountLayout->addWidget(m_user);
    accountLayout->addWidget(m_domain);
    accountLayout->addWidget(m_password);
    m_accountRow->setVisible(false);
    identityLayout->addWidget(m_accountRow, 3);

    auto* launchButton = new QPushButton(QStringLiteral("启动程序"), identityRow);
    launchButton->setProperty("accent", true);
    launchButton->setCursor(Qt::PointingHandCursor);
    identityLayout->addWidget(launchButton);
    launchLayout->addWidget(identityRow);

    m_launchResult = hintLabel(QStringLiteral("尚未启动任何程序。"), launchCard);
    launchLayout->addWidget(m_launchResult);

    root->addWidget(launchCard);
    root->addStretch(1);

    connect(browseFile, &QPushButton::clicked, this, &FilePrivilegePage::browseTarget);
    connect(browseDir, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("选择文件夹"));
        if (!path.isEmpty())
            m_target->setText(path);
    });
    connect(inspect, &QPushButton::clicked, this, &FilePrivilegePage::refreshAccess);
    connect(takeOwn, &QPushButton::clicked, this, &FilePrivilegePage::runTakeOwnership);
    connect(grant, &QPushButton::clicked, this, &FilePrivilegePage::runGrantControl);
    connect(deny, &QPushButton::clicked, this, &FilePrivilegePage::runRemoveDeny);
    connect(browseProgramButton, &QPushButton::clicked, this, &FilePrivilegePage::browseProgram);
    connect(launchButton, &QPushButton::clicked, this, &FilePrivilegePage::launchProgram);
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_accountRow->setVisible(m_mode->itemData(index).toInt() == 2);
    });
    connect(m_target, &QLineEdit::returnPressed, this, &FilePrivilegePage::refreshAccess);
}

void FilePrivilegePage::browseTarget()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择文件"), QString(),
                                                      QStringLiteral("所有文件 (*.*)"));
    if (!path.isEmpty()) {
        m_target->setText(path);
        refreshAccess();
    }
}

void FilePrivilegePage::browseProgram()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择程序"), QString(),
                                                      QStringLiteral("程序 (*.exe *.bat *.cmd *.msi);;所有文件 (*.*)"));
    if (!path.isEmpty())
        m_program->setText(path);
}

void FilePrivilegePage::refreshAccess()
{
    const QString path = m_target->text().trimmed();
    if (path.isEmpty()) {
        m_access->setPlainText(QStringLiteral("请先指定一个文件或文件夹。"));
        return;
    }
    m_access->setPlainText(describeFileAccess(path));
}

void FilePrivilegePage::setBusy(bool busy, const QString& text)
{
    m_busy = busy;
    for (QPushButton* button : m_dangerButtons)
        button->setEnabled(!busy);
    m_recursive->setEnabled(!busy);
    if (!text.isEmpty())
        m_result->setText(text);
}

void FilePrivilegePage::runPrivilegeTask(int kind, const QString& path, bool recursive)
{
    if (m_busy)
        return;

    const QString operation = kind == 0   ? QStringLiteral("file-take-ownership")
                              : kind == 1 ? QStringLiteral("file-grant-full-control")
                                          : QStringLiteral("file-remove-deny");
    setBusy(true, recursive ? QStringLiteral("处理中（递归，最多 5000 个对象）…") : QStringLiteral("处理中…"));

    // 后台线程执行：递归遍历上万项时界面仍然可以拖动、不再假死
    QPointer<FilePrivilegePage> guard(this);
    std::thread([guard, kind, path, recursive, operation]() {
        const FilePrivilegeResult result = kind == 0   ? takeOwnership(path, recursive)
                                           : kind == 1 ? grantFullControl(path, recursive)
                                                       : removeDenyEntries(path, recursive);
        AuditLog::instance().record(operation, 0, path, result.ok, result.win32Error, result.message);

        if (!guard)
            return;
        const QString finalMessage = result.message;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, finalMessage]() {
                if (!guard)
                    return;
                guard->setBusy(false, finalMessage);
                guard->refreshAccess();
            },
            Qt::QueuedConnection);
    }).detach();
}

void FilePrivilegePage::runTakeOwnership()
{
    const QString path = m_target->text().trimmed();
    if (path.isEmpty()) {
        m_result->setText(QStringLiteral("请先指定路径。"));
        return;
    }
    const bool recursive = m_recursive->isChecked() && QFileInfo(path).isDir();
    runPrivilegeTask(0, path, recursive);
}

void FilePrivilegePage::runGrantControl()
{
    const QString path = m_target->text().trimmed();
    if (path.isEmpty()) {
        m_result->setText(QStringLiteral("请先指定路径。"));
        return;
    }
    const bool recursive = m_recursive->isChecked() && QFileInfo(path).isDir();
    runPrivilegeTask(1, path, recursive);
}

void FilePrivilegePage::runRemoveDeny()
{
    const QString path = m_target->text().trimmed();
    if (path.isEmpty()) {
        m_result->setText(QStringLiteral("请先指定路径。"));
        return;
    }
    const bool recursive = m_recursive->isChecked() && QFileInfo(path).isDir();
    runPrivilegeTask(2, path, recursive);
}

void FilePrivilegePage::launchProgram()
{
    const QString program = m_program->text().trimmed();
    if (program.isEmpty()) {
        m_launchResult->setText(QStringLiteral("请先选择要启动的程序。"));
        return;
    }

    const QString arguments = m_arguments->text();
    const int mode = m_mode->currentData().toInt();
    QString error;
    bool ok = false;
    QString description;

    if (mode == 0) {
        ok = launchElevated(program, arguments, &error);
        description = QStringLiteral("以管理员身份（runas）");
    } else if (mode == 1) {
        quint32 pid = 0;
        ok = launchCurrentUser(program, arguments, &error, &pid);
        description = ok ? QStringLiteral("以当前用户，PID %1").arg(pid) : QStringLiteral("以当前用户");
    } else {
        const QString password = m_password->text();
        if (m_user->text().trimmed().isEmpty() || password.isEmpty()) {
            m_launchResult->setText(QStringLiteral("以指定账号运行需要用户名与密码。"));
            return;
        }
        quint32 pid = 0;
        ok = launchAsUser(program, arguments, m_user->text(), m_domain->text(), password, &error, &pid);
        description = ok ? QStringLiteral("以 %1，PID %2").arg(m_user->text(), QString::number(pid))
                         : QStringLiteral("以 %1").arg(m_user->text());
    }

    AuditLog::instance().record(QStringLiteral("launch-process"), 0, program, ok, 0,
                                QStringLiteral("%1：%2").arg(description, ok ? QStringLiteral("已创建进程") : error));
    if (ok) {
        m_launchResult->setText(QStringLiteral("已启动（%1）：%2").arg(description, program));
        m_password->clear();
    } else {
        m_launchResult->setText(QStringLiteral("启动失败（%1）：%2").arg(description, error));
    }
}

} // namespace Sn
