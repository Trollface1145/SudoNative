#pragma once

#include <QByteArray>
#include <QString>

namespace Sn {
namespace AppSettings {

void initialize();                 // 设置组织/应用名与存储位置（INI，%APPDATA%\SudoNative）

int opacityPercent();              // 75 / 85 / 100（控件不透明度）
void setOpacityPercent(int value);

int refreshIntervalMs();           // 1000 / 2000 / 5000
void setRefreshIntervalMs(int ms);

// 界面缩放（100 / 110 / 125）与窗口尺寸预设
int scalePercent();
void setScalePercent(int percent);

int windowPreset();                // 0 = 恢复默认，1 = 1280x800，2 = 1440x900，3 = 1600x1000，4 = 最大化
void setWindowPreset(int preset);

// 启动模式：安全模式（只读）/ 完全模式（允许用户态高危操作，内核组件仍需单独开启）
bool fullMode();
void setFullMode(bool full);

// 本次运行由启动向导选择的模式（不写入 INI，重启后重新询问）
bool startupFullMode();
void setStartupFullMode(bool full);

// 外观：暗色主题（默认浅色）
bool darkMode();
void setDarkMode(bool dark);

// 界面语言：0 = 中文（源语言），1 = English
int uiLanguage();
void setUiLanguage(int language);

// 完全模式下的细粒度危险能力开关（默认全部关闭）
bool allowIntegrityChange();
void setAllowIntegrityChange(bool allow);
bool allowImageDelete();
void setAllowImageDelete(bool allow);
bool allowKernelComponent();
void setAllowKernelComponent(bool allow);

bool warningAccepted();
void setWarningAccepted(bool accepted);

bool readOnlyMode();
void setReadOnlyMode(bool readOnly);

bool debugPrivilegePrompted();
void setDebugPrivilegePrompted(bool prompted);

QByteArray windowGeometry();
void setWindowGeometry(const QByteArray& data);

QString settingsFilePath();

} // namespace AppSettings
} // namespace Sn
