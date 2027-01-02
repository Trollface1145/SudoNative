# Driver\SudoNativeCore

> 中文 · English (default): [README.md](README.md)

SudoNative 的可选内核组件源码。做三件事：按 PID 结束进程（白名单）、只读枚举内核进程表、
回答一次能力查询。默认不构建、不部署、不加载；主程序未找到驱动文件时会正常降级（Ring 0 菜单项灰显）。

## 文件

| 文件 | 说明 |
| --- | --- |
| `Public.h` | 用户态 / 内核态共享的设备名、IOCTL 常量与请求响应结构 |
| `SudoNativeCore.c` | WDM 驱动：`DriverEntry` / `IRP_MJ_CREATE` / `IRP_MJ_CLOSE` / `IRP_MJ_DEVICE_CONTROL` / unload |

## 红线

- 三个控制码：`IOCTL_SN_TERMINATE_PROCESS`（0x800）、`IOCTL_SN_QUERY_INFO`（0x801）、
  `IOCTL_SN_ENUM_PROCESS`（0x802，只读、分页）。
- 拒绝 PID 0、PID 4、受保护进程（`PsIsProtectedProcess`）、阻断表中的系统关键镜像名。
- 不做任意内核内存读写、不隐藏进程、不绕过 PatchGuard / DSE、不对抗安全软件。

## 构建

需要 WDK（`km\wdm.h`）。仓库 CMake 提供 `SN_BUILD_DRIVER`（默认 ON）：

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=<Qt> -DSN_BUILD_DRIVER=ON
cmake --build build --config Release
```

没有 WDK 时配置会打印「跳过内核驱动构建」，主程序与冒烟测试不受影响。
也可以把别处用 WDK 编好的 `SudoNativeCore.sys` 放到主程序目录或 `kernel\` 子目录。

## 安装与卸载

```bat
sc create SudoNativeCore type= kernel binPath= "C:\path\SudoNativeCore.sys"
sc start SudoNativeCore
sc stop SudoNativeCore
sc delete SudoNativeCore
```

要求：驱动已签名，或系统开启测试签名（`bcdedit /set testsigning on` 并重启）；
Secure Boot 与 HVCI 开启时，未签名驱动会被拒绝加载。主程序内核组件卡片会显示这三项本机状态。

## 接口契约

请求 / 响应结构见 `Public.h`，与 `Core/KernelLink.cpp` 中的常量必须保持一致：

| 名称 | 值 |
| --- | --- |
| 设备 | `\Device\SudoNativeCore`（`\\.\SudoNativeCore`） |
| `IOCTL_SN_TERMINATE_PROCESS` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| `IOCTL_SN_QUERY_INFO` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA)` |
| `IOCTL_SN_ENUM_PROCESS` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_DATA)` |
| ABI | `SN_KERNEL_ABI_VERSION = 4` |
| 能力位 | `SN_CAP_TERMINATE = 0x1`、`SN_CAP_MSR = 0x2`、`SN_CAP_FILE_DELETE = 0x4`、`SN_CAP_ENUM_PROCESS = 0x8`、`SN_CAP_TERMINATE_VERIFY = 0x10` |

`IOCTL_SN_TERMINATE_PROCESS`（ABI 4）的执行顺序与回传语义：

1. `PsLookupProcessByProcessId` 取 EPROCESS，拒绝 PID 0/4 与「结束即蓝屏」的镜像名；
2. 用 `PsIsProtectedProcess` + `PsIsProtectedProcessLight` 判保护（PPL 与 PPL 轻量级都算），
   命中就置 `SN_VERIFY_PROTECTED` 并返回 `STATUS_ACCESS_DENIED`——这是**保护锁定**，
   任务管理器对同一目标同样只能报「拒绝访问」；
3. 按请求里的创建时间（±1 秒）与映像短名核对身份，对不上置 `SN_VERIFY_PID_REUSED`，**不终止**；
4. `ZwTerminateProcess(handle, STATUS_SUCCESS)`：退出码用 0，避免被 WerFault 记成异常崩溃；
5. 用 `KeWaitForSingleObject` 最多等 1 秒确认目标真的变成了 signaled：确认才算 `STATUS_SUCCESS`，
   超时返回 `STATUS_TIMEOUT`（0x102），不把「已下发」当「已成功」。

IRP 层面**一律**返回 `STATUS_SUCCESS`，真正的结果放在响应体的 `Status` / `VerifyFlags` / `PidReused`。
这样用户态才能区分「已终止 / 已下发但未确认 / 保护锁定 / PID 已复用」，而不是只拿到一句
`DeviceIoControl` 失败。

`IOCTL_SN_ENUM_PROCESS` 走 `NtQuerySystemInformation(SystemProcessInformation)`（用
`MmGetSystemRoutineAddress` 动态解析，WDK 头文件不声明它），按 `StartIndex` / `MaxEntries` 分页把
`SN_PROCESS_ENTRY` 数组填给调用方：`Status` / `Total` / `Returned` 加每进程一条（PID、父 PID、
线程数、句柄数、会话、保护标记、创建时间、映像名）。拷贝前先做布局合理性校验，链表不合法就返回
`STATUS_INTERNAL_ERROR`，不把垃圾交给用户态。驱动未加载时主程序显示「内核组件不可用」，
绝不伪造内核进程视图。
