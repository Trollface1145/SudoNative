# 内核组件（可选 · 默认不加载）

> English (default): [KERNEL.md](KERNEL.md)

SudoNative 共四个可选内核组件，默认都不构建、不部署、不加载；没有它们主程序功能完整，
相关入口灰显并说明缺什么。

| 组件 | 能力 |
| --- | --- |
| `SudoNativeCore.sys` | 按 PID 结束进程（白名单）、MSR 读写、CPU 频率快照、内核删除文件 |
| `SnStable.sys` | 内核压力源：非分页池分配 / 填充 / 释放、自旋锁竞争 |
| `SnCapture.sys` | WFP 抓包（协议、五元组、所属 PID、环形缓冲） |
| `SnFlow.sys` | WFP 流量阻断（协议 + 目标端口） |

## 设计红线

- 只暴露两个控制码：按 PID 结束进程（白名单）与查询能力；请求结构只有 PID 一个字段。
- 不提供任意内核内存读写、不提供隐藏进程 / 隐藏驱动、不绕过 PatchGuard / DSE、
  不对抗任何安全软件、不修改系统回调。
- 目标校验在驱动内完成：拒绝 PID 0 / 4、`PsIsProtectedProcess` 判定为受保护（PPL）的进程、
  镜像名命中阻断表的进程（system、registry、smss、csrss、wininit、winlogon、services、lsass 等）。
- 只有用户态显式 `sc create` + `sc start` 才会运行；退出时由用户态 `sc stop` + `sc delete` 清理。

## 设备与 IOCTL

| 项目 | 值 |
| --- | --- |
| 设备名 | `\Device\SudoNativeCore` |
| 符号链接 | `\DosDevices\SudoNativeCore`，用户态打开 `\\.\SudoNativeCore` |
| 结束进程 | `IOCTL_SN_TERMINATE_PROCESS` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| 查询能力 | `IOCTL_SN_QUERY_INFO` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA)` |
| 读 MSR | `IOCTL_SN_MSR_READ` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x810, METHOD_BUFFERED, FILE_ANY_ACCESS)` |
| 写 MSR | `IOCTL_SN_MSR_WRITE` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x811, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| 频率快照 | `IOCTL_SN_CPU_CLOCK_QUERY` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x812, METHOD_BUFFERED, FILE_READ_DATA)` |
| 内核删除文件 | `IOCTL_SN_FILE_DELETE` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x813, METHOD_BUFFERED, FILE_WRITE_DATA)` |

请求 / 响应结构见 `Public.h`：

```c
typedef struct _SN_TERMINATE_REQUEST  { ULONG Pid; ULONG Reserved; } SN_TERMINATE_REQUEST;
typedef struct _SN_TERMINATE_RESPONSE { LONG Status; ULONG TerminatedPid; ULONG Reserved; } SN_TERMINATE_RESPONSE;
typedef struct _SN_INFO_RESPONSE      { ULONG AbiVersion; ULONG Capabilities; ULONG Reserved[2]; } SN_INFO_RESPONSE;
typedef struct _SN_MSR_REQUEST        { ULONG MsrIndex; ULONG ProcessorNumber; ULONGLONG Value; } SN_MSR_REQUEST;
typedef struct _SN_MSR_RESPONSE       { LONG Status; ULONG Reserved; ULONGLONG Value; } SN_MSR_RESPONSE;
typedef struct _SN_CLOCK_RESPONSE     { LONG Status; ULONG ProcessorCount; ULONGLONG PerfStatus; ULONGLONG PerfControl;
                                        ULONGLONG HwpCapabilities; ULONGLONG HwpRequest; ULONGLONG MaxNonTurboRatio; } SN_CLOCK_RESPONSE;
typedef struct _SN_FILE_DELETE_REQUEST  { ULONG PathLengthBytes; ULONG Flags; WCHAR Path[1]; } SN_FILE_DELETE_REQUEST;  // 变长
typedef struct _SN_FILE_DELETE_RESPONSE { LONG Status; ULONG Deleted; ULONG Reserved; } SN_FILE_DELETE_RESPONSE;
```

`SN_KERNEL_ABI_VERSION = 2`，能力位 `SN_CAP_TERMINATE = 0x1` / `SN_CAP_MSR = 0x2` / `SN_CAP_FILE_DELETE = 0x4`。
用户态 `Core/KernelLink.cpp` 与 `Driver/SudoNativeCore/Public.h` 里的常量必须一致，改动时两边同步。

