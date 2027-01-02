# Acceptance checklist (V0.3.9)

> 中文: [ACCEPTANCE.zh.md](ACCEPTANCE.zh.md)

Stage suffix (`-Build` / `-Alpha` / `-Beta` / `-Assessment` / `-RC` / `-Preview` / `-Release`) is a configure-time choice; wherever a full identifier appears below, read it as `V0.3.9 Build<n>-<yymmdd>-<stage>`.

Derived from the V2 baseline [REQUIREMENTS_V2.md](REQUIREMENTS_V2.md) and the later correction
rounds. Every item can be checked by hand on the build output.

## 1. Privilege flow

| ID | Check | How to verify |
| --- | --- | --- |
| P1 | Starts with normal privileges, no UAC prompt | Double-click the exe: manifest is `asInvoker`, no UAC dialog |
| P2 | Top bar shows "normal privileges" | Top-right label, status bar and home "privilege state" |
| P3 | "Restart as administrator" asks inside the app first | Dialog explaining UAC and SeDebugPrivilege |
| P4 | Restart uses `ShellExecuteEx(runas)` | System UAC → new instance; the old instance exits |
| P5 | Elevated instance is clearly distinguishable | Top-bar chips show administrator / integrity level / SeDebug / run mode |
| P6 | Enabling SeDebugPrivilege is confirmed and audited | Confirmation dialog → on success an `enable-sedebug` audit record appears |
| P7 | Failures are never silent | Dialog with `GetLastError` / `FormatMessage` |
| P8 | No automatic escalation to SYSTEM / TrustedInstaller | No such code path exists |

## 2. Process page

| ID | Check | How to verify |
| --- | --- | --- |
| T1 | Table shows PID, PPID, name, path, command line, architecture, integrity, user, start time, threads, handles, working set, private bytes, CPU | All columns visible, horizontally scrollable |
| T2 | Machine CPU via `GetSystemTimes`, per-process CPU via `GetProcessTimes` deltas | First sample shows "—", numbers from the second second on |
| T3 | Memory via `GetProcessMemoryInfo`; inaccessible processes show "access denied" | System processes show "access denied" without elevation, never 0 |
| T4 | 1 s refresh on a worker thread | Default 1 s; switching tables or paging does not stutter |
| T5 | Line charts use a 120-sample ring buffer, painted with QPainter | After two minutes the chart start shifts left |
| T6 | Pausing keeps history | Charts stop growing while paused and continue afterwards |
| T7 | Search and sort | Filter by PID, name or path fragment; click headers to sort |
| T8 | Selected PID and scroll position survive refreshes | Selection stays, scrollbar does not jump to top |
| T9 | Terminating requires confirmation and writes audit | A `terminate` record appears in the audit log |
| T10 | Process tree terminates children first | Audit order shows children before the parent |
| T11 | Refuses PID 0 / 4 / System / Registry / own process / critical / protected | Those rows report "refused" and log `terminate-refused` |
| T12 | Failures show `GetLastError` / `FormatMessage` | Failure dialog lists code and system message |

## 3. Read-only pages and skeletons

| ID | Check | How to verify |
| --- | --- | --- |
| R1 | System debug page lists drivers read-only | Name / path / base address; no write buttons in protected mode |
| R2 | Network page shows TCP summary read-only | Protocol / local / remote / state / PID / process |
| R3 | HookDriver danger buttons disabled in protected mode | Buttons greyed with the reason in tooltips |
| R4 | Stability skeletons stay disabled | Stress buttons require full mode and a deployed driver |
| R5 | No hidden injection / hook / clock capability | Driving code paths are visible in the UI and audited |

## 4. Appearance

| ID | Check | How to verify |
| --- | --- | --- |
| V1 | Light theme, default 75% control opacity | First-run opacity is 75%; the top bar can switch 75 / 85 / 100 |
| V2 | Accent is #2563EB → #06B6D4 | Active navigation items use the blue-cyan gradient |
| V3 | Dense data areas use 88–92% white surfaces | Tables and charts use `rgba(255,255,255,92%)` |
| V4 | No emoji | UI strings contain no emoji |
| V5 | Fonts fall back Segoe UI Variable / Microsoft YaHei | Global font family chain |
| V6 | 10 px card radii, 26–28 px rows | QSS radius 10 px, table row height 27 px |
| V7 | First run shows the usage warning | Dialog appears and must be accepted before the main window |

## 5. Engineering

