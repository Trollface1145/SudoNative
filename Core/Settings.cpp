#include "Core/Settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>

namespace Sn {
namespace AppSettings {

namespace {

QSettings& settings()
{
    static QSettings store(QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                               .filePath(QStringLiteral("SudoNative.ini")),
                           QSettings::IniFormat);
    return store;
}

} // namespace

void initialize()
{
    QCoreApplication::setOrganizationName(QStringLiteral("SudoNative"));
    QCoreApplication::setApplicationName(QStringLiteral("SudoNative"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SN_VERSION_STRING));
}

int opacityPercent()
{
    const int value = settings().value(QStringLiteral("ui/opacityPercent"), 75).toInt();
    if (value == 75 || value == 85 || value == 100)
        return value;
    return 75;
}

void setOpacityPercent(int value)
{
    if (value != 75 && value != 85 && value != 100)
        return;
    settings().setValue(QStringLiteral("ui/opacityPercent"), value);
}

int refreshIntervalMs()
{
    const int value = settings().value(QStringLiteral("ui/refreshIntervalMs"), 1000).toInt();
    if (value == 1000 || value == 2000 || value == 5000)
        return value;
    return 1000;
}

void setRefreshIntervalMs(int ms)
{
    if (ms != 1000 && ms != 2000 && ms != 5000)
        return;
    settings().setValue(QStringLiteral("ui/refreshIntervalMs"), ms);
}

int scalePercent()
{
    const int value = settings().value(QStringLiteral("ui/scalePercent"), 100).toInt();
    if (value >= 90 && value <= 150)
        return value;
    return 100;
}

void setScalePercent(int percent)
{
    settings().setValue(QStringLiteral("ui/scalePercent"), qBound(90, percent, 150));
}

int windowPreset()
{
    return qBound(0, settings().value(QStringLiteral("ui/windowPreset"), 0).toInt(), 4);
}

void setWindowPreset(int preset)
{
    settings().setValue(QStringLiteral("ui/windowPreset"), qBound(0, preset, 4));
}

bool warningAccepted()
{
    return settings().value(QStringLiteral("legal/warningAccepted"), false).toBool();
}

void setWarningAccepted(bool accepted)
{
    settings().setValue(QStringLiteral("legal/warningAccepted"), accepted);
}

bool readOnlyMode()
{
    return settings().value(QStringLiteral("safety/readOnlyMode"), false).toBool();
}

void setReadOnlyMode(bool readOnly)
{
    settings().setValue(QStringLiteral("safety/readOnlyMode"), readOnly);
}

bool fullMode()
{
    return settings().value(QStringLiteral("mode/fullMode"), false).toBool();
}

void setFullMode(bool full)
{
    settings().setValue(QStringLiteral("mode/fullMode"), full);
}

namespace {
bool s_startupFullMode = false;
}

bool startupFullMode()
{
    return s_startupFullMode;
}

void setStartupFullMode(bool full)
{
    s_startupFullMode = full;
}

bool darkMode()
{
    return settings().value(QStringLiteral("ui/darkMode"), false).toBool();
}

void setDarkMode(bool dark)
{
    settings().setValue(QStringLiteral("ui/darkMode"), dark);
}

int uiLanguage()
{
    return qBound(0, settings().value(QStringLiteral("ui/language"), 0).toInt(), 1);
}

void setUiLanguage(int language)
{
    settings().setValue(QStringLiteral("ui/language"), qBound(0, language, 1));
}

bool allowIntegrityChange(){
    return settings().value(QStringLiteral("danger/allowIntegrityChange"), false).toBool();
}

void setAllowIntegrityChange(bool allow)
{
    settings().setValue(QStringLiteral("danger/allowIntegrityChange"), allow);
}

bool allowImageDelete()
{
    return settings().value(QStringLiteral("danger/allowImageDelete"), false).toBool();
}

void setAllowImageDelete(bool allow)
{
    settings().setValue(QStringLiteral("danger/allowImageDelete"), allow);
}

bool allowKernelComponent()
{
    return settings().value(QStringLiteral("danger/allowKernelComponent"), false).toBool();
}

void setAllowKernelComponent(bool allow)
{
    settings().setValue(QStringLiteral("danger/allowKernelComponent"), allow);
}

bool debugPrivilegePrompted()
{
    return settings().value(QStringLiteral("safety/debugPrivilegePrompted"), false).toBool();
}

void setDebugPrivilegePrompted(bool prompted)
{
    settings().setValue(QStringLiteral("safety/debugPrivilegePrompted"), prompted);
}

QByteArray windowGeometry()
{
    return settings().value(QStringLiteral("ui/windowGeometry")).toByteArray();
}

void setWindowGeometry(const QByteArray& data)
{
    settings().setValue(QStringLiteral("ui/windowGeometry"), data);
}

QString settingsFilePath()
{
    return settings().fileName();
}

} // namespace AppSettings
} // namespace Sn
