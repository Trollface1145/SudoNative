#pragma once

#include <QWidget>

#include "Core/Inspector.h"

class QLabel;
class QListWidget;
class QPushButton;
class QTableWidget;

namespace Sn {

// 应用检查器（Inspector）：只读卡片 + 历史。
// 卡片自己不做任何危险操作，只提供“去进程表 / 看详情 / 加入时间线”三个跳转。
class InspectorPage : public QWidget
{
    Q_OBJECT

public:
    explicit InspectorPage(QWidget* parent = nullptr);

    void showPid(quint32 pid);
    void showWindowHandle(quintptr window);

signals:
    void jumpToProcess(quint32 pid);
    void openProcessDetail(quint32 pid);
    void traceTarget(quint32 pid);
    void pickRequested();
    void userMessage(const QString& message);

private:
    void buildUi();
    void applyReport(const InspectorReport& report);
    void addHistory(const InspectorReport& report);
    void clearCard(const QString& reason);

    QPushButton* m_pickButton = nullptr;
    QPushButton* m_jumpButton = nullptr;
    QPushButton* m_detailButton = nullptr;
    QPushButton* m_traceButton = nullptr;
    QLabel* m_headline = nullptr;
    QLabel* m_footnote = nullptr;
    QTableWidget* m_card = nullptr;
    QListWidget* m_history = nullptr;

    InspectorReport m_report;
};

} // namespace Sn