| ID | Check | How to verify |
| --- | --- | --- |
| E1 | Directories `Core` / `UI` / `Driver` / `Docs` / `Tests` / `res` / `Tools` / `Plugins`; root files `README.md`, `README.zh.md`, `CMakeLists.txt`, `CMakePresets.json`, `build.bat`, `任务.txt`, `.gitignore` | See repository root |
| E2 | Single-instance lock | A second launch activates the existing window and exits |
| E3 | Build outputs not in Git | `.gitignore` ignores `build/`, `*.exe`, `*.dll`, … |
| E4 | x64 build | CMake asserts `CMAKE_SIZEOF_VOID_P == 8`; dumpbin / Task Manager shows 64-bit |
| E5 | Log redaction | Audit contains time / operation / PID / path / result / error code only |
| E6 | Plugin skeleton keeps risky capabilities disabled | Risk level defaults to refused in `Plugins/PluginApi.h` |

## 6. Smoke tests

```bat
build\Release\SnSmoke.exe
build\bin\Release\SnUiSmoke.exe -o build\ui_real
```

Expected: `SnSmoke` all green; `SnUiSmoke` reports "all pages passed" and writes `page_0..page_8.png`.
Each page also prints `charts=<n> overlap=<yes|no>`: trend cards must never overlap, because a container
shorter than `rows × TrendChart::MinimumCardHeight` makes the layout push the second row up into the first one.

## 7. V2 acceptance (0.2.0-alpha)

### 7.1 Stage 0: appearance and observation

| ID | Check | How to verify |
| --- | --- | --- |
| V2-1 | Opacity applies to controls, not the window | At 75% the window behind does not shine through; buttons, inputs and top bar fade, tables and charts stay 88–92% white |
| V2-2 | Resource page detail | Four overview cards + per logical core bars (4-column grid) + physical/committed bars + cache / paged / non-paged + process / thread / handle + uptime |
| V2-3 | Right-click process details | Both the context menu and double-click open the dialog; 18 fields, "copy all" works |
| V2-4 | Resolution adjustment | Settings → display: UI scale 100/110/125, four window presets, custom width and height; applies immediately, display mode untouched |
| V2-5 | Startup mode | Starts safe; "enter full mode" requires confirmation; restart returns to safe mode |
| V2-6 | Settings | Five groups (appearance / sampling / startup mode / kernel component / audit) all functional and applied immediately |

### 7.2 Stage 1: crosshair picker

| ID | Check | How to verify |
| --- | --- | --- |
| V2-7 | Transparent crosshair overlay | Overlay dims the screen, draws crosshair, info card and top hint |
| V2-8 | Correct picking chain | Title / class / PID / process name / path / integrity match Task Manager |
| V2-9 | UWP proxy resolution | Targeting a UWP window is labelled "resolved from ApplicationFrameHost" with the real host PID |
| V2-10 | Esc / right click cancels | Overlay disappears, status bar says "crosshair cancelled" |
| V2-11 | Selection only | Left click selects the PID and shows a read-only box; no dangerous audit records |

### 7.3 Stage 2: integrity downgrade

| ID | Check | How to verify |
| --- | --- | --- |
| V2-12 | Downgrade only | Target list contains only lower levels; high-integrity processes cannot pick high/system/protected |
| V2-13 | Real downgrade succeeds | Downgrading a high-integrity Notepad to low logs `integrity-downgrade from=high to=low` |
| V2-14 | Refusal scope | Own process, PID 0/4, critical and PPL processes report "refused" and log `integrity-refused` |
| V2-15 | SeDebugPrivilege prerequisite | Prompts to enable it first instead of failing silently |
| V2-16 | Errors visible | Failure dialog contains both `GetLastError` and `NTSTATUS` text |

### 7.4 Stage 3: delete main image

| ID | Check | How to verify |
| --- | --- | --- |
| V2-17 | Windows protected directory refused | `C:\Windows\System32\notepad.exe` → "target is inside the Windows directory, deletion refused", audit `image-delete-refused` |
| V2-18 | Prefixed paths refused | `\\?\C:\...` and `\\.\C:\...` are rejected (covered by the smoke test) |
| V2-19 | Three fallbacks | Deletable files use `FileDispositionInformationEx`; locked ones fall back to delete-on-reboot and say so |
| V2-20 | Confirmation shows risks | Dialog shows path, PID, execution order and risk notes |

### 7.5 Stage 4: Ring 0 termination (optional)

| ID | Check | How to verify |
| --- | --- | --- |
| V2-21 | Driver not loaded by default | Without deployment the card reads "unavailable (not deployed)" and the Ring 0 item is greyed with "SudoNativeCore.sys not found" |
| V2-22 | Three-step enabling | Full mode + allow kernel component + deploy confirmation; whichever is missing is named in the hint |
| V2-23 | IOCTL whitelist | Only 0x800 (terminate) and 0x801 (capabilities); anything else returns `STATUS_INVALID_DEVICE_REQUEST` |
| V2-24 | In-driver validation | `PsLookupProcessByProcessId` → refuse PID 0/4, PPL, critical image names → `ZwTerminateProcess`, returning `NTSTATUS` |
| V2-25 | Limit hints | The card shows test signing / Secure Boot / HVCI state |
| V2-26 | No out-of-scope capability | Driver source has no arbitrary memory access, no hiding, no PatchGuard/DSE bypass |

