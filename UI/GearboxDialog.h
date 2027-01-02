#pragma once

#include <QDialog>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QSpinBox;

namespace Sn {

// 行星齿轮变速箱：以内核身份读/写 IA32_PERF_CTL / IA32_HWP_REQUEST，实现系统时钟超频与降频。
// 全部操作走 SudoNativeCore.sys 的白名单 MSR IOCTL，没有任何“模拟”路径。
// GearboxPanel 是内容本体（可嵌入稳定性页的二级菜单里），GearboxDialog 是弹窗外壳。
class GearboxPanel : public QWidget
{
    Q_OBJECT

public:
    explicit GearboxPanel(QWidget* parent = nullptr);

private:
    void refreshSnapshot();
    void applyRatio();
    void restoreDefault();
    void appendLog(const QString& line);

    QComboBox* m_processor = nullptr;
    QLabel* m_state = nullptr;
    QLabel* m_live = nullptr;
    QSpinBox* m_ratio = nullptr;
    QSpinBox* m_delta = nullptr;
    QPlainTextEdit* m_log = nullptr;

    quint64 m_initialPerfControl = 0;
    quint64 m_initialHwpRequest = 0;
    quint32 m_maxRatio = 0;
    quint32 m_currentRatio = 0;
    // 本机能力：Haswell 等没有 HWP，"写 HWP_REQUEST" 这种指令在内核里会直接 #GP 蓝屏，
    // 所以驱动明确说不支持时，UI 连按钮都不给按。
    bool m_perfSupported = false;
    bool m_perfCtlSupported = false;
    bool m_hwpSupported = false;
};

class GearboxDialog : public QDialog
{
    Q_OBJECT

public:
    explicit GearboxDialog(QWidget* parent = nullptr);

    GearboxPanel* panel() const { return m_panel; }

private:
    GearboxPanel* m_panel = nullptr;
};

} // namespace Sn
