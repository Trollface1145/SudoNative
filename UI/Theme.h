#pragma once

#include <QColor>
#include <QFont>
#include <QString>

namespace Sn {
namespace Theme {

// 明暗主题：切换后颜色取值与样式表都跟着变（暗色用于夜间诊断）
void setDarkMode(bool dark);
bool isDarkMode();

// 自定义主题色：传无效色即恢复品牌蓝青；样式表与曲线颜色都取自这两个值
void setAccent(const QColor& start, const QColor& end);
bool hasCustomAccent();

// 页面底色透明：启用自定义背景时打开，让背景图从页面底下透出来（卡片仍是半透明白）
void setGlassPages(bool glass);
bool glassPages();

// 品牌色：蓝 -> 青（禁止蓝紫渐变）；设置过主题色时返回用户的颜色
QColor accentStart();      // #2563EB
QColor accentEnd();        // #06B6D4
QColor background();       // #F5F7FA
QColor surface();          // rgba(255,255,255,0.88)
QColor surfaceDense();     // rgba(255,255,255,0.92)
QColor textPrimary();      // #0F172A
QColor textSecondary();    // #475569
QColor border();           // #D8E1EE
QColor borderAccent();     // rgba(37,99,235,0.16)
QColor danger();           // #DC2626
QColor warning();          // #D97706
QColor success();          // #059669

QString accentGradientStyle();   // 供 QSS 复用的 qlineargradient 片段

QFont applicationFont();

// opacityPercent：控件（按钮 / 输入框 / 顶栏）的不透明度 75 / 85 / 100。
// scalePercent：界面缩放 100 / 110 / 125，影响基础字号。
// 窗口本身保持不透明，避免整窗半透明影响密集表格可读性。
QString globalStyleSheet(int opacityPercent = 100, int scalePercent = 100);

} // namespace Theme
} // namespace Sn
