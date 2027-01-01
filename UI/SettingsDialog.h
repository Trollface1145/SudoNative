#pragma once

#include <QDialog>
#include <QSize>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;

namespace Sn {

class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(bool elevated, QWidget* parent = nullptr);

signals:
    // 设置或模式发生变化，主窗口据此刷新策略
    void settingsChanged();
    // 显示与分辨率变更（缩放 / 预设 / 自定义尺寸）
    void resolutionChanged(int scalePercent, int presetIndex, QSize customSize);

private:
    void buildUi();
    void refreshKernelStatus();
    void applySettings();
    void handleKernelEnable();
    void handleKernelDisable();
    void openResolutionDialog();
    void updateModeUi();

    bool m_elevated = false;

    QComboBox* m_opacityBox = nullptr;
    QComboBox* m_intervalBox = nullptr;
    QComboBox* m_scaleBox = nullptr;
    QComboBox* m_themeBox = nullptr;

    QRadioButton* m_safeRadio = nullptr;
    QRadioButton* m_fullRadio = nullptr;
    QCheckBox* m_integrityCheck = nullptr;
    QCheckBox* m_deleteCheck = nullptr;
    QCheckBox* m_kernelCheck = nullptr;
    QLabel* m_modeNote = nullptr;

    QLabel* m_kernelState = nullptr;
    QLabel* m_kernelDetail = nullptr;
    QPushButton* m_kernelEnableButton = nullptr;
    QPushButton* m_kernelStopButton = nullptr;

    QLabel* m_auditPath = nullptr;
};

} // namespace Sn
