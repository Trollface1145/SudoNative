#include "Core/KernelMonitor.h"

#include <QLibrary>
#include <QStringList>

#include <windows.h>
#include <psapi.h>
#include <evntrace.h>

#include <comdef.h>
#include <wbemidl.h>

#include "Core/Types.h"

#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "advapi32.lib")

namespace Sn {

namespace {

QString classifyKernelPath(const QString& path)
{
    const QString lower = path.toLower();
    if (lower.contains(QStringLiteral("\\system32\\ntoskrnl.exe")) || lower.contains(QStringLiteral("\\system32\\ntkrnl"))
        || lower.contains(QStringLiteral("\\system32\\hal.dll")) || lower.contains(QStringLiteral("\\system32\\kd")))
        return QStringLiteral("内核映像");
    if (lower.contains(QStringLiteral("\\system32\\drivers\\")))
        return QStringLiteral("驱动");
    if (lower.contains(QStringLiteral("win32k")) || lower.contains(QStringLiteral("\\system32\\wdf")))
        return QStringLiteral("内核子系统");
    if (!lower.isEmpty())
        return QStringLiteral("内核模块");
    return QStringLiteral("未知");
}

QString variantToText(VARIANT& value)
{
    switch (value.vt) {
    case VT_NULL:
    case VT_EMPTY:
        return QString();
    case VT_BSTR:
        return QString::fromWCharArray(value.bstrVal ? value.bstrVal : L"");
    case VT_BOOL:
        return value.boolVal ? QStringLiteral("是") : QStringLiteral("否");
    case VT_UI1:
        return QString::number(value.bVal);
    case VT_UI2:
        return QString::number(value.uiVal);
    case VT_UI4:
        return QString::number(value.ulVal);
    case VT_I1:
        return QString::number(value.cVal);
    case VT_I2:
        return QString::number(value.iVal);
    case VT_I4:
        return QString::number(value.lVal);
    case VT_UI8:
        return QString::number(static_cast<qulonglong>(value.ullVal));
    case VT_I8:
        return QString::number(static_cast<qlonglong>(value.llVal));
    case VT_R4:
        return QString::number(static_cast<double>(value.fltVal), 'f', 2);
    case VT_R8:
        return QString::number(value.dblVal, 'f', 2);
    default:
        return QStringLiteral("(类型 %1)").arg(value.vt);
    }
}

class ComScope {
public:
    ComScope()
    {
        m_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_initialized = SUCCEEDED(m_result);
        if (m_result == RPC_E_CHANGED_MODE)
            m_initialized = true;   // 已被别的线程以 STA 初始化，可以直接用
    }
    ~ComScope()
    {
        if (SUCCEEDED(m_result))
            CoUninitialize();
    }
    bool usable() const { return m_initialized; }

private:
    HRESULT m_result = E_FAIL;
    bool m_initialized = false;
};

QString formatPropertyRow(const QString& label, const QString& value)
{
    if (value.isEmpty())
        return QString();
    return QStringLiteral("%1：%2").arg(label, value);
}

} // namespace

QVector<KernelModuleDetail> queryKernelModuleDetails(QString* error)
{
    QVector<KernelModuleDetail> modules;

    std::vector<LPVOID> handles(1024);
    DWORD needed = 0;
    if (!EnumDeviceDrivers(handles.data(), static_cast<DWORD>(handles.size() * sizeof(LPVOID)), &needed)) {
        if (error)
            *error = QStringLiteral("EnumDeviceDrivers 失败：%1").arg(win32ErrorText(GetLastError()));
        return modules;
    }
    handles.resize(needed / sizeof(LPVOID));
    if (!EnumDeviceDrivers(handles.data(), needed, &needed)) {
        if (error)
            *error = QStringLiteral("EnumDeviceDrivers 二次调用失败：%1").arg(win32ErrorText(GetLastError()));
        return modules;
    }
    handles.resize(needed / sizeof(LPVOID));

    for (LPVOID handle : handles) {
        KernelModuleDetail entry;
        entry.base = reinterpret_cast<quint64>(handle);
        wchar_t name[MAX_PATH] = {};
        wchar_t path[MAX_PATH] = {};
        if (GetDeviceDriverBaseNameW(handle, name, MAX_PATH))
            entry.name = QString::fromWCharArray(name);
        if (GetDeviceDriverFileNameW(handle, path, MAX_PATH))
            entry.path = QString::fromWCharArray(path);

        MODULEINFO info{};
        if (GetModuleInformation(GetCurrentProcess(), reinterpret_cast<HMODULE>(handle), &info, sizeof(info)))
            entry.size = info.SizeOfImage;

        entry.typeText = classifyKernelPath(entry.path.isEmpty() ? entry.name : entry.path);
        modules.push_back(entry);
    }

    return modules;
}

QString queryWmiSnapshot(QString* error)
{
    ComScope com;
    if (!com.usable()) {
        if (error)
            *error = QStringLiteral("COM 初始化失败，WMI 不可用。");
        return QString();
    }

    IWbemLocator* locator = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                 reinterpret_cast<void**>(&locator));
    if (FAILED(hr) || !locator) {
        if (error)
            *error = QStringLiteral("CoCreateInstance(IWbemLocator) 失败：0x%1").arg(static_cast<quint32>(hr), 8, 16,
                                                                                  QLatin1Char('0'));
        return QString();
    }

