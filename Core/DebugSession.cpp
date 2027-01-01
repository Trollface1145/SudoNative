#include "Core/DebugSession.h"

#include <QThread>

#include <windows.h>

#include "Core/Types.h"

namespace Sn {

namespace {

QString describeException(const EXCEPTION_DEBUG_INFO& info)
{
    const EXCEPTION_RECORD& record = info.ExceptionRecord;
    QString text = QStringLiteral("异常码 0x%1 · 地址 0x%2 · 首次=%3")
                       .arg(record.ExceptionCode, 8, 16, QLatin1Char('0'))
                       .arg(reinterpret_cast<quint64>(record.ExceptionAddress), 0, 16)
                       .arg(info.dwFirstChance ? QStringLiteral("是") : QStringLiteral("否"));
    switch (record.ExceptionCode) {
    case EXCEPTION_BREAKPOINT:
        text += QStringLiteral(" · 断点(int3)");
        break;
    case EXCEPTION_SINGLE_STEP:
        text += QStringLiteral(" · 单步/硬件断点命中");
        break;
    case EXCEPTION_ACCESS_VIOLATION:
        text += QStringLiteral(" · 访问违例(%1)")
                    .arg(record.NumberParameters >= 1 && record.ExceptionInformation[0] == 0
                             ? QStringLiteral("读")
                             : QStringLiteral("写/执行"));
        break;
    default:
        break;
    }
    return text;
}

QString readRemoteUnicodeString(HANDLE process, void* remotePointer, SIZE_T bytes)
{
    if (!process || !remotePointer || bytes == 0)
        return QString();
    QByteArray raw(static_cast<int>(bytes), '\0');
    if (!ReadProcessMemory(process, remotePointer, raw.data(), bytes, nullptr))
        return QString();
    return QString::fromWCharArray(reinterpret_cast<const wchar_t*>(raw.constData()),
                                   static_cast<int>(bytes / sizeof(wchar_t)));
}

} // namespace

DebugSession::DebugSession(QObject* parent)
    : QObject(parent)
{
}

DebugSession::~DebugSession()
{
    detach();
}

bool DebugSession::attach(quint32 pid, QString* error)
{
    if (m_attached.load()) {
        if (error)
            *error = QStringLiteral("已经附加在一个进程上，先点「分离」。");
        return false;
    }
    if (pid == 0 || pid == 4) {
        if (error)
            *error = QStringLiteral("PID 0 / 4 不允许附加（系统进程）。");
        return false;
    }

    // 关键：DebugActiveProcess 与 WaitForDebugEvent 必须是同一个线程，
    // 所以附加动作也放进 worker 线程里做，主线程等它回报结果。
    m_pid = pid;
    m_stop.store(false);
    m_attached.store(true);

    std::promise<QString> ready;
    std::future<QString> result = ready.get_future();
    m_thread = std::thread(&DebugSession::eventLoop, this, &ready);

    const QString failure = result.get();
    if (!failure.isEmpty()) {
        if (m_thread.joinable())
            m_thread.join();
        m_attached.store(false);
        if (error)
            *error = failure;
        return false;
    }
    return true;
}

void DebugSession::detach()
{
    if (!m_attached.load())
        return;

    m_stop.store(true);
    DebugActiveProcessStop(m_pid);
    if (m_thread.joinable())
        m_thread.join();
    m_attached.store(false);
}

void DebugSession::eventLoop(std::promise<QString>* ready)
{
    const quint32 pid = m_pid;

    if (!DebugActiveProcess(pid)) {
        ready->set_value(QStringLiteral("DebugActiveProcess 失败：%1（需要管理员 + SeDebugPrivilege，"
                                        "目标也不能是受保护进程）")
                             .arg(win32ErrorText(GetLastError())));
        return;
    }
    ready->set_value(QString());

    while (!m_stop.load()) {
        DEBUG_EVENT event{};
        if (!WaitForDebugEvent(&event, 200))
            continue;

        DWORD continueStatus = DBG_CONTINUE;
        switch (event.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT: {
            const auto& info = event.u.CreateProcessInfo;
            if (info.hFile)
                CloseHandle(info.hFile);
            emit debugEventEmitted(QStringLiteral("进程创建"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("映像基址 0x%1 · 入口 0x%2")
                                       .arg(reinterpret_cast<quint64>(info.lpBaseOfImage), 0, 16)
                                       .arg(reinterpret_cast<quint64>(info.lpStartAddress), 0, 16),
                                   false);
            break;
        }
        case CREATE_THREAD_DEBUG_EVENT:
            emit debugEventEmitted(QStringLiteral("线程创建"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("起始地址 0x%1")
                                       .arg(reinterpret_cast<quint64>(event.u.CreateThread.lpStartAddress), 0, 16),
                                   false);
            break;
        case LOAD_DLL_DEBUG_EVENT: {
            const auto& info = event.u.LoadDll;
            HANDLE process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE,
                                         event.dwProcessId);
            const QString name = readRemoteUnicodeString(process, info.lpImageName, 520);
            if (process)
                CloseHandle(process);
            if (info.hFile)
                CloseHandle(info.hFile);
            emit debugEventEmitted(QStringLiteral("模块加载"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("%1 · 基址 0x%2")
                                       .arg(name.isEmpty() ? QStringLiteral("(名称不可读)") : name)
                                       .arg(reinterpret_cast<quint64>(info.lpBaseOfDll), 0, 16),
                                   false);
            break;
        }
        case UNLOAD_DLL_DEBUG_EVENT:
            emit debugEventEmitted(QStringLiteral("模块卸载"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("基址 0x%1")
                                       .arg(reinterpret_cast<quint64>(event.u.UnloadDll.lpBaseOfDll), 0, 16),
                                   false);
            break;
        case EXCEPTION_DEBUG_EVENT: {
            const auto& info = event.u.Exception;
            emit debugEventEmitted(QStringLiteral("异常"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId), describeException(info), true);
            if (!info.dwFirstChance)
                continueStatus = DBG_EXCEPTION_NOT_HANDLED;
            break;
        }
        case OUTPUT_DEBUG_STRING_EVENT: {
            const auto& info = event.u.DebugString;
            HANDLE process = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE,
                                         event.dwProcessId);
            QByteArray raw(static_cast<int>(info.nDebugStringLength), '\0');
            QString text = QStringLiteral("(读取失败)");
            if (process && info.lpDebugStringData
                && ReadProcessMemory(process, info.lpDebugStringData, raw.data(),
                                     static_cast<SIZE_T>(raw.size()), nullptr)) {
                text = info.fUnicode ? QString::fromWCharArray(reinterpret_cast<const wchar_t*>(raw.constData()),
                                                               raw.size() / 2)
                                     : QString::fromLocal8Bit(raw);
            }
            if (process)
                CloseHandle(process);
            emit debugEventEmitted(QStringLiteral("调试输出"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId), text.trimmed(), false);
            break;
        }
        case EXIT_THREAD_DEBUG_EVENT:
            emit debugEventEmitted(QStringLiteral("线程退出"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("退出码 %1").arg(event.u.ExitThread.dwExitCode), false);
            break;
        case EXIT_PROCESS_DEBUG_EVENT:
            emit debugEventEmitted(QStringLiteral("进程退出"),
                                   static_cast<quint32>(event.dwProcessId),
                                   static_cast<quint32>(event.dwThreadId),
                                   QStringLiteral("退出码 %1").arg(event.u.ExitProcess.dwExitCode), false);
            ContinueDebugEvent(event.dwProcessId, event.dwThreadId, continueStatus);
            m_attached.store(false);
            emit sessionEnded(QStringLiteral("目标进程已退出，调试会话结束。"));
            return;
        default:
            break;
        }

        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, continueStatus);
    }

    m_attached.store(false);
    emit sessionEnded(QStringLiteral("已从 PID %1 分离，进程继续运行。").arg(pid));
}

ThreadRegisters readThreadRegisters(quint32 pid, quint32 tid, QString* error)
{
    Q_UNUSED(pid);
    ThreadRegisters result;

    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!thread) {
        if (error)
            *error = QStringLiteral("OpenThread 失败：%1").arg(win32ErrorText(GetLastError()));
        return result;
    }

    SuspendThread(thread);
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL | CONTEXT_DEBUG_REGISTERS;
    const bool ok = GetThreadContext(thread, &context) != FALSE;
    ResumeThread(thread);
    CloseHandle(thread);

    if (!ok) {
        if (error)
            *error = QStringLiteral("GetThreadContext 失败：%1").arg(win32ErrorText(GetLastError()));
        return result;
    }

    QStringList lines;
    lines << QStringLiteral("RAX 0x%1  RBX 0x%2  RCX 0x%3  RDX 0x%4")
                 .arg(context.Rax, 0, 16).arg(context.Rbx, 0, 16).arg(context.Rcx, 0, 16).arg(context.Rdx, 0, 16);
    lines << QStringLiteral("RSI 0x%1  RDI 0x%2  RBP 0x%3  RSP 0x%4")
                 .arg(context.Rsi, 0, 16).arg(context.Rdi, 0, 16).arg(context.Rbp, 0, 16).arg(context.Rsp, 0, 16);
    lines << QStringLiteral("R8  0x%1  R9  0x%2  R10 0x%3  R11 0x%4")
                 .arg(context.R8, 0, 16).arg(context.R9, 0, 16).arg(context.R10, 0, 16).arg(context.R11, 0, 16);
    lines << QStringLiteral("R12 0x%1  R13 0x%2  R14 0x%3  R15 0x%4")
                 .arg(context.R12, 0, 16).arg(context.R13, 0, 16).arg(context.R14, 0, 16).arg(context.R15, 0, 16);
    lines << QStringLiteral("RIP 0x%1  EFLAGS 0x%2").arg(context.Rip, 0, 16).arg(context.EFlags, 0, 16);
    lines << QStringLiteral("DR0 0x%1  DR1 0x%2").arg(context.Dr0, 0, 16).arg(context.Dr1, 0, 16);
    lines << QStringLiteral("DR2 0x%1  DR3 0x%2").arg(context.Dr2, 0, 16).arg(context.Dr3, 0, 16);
    lines << QStringLiteral("DR6 0x%1  DR7 0x%2").arg(context.Dr6, 0, 16).arg(context.Dr7, 0, 16);

    result.valid = true;
    result.text = lines.join(QLatin1Char('\n'));
    return result;
}

bool setHardwareBreakpoint(quint32 pid, quint32 tid, int slot, quint64 address, int size, bool execute,
                          QString* error)
{
    Q_UNUSED(pid);
    if (slot < 0 || slot > 3) {
        if (error)
            *error = QStringLiteral("硬件断点只有 Dr0-Dr3 四个槽位。");
        return false;
    }

    int lengthBits = 0;
    switch (size) {
    case 1: lengthBits = 0; break;
    case 2: lengthBits = 1; break;
    case 4: lengthBits = 3; break;
    case 8: lengthBits = 2; break;
    default:
        if (error)
            *error = QStringLiteral("长度只能是 1、2、4、8 字节。");
        return false;
    }
    if (!execute && address % static_cast<quint64>(size) != 0) {
        if (error)
            *error = QStringLiteral("数据断点地址必须按长度对齐（%1 字节）。").arg(size);
        return false;
    }

    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
    if (!thread) {
        if (error)
            *error = QStringLiteral("OpenThread 失败：%1").arg(win32ErrorText(GetLastError()));
        return false;
    }

    SuspendThread(thread);
    CONTEXT context{};
    context.ContextFlags = CONTEXT_DEBUG_REGISTERS | CONTEXT_FULL;
    bool ok = GetThreadContext(thread, &context) != FALSE;
    if (ok) {
        quint64* drSlots[4] = { &context.Dr0, &context.Dr1, &context.Dr2, &context.Dr3 };
        *drSlots[slot] = address;

        const quint64 rw = execute ? 0ull : 3ull;
        const quint64 shift = static_cast<quint64>(16 + slot * 4);
        context.Dr7 |= (1ull << slot);
        context.Dr7 &= ~(3ull << shift);
        context.Dr7 |= (rw << shift);
        context.Dr7 &= ~(3ull << (shift + 2));
        context.Dr7 |= (static_cast<quint64>(lengthBits) << (shift + 2));
        context.Dr6 = 0;
        ok = SetThreadContext(thread, &context) != FALSE;
    }
    ResumeThread(thread);
    CloseHandle(thread);

    if (!ok) {
        if (error)
            *error = QStringLiteral("设置硬件断点失败：%1（线程可能已退出）").arg(win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

bool clearHardwareBreakpoints(quint32 pid, quint32 tid, QString* error)
{
    Q_UNUSED(pid);
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
    if (!thread) {
        if (error)
            *error = QStringLiteral("OpenThread 失败：%1").arg(win32ErrorText(GetLastError()));
        return false;
    }
    SuspendThread(thread);
    CONTEXT context{};
    context.ContextFlags = CONTEXT_DEBUG_REGISTERS | CONTEXT_FULL;
    bool ok = GetThreadContext(thread, &context) != FALSE;
    if (ok) {
        context.Dr0 = context.Dr1 = context.Dr2 = context.Dr3 = 0;
        context.Dr6 = 0;
        context.Dr7 = 0;
        ok = SetThreadContext(thread, &context) != FALSE;
    }
    ResumeThread(thread);
    CloseHandle(thread);
    if (!ok && error)
        *error = QStringLiteral("清除硬件断点失败：%1").arg(win32ErrorText(GetLastError()));
    return ok;
}

} // namespace Sn