### 7.6 Safety and appearance

| ID | Check | How to verify |
| --- | --- | --- |
| V2-27 | All four action entry points | Toolbar danger menu and context menu both contain crosshair / integrity / image delete / Ring 0 terminate / details |
| V2-28 | Red outline and default disabled | Safe mode greys everything dangerous; unselected items stay grey in full mode |
| V2-29 | Audit action names | `integrity-downgrade`, `integrity-refused`, `image-delete`, `image-delete-refused`, `kernel-terminate`, `kernel-terminate-refused`, `mode-change`, `kernel-enable`, `kernel-disable` |
| V2-30 | Appearance unchanged | Light blue-cyan theme, no emoji, default control opacity 75% |

## 8. Measured records

| Item | Result |
| --- | --- |
| `build.bat` one-command build | Passed; output `build\bin\Release\SudoNative.exe` |
| `ctest -C Release` (`sn_smoke`, including a real terminate of a controlled child process plus audit read-back) | 27/27 OK |
| Rendering of home / process / system debug / experimental / network / HookDriver pages | Verified with real screenshots, real data |
| Single instance | Second launch exits immediately (exit 0), first instance stays |
| Column widths and long paths | Explicit widths plus a stretching main column, no ellipsis cramping |

### V2 record (2026-12-31, Windows 10 Pro 19044.1682 / i5-4460 / 1280×768)

| Item | Result |
| --- | --- |
| Release build (VS 2022 + Qt 6.8.3 msvc2022_64) | Passed; no WDK on that machine, configure printed "skipping kernel driver build" as designed |
| `SnSmoke.exe` | 42/42 passed (NTSTATUS text, integrity SIDs, protected directories, crosshair resolution, kernel paths, resource sampling, settings paths) |
| Home / resource / process / HookDriver screenshots | Verified on the real machine; the resource page showed four core bars and the memory breakdown |
| Settings dialog | Screenshotted; five groups and scroll content fine, combo boxes and resolution list usable |
| Display and resolution dialog | Screenshotted; shows 1280×768 / DPI 96 / scale 100% |
| Crosshair picker | Screenshotted; overlay, crosshair, info card and hint all present; real left-click confirm; Esc cancels with a status message |
| Entering full mode | Screenshotted; confirmation lists four constraints; the mode chip changes and the banner offers safe mode |
| Danger menu gating | All grey in safe mode; unselected items stay grey in full mode |
| Integrity downgrade (real) | High-integrity Notepad downgraded to low; audit `integrity-downgrade from=high to=low` |
| Image delete (refused path) | `notepad.exe` → "target is inside the Windows directory, deletion refused", audit `image-delete-refused` |
| Ring 0 terminate (no driver) | Reports "kernel component not ready or policy not enabled" and "SudoNativeCore.sys not found"; nothing executed |
| Process details | Screenshotted, 18 fields plus "copy all" |
| Fix | Protected-process detection used `ProtectionLevel != 0`, which misjudged unprotected processes returning `0xFFFFFFFE` on Win10 19044; now only the low 3 bits of `PS_PROTECTION` are used, with sentinel exclusion |
| Fix | The crosshair used to confirm on any left-button-up event, auto-confirming without a click; it now requires press-then-release with a 350 ms grace period |
| Driver state | Source complete; no WDK on that machine, so it was not compiled or loaded, and the flows were verified through the "unavailable" branch |

### V2.1 (0.2.1-alpha) record

| ID | Item | Result | Notes |
| --- | --- | --- | --- |
| V21-1 | Splash screen | Passed | 520×300 blue-cyan gradient with name / version / step, about 0.7 s |
| V21-2 | Startup wizard: resolution | Passed | UI scale 100/110/125, five window presets, monitor and DPI shown; size clamped to the available area (1280×768 verified) |
| V21-3 | Startup wizard: mode | Passed | Protected selected by default; full mode unavailable when not elevated; full mode never persisted |
| V21-4 | Dark theme | Passed | Top-bar toggle and settings; wizard, main window, resource cards and hex view all invert correctly |
| V21-5 | Resource CPU split | Passed | Total card + four logical core bars + measurement notes |
| V21-6 | Resource GPU split | Passed | DXGI reported Intel HD 4600 and Microsoft Basic Render Driver, budgets 2.0 / 3.6 GB, de-duplicated by LUID |
| V21-7 | Resource memory / disk / network | Passed | Independent cards and notes per sub-page, same sampling cadence as the main table |
| V21-8 | Hex editor | Passed | Opened SudoNative.exe (688 128 bytes) at 16 bytes per row; jumps, search, in-memory edit and save-copy all worked |
| V21-9 | Full mode unlocks everything | Passed | The four danger capabilities become available; the three switches turn into read-only status |
| V21-10 | Full mode auto-loads the driver | Passed (limited) | Auto-registers when the `.sys` exists; without the WDK it stopped at "SudoNativeCore.sys not found" and logged it |
| V21-11 | Crosshair hitting itself | Passed (logic fix) | Walks down the Z order to the real top-level window; reports when only SudoNative's own windows are under the cursor |
| V21-12 | Smoke test | Passed | SnSmoke 42/42 |

