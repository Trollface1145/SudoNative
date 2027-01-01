#include "Core/WindowTarget.h"

#include <QSet>

#include <windows.h>

namespace Sn {

namespace {

struct ChildSearch {
    DWORD hostPid;
    HWND found;
    DWORD childPid;
};

BOOL CALLBACK childCallback(HWND child, LPARAM param)
{
    auto* search = reinterpret_cast<ChildSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(child, &pid);
    if (pid != 0 && pid != search->hostPid) {
        search->found = child;
        search->childPid = pid;
        return FALSE;
    }
    return TRUE;
}

QString windowText(HWND hwnd)
{
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0)
        return QString();
    wchar_t* buffer = new wchar_t[static_cast<size_t>(length) + 1];
    const int copied = GetWindowTextW(hwnd, buffer, length + 1);
    const QString text = QString::fromWCharArray(buffer, copied > 0 ? copied : 0);
    delete[] buffer;
    return text;
}

QString classNameOf(HWND hwnd)
{
    wchar_t buffer[256] = {};
    const int length = GetClassNameW(hwnd, buffer, 256);
    return QString::fromWCharArray(buffer, length > 0 ? length : 0);
}

QString queryImagePath(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return QString();
    wchar_t buffer[32768] = {};
    DWORD size = 32768;
    const BOOL ok = QueryFullProcessImageNameW(process, 0, buffer, &size);
    CloseHandle(process);
    if (!ok)
        return QString();
    return QString::fromWCharArray(buffer, static_cast<int>(size));
}

IntegrityLevel queryIntegrity(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return IntegrityLevel::Unknown;
    HANDLE token = nullptr;
    IntegrityLevel level = IntegrityLevel::Unknown;
    if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
        DWORD size = 0;
        GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
        if (size > 0) {
            QByteArray buffer(static_cast<int>(size), 0);
            if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size)) {
                const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.constData());
                const DWORD count = *GetSidSubAuthorityCount(label->Label.Sid);
                if (count > 0) {
                    const DWORD rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
                    if (rid < SECURITY_MANDATORY_LOW_RID)
                        level = IntegrityLevel::Untrusted;
                    else if (rid < SECURITY_MANDATORY_MEDIUM_RID)
                        level = IntegrityLevel::Low;
                    else if (rid < SECURITY_MANDATORY_MEDIUM_PLUS_RID)
                        level = IntegrityLevel::Medium;
                    else if (rid < SECURITY_MANDATORY_HIGH_RID)
                        level = IntegrityLevel::MediumPlus;
                    else if (rid < SECURITY_MANDATORY_SYSTEM_RID)
                        level = IntegrityLevel::High;
                    else if (rid < SECURITY_MANDATORY_PROTECTED_PROCESS_RID)
                        level = IntegrityLevel::System;
                    else
                        level = IntegrityLevel::Protected;
                }
            }
        }
        CloseHandle(token);
    }
    CloseHandle(process);
    return level;
}

} // namespace

QString processImageName(quint32 pid)
{
    const QString path = queryImagePath(pid);
    if (path.isEmpty())
        return QString();
    const int slash = path.lastIndexOf(QLatin1Char('\\'));
    return slash >= 0 ? path.mid(slash + 1) : path;
}

WindowTarget resolveWindowTargetAtCursor(const QVector<unsigned long long>& ignoreWindows)
{
    WindowTarget target;

    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        target.note = QStringLiteral("无法读取光标位置。");
        return target;
    }

    HWND hwnd = WindowFromPoint(cursor);
    if (!hwnd) {
        target.note = QStringLiteral("光标下没有窗口（可能是桌面空白处）。");
        return target;
    }

    const DWORD selfPid = GetCurrentProcessId();
    auto isIgnored = [&](HWND candidate) {
        if (!candidate)
            return true;
        for (unsigned long long raw : ignoreWindows) {
            if (reinterpret_cast<HWND>(static_cast<ULONG_PTR>(raw)) == candidate)
                return true;
        }
        DWORD owner = 0;
        GetWindowThreadProcessId(candidate, &owner);
        // 瞄准镜覆盖层与主窗口都属于本进程：命中自己时必须继续向下取真实窗口，
        // 否则覆盖层会“挡住”所有应用，导致窗口无法选择。
        return owner != 0 && owner == selfPid;
    };

    if (isIgnored(hwnd)) {
        // 沿 Z 序向下找第一个不属于本进程、可见且有标题/客户区的窗口
        HWND next = hwnd;
        HWND found = nullptr;
        for (int guard = 0; guard < 512 && next; ++guard) {
            next = GetWindow(next, GW_HWNDNEXT);
            if (!next)
                break;
            if (isIgnored(next))
                continue;
            if (!IsWindowVisible(next))
                continue;
            if (GetAncestor(next, GA_ROOT) != next && GetAncestor(next, GA_ROOTOWNER) != next)
                continue;
            found = next;
            break;
        }
        if (!found) {
            target.note = QStringLiteral("光标下方只有 SudoNative 自己的窗口，没有可选目标。");
            return target;
        }
        hwnd = found;
    }

    HWND root = GetAncestor(hwnd, GA_ROOTOWNER);
    if (!root)
        root = GetAncestor(hwnd, GA_ROOT);
    if (!root)
        root = hwnd;

    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    if (pid == 0) {
        target.note = QStringLiteral("窗口没有关联进程。");
        return target;
    }

    target.pid = pid;
    target.title = windowText(root);
    target.className = classNameOf(root);
    target.processName = processImageName(pid);
    target.path = queryImagePath(pid);
    target.integrity = queryIntegrity(pid);
    target.valid = true;

    // UWP：ApplicationFrameHost 只是代理，真正的内容窗口是它的子窗口
    if (target.processName.compare(QStringLiteral("ApplicationFrameHost.exe"), Qt::CaseInsensitive) == 0) {
        ChildSearch search{ pid, nullptr, 0 };
        EnumChildWindows(root, childCallback, reinterpret_cast<LPARAM>(&search));
        if (search.found && search.childPid != 0) {
            target.viaUwpHost = true;
            target.pid = search.childPid;
            target.processName = processImageName(search.childPid);
            target.path = queryImagePath(search.childPid);
            target.integrity = queryIntegrity(search.childPid);
            const QString childTitle = windowText(search.found);
            if (!childTitle.isEmpty())
                target.title = childTitle;
        } else {
            target.note = QStringLiteral("UWP 代理窗口未找到实际内容进程，保留代理进程 PID。");
        }
    }

    if (target.title.isEmpty())
        target.title = QStringLiteral("（无标题窗口）");
    return target;
}

} // namespace Sn
