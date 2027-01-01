#pragma once

#include <QWidget>

#include <atomic>
#include <thread>

#include "Core/NmfReport.h"

class QLabel;
class QPushButton;
class QTableWidget;

namespace Sn {

// Not my fault 故障实验室：每种故障在独立子进程 + 独立任务目录里跑，宿主只观测与记录。
class NmfPage : public QWidget
{
    Q_OBJECT

public:
    explicit NmfPage(QWidget* parent = nullptr);
    ~NmfPage() override;

    bool isRunning() const { return m_running; }

signals:
    void userMessage(const QString& message);

private:
    void buildUi();
    void runSelected();
    void runAll();
    void cancel();
    void exportReport();
    void appendResult(const NmfRunResult& run);
    void setRunning(bool running);
    QVector<FaultKind> selectedKinds() const;

    QTableWidget* m_faultTable = nullptr;
    QTableWidget* m_resultTable = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_runSelectedButton = nullptr;
    QPushButton* m_runAllButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QPushButton* m_exportButton = nullptr;

    NmfReport m_report;
    std::atomic_bool m_cancel{ false };
    std::thread m_worker;
    bool m_running = false;
};

} // namespace Sn