Boundaries (explicitly not done): token-hijack escalation to SYSTEM / TrustedInstaller; removing the hard
refusals for own process / PID 0/4 / protected processes / critical processes / Windows protected
directories; real injection or testing on the stability page.

### V2.2 (0.2.1-alpha) record

| ID | Item | Result | Notes |
| --- | --- | --- | --- |
| V22-1 | Dark inputs / lists / scroll areas / radio / disabled states | Passed | Screenshotted, dark surfaces with light text |
| V22-2 | Status chip contrast in dark mode | Passed | Separate palettes for ChipOk / ChipWarn / ChipDanger / ChipMuted |
| V22-3 | Home page detail | Passed | Screen / DPI, system directory, install date, committed memory, virtual space, page size, frequency |
| V22-4 | Resource line charts | Passed | CPU / memory / disk read-write / network send-receive / video memory, 120 points |
| V22-5 | GPU adapter de-duplication | Passed | Three entries reduced to two on the real machine |
| V22-6 | Window fits the screen | Passed | Client 1278×695, visible 1280×729 at 1280×768 |
| V22-7 | Administrator banner removed | Passed | Top bar keeps only privilege chip, mode chip and menu |
| V22-8 | Process table density | Passed | 25 columns incl. session / protection / GDI / USER / peak working set / virtual size / page faults / priority / file description / company |
| V22-9 | Process detail rows | Passed | 23 fields |
| V22-10 | Memory enumerate / read / modify | Passed | 961 regions, 16 KB hex view, confirmation plus audit on write; disabled in protected mode |
| V22-11 | Smoke test | Passed | SnSmoke 42/42 |
| V22-12 | Capture / driver management | Not implemented then | Delivered later as SnCapture / SnFlow / SnStable drivers plus the driver cards |

## 9. V3.1 acceptance (0.3.1-Assessment)

Verification environment: Windows 10 Pro 19044.1682, i5-4460, 1280×768, Qt 6.8.3 msvc2022_64,
MSVC 2022, WDK 10.0.22621 installed on a non-system drive.

| ID | Check | Result | Notes |
| --- | --- | --- | --- |
| V31-1 | Overview band uses line charts | Passed | CPU / memory / storage occupancy are 60-sample polylines with gradient fill instead of progress bars; `page_0.png` verified |
| V31-2 | Stability page text no longer clipped | Passed | Parameter row moved to a two-row grid, driver card descriptions get a font-metric minimum height, whole page scrolls; `page_8.png` verified |
| V31-3 | File privilege is non-recursive by default | Passed | "Recurse into children" checkbox unchecked by default, capped at 5000 objects, reparse points not followed, work runs on a worker thread so the UI cannot freeze |
| V31-4 | Window thumbnails are on demand | Passed | Strip collapsed by default (list keeps full height), opened with the "Thumbnails" button, closable with "×"; `page_7.png` (closed) and `page_7_thumbs.png` (open) verified |
| V31-5 | No crash when selecting a window | Passed | The old code fed an `HBITMAP` to `QImage` as a pixel pointer and crashed on every selection; now a `CreateDIBSection` surface is used, with `PrintWindow` and screen-region fallback |
| V31-6 | Process page is a collapsible tree | Passed | Category rows span the full row; PID column width computed from font metrics (95 px measured) |
| V31-7 | Startup order | Passed | startup menu → splash → main window |
| V31-8 | Release build | Passed | 0 errors for `SudoNative`, `SnSmoke`, `SnUiSmoke` |
| V31-9 | Core smoke test | Passed | All `SnSmoke` checks green |
| V31-10 | UI smoke test | Passed | All nine pages rendered; thumbnail toggle open/close assertions pass; "all pages passed" |

Known limits at this version:

- Kernel drivers are unsigned: on 64-bit Windows they only load in test-signing mode
  (`bcdedit / set testsigning on`), otherwise `StartService` fails with error 577.
- The GPU page reports **this process's** video memory usage, not whole-machine usage.
- Windows that refuse `PrintWindow` and are not drawable on screen show a "cannot capture" placeholder
  instead of a black rectangle.

## 10. Differentiation features: stage A-C (2027-01-01)

