#pragma once

#include <QDialog>
#include <QSize>

class QComboBox;
class QLabel;
class QSpinBox;

namespace Sn {

// 显示与分辨率：界面缩放 + 窗口尺寸（不改系统显示模式，避免黑屏风险）
class ResolutionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ResolutionDialog(QWidget* parent = nullptr);

    int scalePercent() const;
    int presetIndex() const;      // 0 默认 / 1 1280x800 / 2 1440x900 / 3 1600x1000 / 4 最大化
    QSize customSize() const;

private:
    QComboBox* m_scaleBox = nullptr;
    QComboBox* m_presetBox = nullptr;
    QSpinBox* m_widthBox = nullptr;
    QSpinBox* m_heightBox = nullptr;
    QLabel* m_screenLabel = nullptr;
};

} // namespace Sn
