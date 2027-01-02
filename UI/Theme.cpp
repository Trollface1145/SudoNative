#include "UI/Theme.h"

#include <QFontDatabase>

namespace Sn {
namespace Theme {

namespace {
bool s_dark = false;
bool s_glass = false;
QColor s_accentStart;
QColor s_accentEnd;

QColor blend(const QColor& a, const QColor& b, qreal ratio)
{
    return QColor(qRound(a.red() * ratio + b.red() * (1.0 - ratio)),
                  qRound(a.green() * ratio + b.green() * (1.0 - ratio)),
                  qRound(a.blue() * ratio + b.blue() * (1.0 - ratio)));
}

QString rgbaText(const QColor& color)
{
    return QStringLiteral("rgba(%1, %2, %3,").arg(color.red()).arg(color.green()).arg(color.blue());
}
}  // namespace

void setDarkMode(bool dark) { s_dark = dark; }
bool isDarkMode() { return s_dark; }

void setAccent(const QColor& start, const QColor& end)
{
    s_accentStart = start.isValid() ? start : QColor();
    s_accentEnd = end.isValid() ? end : QColor();
    if (s_accentStart.isValid() && !s_accentEnd.isValid())
        s_accentEnd = s_accentStart;
}

bool hasCustomAccent() { return s_accentStart.isValid(); }

void setGlassPages(bool glass) { s_glass = glass; }
bool glassPages() { return s_glass; }

QColor accentStart() { return s_accentStart.isValid() ? s_accentStart : QColor(0x25, 0x63, 0xEB); }
QColor accentEnd() { return s_accentEnd.isValid() ? s_accentEnd : QColor(0x06, 0xB6, 0xD4); }
QColor background() { return s_dark ? QColor(0x0B, 0x11, 0x20) : QColor(0xF5, 0xF7, 0xFA); }
QColor surface() { return s_dark ? QColor(20, 30, 48, 224) : QColor(255, 255, 255, 224); }
QColor surfaceDense() { return s_dark ? QColor(23, 34, 54, 235) : QColor(255, 255, 255, 235); }
QColor textPrimary() { return s_dark ? QColor(0xE6, 0xED, 0xF7) : QColor(0x0F, 0x17, 0x2A); }
QColor textSecondary() { return s_dark ? QColor(0x9F, 0xB0, 0xC7) : QColor(0x47, 0x55, 0x69); }
QColor border() { return s_dark ? QColor(0x26, 0x36, 0x4F) : QColor(0xD8, 0xE1, 0xEE); }
QColor borderAccent() { return QColor(37, 99, 235, 41); }
QColor danger() { return QColor(0xDC, 0x26, 0x26); }
QColor warning() { return QColor(0xD9, 0x77, 0x06); }
QColor success() { return QColor(0x05, 0x96, 0x69); }

QString accentGradientStyle()
{
    return QStringLiteral("qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2)")
        .arg(accentStart().name(QColor::HexRgb), accentEnd().name(QColor::HexRgb));
}

QFont applicationFont()
{
    QFont font;
    font.setFamilies({ QStringLiteral("Segoe UI Variable Text"),
                       QStringLiteral("Microsoft YaHei UI"),
                       QStringLiteral("Microsoft YaHei"),
                       QStringLiteral("Segoe UI") });
    font.setPointSizeF(9.5);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

QString globalStyleSheet(int opacityPercent, int scalePercent)
{
    const int percent = (opacityPercent == 75 || opacityPercent == 85 || opacityPercent == 100)
                            ? opacityPercent
                            : 100;
    const int scale = (scalePercent >= 80 && scalePercent <= 200) ? scalePercent : 100;
    const int baseFontPx = qBound(10, 13 * scale / 100, 26);
    // 控件不透明度：基准值乘以用户选择的百分比，窗口本身保持不透明
    const int buttonAlpha = qBound(20, 90 * percent / 100, 100);
    const int inputAlpha = qBound(20, 96 * percent / 100, 100);
    const int barAlpha = qBound(10, 62 * percent / 100, 100);

    QString sheet = QStringLiteral(R"(
QWidget {
    color: #0F172A;
    font-size: @@FONT@@px;
}

QMainWindow, QDialog {
    background-color: #F5F7FA;
}

QWidget#PageRoot {
    background-color: #F5F7FA;
}

QWidget#TopBar {
    background-color: rgba(255, 255, 255, @@BAR@@%);
    border-bottom: 1px solid rgba(37, 99, 235, 16%);
}

QWidget#Banner {
    background-color: rgba(255, 255, 255, 90%);
    border: 1px solid rgba(37, 99, 235, 16%);
    border-radius: 10px;
}

QWidget#BannerDanger {
    background-color: rgba(255, 255, 255, 92%);
    border: 1px solid rgba(220, 38, 38, 40%);
    border-radius: 10px;
}

QFrame#Card {
    background-color: rgba(255, 255, 255, 88%);
    border: 1px solid rgba(37, 99, 235, 16%);
    border-radius: 10px;
}

