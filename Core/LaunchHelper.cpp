#include "Core/LaunchHelper.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>
#include <shellapi.h>

#include "Core/Types.h"

namespace Sn {

namespace {

std::wstring quoteArgument(const std::wstring& value)
{
    // CreateProcessW 的 lpCommandLine 需要完整命令行：程序路径与含空格参数都加引号
    if (value.empty())
        return std::wstring(L"\"\"");
    std::wstring result = L"\"";
    result += value;
    result += L"\"";
    return result;
}

QString workingDirectoryFor(const QString& program)
{
    const QFileInfo info(program);
    return info.absolutePath().isEmpty() ? QDir::currentPath() : info.absolutePath();
}

bool startProcess(const QString& program, const QString& arguments, HANDLE token, const QString& user,
                  const QString& password, bool logon, QString* error, quint32* pid)
{
    const std::wstring wideProgram = QDir::toNativeSeparators(program).toStdWString();
    const std::wstring wideArgs = arguments.toStdWString();
    std::wstring commandLine = quoteArgument(wideProgram);
    if (!wideArgs.empty()) {
        commandLine += L' ';
        commandLine += wideArgs;
    }
    const std::wstring cwd = QDir::toNativeSeparators(workingDirectoryFor(program)).toStdWString();

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};

    BOOL ok = FALSE;
    if (logon) {
        ok = CreateProcessWithLogonW(user.toStdWString().c_str(), password.toStdWString().c_str(),
                                     nullptr, LOGON_WITH_PROFILE, wideProgram.c_str(),
                                     commandLine.data(), CREATE_UNICODE_ENVIRONMENT, nullptr, cwd.c_str(),
                                     &startup, &process);
    } else if (token) {
        ok = CreateProcessAsUserW(token, wideProgram.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                                  CREATE_UNICODE_ENVIRONMENT, nullptr, cwd.c_str(), &startup, &process);
    } else {
        ok = CreateProcessW(wideProgram.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                            CREATE_UNICODE_ENVIRONMENT, nullptr, cwd.c_str(), &startup, &process);
    }

    if (!ok) {
        if (error)
            *error = win32ErrorText(GetLastError());
        return false;
    }

    if (pid)
        *pid = process.dwProcessId;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

} // namespace

bool launchElevated(const QString& program, const QString& arguments, QString* error)
{
    const QFileInfo info(program);
    if (!info.exists()) {
        if (error)
            *error = QStringLiteral("程序不存在：%1").arg(program);
        return false;
    }

    const QString native = QDir::toNativeSeparators(info.absoluteFilePath());
    const std::wstring wideProgram = native.toStdWString();
    std::wstring parameters = QStringLiteral("\"%1\"").arg(native).toStdWString();
    const QString args = arguments.trimmed();
    if (!args.isEmpty()) {
        parameters += L' ';
        parameters += args.toStdWString();
    }

    SHELLEXECUTEINFOW exec = {};
    exec.cbSize = sizeof(exec);
    exec.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    exec.lpVerb = L"runas";
    exec.lpFile = wideProgram.c_str();
    exec.lpParameters = parameters.c_str();
    const std::wstring cwd = QDir::toNativeSeparators(info.absolutePath()).toStdWString();
    exec.lpDirectory = cwd.c_str();
    exec.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&exec)) {
        const DWORD code = GetLastError();
        if (error) {
            *error = code == ERROR_CANCELLED ? QStringLiteral("用户取消了 UAC 提升")
                                             : win32ErrorText(code);
        }
        return false;
    }
    if (exec.hProcess)
        CloseHandle(exec.hProcess);
    return true;
}

bool launchCurrentUser(const QString& program, const QString& arguments, QString* error, quint32* pid)
{
    const QFileInfo info(program);
    if (!info.exists()) {
        if (error)
            *error = QStringLiteral("程序不存在：%1").arg(program);
        return false;
    }
    return startProcess(info.absoluteFilePath(), arguments, nullptr, QString(), QString(), false, error, pid);
}

bool launchAsUser(const QString& program, const QString& arguments, const QString& user, const QString& domain,
                  const QString& password, QString* error, quint32* pid)
{
    const QFileInfo info(program);
    if (!info.exists()) {
        if (error)
            *error = QStringLiteral("程序不存在：%1").arg(program);
        return false;
    }
    if (user.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("用户名不能为空");
        return false;
    }

    // CreateProcessWithLogonW 的 lpUsername 允许 "域\用户" 形式；单独给了域就用域 + 用户名
    QString account = user.trimmed();
    const QString domainName = domain.trimmed();
    if (!domainName.isEmpty() && !account.contains(QLatin1Char('\\')))
        account = QStringLiteral("%1\\%2").arg(domainName, account);

    return startProcess(info.absoluteFilePath(), arguments, nullptr, account, password, true, error, pid);
}

} // namespace Sn
