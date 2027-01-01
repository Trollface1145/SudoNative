# Requirements V2.1 (0.2.1-alpha): requirements and implementation record

> 中文: [REQUIREMENTS_V21.zh.md](REQUIREMENTS_V21.zh.md)

This file answers the six requirements raised after V2, one by one with status, boundaries and how each
was verified.

## 1. Load the driver automatically when entering full mode

Original request: "the driver should load automatically after entering full mode and escalate to the
highest privilege".

- **Implemented (auto-load)**: when full mode is entered (startup menu, banner or settings),
  `MainWindow::autoLoadKernelComponent()` checks whether `SudoNativeCore.sys` exists; if so it calls
  `enableKernelComponent()` to register and start the kernel service, and the result goes to the status
  bar and the audit log (`kernel-enable`, remark "auto-loaded by full mode"). Switching back to safe mode
  does not unload it automatically; stopping is a manual step.
- **Not implemented (escalate to highest privilege)**: raising this process token to SYSTEM /
  TrustedInstaller is token hijacking. It equals leaving a backdoor on the system and breaks the premise
  that the tool never runs silently as SYSTEM. The project does not hijack tokens and does not modify
  other processes' tokens.
- Kernel termination already has a privilege user mode cannot obtain: the driver calls
  `ZwTerminateProcess` as kernel identity, so the process itself never needs to become SYSTEM.
  Full mode plus the optional driver therefore covers what elevation was meant to achieve.
- Limits: without the WDK the driver is not compiled; loading is also constrained by test signing /
  HVCI / Secure Boot, and failures only report the reason — nothing is bypassed.

## 2. Ask for resolution and mode at startup

- New `UI/StartupDialog`, shown on every launch, containing:
  - current monitor resolution and DPI scale;
  - UI scale (100 / 110 / 125%);
  - window size (fit content / 1280×800 / 1440×900 / 1600×1000 / maximized);
  - theme (light / dark);
  - startup mode: protected (read-only) or full (requires administrator).
- Full mode applies to the current run only (it never writes `mode/fullMode`) and is re-asked after a
  restart; it is unavailable in a non-elevated session.
- A splash screen (`QSplashScreen`, 520×300 blue-cyan gradient showing name, version and current step)
  appears for about 0.7 s before the wizard. Since v0.3.1 the order is
  **startup menu → splash → main window**.
- Window size is clamped to the current screen's available area so small screens (1280×768) never
  overflow.

## 3. Split the resource page into CPU / GPU / memory / disk / network

`UI/ResourcePage` became five sub-pages (`QTabWidget`):

- **CPU**: total usage card + per logical core bars (4-column grid) + measurement notes;
- **GPU**: `IDXGIAdapter3::QueryVideoMemoryInfo` reads budget and usage (every 3 s), showing vendor,
  dedicated memory, shared system memory and a usage bar; de-duplicated by LUID (one adapter with several
  outputs appears once); falls back to static memory when the driver does not support it;
- **memory**: physical / committed progress bars + system cache + paged / non-paged kernel pools +
  process / thread / handle counts + uptime;
- **disk**: combined read + write throughput card + read/write detail + `IOCTL_DISK_PERFORMANCE` notes;
- **network**: receive throughput card + send/receive detail + `GetIfTable` notes
  (per-connection detail stays on the network page).
- New `Core/GpuMetrics` (DXGI, links `dxgi.lib`).

## 4. Dark theme, hex editor, splash screen

- **Dark theme**: `Theme::setDarkMode()`. One QSS is kept and recoloured in a fixed order for dark mode
  (background `#0B1120`, cards `rgba(20,30,48,…)`, text `#E6EDF7`, …); custom-painted widgets follow
  through accessors such as `Theme::textPrimary()`. A "dark / light" button was added to the top bar and a
  theme combo box to settings; the choice is written to `ui/darkMode` and reused by the startup wizard.
- **Hex editor** (new page): opens any file up to 32 MB (only the first 32 MB is loaded), 16 bytes per row
  with offset / hex / ASCII columns; decimal and `0x` offset jumps, text or `48 65 6C 6C 6F` style search
  (continuing from the current hit). Since v0.3.1 the view is `UI/HexEditView` with in-place editing,
  yellow marking and "save and reload" with a re-read verification; a separate file is still produced by
  "save copy" (audited as `hex-save`), the original file is not overwritten directly.
- **Splash screen**: see item 2.

## 5. Crosshair picker kept bringing SudoNative forward, other windows unselectable

- The fix lives in `Core/WindowTarget.cpp`: the old code treated only the overlay window handle as
  "ignored", so as soon as `WindowFromPoint` hit the main window or the overlay (both are this process) it
  returned an invalid result, which looked like "only itself can be selected".
- Now: if the hit window belongs to this process
  (`GetWindowThreadProcessId == GetCurrentProcessId()`) or is in the ignore list, the code walks down the Z
  order with `GetWindow(GW_HWNDNEXT)`, skipping this process's windows and invisible ones, and takes the
  first real top-level window. When there is genuinely nothing to select it says
  "only SudoNative's own windows under the cursor".
- v0.3.1 additionally minimizes the main window while picking and restores it after a window is chosen, so
  the overlay no longer pushes the application to the front.

## 6. No per-item limits in full mode

Original request: "in full mode it should be possible to do anything in SudoNative (no limits, only warning
boxes)".

- **Unlocked**: in full mode terminate process, integrity downgrade, delete main image and Ring 0 terminate
  are all unlocked at once; the three settings switches became status-only (checked and read-only).
  v0.3.1 extends this rule: **only safe / protected mode is read-only**, new features are operable by
  default.
- **Remaining hard refusals** (fixed code-level decisions, not switches, so the system or the tool itself
  is not broken):
  - the tool's own process;
  - PID 0 and PID 4;
  - protected processes (PPL / `PsIsProtectedProcess`);
  - critical system processes on the image-name block list;
  - "delete main image" refuses files inside the Windows system directory and Program Files.
- Every dangerous action still shows a confirmation dialog and writes an audit record (operation, PID,
  path, result, error code — never token contents).
- The stability page (formerly "experimental": dangling pointer / stack overflow / memory leak / deadlock)
  keeps its skeleton on purpose and performs no real injection or testing.

## Not completed in that round (next stage)

- **Real packet capture**: planned with native `SOCK_RAW + SIO_RCVALL` (administrator, local IPv4 only),
  parsing IP / TCP / UDP / ICMP headers, list plus hex detail, without an Npcap dependency.
  Shipped later as `SnCapture.sys` (WFP).
- **Driver management**: limited to registering, starting, stopping and replacing the project's own drivers
  — no patching of system driver memory, no PatchGuard / DSE bypass.

## Verification record

- Release build passed (MSVC 2022 x64 + Qt 6.8.3).
- `SnSmoke.exe`: all 42 checks passed.
- Startup wizard (light / dark), resource sub-pages CPU / GPU / memory / disk / network and the hex editor
  were verified with real screenshots.
- Audit logs keep going to `%LOCALAPPDATA%\SudoNative\audit\audit-YYYYMMDD.log`.
