# Kernel components (optional, never loaded automatically)

> 中文: [KERNEL.zh.md](KERNEL.zh.md)

SudoNative ships four optional kernel components. None of them is built, deployed or loaded by
default; without them the application is fully functional and the related entries are greyed out with
an explanation of what is missing.

| Component | Capability |
| --- | --- |
| `SudoNativeCore.sys` | Terminate process by PID (whitelisted), MSR read/write, CPU clock snapshot, kernel file delete |
| `SnStable.sys` | Kernel stress sources: non-paged pool allocation / fill / free, spin-lock contention |
| `SnCapture.sys` | WFP packet capture (protocol, 5-tuple, owning PID, ring buffer) |
| `SnFlow.sys` | WFP flow blocking (protocol + destination port) |

## Design red lines

- Every control code is purpose-built; there is no generic "read/write any kernel memory" interface.
- No process or driver hiding, no PatchGuard / DSE bypass, no patching of system callbacks,
  no fighting security products.
- Target validation happens inside the driver: PID 0 / 4 are refused, `PsIsProtectedProcess`
  (PPL) processes are refused, and images matching the block list (system, registry, smss, csrss,
  wininit, winlogon, services, lsass, …) are refused.
- A component only runs after an explicit user-mode `sc create` + `sc start`; cleanup is
  `sc stop` + `sc delete`. Driver files are never deleted automatically.

## Devices and IOCTLs

| Item | Value |
| --- | --- |
| Device name | `\Device\SudoNativeCore` |
| Symbolic link | `\DosDevices\SudoNativeCore`, user mode opens `\\.\SudoNativeCore` |
| Terminate | `IOCTL_SN_TERMINATE_PROCESS` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| Query capabilities | `IOCTL_SN_QUERY_INFO` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA)` |
| Read MSR | `IOCTL_SN_MSR_READ` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x810, METHOD_BUFFERED, FILE_ANY_ACCESS)` |
| Write MSR | `IOCTL_SN_MSR_WRITE` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x811, METHOD_BUFFERED, FILE_WRITE_DATA)` |
| Clock snapshot | `IOCTL_SN_CPU_CLOCK_QUERY` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x812, METHOD_BUFFERED, FILE_READ_DATA)` |
| Kernel file delete | `IOCTL_SN_FILE_DELETE` = `CTL_CODE(FILE_DEVICE_UNKNOWN, 0x813, METHOD_BUFFERED, FILE_WRITE_DATA)` |

Request / response structures live in `Public.h`:

```c
typedef struct _SN_TERMINATE_REQUEST  { ULONG Pid; ULONG Reserved; } SN_TERMINATE_REQUEST;
typedef struct _SN_TERMINATE_RESPONSE { LONG Status; ULONG TerminatedPid; ULONG Reserved; } SN_TERMINATE_RESPONSE;
typedef struct _SN_INFO_RESPONSE      { ULONG AbiVersion; ULONG Capabilities; ULONG Reserved[2]; } SN_INFO_RESPONSE;
typedef struct _SN_MSR_REQUEST        { ULONG MsrIndex; ULONG ProcessorNumber; ULONGLONG Value; } SN_MSR_REQUEST;
typedef struct _SN_MSR_RESPONSE       { LONG Status; ULONG Reserved; ULONGLONG Value; } SN_MSR_RESPONSE;
typedef struct _SN_CLOCK_RESPONSE     { LONG Status; ULONG ProcessorCount; ULONGLONG PerfStatus; ULONGLONG PerfControl;
                                        ULONGLONG HwpCapabilities; ULONGLONG HwpRequest; ULONGLONG MaxNonTurboRatio; } SN_CLOCK_RESPONSE;
typedef struct _SN_FILE_DELETE_REQUEST  { ULONG PathLengthBytes; ULONG Flags; WCHAR Path[1]; } SN_FILE_DELETE_REQUEST;  // variable length
typedef struct _SN_FILE_DELETE_RESPONSE { LONG Status; ULONG Deleted; ULONG Reserved; } SN_FILE_DELETE_RESPONSE;
```