Scope: snapshot / data model (A), Shadow Diff (B), Inspector + SnTrace (C). Everything stays read-only
unless an existing dangerous action is explicitly confirmed; nothing here hides processes, bypasses
PatchGuard or DSE, or escalates to SYSTEM.

| ID | Check | Result | Notes |
| --- | --- | --- | --- |
| DA-1 | "Terminate succeeded but the window is still there" | Passed | `terminateProcessChecked` matches PID + create time + image name, then waits 5 s for real exit; PID reuse is reported as "PID 已易主" and the wrong process is not touched |
| DA-2 | Terminating the tree no longer kills SudoNative itself | Passed | Self PID is blocked in both the UI loop and the core, even when the sample lookup returns null |
| DA-3 | Snapshot save / load | Passed | Versioned JSONL (`kSnapshotVersion = 1`, `meta` first line), redaction masks paths / user / titles |
| DA-4 | Current vs baseline diff | Passed | Added / removed / changed rows with evidence path; access-denied entries keep `handleCountKnown = false` |
| DA-5 | Snapshot compared with itself yields zero differences | Passed | Multi-instance images (`svchost.exe`) compare attribute distribution instead of collapsing in a hash |
| DA-6 | Kernel view honesty without the driver | Passed | Kernel process pane hidden, reason printed, diff returns an empty list; user-mode data never echoed as kernel data |
| DA-7 | `IOCTL_SN_ENUM_PROCESS` (0x802) | Compiled | ABI 3, capability bit 8, paged `SN_PROCESS_ENTRY` list with layout sanity check; **runtime not verified** because test signing is off on this machine |
| DA-8 | Inspector on self / desktop window | Passed | PID, path, integrity, protection, signature filled; self is marked not operable; invalid window handle and PID 0 fail honestly |
| DA-9 | Inspector read-only guarantee | Passed | Card only offers jump actions; protected / high-integrity / security-product targets carry `operableReason` |
| DA-10 | SnTrace record / save / replay | Passed | Session start/stop recorded, events carry a source column ("采样"), save + `loadSnTrace` round-trip keeps version and event count |
| DA-11 | SnTrace UI stays responsive | Passed | Sampling thread + 4000-event ring, UI polls at 500 ms and renders at most 800 visible rows; live capture screenshot `page_trace_live.png` |
| DA-12 | Top navigation with 12 pages | Passed | Last item ends well inside the 1386 px window; `window_nav.png` verified |
| DA-13 | Both smoke tests | Passed | `SnSmoke` all green (24 sections), `SnUiSmoke` "all pages passed" including pages 10/11 |

Known limits at this stage:

- SnTrace is sampling based, not ETW: exception / debug events are not collected and the source column
  says so.
- The kernel process enumeration only proves compilation and honest user-mode degradation; loading the
  unsigned driver needs test-signing mode, which is a user-machine action.

## 11. Differentiation features: stage D (2027-01-01)

Stage D covers D1 fault-injection loop, D2 system check / one-click diagnosis and D3 read-only rules.
All three pages are reachable from the main navigation (故障闭环 hangs under 稳定性, 系统体检 and
只读规则 under 体检) and run their collection work on worker threads.

| ID | Check | Result | Notes |
| --- | --- | --- | --- |
| DD-1 | Fault child exists and is separable | Passed | `SnFaultChild.exe` is a plain Win32 target (`--target SnFaultChild`); when missing, the page disables the run buttons and names the target |
| DD-2 | Null pointer and divide-by-zero really crash the child | Passed | Child reports `0xC0000005` / `0xC0000094` itself through a vectored handler; host records exit code, exception code, module + offset |
| DD-3 | Memory leak is measured, not guessed | Passed | 128 MB child exits normally; host records peak working set > 64 MB from `GetProcessMemoryInfo` |
| DD-4 | Deadlock is terminated by the host | Passed | 1500 ms timeout in the smoke run, 4000 ms in the UI; result marked `超时（已终止）` |
| DD-5 | Minidump and evidence chain | Passed | Child writes `fault-child.dmp` via `MiniDumpWriteDump`; report keeps the dump path and evidence list |
| DD-6 | Report wording is honest | Passed | HTML / JSON / TXT all state the fault was injected on purpose and does not mean SudoNative crashed |
| DD-7 | System check is read-only and exportable | Passed | 10-22 findings on the test machine; HTML / JSON (`"report":"system-check"`) / TXT export; every run ends with "不自动清理、不结束进程、不修改任何配置" |
| DD-8 | Rules default set and evaluation | Passed | 6 default rules, `rule.orphan-process` and `rule.handle-growth` verified; baseline-dependent rules say `需要基线快照，本次跳过` |
| DD-9 | Rule hits stay readable in the system check | Passed | Hits are aggregated per rule (one row + first three subjects + total count) so the finding table is not flooded |
| DD-10 | Navigation covers 15 pages without squeezing | Passed | Top level reduced to 11 entries, the remaining pages live in a second-level row (稳定性 / 分析 / 体检); top bar needs 1187 px, fits the 1262 px usable width of a 1280 screen and no label is clipped; `window_nav.png` regenerated |
| DD-11 | Both smoke tests | Passed | `SnSmoke` all green (27 sections), `SnUiSmoke` "all pages passed" including live fault run, system check and rule evaluation (pages 12 / 13 / 14 filled screenshots) |

