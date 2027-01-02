# Build guide (SudoNative V0.3.8-Assessment)

> 中文: [BUILD.zh.md](BUILD.zh.md)

## Version identifier

Every artifact carries one generated string; do not hand-write a version anywhere else:

`V<major.minor.patch> Build<number>-<yymmdd>-<stage>[_Portable]`  e.g. `V0.3.8 Build22-270102-Assessment`

| Piece | Source | Override |
| --- | --- | --- |
| `major.minor.patch` | `project(... VERSION ...)` in `CMakeLists.txt` | edit the file |
| `Build<number>` | `git rev-list --count HEAD` at configure time | `-DSN_BUILD_NUMBER=NNN` |
| `<yymmdd>` | configure date | `-DSN_BUILD_DATE=YYMMDD` |
| `<stage>` | `-DSN_STAGE=` (default `Assessment`) | `Build`, `Alpha`, `Beta`, `Assessment`, `RC`, `Preview`, `Release` — least to most stable; lower-case is accepted (`rc` → `RC`), anything else fails at configure time |
| `_Portable` | only when built with `-DSN_PORTABLE=ON` (no Qt / VC runtime bundled) | that option |

CMake writes it into `build/gen/version.rc` (PE `FileVersion` / `ProductVersion`) and into the
`SN_VERSION_STRING` compile definition used by the splash screen, "About", and the audit log header.
`Tools\Make-AppBundle.ps1` names its zip after the PE string, and `-Portable` produces the
no-runtime-libraries package.

## Requirements

| Item | Requirement |
| --- | --- |
| OS | Windows 10 1809+ / Windows 11 (x64) |
| Compiler | MSVC Build Tools 2022, x64 toolset (`vcvars64.bat`) |
| CMake | 3.21 or newer |
| Qt | Qt 6.8.3 **msvc2022_64** (dynamic linking; the MinGW build is not compatible) |
| Architecture | x64 only (CMake asserts pointer width) |
| WDK (optional) | Windows Driver Kit 10.0.22621 for the kernel components |

## Optional: kernel components

There are four optional kernel components. They are never built, deployed or loaded by themselves,
and the app works fully without them (the related menu items are greyed out with an explanation).

| Component | Purpose |
| --- | --- |
| `SudoNativeCore.sys` | Terminate process by PID, MSR read/write, CPU clock snapshot, kernel file delete |
| `SnStable.sys` | Kernel stress sources (non-paged pool churn, spin-lock contention) |
| `SnCapture.sys` | WFP packet capture |
| `SnFlow.sys` | Flow blocking by protocol + destination port |

CMake provides the switch `SN_BUILD_DRIVER` (ON by default) and probes the WDK for `km\wdm.h`:

- WDK found: the drivers are compiled into `build\bin\Release\kernel\`;
- WDK missing: the configure step prints "WDK km directory not found, skipping kernel driver build"
  and the app plus smoke tests still build.

You can also drop a `*.sys` built elsewhere into the application directory or a `kernel\`
subdirectory; the app looks in both places. Interfaces and limits are described in
[KERNEL.md](KERNEL.md).

## One-command build

```bat
build.bat
```

The script does, in order:

1. locate Qt (default `D:\Qt_Famework\6.8.3\msvc2022_64`, override with `QT_ROOT`)
2. find VS 2022 Build Tools through `vswhere` and `call vcvars64.bat`
3. `cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=<Qt>`
4. `cmake --build build --config Release --parallel`
5. `windeployqt` the Qt DLLs into `build\bin\Release\`

Debug: `build.bat debug`; clean rebuild: `build.bat clean`.
Script messages are pure ASCII on purpose (console code pages corrupt Chinese command lines);
this document is the reference for the Chinese explanation.

## Manual build used in this repository

```bat
"E:\CMake\bin\cmake.exe" -S D:\SudoNative -B D:\SudoNative\build -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64
"E:\CMake\bin\cmake.exe" --build D:\SudoNative\build --config Release ^
    --target SudoNative SnSmoke SnUiSmoke SnFaultChild