QFrame#DenseCard {
    background-color: rgba(255, 255, 255, 92%);
    border: 1px solid #D8E1EE;
    border-radius: 10px;
}

QFrame#CardDanger {
    background-color: rgba(255, 255, 255, 92%);
    border: 1px solid rgba(220, 38, 38, 42%);
    border-radius: 10px;
}

QLabel#AppTitle {
    font-size: 16px;
    font-weight: 600;
    color: #0F172A;
}

QLabel#AppSubtitle {
    font-size: 11px;
    color: #475569;
}

QLabel#CardTitle {
    font-size: 13px;
    font-weight: 600;
    color: #0F172A;
}

QLabel#FieldLabel {
    color: #475569;
}

QLabel#FieldValue {
    color: #0F172A;
    font-weight: 500;
}

QLabel#HintText {
    color: #475569;
    font-size: 12px;
}

QLabel#MetricValue {
    color: #0F172A;
    font-size: 17px;
    font-weight: 600;
}

QLabel#ChipOk {
    color: #059669;
    background-color: rgba(5, 150, 105, 10%);
    border: 1px solid rgba(5, 150, 105, 28%);
    border-radius: 9px;
    padding: 2px 10px;
    font-size: 12px;
}

QLabel#ChipWarn {
    color: #D97706;
    background-color: rgba(217, 119, 6, 10%);
    border: 1px solid rgba(217, 119, 6, 28%);
    border-radius: 9px;
    padding: 2px 10px;
    font-size: 12px;
}

QLabel#ChipDanger {
    color: #DC2626;
    background-color: rgba(220, 38, 38, 08%);
    border: 1px solid rgba(220, 38, 38, 28%);
    border-radius: 9px;
    padding: 2px 10px;
    font-size: 12px;
}

QLabel#ChipMuted {
    color: #475569;
    background-color: rgba(71, 85, 105, 08%);
    border: 1px solid rgba(71, 85, 105, 22%);
    border-radius: 9px;
    padding: 2px 10px;
    font-size: 12px;
}

