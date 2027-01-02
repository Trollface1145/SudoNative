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
| ABI | `SN_KERNEL_ABI_VERSION = 4` |
| Capabilities | `SN_CAP_TERMINATE = 0x1`, `SN_CAP_MSR = 0x2`, `SN_CAP_FILE_DELETE = 0x4`, `SN_CAP_ENUM_PROCESS = 0x8`, `SN_CAP_TERMINATE_VERIFY = 0x10` |

`IOCTL_SN_TERMINATE_PROCESS` (ABI 4) runs in this order:

1. `PsLookupProcessByProcessId` obtains the EPROCESS; PID 0/4 and "kill = bluescreen" image names are refused.
2. Protection is decided with both `PsIsProtectedProcess` and `PsIsProtectedProcessLight` (PPL and PPL-light).
   A hit sets `SN_VERIFY_PROTECTED` and returns `STATUS_ACCESS_DENIED` — that is *protection-locked*, and Task
   Manager can only report "access denied" for the same target.
3. The requested create time (±1 s) and image short name are checked against the EPROCESS; a mismatch sets
   `SN_VERIFY_PID_REUSED` and nothing is terminated.
4. `ZwTerminateProcess(handle, STATUS_SUCCESS)` — exit code 0, so WerFault does not record the kill as a crash.
5. `KeWaitForSingleObject` confirms the process actually became signaled (up to 1 s). Confirmed means
   `STATUS_SUCCESS`; otherwise `STATUS_TIMEOUT` (0x102) — "issued" is never reported as "confirmed".

The IRP always completes with `STATUS_SUCCESS`; the real result travels in the response body's
`Status` / `VerifyFlags` / `PidReused`, so user mode can distinguish terminated / issued-but-unconfirmed /
protection-locked / PID-reused instead of just seeing `DeviceIoControl` fail.

`IOCTL_SN_ENUM_PROCESS` walks `NtQuerySystemInformation(SystemProcessInformation)` (resolved with
`MmGetSystemRoutineAddress`, the WDK headers do not declare it) into a caller-sized `SN_PROCESS_ENTRY`
array with `StartIndex` / `MaxEntries` paging: `Status` / `Total` / `Returned` plus one entry per process
(PID, parent PID, thread count, handle count, session id, protection flags, create time, image name).
The layout is sanity-checked before anything is copied; a malformed list returns
`STATUS_INTERNAL_ERROR` instead of handing garbage to user mode. When the driver is not loaded the
application shows "内核组件不可用" and never fakes a kernel process view.

## MSR access is gated by CPUID (ABI 5)

`RDMSR`/`WRMSR` of a register the CPU does not implement raises `#GP`. Unhandled in kernel mode that is
`SYSTEM_SERVICE_EXCEPTION` (0x3B) with this driver named as the faulting module — the whole machine goes down.
This actually happened on a Haswell i5-4460: `IA32_HWP_CAPABILITIES` (0x770) and `IA32_HWP_REQUEST` (0x774)
only exist when `CPUID.06H:EAX[7]` (HWP) is set, i.e. Skylake and later.

Rules now enforced in the driver:

* vendor must be GenuineIntel — 0x198/0x199 have different semantics on AMD, so they are never touched there;
* 0x770/0x774 are only touched when `CPUID.06H:EAX[7] = 1`;
* every access is additionally wrapped in `__try/__except`, so a firmware or hypervisor that lies about CPUID
  costs one failed IOCTL, not a bugcheck;
* `IOCTL_SN_CPU_CLOCK_QUERY` returns `SN_CLOCK_FLAG_*` bits saying which registers were really readable,
  zeroes the rest and reports `STATUS_NOT_SUPPORTED` when 0x198 itself is missing;
* `IOCTL_SN_MSR_READ` / `IOCTL_SN_MSR_WRITE` answer `STATUS_NOT_SUPPORTED` for an unsupported register;
  they never read it "to see what happens".

User mode mirrors this: the gearbox panel disables the write path when the snapshot says HWP or PERF_CTL is
unavailable, instead of writing a zero it read from nowhere.
