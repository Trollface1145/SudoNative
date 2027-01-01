#pragma once

#include <QObject>
#include <QRect>
#include <QString>
#include <QVector>

namespace Sn {

struct WindowEntry {
    quintptr handle = 0;       // HWND
    quint32 pid = 0;
    QString processName;
    QString title;
    QString className;
    QRect rect;
    bool visible = false;
    bool topMost = false;
    bool cloaked = false;      // UWP 不可见窗口
    QString stateText;         // 可见 / 最小化 / 隐藏 / 挂起(不可见)
};

QVector<WindowEntry> enumerateTopLevelWindows(QString* error = nullptr);
QString windowProcessName(quint32 pid);

enum class WindowAction {
    Minimize,
    Restore,
    Focus,
    Close
};

bool applyWindowAction(quintptr handle, WindowAction action, QString* error);

// 窗口事件监听：基于 SetWinEventHook，只观察不注入
class WindowEventListener : public QObject
{
    Q_OBJECT

public:
    explicit WindowEventListener(QObject* parent = nullptr);
    ~WindowEventListener() override;

    void start();
    void stop();
    bool isListening() const { return m_hook != nullptr; }

signals:
    void windowEvent(const QString& kind, quint32 pid, const QString& title);

private:
    // 回调签名与 WINEVENTPROC 一致；x64 下调用约定统一，注册时按 WINEVENTPROC 转换
    static void onWinEvent(void* hook, unsigned long event, void* hwnd, long idObject, long idChild,
                           unsigned long thread, unsigned long time);
    static WindowEventListener* s_instance;

    void handleEvent(unsigned long event, void* hwnd);
    void* m_hook = nullptr;
};

} // namespace Sn