QPushButton {
    background-color: rgba(255, 255, 255, @@BTN@@%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    padding: 6px 14px;
    color: #0F172A;
}

QPushButton:hover {
    border-color: #2563EB;
    color: #2563EB;
}

QPushButton:pressed {
    background-color: rgba(37, 99, 235, 10%);
}

QPushButton:disabled {
    color: #94A3B8;
    background-color: rgba(248, 250, 252, 75%);
    border-color: #E2E8F0;
}

QPushButton[nav="true"] {
    background-color: transparent;
    border: none;
    border-radius: 8px;
    padding: 6px 6px;
    color: #475569;
    font-weight: 500;
    font-size: 11px;
}

QPushButton[nav="true"]:hover {
    color: #2563EB;
    background-color: rgba(37, 99, 235, 07%);
}

QPushButton[nav="true"]:checked {
    color: #FFFFFF;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
}

QPushButton[subnav="true"] {
    background-color: transparent;
    border: 1px solid rgba(37, 99, 235, 22%);
    border-radius: 12px;
    padding: 3px 12px;
    color: #475569;
    font-weight: 500;
}

QPushButton[subnav="true"]:hover {
    color: #2563EB;
    border-color: rgba(37, 99, 235, 55%);
}

QPushButton[subnav="true"]:checked {
    color: #FFFFFF;
    border-color: transparent;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
}

QPushButton[accent="true"] {
    color: #FFFFFF;
    border: none;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
}

QPushButton[accent="true"]:hover {
    color: #FFFFFF;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #1D4ED8, stop:1 #0891B2);
}

QPushButton[danger="true"] {
    color: #DC2626;
    background-color: rgba(220, 38, 38, 06%);
    border: 1px solid rgba(220, 38, 38, 45%);
}

QPushButton[danger="true"]:hover {
    background-color: rgba(220, 38, 38, 12%);
    color: #B91C1C;
}

QPushButton[danger="true"]:disabled {
    color: #B9A0A0;
    background-color: rgba(248, 250, 252, 75%);
    border-color: #E7D6D6;
}

QToolButton {
    background-color: rgba(255, 255, 255, @@BTN@@%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    padding: 6px 12px;
    color: #0F172A;
}

QToolButton:hover {
    border-color: #2563EB;
    color: #2563EB;
}

QToolButton:disabled {
    color: #94A3B8;
    border-color: #E2E8F0;
}

QToolButton[danger="true"] {
    color: #DC2626;
    border: 1px solid rgba(220, 38, 38, 45%);
    background-color: rgba(220, 38, 38, 06%);
}

QToolButton::menu-indicator {
    image: none;
    width: 0;
}

QLineEdit, QComboBox, QSpinBox {
    background-color: rgba(255, 255, 255, @@INPUT@@%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    padding: 5px 10px;
    selection-background-color: rgba(37, 99, 235, 25%);
}

QLineEdit:focus, QComboBox:focus, QSpinBox:focus {
    border-color: #2563EB;
}

QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: center right;
    border-left: 1px solid #E2E8F0;
    margin: 3px 3px 3px 0px;
    width: 20px;
}

QComboBox QAbstractItemView {
    background-color: #FFFFFF;
    border: 1px solid #D8E1EE;
    selection-background-color: rgba(37, 99, 235, 12%);
    selection-color: #0F172A;
}

QPlainTextEdit, QTextEdit, QTextBrowser {
    background-color: rgba(255, 255, 255, 92%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    selection-background-color: rgba(37, 99, 235, 25%);
    selection-color: #0F172A;
}

QListView, QTreeView {
    background-color: rgba(255, 255, 255, 92%);
    alternate-background-color: rgba(248, 250, 252, 92%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    selection-background-color: rgba(37, 99, 235, 12%);
    selection-color: #0F172A;
}

QScrollArea {
    border: none;
    background: transparent;
}

QScrollArea > QWidget > QWidget {
    background: transparent;
}

QTableView, QTableWidget {
    background-color: rgba(255, 255, 255, 92%);
    alternate-background-color: rgba(248, 250, 252, 92%);
    border: 1px solid #D8E1EE;
    border-radius: 10px;
    gridline-color: rgba(216, 225, 238, 75%);
    selection-background-color: rgba(37, 99, 235, 12%);
    selection-color: #0F172A;
}

QHeaderView::section {
    background-color: rgba(241, 245, 249, 96%);
    color: #475569;
    border: none;
    border-right: 1px solid rgba(216, 225, 238, 9%);
    border-bottom: 1px solid #D8E1EE;
    padding: 4px 8px;
    font-weight: 600;
    font-size: 12px;
}

QHeaderView::section:hover {
    color: #2563EB;
}

QTableCornerButton::section {
    background-color: rgba(241, 245, 249, 96%);
    border: none;
}

QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 2px;
}

QScrollBar::handle:vertical {
    background: rgba(71, 85, 105, 32%);
    border-radius: 5px;
    min-height: 28px;
}

QScrollBar::handle:vertical:hover {
    background: rgba(37, 99, 235, 55%);
}

QScrollBar:horizontal {
    background: transparent;
    height: 10px;
    margin: 2px;
}

QScrollBar::handle:horizontal {
    background: rgba(71, 85, 105, 32%);
    border-radius: 5px;
    min-width: 28px;
}

QScrollBar::add-line, QScrollBar::sub-line {
    width: 0;
    height: 0;
}

QScrollBar::add-page, QScrollBar::sub-page {
    background: transparent;
}

QMenu {
    background-color: #FFFFFF;
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    padding: 4px;
}

QTabWidget {
    /* 去掉标签条上方那条贯穿整行的横线：外层控件不再画边框 */
    border: none;
    background: transparent;
}

QTabWidget::pane {
    /* 去掉标签条下方那条多余的横线：pane 不再画上边框，也不再下移 */
    border: 1px solid #D8E1EE;
    border-top: none;
    border-radius: 0px 10px 10px 10px;
    background-color: rgba(255, 255, 255, 88%);
    top: 0px;
}

QTabBar::tab {
    background-color: rgba(255, 255, 255, 72%);
    color: #475569;
    border: 1px solid #D8E1EE;
    border-bottom: none;
    border-top-left-radius: 8px;
    border-top-right-radius: 8px;
    padding: 6px 18px;
    margin-right: 4px;
    min-width: 56px;
}

QTabBar::tab:selected {
    background-color: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
    color: #FFFFFF;
    border-color: #2563EB;
}

QTabBar::tab:hover:!selected {
    color: #1D4ED8;
    border-color: #C7D2E1;
}

QMenu::item {
    padding: 6px 22px;
    border-radius: 6px;
}

QMenu::item:selected {
    background-color: rgba(37, 99, 235, 10%);
    color: #2563EB;
}

QMenu::item:disabled {
    color: #94A3B8;
}

QMenu::separator {
    height: 1px;
    background: #D8E1EE;
    margin: 4px 8px;
}

QStatusBar {
    background-color: rgba(255, 255, 255, 72%);
    border-top: 1px solid rgba(37, 99, 235, 16%);
    color: #475569;
}

QStatusBar::item {
    border: none;
}

QProgressBar {
    background-color: rgba(216, 225, 238, 55%);
    border: none;
    border-radius: 5px;
    height: 10px;
    text-align: center;
    color: #475569;
}

QProgressBar::chunk {
    border-radius: 5px;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
}

QProgressBar[danger="true"]::chunk {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #DC2626, stop:1 #F97316);
}

QCheckBox {
    spacing: 8px;
    color: #0F172A;
}

QCheckBox::indicator {
    width: 15px;
    height: 15px;
    border: 1px solid #C7D2E1;
    border-radius: 4px;
    background-color: #FFFFFF;
}

QCheckBox::indicator:checked {
    background-color: #2563EB;
    border-color: #2563EB;
}

QRadioButton {
    spacing: 8px;
    color: #0F172A;
}

QRadioButton::indicator {
    width: 15px;
    height: 15px;
    border: 1px solid #C7D2E1;
    border-radius: 8px;
    background-color: #FFFFFF;
}

QRadioButton::indicator:checked {
    border: 4px solid #2563EB;
    background-color: #FFFFFF;
}

QPushButton:disabled, QCheckBox:disabled, QRadioButton:disabled, QLabel:disabled {
    color: #94A3B8;
}

QGroupBox {
    border: 1px solid #D8E1EE;
    border-radius: 10px;
    margin-top: 14px;
    padding: 12px 12px 8px 12px;
    background-color: rgba(255, 255, 255, 88%);
}

QGroupBox::title {
    subcontrol-origin: margin;
    left: 12px;
    padding: 0 4px;
    color: #0F172A;
    font-weight: 600;
}

QToolTip {
    background-color: #0F172A;
    color: #F8FAFC;
    border: none;
    padding: 5px 8px;
    border-radius: 6px;
}

QToolButton[quick="true"] {
    background-color: transparent;
    border: 1px solid rgba(37, 99, 235, 22%);
    border-radius: 11px;
    padding: 2px 9px;
    color: #475569;
    font-size: 12px;
    font-weight: 500;
}

QToolButton[quick="true"]:hover {
    color: #2563EB;
    border-color: rgba(37, 99, 235, 55%);
}

QPushButton[swatch="true"] {
    border: 1px solid #D8E1EE;
    border-radius: 8px;
    padding: 0px;
    min-width: 30px;
    max-width: 30px;
    min-height: 30px;
    max-height: 30px;
}

QPushButton[swatch="true"][picked="true"] {
    border: 2px solid #0F172A;
}

QListWidget#ChipList {
    background-color: rgba(255, 255, 255, 92%);
    border: 1px solid #D8E1EE;
    border-radius: 8px;
}
)");

    sheet.replace(QStringLiteral("@@BTN@@"), QString::number(buttonAlpha));
    sheet.replace(QStringLiteral("@@INPUT@@"), QString::number(inputAlpha));
    sheet.replace(QStringLiteral("@@BAR@@"), QString::number(barAlpha));
    sheet.replace(QStringLiteral("@@FONT@@"), QString::number(baseFontPx));

    if (s_dark) {
        // 暗色：同一份样式表按固定顺序换色，避免维护两份 QSS
        struct Swap { const char* from; const char* to; };
        static const Swap swaps[] = {
            { "background-color: #FFFFFF;", "background-color: #1B2740;" },
            { "#F5F7FA", "#0B1120" },
            { "#F8FAFC", "#0F1A2E" },
            { "#0F172A", "#E6EDF7" },
            { "#475569", "#9FB0C7" },
            { "#94A3B8", "#A9B8CC" },
            { "#D8E1EE", "#26364F" },
            { "#E2E8F0", "#26364F" },
            { "#C7D2E1", "#2E405B" },
            { "#E7D6D6", "#4B2B2B" },
            { "#B9A0A0", "#9C8080" },
            { "rgba(255, 255, 255,", "rgba(19, 28, 46," },
            { "rgba(248, 250, 252,", "rgba(14, 22, 38," },
            { "rgba(241, 245, 249,", "rgba(17, 26, 42," },
            { "rgba(216, 225, 238,", "rgba(38, 54, 79," },
            { "rgba(71, 85, 105,", "rgba(148, 163, 184," },
        };
        for (const Swap& swap : swaps)
            sheet.replace(QLatin1String(swap.from), QLatin1String(swap.to));

        // 状态 chip 的浅色配色在深底上对比不足，暗色下单独给一套
        sheet += QStringLiteral(R"(
QLabel#ChipOk {
    background-color: rgba(16, 185, 129, 0.16);
    color: #6EE7B7;
    border: 1px solid rgba(16, 185, 129, 0.45);
}
QLabel#ChipWarn {
    background-color: rgba(245, 158, 11, 0.16);
    color: #FBBF24;
    border: 1px solid rgba(245, 158, 11, 0.45);
}
QLabel#ChipDanger {
    background-color: rgba(239, 68, 68, 0.18);
    color: #FCA5A5;
    border: 1px solid rgba(239, 68, 68, 0.5);
}
QLabel#ChipMuted {
    background-color: rgba(148, 163, 184, 0.14);
    color: #C7D3E3;
    border: 1px solid rgba(148, 163, 184, 0.4);
}

