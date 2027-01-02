#pragma once

// 个性化配置：自定义背景 / 主题色 / 顶栏自定义控件 / 窗口蒙板。
// 配置存独立的 personalization.ini（与 SudoNative.ini 同目录），方便单独重置或整份拷走。

#include <QColor>
#include <QString>
#include <QStringList>

namespace Sn {

// 背景图填充方式
enum class BackdropFit {
    Fill = 0,      // 铺满（等比放大后裁切）
    Fit = 1,       // 适应（等比缩小后留边）
    Stretch = 2,   // 拉伸（不保持比例）
    Tile = 3,      // 平铺
    Center = 4,    // 居中（原始大小）
};

struct BackdropConfig
{
    bool enabled = false;
    QString path;                 // 图片（png/jpg/bmp/webp）或动图（gif）
    BackdropFit fit = BackdropFit::Fill;
    int blur = 0;                 // 0..24 px
    int opacity = 100;            // 10..100 %
    int scrimColor = 0;           // 0 黑 / 1 白 / 2 主题色
    int scrimStrength = 0;        // 0..80 %（压在图片上的蒙板，保证文字可读）
};

// 窗口蒙板：整窗柔光层，只压亮度，不吃鼠标事件
struct WindowMaskConfig
{
    bool enabled = false;
    int color = 0;                // 0 黑 / 1 暖白 / 2 主题色
    int strength = 0;             // 0..70 %
};

// 主题色：只存基色，末端色由基色推导（同色系渐变）
struct AccentConfig
{
    QString start;                // 空 = 品牌蓝 #2563EB
    QString end;                  // 空 = 品牌青 #06B6D4
    bool isCustom() const { return !start.isEmpty(); }
};

struct PersonalizeConfig
{
    BackdropConfig backdrop;
    WindowMaskConfig mask;
    AccentConfig accent;
    QStringList quickChips;       // 顶栏自定义控件的 id 序列
};

namespace Personalization {

PersonalizeConfig defaults();
PersonalizeConfig load();
void save(const PersonalizeConfig& config);
// 清空整个配置（回到默认外观）
void reset();

// 顶栏可用的自定义控件 id / 显示名
QStringList knownQuickChips();
QString quickChipLabel(const QString& id);

// 蒙板颜色：0 黑 / 1 暖白 / 2 主题色
QColor maskColor(int index, const QColor& accent);

// 主题色推导：基色 -> {start, end}。
// 用户可能挑一个很亮的颜色，白字会糊；这里把亮度钳到 28%..55%，
// 末端色按色相 -28°、亮度 -6% 生成同色系渐变。
AccentConfig deriveAccent(const QColor& base);
// 把任意字符串归一成 "#RRGGBB"；非法返回空
QString normalizeHex(const QString& text);

QString fitLabel(BackdropFit fit);
BackdropFit fitFromIndex(int index);
int fitToIndex(BackdropFit fit);

} // namespace Personalization
} // namespace Sn