Known limits at this stage:

- The fault lab only injects into its own child process inside an isolated run directory; it never
  attaches to a third-party process. Debugger-attach style injection is deliberately not implemented.
- System check caps expensive work (150 services, 24 processes / 60 signature checks for module scan,
  400 scheduled task entries) and prints every cap in the notes.
- Rules are alert-only by design; there is no auto-remediation path at all.

## 12. Process identity and terminate semantics (2027-01-02)

Selection, terminate and tree-kill were hardened so a PID is never trusted on its own. The selection key
is `{pid, createTime (100ns), imageName, instanceId}`; terminate results are classified into
`已终止 / 已退出（跳过）/ PID 已复用（取消）/ 拒绝访问 · 保护锁定 / 准入拒绝 / 真正失败`, and only
`真正失败` counts as a failure.

| ID | Check | Result | Notes |
| --- | --- | --- | --- |
| DI-1 | Instance key carries creation time | Passed | `ProcessSample::startTimeQuad` (100ns since 1601) filled from `GetProcessTimes`; `ProcessIdentity::instanceId()` = `pid-createTime100ns` |
| DI-2 | PID reuse clears selection and charts | Passed | `SnUiSmoke` injects PID 777 twice with different creation times: after the second snapshot `selectedPid()==0` and the status line carries `原进程已退出，PID 已被复用`; the monitor is never re-attached to the new process |
| DI-3 | Transient gap is not mistaken for exit | Passed | A single missing frame only shows `等待采样…`; the identity is dropped after two consecutive misses |
| DI-4 | Handle-level terminate + creation-time check | Passed | One `OpenProcess(PROCESS_TERMINATE|QUERY_LIMITED|SYNCHRONIZE)` → compare `GetProcessTimes` and image/path → `TerminateProcess` on the same handle → 5 s wait for real exit |
| DI-5 | Status classification | Passed | `SnSmoke` section 28: tampered creation time → `PID 已复用（取消）` and the target stays alive; wrong image name → same; killing the self process → `准入拒绝`; already-gone target → `已退出（跳过）` and `terminateStatusIsFailure()` is false |
| DI-6 | Tree kill re-samples the whole tree | Passed | `terminateTreeChecked()` re-enumerates the subtree with Toolhelp, re-checks every node by creation time, marks dead nodes `已退出（跳过）` and returns per-node results |
| DI-7 | Tree result dialog lists every node | Passed | The dialog text is the status summary; the detailed pane lists `name (PID) · status` plus the per-node message, so a mixed result is readable |
| DI-8 | Ring 0 terminate is identity-checked | Passed (build) / not re-verified in Ring 0 | ABI 4 request carries `CreateTimeQuad + ImageName[16]`; the driver compares them against `EPROCESS` (`ZwQueryInformationProcess(ProcessTimes)` + `PsGetProcessImageFileName`) and fails closed with `STATUS_NOT_SUPPORTED` when the creation time cannot be read. The machine still runs the ABI 3 driver, so the Ring 0 path was only compiled and the user-mode fallbacks were verified |
| DI-9 | Both smoke tests | Passed | `SnSmoke` all green (28 sections), `SnUiSmoke -light` / `-dark` "all pages passed", three consecutive runs green |

Known limits at this stage:

- The creation-time comparison allows a ±1 second tolerance so a request built from Unix seconds still
  matches; user-mode calls carry the full 100ns value and match exactly.
- If the target handle cannot be opened at all (`拒绝访问`), the UI cannot read its creation time and the
  Ring 0 path is refused outright instead of being sent as a bare PID.
- Deploying the ABI 4 driver needs a signed `SudoNativeCore.sys`; while the ABI 3 driver is loaded the
  Ring 0 terminate path answers `内核组件不支持创建时间校验（ABI 低于 4）` and does not terminate anything.

## 13. Why Ring 0 terminate still reported an error (2027-01-02)

Symptom: processes that Task Manager can end made SudoNative answer "access denied", and the Ring 0 menu
item only produced a bare `IOCTL_SN_TERMINATE_PROCESS 失败`, with no way to tell protection lock, PID reuse
and a real failure apart.