`SN_KERNEL_ABI_VERSION = 2`; capability bits `SN_CAP_TERMINATE = 0x1`, `SN_CAP_MSR = 0x2`,
`SN_CAP_FILE_DELETE = 0x4`. The constants in `Core/KernelLink.cpp` and
`Driver/SudoNativeCore/Public.h` must stay in sync.

### Boundaries of kernel file delete

- Only ordinary DOS paths (`X:\...`) are accepted. Paths starting with `\` (`\Device\`, `\??\`) are
  rejected so they cannot be turned into device-object operations.
- Open with `ZwOpenFile` + `OBJ_KERNEL_HANDLE` (bypassing user-mode ACLs), then
  `ZwSetInformationFile(FileDispositionInformationEx)` (`DELETE | POSIX semantics | ignore read-only`),
  falling back to `FileDispositionInformation`.
- Purpose: delete a running image, where user mode only gets `STATUS_CANNOT_DELETE` or access denied.
  Even through the kernel the image may refuse to vanish immediately; the user-mode
  `MOVEFILE_DELAY_UNTIL_REBOOT` step then schedules the delete for the next boot.
- The whitelist check only validates the path itself. Whether the tool may delete *its own* image is
  decided in user mode by `Sn::imageDeleteProtectionReason()` (which requires the kernel component to be
  loaded).

## Clock control (planetary gearbox)

The stability page ("planetary gearbox") uses `IOCTL_SN_MSR_WRITE` to write `IA32_PERF_CTL` /
`IA32_HWP_REQUEST`, raising or lowering the system clock as kernel identity.
The user-mode side always shows a warning confirmation before writing, records the original value with
`IOCTL_SN_CPU_CLOCK_QUERY`, and offers "restore defaults". On hardware or firmware without HWP support
only the legacy ratio field is used, and the UI says so instead of pretending success.

## Building

The WDK (with `km/wdm.h`) is required. CMake switch `SN_BUILD_DRIVER` (ON by default):

```bat
"E:\CMake\bin\cmake.exe" -S . -B build -G "Visual Studio 17 2022" -A x64 ^
      -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64 -DSN_BUILD_DRIVER=ON
"E:\CMake\bin\cmake.exe" --build build --config Release
```

- WDK detected: the drivers build into `build\bin\Release\kernel\` (a POST_BUILD step copies them).
- WDK missing: the configure step prints "skipping kernel driver build"; the application and tests
  still build. You can also drop a `*.sys` built elsewhere into the application directory or `kernel\`.

## Signing and system limits

| Limit | Effect |
| --- | --- |
| Unsigned driver | 64-bit Windows refuses to load it; test-signing mode plus reboot is required |
| Test signing | `bcdedit /set testsigning on`, then reboot; a watermark appears on the desktop |
| Secure Boot | Unsigned drivers are rejected; sign properly or disable Secure Boot |
| HVCI / memory integrity | Only compliant drivers are accepted; unsigned or incompatible ones are refused |

The driver cards show the machine's test-signing / Secure Boot / HVCI state, and failures report both
`GetLastError` and `NTSTATUS` so it is clear which layer refused the request.

## Deployment (always user-triggered)

1. Enter full mode (current run only).
2. Open the driver card (HookDriver page or the stability page).
3. Click "Deploy driver" → confirmation dialog → the service is registered as demand start and started.
4. "Refresh" to confirm "running / device openable".
5. To undo, click "Uninstall driver": the service is stopped and its registration deleted.
   The `.sys` file is not removed automatically.

## Relationship with the application

- No component: the Ring 0 entries are greyed out and only report "SudoNativeCore.sys not found".
- Component present but not loaded: "kernel component not ready or policy not enabled".
- Loaded: user-mode protection checks still run first (own process, critical, PPL), then the IOCTL is
  sent; the driver validates again — two independent gates.
