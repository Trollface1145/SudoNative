#include "Core/WindowManager.h"

#include <QFileInfo>

#include <windows.h>
#include <dwmapi.h>

#include "Core/Types.h"

namespace Sn {

namespace {

QString windowTitleText(HWND window)
{
    const int length = GetWindowTextLengthW(window);
    if (length <= 0)
        return QString();
    std::wstring buffer(static_cast<size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(window, buffer.data(), length + 1);
    if (copied <= 0)
        return QString();
    return QString::fromWCharArray(buffer.data(), copied);
}

QString windowClassText(HWND window)
{
    wchar_t buffer[256] = {};
    if (GetClassNameW(window, buffer, 256) == 0)
        return QString();
    return QString::fromWCharArray(buffer);
}

bool isCloaked(HWND window)
{
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))))
        return cloaked != 0;
    return false;
}

BOOL __stdcall enumProc(HWND window, LPARAM param)
{
    auto* list = reinterpret_cast<QVector<WindowEntry>*>(param);

    WindowEntry entry;
    entry.handle = reinterpret_cast<quintptr>(window);
    entry.title = windowTitleText(window);
    entry.className = windowClassText(window);

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    entry.pid = pid;
    entry.processName = windowProcessName(pid);

    RECT rect = {};
    if (GetWindowRect(window, &rect))
        entry.rect = QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);

    const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    entry.topMost = (exStyle & WS_EX_TOPMOST) != 0;
    entry.visible = IsWindowVisible(window) != FALSE;
    entry.cloaked = isCloaked(window);

    if (entry.cloaked)
        entry.stateText = QStringLiteral("不可见（Cloaked）");
    else if (IsIconic(window))
        entry.stateText = QStringLiteral("最小化");
    else if (entry.visible)
        entry.stateText = QStringLiteral("可见");
    else
        entry.stateText = QStringLiteral("隐藏");

    // 只保留「有标题」或「可见」的顶层窗口，过滤掉系统内部大量空壳窗口
    if (!entry.title.isEmpty() || entry.visible)
        list->push_back(entry);
    return TRUE;
}

} // namespace

QString windowProcessName(quint32 pid)
{
    if (pid == 0)
        return QStringLiteral("System");
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return QString();
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD size = MAX_PATH * 2;
    QString result;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size))
        result = QFileInfo(QString::fromWCharArray(buffer)).fileName();
    CloseHandle(process);
    return result;
}

QVector<WindowEntry> enumerateTopLevelWindows(QString* error)
{
    QVector<WindowEntry> list;
    if (!EnumWindows(&enumProc, reinterpret_cast<LPARAM>(&list))) {
        if (error)
            *error = win32ErrorText(GetLastError());
    }
    return list;
}

bool applyWindowAction(quintptr handle, WindowAction action, QString* error)
{
    HWND window = reinterpret_cast<HWND>(handle);
    if (!IsWindow(window)) {
        if (error)
            *error = QStringLiteral("窗口已不存在");
        return false;
    }

    switch (action) {
    case WindowAction::Minimize:
        ShowWindow(window, SW_MINIMIZE);
        return true;
    case WindowAction::Restore:
        ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
        return true;
    case WindowAction::Focus:
        if (IsIconic(window))
            ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
        return true;
    case WindowAction::Close:
        if (!PostMessageW(window, WM_CLOSE, 0, 0)) {
            if (error)
                *error = win32ErrorText(GetLastError());
            return false;
        }
        return true;
    }
    return false;
}

WindowEventListener* WindowEventListener::s_instance = nullptr;

WindowEventListener::WindowEventListener(QObject* parent)
    : QObject(parent)
{
}

WindowEventListener::~WindowEventListener()
{
    stop();
}

void WindowEventListener::start()
{
    if (m_hook)
        return;
    s_instance = this;
    m_hook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr,
                             reinterpret_cast<WINEVENTPROC>(&WindowEventListener::onWinEvent), 0, 0,
                             WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

void WindowEventListener::stop()
{
    if (m_hook) {
        UnhookWinEvent(static_cast<HWINEVENTHOOK>(m_hook));
        m_hook = nullptr;
    }
    if (s_instance == this)
        s_instance = nullptr;
}

void WindowEventListener::onWinEvent(void* hook, unsigned long event, void* hwnd, long idObject, long idChild,
                                     unsigned long thread, unsigned long time)
{
    Q_UNUSED(hook);
    Q_UNUSED(idChild);
    Q_UNUSED(thread);
    Q_UNUSED(time);
    if (!s_instance || !hwnd)
        return;
    // 只看顶层窗口对象（OBJID_WINDOW），不关心子控件
    if (idObject != OBJID_WINDOW)
        return;
    s_instance->handleEvent(event, hwnd);
}

void WindowEventListener::handleEvent(unsigned long event, void* hwnd)
{
    HWND window = static_cast<HWND>(hwnd);
    quint32 pid = 0;
    DWORD win32Pid = 0;
    GetWindowThreadProcessId(window, &win32Pid);
    pid = static_cast<quint32>(win32Pid);

    QString kind;
    switch (event) {
    case EVENT_OBJECT_CREATE: kind = QStringLiteral("新建窗口"); break;
    case EVENT_OBJECT_DESTROY: kind = QStringLiteral("窗口销毁"); break;
    case EVENT_OBJECT_SHOW: kind = QStringLiteral("窗口显示"); break;
    case EVENT_OBJECT_HIDE: kind = QStringLiteral("窗口隐藏"); break;
    default: return;
    }

    const QString title = windowTitleText(window);
    emit windowEvent(kind, pid, title.isEmpty() ? windowClassText(window) : title);
}

} // namespace Sn