### 内核删除文件的边界

- 只接受普通 DOS 路径（`X:\...`），拒绝以 `\` 开头的 `\Device\` / `\??\` 形式，避免被当成设备对象操作。
- 打开方式：`ZwOpenFile` + `OBJ_KERNEL_HANDLE`（不受用户态 ACL 限制），
  然后 `ZwSetInformationFile(FileDispositionInformationEx)`（`DELETE | POSIX 语义 | 忽略只读`），
  失败再退回 `FileDispositionInformation`。
- 用途：删除运行中的映像（用户态会拿到 `STATUS_CANNOT_DELETE` 或拒绝访问）。即使走内核，
  映像仍可能拒绝立即消失，这时用户态那一步的 `MOVEFILE_DELAY_UNTIL_REBOOT` 会兜底成“重启后删除”。
- 白名单校验只看路径合法性，不看“是否本程序映像”——是否允许删自身由用户态
  `Sn::imageDeleteProtectionReason()` 决定（要求内核组件已加载）。

## 构建

需要 Windows Driver Kit（WDK，含 `km/wdm.h`）。CMake 里有开关 `SN_BUILD_DRIVER`（默认 ON）：

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
      -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64 -DSN_BUILD_DRIVER=ON
cmake --build build --config Release
```

- 检测到 WDK 的 `km\wdm.h` 时正常编译，产物由 POST_BUILD 复制到 `build\bin\Release\kernel\`。
- 未检测到 WDK 时，配置阶段打印「跳过内核驱动构建」，主程序与测试照常构建。
  这时也可以把其它机器上用 WDK 编译好的 `.sys` 放进程序目录或 `kernel/` 子目录，
  主程序会在这两个位置查找驱动文件。

本机实测环境：WDK / SDK 10.0.22621 安装在 `E:\WindowsKits\10`（不占 C 盘），
`signtool` 在 `E:\WindowsKits\10\bin\10.0.19041.0\x64\signtool.exe`，
测试证书 subject 为 `CN=SudoNative Test Signing`。

## 行星齿轮变速箱（MSR 调频）

稳定性页的「行星齿轮变速箱」通过 `IOCTL_SN_MSR_WRITE` 写 `IA32_PERF_CTL` / `IA32_HWP_REQUEST`，
以内核身份调高或调低系统时钟。用户态在写入前固定弹警告确认，用 `IOCTL_SN_CPU_CLOCK_QUERY`
先存原值，并提供「恢复默认」。硬件或固件不支持 HWP 时只用传统倍频字段，
界面如实说明而不是假装成功。

## 签名与系统限制

| 限制 | 影响 |
| --- | --- |
| 未签名驱动 | 64 位 Windows 默认拒绝加载，需要测试签名模式并重启 |
| 测试签名 | `bcdedit /set testsigning on` 后重启；桌面右下角出现测试模式水印 |
| Secure Boot | 开启时不允许未签名驱动，需要正式签名或关闭 Secure Boot |
| HVCI / 内存完整性 | 开启时只接受符合要求的驱动，未签名或不兼容的驱动会被拒绝 |

主程序的内核组件卡片会显示本机「测试签名 / Secure Boot / HVCI」状态，失败时把
`GetLastError` 与 `NTSTATUS` 一并给出，方便判断卡在哪一层。

## 部署流程（全部由用户显式触发）

1. 进入完全模式（当次运行有效）。
2. 设置 → 勾选「允许内核组件」。
3. 内核组件卡片点「部署并启动」→ 弹确认框 → 服务注册为 demand start 并启动。
4. 「刷新状态」确认「运行中 / 设备可打开」。
5. 需要撤销时点「停止并删除服务」，停止服务并删除注册项；驱动文件不自动删除。

## 与主程序的关系

- 没有内核组件：`Ring 0 结束进程` 等入口灰显，点击只提示「未找到 SudoNativeCore.sys」。
- 有内核组件但未加载：提示「内核组件未就绪或策略未开放」。
- 加载后：仍要先过用户态保护检查（自身 / 系统关键 / PPL），再发 IOCTL；
  驱动侧会再校验一次，双保险。
- 未签名驱动在 64 位 Windows 上必须开测试签名（`bcdedit / set testsigning on` 后重启），
  否则 `StartService` 返回 577；界面会把这项状态显示出来。
