#pragma once

#include <QWidget>

#include <atomic>
#include <thread>

#include "Core/SystemCheck.h"

class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace Sn {

// 系统体检 / 一键诊断快照：只读输出「风险点 + 证据 + 建议」，不自动清理任何东西。
class SystemCheckPage : public QWidget
{
    Q_OBJECT

public:
    explicit SystemCheckPage(QWidget* parent = nullptr);
    ~SystemCheckPage() override;

    bool isRunning() const { return m_running; }

signals:
    void userMessage(const QString& message);

private:
    void buildUi();
    void startCheck();
    void cancelCheck();
    void exportReport();
    void applyResult(SystemCheckResult result);
    void setRunning(bool running);
    void addRuleFindings(SystemCheckResult* result);

    QTableWidget* m_findingTable = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_notes = nullptr;
    QCheckBox* m_redactBox = nullptr;
    QPushButton* m_checkButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QPushButton* m_exportButton = nullptr;

    SystemCheckResult m_result;
    std::atomic_bool m_cancel{ false };
    std::thread m_worker;
    bool m_running = false;
};

} // namespace Sn
