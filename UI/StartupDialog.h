#pragma once

#include <QDialog>

class QComboBox;
class QLabel;
class QRadioButton;

namespace Sn {

// 启动向导：每次启动都询问窗口分辨率与本次运行模式（保护模式 / 完全模式）。
// 完全模式仅在本次运行有效，不写入 INI，重启后重新询问。
class StartupDialog : public QDialog
{
    Q_OBJECT

public:
    explicit StartupDialog(bool elevated, QWidget* parent = nullptr);

    bool fullMode() const;
    int scalePercent() const;
    int windowPreset() const;
    bool darkMode() const;

private:
    void buildUi();
    void updateModeUi();

    bool m_elevated = false;
    QRadioButton* m_safeRadio = nullptr;
    QRadioButton* m_fullRadio = nullptr;
    QLabel* m_modeNote = nullptr;
    QLabel* m_displayLabel = nullptr;
    QComboBox* m_scaleBox = nullptr;
    QComboBox* m_presetBox = nullptr;
    QComboBox* m_themeBox = nullptr;
};

} // namespace Sn