    IWbemServices* services = nullptr;
    hr = locator->ConnectServer(_bstr_t(L"ROOT\\CIMV2"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services);
    if (FAILED(hr) || !services) {
        locator->Release();
        if (error)
            *error = QStringLiteral("连接 WMI 命名空间 ROOT\\CIMV2 失败：0x%1")
                         .arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
        return QString();
    }

    CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                      RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    struct QuerySpec {
        const wchar_t* wql;
        QString title;
        QStringList props;
    };

    const QuerySpec specs[] = {
        { L"SELECT Caption, Version, BuildNumber, TotalVisibleMemorySize, FreePhysicalMemory, LastBootUpTime, "
          L"NumberOfProcesses FROM Win32_OperatingSystem",
          QStringLiteral("操作系统"),
          { QStringLiteral("Caption"), QStringLiteral("Version"), QStringLiteral("BuildNumber"),
            QStringLiteral("TotalVisibleMemorySize"), QStringLiteral("FreePhysicalMemory"),
            QStringLiteral("LastBootUpTime"), QStringLiteral("NumberOfProcesses") } },
        { L"SELECT Name, NumberOfCores, NumberOfLogicalProcessors, MaxClockSpeed, LoadPercentage FROM Win32_Processor",
          QStringLiteral("处理器"),
          { QStringLiteral("Name"), QStringLiteral("NumberOfCores"), QStringLiteral("NumberOfLogicalProcessors"),
            QStringLiteral("MaxClockSpeed"), QStringLiteral("LoadPercentage") } },
        { L"SELECT Capacity, Speed, Manufacturer, PartNumber FROM Win32_PhysicalMemory",
          QStringLiteral("内存条"),
          { QStringLiteral("Capacity"), QStringLiteral("Speed"), QStringLiteral("Manufacturer"),
            QStringLiteral("PartNumber") } },
        { L"SELECT Model, InterfaceType, MediaType, Size, Status FROM Win32_DiskDrive",
          QStringLiteral("磁盘"),
          { QStringLiteral("Model"), QStringLiteral("InterfaceType"), QStringLiteral("MediaType"),
            QStringLiteral("Size"), QStringLiteral("Status") } },
    };

    QStringList report;
    for (const QuerySpec& spec : specs) {
        report << QStringLiteral("【%1】").arg(spec.title);

        IEnumWbemClassObject* enumerator = nullptr;
        hr = services->ExecQuery(_bstr_t(L"WQL"), _bstr_t(spec.wql),
                                 WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator);
        if (FAILED(hr) || !enumerator) {
            report << QStringLiteral("查询失败：0x%1").arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
            continue;
        }

        int index = 0;
        while (enumerator) {
            IWbemClassObject* object = nullptr;
            ULONG returned = 0;
            const HRESULT next = enumerator->Next(2000, 1, &object, &returned);
            if (next != S_OK || returned == 0 || !object)
                break;

            ++index;
            for (const QString& prop : spec.props) {
                VARIANT value;
                VariantInit(&value);
                if (SUCCEEDED(object->Get(prop.toStdWString().c_str(), 0, &value, nullptr, nullptr))) {
                    const QString text = variantToText(value);
                    VariantClear(&value);
                    if (!text.isEmpty()) {
                        const QString line = formatPropertyRow(prop, text);
                        if (!line.isEmpty())
                            report << (index > 1 ? QStringLiteral("  · %1").arg(line) : line);
                    }
                }
            }
            object->Release();
            if (index >= 4)
                break;
        }
        if (enumerator)
            enumerator->Release();
        if (index == 0)
            report << QStringLiteral("（无数据）");
        report << QString();
    }

    services->Release();
    locator->Release();
    return report.join(QLatin1Char('\n')).trimmed();
}

QVector<EtwSessionInfo> queryEtwSessions(QString* error)
{
    QVector<EtwSessionInfo> sessions;
    constexpr int kMaxSessions = 64;
    const ULONG bufferSize = sizeof(EVENT_TRACE_PROPERTIES) + 1024;
    std::vector<BYTE> buffer(static_cast<size_t>(bufferSize) * kMaxSessions, 0);

    std::vector<PEVENT_TRACE_PROPERTIES> properties;
    for (int i = 0; i < kMaxSessions; ++i) {
        auto* props = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buffer.data() + static_cast<size_t>(i) * bufferSize);
        props->Wnode.BufferSize = bufferSize;
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        properties.push_back(props);
    }

    ULONG count = 0;
    const ULONG status = QueryAllTracesW(properties.data(), kMaxSessions, &count);
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA) {
        if (error)
            *error = QStringLiteral("QueryAllTraces 失败：%1").arg(win32ErrorText(status));
        return sessions;
    }

    for (ULONG i = 0; i < count; ++i) {
        const PEVENT_TRACE_PROPERTIES props = properties.at(i);
        EtwSessionInfo info;
        info.name = QString::fromWCharArray(reinterpret_cast<const wchar_t*>(
            reinterpret_cast<const BYTE*>(props) + props->LoggerNameOffset));
        info.buffers = props->NumberOfBuffers;
        info.freeBuffers = props->FreeBuffers;
        info.eventsLost = props->EventsLost;
        info.buffersWritten = props->BuffersWritten;
        info.buffersLost = props->LogBuffersLost;
        info.enableFlags = props->EnableFlags;

        switch (props->Wnode.ClientContext) {
        case 1: info.stateText = QStringLiteral("QPC 时钟"); break;
        case 2: info.stateText = QStringLiteral("系统时钟"); break;
        case 3: info.stateText = QStringLiteral("CPU 周期"); break;
        default: info.stateText = QStringLiteral("未运行"); break;
        }
        if (props->LogFileMode & EVENT_TRACE_REAL_TIME_MODE)
            info.stateText += QStringLiteral(" · 实时");
        sessions.push_back(info);
    }

    return sessions;
}

} // namespace Sn
