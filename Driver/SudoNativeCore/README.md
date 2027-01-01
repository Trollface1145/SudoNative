# Driver\SudoNativeCore

> English (default) · 中文: [README.zh.md](README.zh.md)

Optional kernel component source of SudoNative. It does three read-mostly things: terminate a process
by PID (whitelisted), enumerate the kernel process table read-only, and answer one capability query. It
is **not built, not deployed and not loaded** by default; when the driver file is absent the application degrades gracefully (Ring 0 entries are greyed
out with the missing reason).

## Files

| File | Purpose |
| --- | --- |
| `Public.h` | User / kernel shared device name, IOCTL constants and request-response structures |
| `SudoNativeCore.c` | WDM driver: `DriverEntry` / `IRP_MJ_CREATE` / `IRP_MJ_CLOSE` / `IRP_MJ_DEVICE_CONTROL` / unload |

## Hard limits

- Three control codes: `IOCTL_SN_TERMINATE_PROCESS` (0x800), `IOCTL_SN_QUERY_INFO` (0x801) and
  `IOCTL_SN_ENUM_PROCESS` (0x802, read-only, paged).
- Rejects PID 0, PID 4, protected processes (`PsIsProtectedProcess`) and blocklisted critical image names.
- No arbitrary kernel memory read/write, no process hiding, no PatchGuard / DSE bypass, no fighting
  anti-malware software.

## Build

Requires the WDK (`km\wdm.h`). The repository CMake exposes `SN_BUILD_DRIVER` (ON by default):

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=<Qt> -DSN_BUILD_DRIVER=ON
cmake --build build --config Release
```

Without the WDK the configure step reports "跳过内核驱动构建" (driver build skipped); the application and
the smoke tests are unaffected. Alternatively copy a `SudoNativeCore.sys` built elsewhere with the WDK
into the application directory or the `kernel\` subdirectory.

## Install and uninstall

```bat
sc create SudoNativeCore type= kernel binPath= "C:\path\SudoNativeCore.sys"
sc start SudoNativeCore
sc stop SudoNativeCore
sc delete SudoNativeCore
```

Requirements: the driver is signed, or test signing is enabled (`bcdedit /set testsigning on` plus a
reboot). With Secure Boot and HVCI enabled an unsigned driver is refused. The kernel component card in
the application shows these three local states.

## Interface contract

The structures live in `Public.h` and must stay identical to the constants in `Core/KernelLink.cpp`:

| Name | Value |
| --- | --- |
| Device | `\Device\SudoNativeCore` (`\\.\SudoNativeCore`) |
| `IOCTL_SN_TERMINATE_PROCESS` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| `IOCTL_SN_QUERY_INFO` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA)` |
| `IOCTL_SN_ENUM_PROCESS` | `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_DATA)` |
| ABI | `SN_KERNEL_ABI_VERSION = 3` |
| Capabilities | `SN_CAP_TERMINATE = 0x1`, `SN_CAP_MSR = 0x2`, `SN_CAP_FILE_DELETE = 0x4`, `SN_CAP_ENUM_PROCESS = 0x8` |

`IOCTL_SN_ENUM_PROCESS` walks `NtQuerySystemInformation(SystemProcessInformation)` (resolved with
`MmGetSystemRoutineAddress`, the WDK headers do not declare it) into a caller-sized `SN_PROCESS_ENTRY`
array with `StartIndex` / `MaxEntries` paging: `Status` / `Total` / `Returned` plus one entry per process
(PID, parent PID, thread count, handle count, session id, protection flags, create time, image name).
The layout is sanity-checked before anything is copied; a malformed list returns
`STATUS_INTERNAL_ERROR` instead of handing garbage to user mode. When the driver is not loaded the
application shows "内核组件不可用" and never fakes a kernel process view.