```

Notes:

- **Close any running `SudoNative.exe` first**, otherwise the linker fails with `LNK1104`
  (the file is in use).
- Adding a new `.cpp` requires re-running the configure step, because the source list lives in
  `CMakeLists.txt`.
- `SnFaultChild` (`Tools/fault_child.cpp`) is the plain Win32 fault child used by the
  "Not my fault" page. It lands in `build\bin\Release\SnFaultChild.exe`; without it the fault page
  disables its run buttons and names this target.

## CMake presets

```bat
set QT_ROOT=D:\Qt_Famework\6.8.3\msvc2022_64
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release --output-on-failure
```

## Running

```bat
build\bin\Release\SudoNative.exe
```

The first launch shows the usage warning; confirming it writes
`%APPDATA%\SudoNative\SudoNative.ini` (`legal/warningAccepted=true`).

Startup order is: `startup menu` (UI scale, window size, theme, protected / full mode)
→ `splash` (about 0.7 s) → `main window`.

- Normal privileges: basic process information only, no UAC prompt.
- "Restart as administrator" → in-app confirmation → system UAC → elevated instance.
- The elevated instance still starts in protected (read-only) mode; full mode is chosen in the
  startup menu and applies to the current run only.

## Smoke tests

```bat
:: core logic (Qt DLLs must be on PATH)
set PATH=D:\Qt_Famework\6.8.3\msvc2022_64\bin;%PATH%
build\Release\SnSmoke.exe

:: UI: renders every page and saves screenshots
set QT_PLUGIN_PATH=D:\Qt_Famework\6.8.3\msvc2022_64\plugins
set QT_QPA_PLATFORM=windows
set PATH=D:\Qt_Famework\6.8.3\msvc2022_64\bin;%PATH%
build\bin\Release\SnUiSmoke.exe -light -o build\ui_real
build\bin\Release\SnUiSmoke.exe -dark  -o build\ui_dark
```

`-light` / `-dark` pick the theme explicitly: the dark switch is stored in the application settings,
so a `-dark` run would otherwise leak into the next "light" run.

`SnSmoke` covers privilege queries, system information, process sampling, protection rules, tree
ordering, audit logging, read-only queries (driver / TCP), NTSTATUS text, integrity SID mapping,
Windows protected directory checks, crosshair window resolution, kernel component paths, resource
sampling (CPU / memory / disk / network), settings paths, debug sessions, kernel module types,
WMI and ETW.

`SnUiSmoke` walks all 15 pages, injects fake process samples to verify the grouping tree, checks that
the window-page thumbnail strip is collapsed by default and can be opened and closed without a crash,
and saves `page_0..page_14.png`. Pages 12 / 13 / 14 are also driven for real: one fault run, one system
check and one rule evaluation, saved as `page_12_filled.png` / `page_13_filled.png` /
`page_14_filled.png`. Exit code = number of failed pages (0 = everything passed).

## Layout

```
SudoNative/
├─ Core/        process / memory / network / registry / driver / debug / monitoring
├─ UI/          Qt pages, custom widgets, theme, dialogs
├─ Driver/      SudoNativeCore, SnStable, SnFlow, SnCapture (optional, not built by default)
├─ Docs/        requirements, warning, legal, third-party notices, build, kernel, acceptance
├─ Tests/       SnSmoke, SnUiSmoke
├─ res/         manifest (asInvoker), icon.ico, version resources
├─ CMakeLists.txt / CMakePresets.json / build.bat
```

## FAQ

**CMake cannot find Qt6**
Point `QT_ROOT` at `...\6.8.3\msvc2022_64`, or delete `build/` and re-run `build.bat`.
MinGW Qt is ABI-incompatible with MSVC; use the `msvc2022_64` build.

**Missing Qt6Core.dll at runtime**
Run `windeployqt build\bin\Release\SudoNative.exe`, or temporarily add Qt's `bin` to `PATH`.

**"Access denied" when terminating a process**
Expected without elevation: system processes are out of reach. Administrator plus
SeDebugPrivilege reveals more information. Protected (PPL) and critical processes are always refused —
that is part of the design.

**Kernel component shows "unavailable (not deployed)"**
Normal on a machine without the WDK, because the driver build was skipped. To use Ring 0 features,
build the driver on a machine with the WDK (see [KERNEL.md](KERNEL.md)), place the `.sys` in the
application directory or `kernel\`, then deploy it from the driver card. Test signing, Secure Boot and
HVCI limits still apply.

## Known environment constraints

- Kernel drivers are unsigned; on 64-bit Windows they only load in test-signing mode
  (`bcdedit /set testsigning on`, then reboot).
- When the desktop is locked or the target window is not drawable, `PrintWindow` / `StretchBlt`
  may return a blank image; the window page then shows a "cannot capture" placeholder instead of a
  black rectangle. This is a Windows limitation, not a silent failure.
