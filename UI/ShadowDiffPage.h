#pragma once

#include <QWidget>

#include <atomic>
#include <memory>

#include "Core/ShadowDiff.h"
#include "Core/Snapshot.h"

class QCheckBox;
class QLabel;
class QPushButton;
class QTableView;
class QTableWidget;
class QAbstractTableModel;

namespace Sn {

// 影子对比：左用户态视图 / 右内核视图 / 底部差异列表。
// 全部只读：不杀进程、不删文件、不禁用服务，只把差异摆出来。
class ShadowDiffPage : public QWidget
{
    Q_OBJECT

public:
    explicit ShadowDiffPage(QWidget* parent = nullptr);
    ~ShadowDiffPage() override;

    // 驱动部署/卸载后由主窗口调用，重新查询内核视图可用性
    void refreshKernelView();

signals:
    void jumpToProcess(quint32 pid);
    void userMessage(const QString& message);

protected:
    // 内核视图查询（IOCTL + EnumDeviceDrivers）首次显示再做：构造期跑它要多花 0.7 秒
    void showEvent(QShowEvent* event) override;

private:
    void buildUi();
    void startCapture();
    void applyCapture(const Snapshot& snapshot, const QString& error);
    void saveBaseline();
    void saveCurrent();
    void loadBaseline();
    void recomputeDiff();
    void setBusy(bool busy);
    void updateBaselineLabel();
    void showKernelReason();

    SnapshotOptions currentOptions() const;

    QPushButton* m_captureButton = nullptr;
    QPushButton* m_saveBaselineButton = nullptr;
    QPushButton* m_saveCurrentButton = nullptr;
    QPushButton* m_loadBaselineButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QCheckBox* m_redactBox = nullptr;
    QCheckBox* m_processesBox = nullptr;
    QCheckBox* m_servicesBox = nullptr;
    QCheckBox* m_startupBox = nullptr;
    QCheckBox* m_listenersBox = nullptr;
    QCheckBox* m_driversBox = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_baselineLabel = nullptr;
    QLabel* m_kernelHint = nullptr;
    QLabel* m_diffSummary = nullptr;
    QLabel* m_evidenceLabel = nullptr;
    QTableView* m_processView = nullptr;
    QTableView* m_kernelProcessView = nullptr;
    QTableView* m_moduleView = nullptr;
    QTableWidget* m_diffTable = nullptr;

    Snapshot m_current;
    Snapshot m_baseline;
    KernelView m_kernelView;      // 最近一次内核视图查询结果（不可用时为空）
    QString m_baselinePath;
    std::shared_ptr<std::atomic<bool>> m_cancelFlag;
    qint64 m_captureStartedMs = 0;
    bool m_capturing = false;
    bool m_loading = false;
    bool m_baselineLoaded = false;
    QAbstractTableModel* m_processModel = nullptr;
    QAbstractTableModel* m_kernelProcessModel = nullptr;
    QAbstractTableModel* m_moduleModel = nullptr;
};

} // namespace Sn
