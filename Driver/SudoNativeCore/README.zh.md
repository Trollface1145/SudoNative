# Driver\SudoNativeCore

> 中文 · English (default): [README.md](README.md)

SudoNative 的可选内核组件源码。只做一件事：按 PID 结束进程（白名单），并回答一次能力查询。
默认不构建、不部署、不加载；主程序未找到驱动文件时会正常降级（Ring 0 菜单项灰显）。

## 文件

| 文件 | 说明 |
| --- | --- |
| `Public.h` | 用户态 / 内核态共享的设备名、IOCTL 常量与请求响应结构 |
| `SudoNativeCore.c` | WDM 驱动：`DriverEntry` / `IRP_MJ_CREATE` / `IRP_MJ_CLOSE` / `IRP_MJ_DEVICE_CONTROL` / unload |

## 红线

- 只有 `IOCTL_SN_TERMINATE_PROCESS`（0x800）与 `IOCTL_SN_QUERY_INFO`（0x801）两个控制码。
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
| ABI | `SN_KERNEL_ABI_VERSION = 1`，能力位 `SN_CAP_TERMINATE = 0x1` |