/* 暗色下 12% 的蓝色选中几乎看不见（应用瞄准镜选中进程后尤其明显），单独加强 */
QTreeView, QListView, QTableView, QTableWidget {
    selection-background-color: #2F4C86;
    selection-color: #FFFFFF;
}
QTreeView::item:selected, QListView::item:selected,
QTableView::item:selected, QTableWidget::item:selected {
    background-color: #2F4C86;
    color: #FFFFFF;
}
QTreeView::item:selected:!active, QListView::item:selected:!active,
QTableView::item:selected:!active, QTableWidget::item:selected:!active {
    background-color: #28406F;
    color: #E8EEF9;
}
QTreeView::item:selected:focus, QListView::item:selected:focus,
QTableView::item:selected:focus, QTableWidget::item:selected:focus {
    background-color: #365AA0;
    color: #FFFFFF;
}
)");
    }

    // 自定义主题色：整份样式表里的品牌蓝青按字符串换掉，避免维护第二份 QSS。
    // 放在暗色替换之后，暗色里那几条强调色选中行也跟着换成主题色的深色版。
    if (s_accentStart.isValid()) {
        const QColor start = accentStart();
        const QColor end = accentEnd();
        const QColor startDeep = start.darker(118);
        const QColor endDeep = end.darker(118);
        const QColor startDark = blend(start, QColor(0x0B, 0x11, 0x20), 0.62);
        const QColor startDarkAlt = blend(start, QColor(0x0B, 0x11, 0x20), 0.48);
        const QColor startDarkFocus = blend(start, QColor(0x0B, 0x11, 0x20), 0.78);

        struct AccentSwap
        {
            const char* from;
            QString to;
        };
        const AccentSwap accentSwaps[] = {
            // name() 给的是小写，样式表里的常量是 #RRGGBB 大写：统一转大写再替换，别两边对不上
            { "#2563EB", start.name(QColor::HexRgb).toUpper() },
            { "#06B6D4", end.name(QColor::HexRgb).toUpper() },
            { "#1D4ED8", startDeep.name(QColor::HexRgb).toUpper() },
            { "#0891B2", endDeep.name(QColor::HexRgb).toUpper() },
            { "rgba(37, 99, 235,", rgbaText(start) },
            { "#2F4C86", startDark.name(QColor::HexRgb) },
            { "#28406F", startDarkAlt.name(QColor::HexRgb) },
            { "#365AA0", startDarkFocus.name(QColor::HexRgb) },
        };
        for (const AccentSwap& swap : accentSwaps)
            sheet.replace(QLatin1String(swap.from), swap.to);
    }

    // 自定义背景：页面底色透明，让背景图透出来（卡片/表格仍是半透明白，字不会发花）
    if (s_glass) {
        // 顶栏与状态栏在背景图上必须更实一些：62% 的白底压不住深色壁纸，灰色字会糊
        const QString barFill = s_dark ? QStringLiteral("rgba(19, 28, 46, 92%)")
                                       : QStringLiteral("rgba(255, 255, 255, 92%)");
        sheet += QStringLiteral(R"(
QWidget#WindowRoot {
    background-color: transparent;
}

QStackedWidget#PageStack QWidget#PageRoot {
    background-color: transparent;
}
)");
        sheet += QStringLiteral("\nQWidget#TopBar { background-color: %1; }\nQStatusBar { background-color: %1; }\n")
                     .arg(barFill);
    }
    return sheet;
}

} // namespace Theme
} // namespace Sn

