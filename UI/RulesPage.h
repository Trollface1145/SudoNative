#pragma once

#include <QWidget>

#include <atomic>
#include <thread>

#include "Core/Rules.h"

class QLabel;
class QPushButton;
class QTableWidget;

namespace Sn {

// 只读规则监测：规则可启用/禁用，命中只告警并记录，绝不自动处置。
class RulesPage : public QWidget
{
    Q_OBJECT

public:
    explicit RulesPage(QWidget* parent = nullptr);
    ~RulesPage() override;

    bool isRunning() const { return m_running; }

signals:
    void userMessage(const QString& message);

private:
    void buildUi();
    void saveRules();
    void restoreDefaults();
    void evaluateNow();
    void fillRuleTable();
    void fillHits(const QVector<RuleHit>& hits, const QStringList& notes);
    void setRunning(bool running);

    QTableWidget* m_ruleTable = nullptr;
    QTableWidget* m_hitTable = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_saveButton = nullptr;
    QPushButton* m_defaultsButton = nullptr;
    QPushButton* m_evaluateButton = nullptr;

    RuleSet m_rules;
    std::atomic_bool m_cancel{ false };
    std::thread m_worker;
    bool m_running = false;
};

} // namespace Sn