| Root cause | Location | Fix |
| --- | --- | --- |
| The normal path was user-mode only: no `SeDebugPrivilege`, no Ring 0 fallback | `Core/ProcessActions.cpp` | Enable `SeDebugPrivilege` on demand (the same prerequisite Task Manager uses) and auto-escalate to Ring 0 when user mode is denied and the kernel is available: `terminateWithFallback()` |
| The driver returned the NTSTATUS as the IRP status, so `DeviceIoControl` just failed | `Driver/SudoNativeCore/SudoNativeCore.c` | The IRP always completes with `STATUS_SUCCESS`; the result travels in `Status/VerifyFlags/PidReused`, so user mode can classify it |
| Target exit code was set to `STATUS_ACCESS_DENIED` | same | Now `STATUS_SUCCESS` (exit code 0), so WER no longer records the kill as a crash |
| Success was reported without confirming the exit | same | `KeWaitForSingleObject` confirms the signaled state for up to 1 s; otherwise `STATUS_TIMEOUT(0x102)` |
| Only `PsIsProtectedProcess` was checked, PPL-light was missed | same | Both checks, `SN_VERIFY_PROTECTED(0x8)` set on a hit, UI classifies it as "protection locked" |
| Capabilities omitted `SN_CAP_TERMINATE_VERIFY` although ABI is 4 | same + `Public.h` | Bit 0x10 added |
| Without elevation the creation time was unreadable, so Ring 0 refused outright ("driver loaded but useless") | `UI/ProcessPage.cpp` | Resolve create time and image name through the read-only kernel enumeration first; still refuse when unknown, never a bare PID |
| `dwm.exe` was hard-blocked as a critical image | `Core/ProcessActions.cpp` | Removed from the hard-coded list (Task Manager ends it; the desktop just rebuilds); real bluescreen images remain covered by `IsProcessCritical` and the rest of the list |

| ID | Check | Result | Notes |
| --- | --- | --- | --- |
| DI2-1 | Escalation only on "access denied" | Passed | Admission denial, PID reuse and already-exited never escalate; `SnSmoke` verifies the user-mode path with a self-spawned `cmd.exe` child and `channel=用户态`, so Ring 0 is not used unnecessarily |
| DI2-2 | Kernel identity lookup never fakes data | Passed | With no driver loaded `kernelProcessIdentity()` returns false; the smoke asserts "no fabricated creation time while unloaded" |
| DI2-3 | `dwm.exe` no longer hard-blocked | Passed | Protection-rule cases: `dwm.exe` yields an empty reason while `lsass.exe`, PID 4 and self are still refused |
| DI2-4 | Driver rebuilt and re-signed | Passed | `SudoNativeCore.sys` 16656 B, `signtool verify /pa` succeeds, `deploy\driver` regenerated from the new binary |
| DI2-5 | Both smoke tests | Passed | `SnSmoke` all green (0 failures); `SnUiSmoke -light` covers all 15 pages with working grouped navigation |

Known limits at this stage:

- The Ring 0 terminate path is only "compiles + signed + service can be created"; the driver was **never
  actually loaded on this machine** (red line: experimental kernel code goes to the VMware VM only). The
  `KeWaitForSingleObject` confirmation and the `STATUS_TIMEOUT` branch are implemented per documentation and
  were not re-verified on the host.
- PPL and PPL-light targets are still refused, with no bypass offered; that matches Task Manager and is not a
  capability gap.
- Tests only end child processes they spawned themselves; no system or third-party process was killed to
  verify this change.


## 14. Kernel MSR safety (ABI 5)

* On a CPU without HWP (Haswell and older), opening the gearbox panel must not crash the machine: the driver
  only touches 0x770/0x774 when `CPUID.06H:EAX[7] = 1`, and wraps each access in `__try/__except`.
* `IOCTL_SN_CPU_CLOCK_QUERY` on such a CPU returns `Flags` without `SN_CLOCK_FLAG_HWP_AVAILABLE`; the panel
  shows "no HWP on this CPU (not read)" and writing HWP is skipped (PERF_CTL may still be written).
* On a non-Intel CPU both PERF MSRs are reported unsupported and the write path is refused before any IOCTL.
* Regression test (test bed: [KERNEL-TEST-VM.md](KERNEL-TEST-VM.md)): load the driver in a guest, open 行星齿轮变速箱, confirm no bugcheck; then
  check Event Viewer has no new 0x3B entry.
## 15. Version identifier consistency

* `SudoNative.exe` -> Properties -> Details: `Product version` equals the string shown on the splash screen
  and in "About SudoNative" (currently `V0.3.9 Build22-270102-Assessment`), and `File version` is `0.3.9.0`.
* A freshly created audit log starts with `# SudoNative V0.3.9 Build22-270102-Assessment | opened <ISO time>`
  (covered by the `SnSmoke` check "audit log: version header on a new file").
* Reconfigure with `-DSN_STAGE=RC` -> all four places (PE, splash, About, audit header) become `...-RC` with no
  other edit; an invalid value such as `-DSN_STAGE=Gamma` stops at configure time.
