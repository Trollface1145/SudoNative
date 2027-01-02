#include "Core/Language.h"

#include <QCoreApplication>
#include <QHash>

#include "Core/Settings.h"

namespace Sn {
namespace Language {

namespace {

// 词典：左侧是代码里的中文原文，右侧是英文。新增界面文案时把原文抄进这张表即可，
// 不用改调用方。数值/路径/运行时拼接串不要放进来。
struct Pair
{
    const char* zh;
    const char* en;
};

const Pair kPairs[] = {
    // ---- 一级导航 / 分组 / 二级入口 ----
    { "主页", "Home" },
    { "资源", "Resources" },
    { "进程", "Processes" },
    { "系统调试", "Debug" },
    { "编辑器", "Editor" },
    { "网络", "Network" },
    { "内存Hook与驱动", "Memory" },
    { "小工具", "Tools" },
    { "稳定性", "Stability" },
    { "分析", "Analysis" },
    { "体检", "Health" },
    { "压力源 / 变速箱", "Stress" },
    { "故障闭环", "Fault loop" },
    { "影子对比", "Shadow" },
    { "应用检查器", "Inspector" },
    { "时间线 / 回放", "Timeline" },
    { "系统体检", "Checkup" },
    { "只读规则", "Rules" },
    { "窗口 / 菜单 / 注册表", "Windows" },
    { "系统调试与诊断", "Diagnostics" },

    // ---- 顶栏状态与菜单 ----
    { "菜单", "Menu" },
    { "管理员", "Admin" },
    { "管理员 · SeDebug", "Admin · SeDebug" },
    { "普通权限", "Standard" },
    { "安全模式", "Safe mode" },
    { "完全模式", "Full mode" },
    { "安全模式（普通权限）", "Safe (standard)" },
    { "进入完全模式（本次运行）", "Enter full mode (this run)" },
    { "切换为安全模式", "Switch to safe mode" },
    { "启用 SeDebugPrivilege", "Enable SeDebugPrivilege" },
    { "启用 SeDebugPrivilege（当前未启用）", "Enable SeDebugPrivilege (currently off)" },
    { "SeDebugPrivilege：已启用", "SeDebugPrivilege: enabled" },
    { "SeDebugPrivilege：令牌中不存在", "SeDebugPrivilege: not in token" },
    { "管理员权限 · SeDebugPrivilege 已启用", "Admin · SeDebug on" },
    { "管理员权限 · SeDebugPrivilege 未启用（菜单里可启用）",
      "Admin · SeDebug off" },
    { "只读：危险能力全部禁用", "Read-only" },
    { "完全模式：用户态危险能力已放开", "Full mode" },
    { "以管理员重启", "Restart as administrator" },
    { "设置…", "Settings…" },
    { "暗色主题", "Dark theme" },
    { "控件不透明度", "Control opacity" },
    { "打开审计日志目录", "Open audit log folder" },
    { "个性化…", "Personalize…" },
    { "关于 SudoNative", "About SudoNative" },
    { "语言", "Language" },
    { "中文", "Chinese" },
    { "English", "English" },
    { "跟随系统", "Follow system" },

    // ---- 快捷 chip ----
    { "个性化", "Personalize" },
    { "瞄准镜", "Crosshair" },
    { "影子对比", "Shadow" },
    { "应用检查器", "Inspector" },
    { "审计目录", "Audit folder" },
    { "设置", "Settings" },
    { "暗色", "Dark" },

    // ---- 通用按钮 ----
    { "刷新", "Refresh" },
    { "开始", "Start" },
    { "停止", "Stop" },
    { "暂停", "Pause" },
    { "继续", "Resume" },
    { "保存", "Save" },
    { "取消", "Cancel" },
    { "确定", "OK" },
    { "关闭", "Close" },
    { "应用", "Apply" },
    { "清除", "Clear" },
    { "上移", "Move up" },
    { "下移", "Move down" },
    { "导出", "Export" },
    { "复制", "Copy" },
    { "打开", "Open" },
    { "删除", "Delete" },
    { "新建", "New" },
    { "搜索", "Search" },
    { "详情", "Details" },
    { "退出", "Quit" },
    { "操作日志", "Operation log" },
    { "尚未读取。", "Not read yet." },
    { "尚未运行。", "Not started yet." },
    { "恢复默认", "Reset to default" },

    // ---- 个性化页 ----
    { "背景、主题色、顶栏控件与窗口蒙板，改完立刻生效。",
      "Backdrop, accent colour, top-bar controls and window mask — changes apply immediately." },
    { "恢复默认外观", "Reset appearance" },
    { "自定义背景", "Custom backdrop" },
    { "启用自定义背景", "Enable custom backdrop" },
    { "未选择图片", "No image selected" },
    { "选择图片…", "Choose image…" },
    { "填充方式", "Fit mode" },
    { "模糊", "Blur" },
    { "不透明度", "Opacity" },
    { "背景蒙板颜色", "Backdrop scrim colour" },
    { "背景蒙板强度", "Backdrop scrim strength" },
    { "近黑", "Near black" },
    { "暖白", "Warm white" },
    { "主题色", "Accent" },
    { "自定义主题色", "Custom accent colour" },
    { "自定义…", "Custom…" },
    { "品牌蓝青", "Brand blue/cyan" },
    { "自定义控件（顶栏快捷入口）", "Top-bar shortcuts" },
    { "已显示", "Shown" },
    { "隐藏", "Hidden" },
    { "窗口蒙板", "Window mask" },
    { "启用窗口蒙板（整窗压亮度）", "Enable window mask (dims the whole window)" },
    { "蒙板颜色", "Mask colour" },
    { "蒙板强度", "Mask strength" },
    { "近黑（夜间）", "Near black (night)" },
    { "暖白（日间柔光）", "Warm white (daylight)" },
    { "未选择背景图", "No backdrop image" },
    { "颜色预览", "Preview" },
    { "勾选即显示在顶栏右侧，列表顺序就是显示顺序。一级导航按钮不够位置时优先往这里放常用入口，别硬塞进一级栏。",
      "Ticked entries appear on the right of the top bar in list order. When the top-level navigation runs out of "
      "room, put the frequently used entries here instead of squeezing them in." },
    { "支持 png / jpg / bmp / webp 与 gif 动图；mp4 视频要 Qt Multimedia，当前构建不含该模块，故不做视频背景。"
      "背景是「垫在下面」的一层，卡片和表格仍是半透明白，文字不会被图片顶花。",
      "png / jpg / bmp / webp and animated gif are supported. mp4 would need Qt Multimedia, which this build does "
      "not link, so video backdrops are deliberately not implemented. The picture sits in its own layer underneath: "
      "cards and tables stay translucent, so text never fights with the image." },
    { "主题色同时作用于按钮、导航高亮、表格选中与曲线颜色。挑到很亮的颜色时会按可读性自动压暗"
      "（亮度钳到 28%–55%），末端色按同色系色相 -28° 推导，保证渐变两端都是一个色系。",
      "The accent colour drives buttons, navigation highlights, table selection and chart lines. Very bright picks "
      "are darkened for readability (lightness clamped to 28%-55%) and the end colour is derived 28 degrees earlier "
      "in hue, so both ends of the gradient stay in one family." },
    { "蒙板是覆盖整窗的一层半透明色，只压亮度、不改对比；它不吃鼠标事件，"
      "下面的按钮、表格、滚轮全都照常操作。",
      "The mask is one translucent layer over the whole window: it lowers brightness without changing contrast and "
      "lets every mouse event through, so buttons, tables and the wheel work as usual." },
    { "自定义控件：%1", "Custom control: %1" },
    { "当前主题色：%1 → %2（自定义）", "Current accent: %1 -> %2 (custom)" },
    { "当前主题色：品牌蓝青 %1 → %2", "Current accent: brand blue/cyan %1 -> %2" },
    { "主题色已恢复品牌蓝青。", "Accent restored to the brand blue/cyan." },
    { "主题色已切换：%1", "Accent switched to %1" },
    { "已恢复默认外观。", "Default appearance restored." },
    { "已清除自定义背景。", "Custom backdrop cleared." },
    { "还没选择背景图片：先点「选择图片…」。", "No backdrop image yet - click \"Choose image...\" first." },

    // ---- 取色器 ----
    { "色相", "Hue" },
    { "饱和度", "Saturation" },
    { "明度", "Value" },
    { "十六进制", "Hex" },
    { "颜色值无效，请填 #RRGGBB。", "Invalid colour, expected #RRGGBB." },

    // ---- 设置对话框 ----
    { "外观", "Appearance" },
    { "采样", "Sampling" },
    { "启动模式", "Startup mode" },
    { "界面缩放", "UI scale" },
    { "主题", "Theme" },
    { "刷新间隔", "Refresh interval" },
    { "浅色（蓝青）", "Light (blue/cyan)" },
    { "只影响按钮、输入框与顶栏的背景；窗口与表格保持不透明。",
      "Only affects the background of buttons, inputs and the top bar; the window and tables stay opaque." },
    { "100%（默认）", "100% (default)" },
    { "显示与分辨率…", "Display and resolution…" },
    { "安全模式（只读）", "Safe mode (read-only)" },
    { "完全模式（允许用户态危险操作）", "Full mode (dangerous user-mode actions allowed)" },
    { "允许降低完整性级别", "Allow lowering integrity level" },
    { "允许删除主程序", "Allow deleting the main executable" },
    { "允许内核组件", "Allow kernel component" },
    { "内核组件 SudoNativeCore.sys", "Kernel component SudoNativeCore.sys" },
    { "部署并启动", "Deploy and start" },
    { "停止并删除服务", "Stop and remove service" },
    { "刷新状态", "Refresh status" },
    { "审计日志", "Audit log" },
    { "打开日志目录", "Open log folder" },
    { "1 秒", "1 second" },
    { "2 秒", "2 seconds" },
    { "5 秒", "5 seconds" },

    // ---- 启动向导 ----
    { "启动选项 · SudoNative", "Startup options · SudoNative" },
    { "启动前选择界面分辨率与本次运行模式（每次启动都会询问）",
      "Pick the resolution and this run's mode before starting (asked on every launch)" },
    { "显示与分辨率", "Display and resolution" },
    { "窗口大小", "Window size" },
    { "自适应当前屏幕", "Fit current screen" },
    { "启动最大化", "Start maximised" },
    { "保护模式（只读 / 安全模式）", "Protected mode (read-only / safe)" },
    { "完全模式（放开用户态危险能力，需要管理员）",
      "Full mode (dangerous user-mode actions, requires administrator)" },

    // ---- 启动页步骤 ----
    { "读取配置", "Reading settings" },
    { "应用主题与语言", "Applying theme and language" },
    { "检测权限与内核组件", "Checking privilege and kernel component" },
    { "构建主窗口与页面", "Building the window and pages" },
    { "采集首帧进程快照", "Taking the first process snapshot" },
    { "就绪", "Ready" },
    { "采样器就绪", "Sampler ready" },
    { "页面构建完成", "Pages built" },
    { "外观就绪", "Appearance ready" },
    { "窗口就绪", "Window ready" },
    { "首帧快照就绪", "First snapshot ready" },

    // ---- 列表/窗口管理页签 ----
    { "窗口管理", "Window manager" },
    { "右键菜单管理", "Context menu" },
    { "注册表管理", "Registry" },
    { "文件提权", "File privilege" },

    // ---- 进程表表头 ----
    { "父进程", "Parent" },
    { "进程名", "Name" },
    { "路径", "Path" },
    { "命令行", "Command line" },
    { "架构", "Arch" },
    { "会话", "Session" },
    { "完整性", "Integrity" },
    { "保护", "Protection" },
    { "用户名", "User" },
    { "启动时间", "Start time" },
    { "线程", "Threads" },
    { "句柄", "Handles" },
    { "工作集", "Working set" },
    { "峰值工作集", "Peak working set" },
    { "私有字节", "Private bytes" },
    { "虚拟大小", "Virtual size" },
    { "页错误", "Page faults" },
    { "优先级", "Priority" },
    { "文件说明", "Description" },
    { "公司", "Company" },
    { "分类", "Category" },
    { "数字签名", "Signature" },
};

Ui s_ui = Ui::Chinese;

const QHash<QString, QString>& zhToEn()
{
    static const QHash<QString, QString> map = []() {
        QHash<QString, QString> result;
        for (const Pair& pair : kPairs)
            result.insert(QString::fromUtf8(pair.zh), QString::fromUtf8(pair.en));
        return result;
    }();
    return map;
}

const QHash<QString, QString>& enToZh()
{
    static const QHash<QString, QString> map = []() {
        QHash<QString, QString> result;
        for (const Pair& pair : kPairs) {
            const QString en = QString::fromUtf8(pair.en);
            // 多个中文原文映射到同一句英文时保留第一条，反查不追求完备
            if (!result.contains(en))
                result.insert(en, QString::fromUtf8(pair.zh));
        }
        return result;
    }();
    return map;
}

} // namespace

Ui current()
{
    return s_ui;
}

void setCurrent(Ui value)
{
    if (s_ui == value) {
        AppSettings::setUiLanguage(value == Ui::English ? 1 : 0);
        return;
    }
    s_ui = value;
    AppSettings::setUiLanguage(value == Ui::English ? 1 : 0);
    emit notifier()->changed();
}

QString t(const QString& chinese)
{
    if (s_ui == Ui::Chinese)
        return chinese;
    return zhToEn().value(chinese, chinese);
}

QString retranslate(const QString& text)
{
    if (text.isEmpty())
        return text;
    if (s_ui == Ui::English)
        return zhToEn().value(text, text);
    return enToZh().value(text, text);
}

LanguageNotifier* notifier()
{
    static LanguageNotifier* instance = []() {
        auto* object = new LanguageNotifier(QCoreApplication::instance());
        object->setObjectName(QStringLiteral("SnLanguageNotifier"));
        return object;
    }();
    return instance;
}

} // namespace Language
} // namespace Sn
