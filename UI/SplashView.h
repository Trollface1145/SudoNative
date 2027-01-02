#pragma once

#include <QPixmap>
#include <QStringList>
#include <QWidget>

namespace Sn {

// 启动页：底图仍是那张十六进制水印卡片，但左下角改成真实的启动步骤清单——
// 用户能看到「到底在启动什么」，而不是一句固定的“正在加载模块…”。
// 步骤由 main() 在真实阶段推进（读配置 / 应用主题 / 检测权限 / 建页面 / 首帧快照）。
class SplashView : public QWidget
{
    Q_OBJECT

public:
    explicit SplashView(const QPixmap& background, QWidget* parent = nullptr);

    void setSteps(const QStringList& labels);
    // 进入下一步：把 index 标成进行中，之前的全部标完成
    void enterStep(int index, const QString& note = QString());
    // 只更新当前步骤的补充说明（例如“已枚举 312 个进程”）
    void setNote(const QString& note);
    void completeAll();

    int stepCount() const { return m_steps.size(); }
    int currentStep() const { return m_current; }
    QStringList stepLabels() const { return m_steps; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPixmap m_background;
    QStringList m_steps;
    QString m_note;
    int m_current = -1;
};

} // namespace Sn
