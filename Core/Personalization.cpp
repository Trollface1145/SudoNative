#include "Core/Personalization.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace Sn {
namespace Personalization {

namespace {

QSettings& store()
{
    static QSettings settings(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath(QStringLiteral("personalization.ini")),
        QSettings::IniFormat);
    return settings;
}

const QString kBrandStart = QStringLiteral("#2563EB");
const QString kBrandEnd = QStringLiteral("#06B6D4");

// 已知自定义控件：id -> 显示名（顺序即"可用控件"列表顺序）
struct ChipDef
{
    const char* id;
    const char* label;
};

const ChipDef kChips[] = {
    { "personalize", "个性化" },
    { "crosshair", "瞄准镜" },
    { "shadowdiff", "影子对比" },
    { "inspector", "应用检查器" },
    { "audit", "审计目录" },
    { "settings", "设置" },
    { "dark", "暗色" },
};

QStringList defaultChips()
{
    // 顶栏空间有限：默认只放两个最常用的
    return { QStringLiteral("personalize"), QStringLiteral("crosshair") };
}

int clampPercent(int value, int low, int high)
{
    return qBound(low, value, high);
}

} // namespace

PersonalizeConfig defaults()
{
    PersonalizeConfig config;
    config.backdrop = BackdropConfig();
    config.mask = WindowMaskConfig();
    config.accent = AccentConfig();
    config.quickChips = defaultChips();
    return config;
}

QStringList knownQuickChips()
{
    QStringList ids;
    for (const ChipDef& def : kChips)
        ids << QString::fromLatin1(def.id);
    return ids;
}

QString quickChipLabel(const QString& id)
{
    for (const ChipDef& def : kChips) {
        if (id == QLatin1String(def.id))
            return QString::fromUtf8(def.label);
    }
    return QString();
}

QString normalizeHex(const QString& text)
{
    QString value = text.trimmed();
    if (value.isEmpty())
        return QString();
    if (!value.startsWith(QLatin1Char('#')))
        value.prepend(QLatin1Char('#'));
    const QColor color(value);
    if (!color.isValid())
        return QString();
    return color.name(QColor::HexRgb).toUpper();
}

AccentConfig deriveAccent(const QColor& base)
{
    AccentConfig config;
    if (!base.isValid())
        return config;

    // Qt6 的 getHslF 形参是 float，不能塞 qreal 指针（qreal 是 double）
    float hueF = 0.0F;
    float saturationF = 0.0F;
    float lightnessF = 0.0F;
    float alphaF = 1.0F;
    base.getHslF(&hueF, &saturationF, &lightnessF, &alphaF);
    qreal hue = hueF;
    qreal saturation = saturationF;
    qreal lightness = lightnessF;
    if (hue < 0.0)   // 灰色没有色相，给品牌蓝的色相，避免推导出无彩渐变
        hue = 0.6167;

    // 白字可读性优先：饱和度不低于 35%，亮度钳在 28%..55%
    const qreal startS = qMax<qreal>(saturation, 0.35);
    const qreal startL = qBound<qreal>(0.28, lightness, 0.55);
    const QColor start = QColor::fromHslF(hue, startS, startL);

    qreal endHue = hue - 0.078;   // -28°
    if (endHue < 0.0)
        endHue += 1.0;
    const qreal endL = qBound<qreal>(0.24, startL - 0.06, 0.55);
    const QColor end = QColor::fromHslF(endHue, qMin<qreal>(startS + 0.05, 1.0), endL);

    config.start = start.name(QColor::HexRgb).toUpper();
    config.end = end.name(QColor::HexRgb).toUpper();
    return config;
}

QColor maskColor(int index, const QColor& accent)
{
    switch (index) {
    case 1:
        return QColor(0xFF, 0xF7, 0xE8);   // 暖白
    case 2:
        return accent.isValid() ? accent : QColor(0x25, 0x63, 0xEB);
    default:
        return QColor(0x0B, 0x11, 0x20);   // 近黑
    }
}

QString fitLabel(BackdropFit fit)
{
    switch (fit) {
    case BackdropFit::Fit:
        return QStringLiteral("适应（留边）");
    case BackdropFit::Stretch:
        return QStringLiteral("拉伸");
    case BackdropFit::Tile:
        return QStringLiteral("平铺");
    case BackdropFit::Center:
        return QStringLiteral("居中");
    default:
        return QStringLiteral("铺满（裁切）");
    }
}

int fitToIndex(BackdropFit fit)
{
    return static_cast<int>(fit);
}

BackdropFit fitFromIndex(int index)
{
    if (index < 0 || index > 4)
        return BackdropFit::Fill;
    return static_cast<BackdropFit>(index);
}

PersonalizeConfig load()
{
    PersonalizeConfig config;
    QSettings& ini = store();

    config.backdrop.enabled = ini.value(QStringLiteral("backdrop/enabled"), false).toBool();
    config.backdrop.path = ini.value(QStringLiteral("backdrop/path")).toString();
    config.backdrop.fit = fitFromIndex(ini.value(QStringLiteral("backdrop/fit"), 0).toInt());
    config.backdrop.blur = clampPercent(ini.value(QStringLiteral("backdrop/blur"), 0).toInt(), 0, 24);
    config.backdrop.opacity = clampPercent(ini.value(QStringLiteral("backdrop/opacity"), 100).toInt(), 10, 100);
    config.backdrop.scrimColor = clampPercent(ini.value(QStringLiteral("backdrop/scrimColor"), 0).toInt(), 0, 2);
    config.backdrop.scrimStrength =
        clampPercent(ini.value(QStringLiteral("backdrop/scrimStrength"), 0).toInt(), 0, 80);
    // 文件被删/挪走后不要留一个永远画不出来的背景
    if (config.backdrop.enabled
        && (config.backdrop.path.isEmpty() || !QFileInfo::exists(config.backdrop.path))) {
        config.backdrop.enabled = false;
    }

    config.mask.enabled = ini.value(QStringLiteral("mask/enabled"), false).toBool();
    config.mask.color = clampPercent(ini.value(QStringLiteral("mask/color"), 0).toInt(), 0, 2);
    config.mask.strength = clampPercent(ini.value(QStringLiteral("mask/strength"), 0).toInt(), 0, 70);

    const QString accentStart = normalizeHex(ini.value(QStringLiteral("accent/start")).toString());
    const QString accentEnd = normalizeHex(ini.value(QStringLiteral("accent/end")).toString());
    if (!accentStart.isEmpty() && accentStart != kBrandStart) {
        config.accent.start = accentStart;
        config.accent.end = accentEnd.isEmpty() ? accentStart : accentEnd;
    }

    const QStringList stored = ini.value(QStringLiteral("chips/order")).toStringList();
    QStringList chips;
    for (const QString& id : stored) {
        if (!knownQuickChips().contains(id) || chips.contains(id))
            continue;   // 旧版本残留的未知 id 直接丢掉，别让它变成空按钮
        chips << id;
    }
    config.quickChips = chips.isEmpty() ? defaultChips() : chips;
    return config;
}

void save(const PersonalizeConfig& config)
{
    QSettings& ini = store();
    ini.setValue(QStringLiteral("backdrop/enabled"), config.backdrop.enabled);
    ini.setValue(QStringLiteral("backdrop/path"), config.backdrop.path);
    ini.setValue(QStringLiteral("backdrop/fit"), static_cast<int>(config.backdrop.fit));
    ini.setValue(QStringLiteral("backdrop/blur"), clampPercent(config.backdrop.blur, 0, 24));
    ini.setValue(QStringLiteral("backdrop/opacity"), clampPercent(config.backdrop.opacity, 10, 100));
    ini.setValue(QStringLiteral("backdrop/scrimColor"), clampPercent(config.backdrop.scrimColor, 0, 2));
    ini.setValue(QStringLiteral("backdrop/scrimStrength"),
                 clampPercent(config.backdrop.scrimStrength, 0, 80));

    ini.setValue(QStringLiteral("mask/enabled"), config.mask.enabled);
    ini.setValue(QStringLiteral("mask/color"), clampPercent(config.mask.color, 0, 2));
    ini.setValue(QStringLiteral("mask/strength"), clampPercent(config.mask.strength, 0, 70));

    ini.setValue(QStringLiteral("accent/start"), config.accent.isCustom() ? config.accent.start : QString());
    ini.setValue(QStringLiteral("accent/end"), config.accent.isCustom() ? config.accent.end : QString());

    ini.setValue(QStringLiteral("chips/order"), config.quickChips);
    ini.sync();
}

void reset()
{
    store().clear();
    store().sync();
}

} // namespace Personalization
} // namespace Sn