* Reconfigure with `-DSN_PORTABLE=ON` -> the string ends with `_Portable`, and `Tools\Make-AppBundle.ps1 -Portable`
  produces a package without Qt / VC runtime DLLs.
* `Tools\Make-AppBundle.ps1` output name equals the PE `ProductVersion` (with spaces replaced by `-`).
## 16. Personalization (background / theme colour / custom chips / window mask)

* Open `小工具` -> second-level chip `个性化` (page 15). The page opens without touching the top-level
  bar count (still 11 buttons, no clipped label at 1280 width).
* Background: pick a picture -> it appears behind the pages, the cards/tables stay translucent, and
  `qApp` stylesheet contains the transparent-page rule. Change fit mode / blur / opacity / scrim and the
  picture follows immediately. Deleting the file and reopening the app must not leave a half-enabled
  backdrop: `personalization.ini` records `enabled=false` when the file is gone.
* Theme colour: pick a preset or a custom colour -> buttons, nav highlight, table selection, trend
  charts and sparklines all change; the second gradient stop is derived, not hand-set. A very bright
  choice is darkened into 28-55 % lightness so white button text stays readable; `品牌蓝青` restores
  the default.
* Custom chips: check entries and reorder them -> the top bar's quick-chip row follows at once, and
  every chip still does the same thing as its menu counterpart. The worst case (two chips) still fits
  1262 px (`SnUiSmoke` prints the measured width).
* Window mask: enable it at 25 % -> whole window dims, `QWidget::childAt(window centre)` is *not* the
  mask (mouse events pass through), and every button / table / scroll wheel keeps working.
* `恢复默认外观` clears all of the above; safety, mode and sampling settings are untouched.
* Automated cover: `SnSmoke` checks defaults, colour normalisation, clamping (blur 24 / opacity 10 /
  scrim 80 / mask 70), unknown-chip filtering and restore-after-test; `SnUiSmoke` checks the four parts
  exist, pass-through attributes, backdrop visibility + glass rule, blur actually changes the composed
  image, accent reaches Theme *and* the stylesheet, chip row rebuild, mask coverage + click-through, and
  that the run restores the user's own appearance.
## 17. Bilingual UI, splash steps, colour picker, chip check state, startup performance

* Stability -> `行星齿轮变速箱`: the warning card above the target-multiplier row shows **all four**
  lines of the `内核身份写入 CPU 频率寄存器` text; the card sits in a scroll area, so a narrow window
  never clips the prose into one line (`SnUiSmoke` measures the first label's required height with
  `QFontMetrics::boundingRect`, and saves `page_8_tab1.png`).
* Splash screen: it lists six steps and ticks them one by one — `读取配置` / `应用主题与语言` /
  `检测权限与内核组件` / `构建主窗口与页面` / `采集首帧进程快照` / `就绪`. Step 3 prints the real
  privilege and driver state, step 4 the build percentage, the last line the process count and the
  measured startup time. `SN_SPLASH_DUMP=<png>` reproduces the finished frame; the old
  `正在加载模块...` filler line is gone.
* Colour picker: `个性化 -> 自定义...` opens the built-in dialog (SV square, hue bar, `#RRGGBB` box,
  before / after swatches). Every label follows the UI language, so the Chinese build shows
  `确定 / 取消` instead of Qt's English `OK / Cancel` (`SnSmoke` / `SnUiSmoke` assert both spellings).
* Custom chips: an unchecked row shows a hollow box plus `隐藏`, a checked row a filled accent square
  with a white tick plus `已显示`; toggling one immediately adds / removes that chip on the right of the
  top bar, and no chip appears while its box is unchecked (`personalize_chips.png`).
* Language: `Menu -> Language -> English` switches the whole chrome without a restart (top bar, menu,
  status bar, page titles, process table headers, personalization page, picker, settings, wizard,
  splash, tool tabs); `中文` switches back. The choice survives a restart via `[ui] language`.
* Top-bar width: with two quick chips on, the bar measures 1106 px (Chinese) / 1259 px (English)
  against the 1262 px usable width of a 1280-wide screen, with 0 elided nav labels; `SnUiSmoke` fails
  if either exceeds the budget (`SnUiSmoke -en` renders the English screenshots).
* Startup performance: to "ready" went from 18.9 s to about **4.5 s** (whole process ~5.6 s including
  the splash). `SN_STARTUP_TRACE=1` prints per-stage timings; `applyAppearance` / `applyPersonalization`
  must stay in the tens of milliseconds because an unchanged stylesheet is not re-applied.
* Regression guard: `SnSmoke` still ends with `结果：全部通过（失败 0 项）`, and `SnUiSmoke -light`
  ends with `结果：全部页面通过` in both `-zh` and `-en`.