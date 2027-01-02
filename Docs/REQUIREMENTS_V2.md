# Requirements V2 (0.2.0-alpha)

> 中文: [REQUIREMENTS_V2.zh.md](REQUIREMENTS_V2.zh.md)

This is the V2 requirement baseline. Implementation must map to each row and must not extend beyond
this list. The V1 requirement book (`任务.txt`) stays on the maintainer machine and is git-ignored, so a clone cannot see it; the shipped V1 baseline is documented by the `Versions` table in the [README](../README.md) and by [ACCEPTANCE](ACCEPTANCE.md).
V2 releases danger capabilities **in stages**; enabling everything at once is not allowed.

## 0. Global

| ID | Requirement | Implementation constraint |
| --- | --- | --- |
| G1 | Transparency means **control opacity, not window opacity** | Only button / input / top-bar background alpha changes; the window itself stays fully composited, `setWindowOpacity` is not used. Keep the hint short: just tell the user the current state |
| G2 | Detailed system resource view | Overview cards (CPU / memory / disk / network) + per logical core bars + memory breakdown (physical, committed, cache, paged, non-paged) + process / thread / handle counts + uptime |
| G3 | Right-click "process details" | Reachable from both the process context menu and the danger menu: 18 read-only fields plus "copy all" |
| G4 | Resolution adjustment | Adjusts the application's UI scale and window size (presets 1280×800 / 1440×900 / 1600×1000 / maximized + custom width and height). **The Windows display mode is never touched**, avoiding black screens and broken remote sessions |
| G5 | Startup mode | Safe mode (read-only) and full mode (Ring 0 capability only when the kernel component is present). Full mode lasts for the current run; every start returns to safe mode |
| G6 | Settings | Appearance (control opacity, UI scale, display and resolution), sampling interval, startup mode and the three danger switches, kernel component status and deployment, audit log entry point |

## 1. Crosshair target picker (user mode)

| ID | Requirement | Implementation |
| --- | --- | --- |
| C1 | Transparent crosshair picking mode, Esc cancels | A single `Qt::Tool` overlay spanning all screens, crosshair and info card self-painted; Esc or right click cancels with "crosshair cancelled" |
| C2 | Picking chain | `GetCursorPos` → `WindowFromPoint` → `GetAncestor(GA_ROOTOWNER)` → `GetWindowThreadProcessId` |
| C3 | DPI, multi-monitor, UWP proxy | Overlay uses the union rectangle of all screens; DPI per screen; `ApplicationFrameHost` hits are traced back to the real host process and labelled "UWP" |
| C4 | Information shown | Window title, class name, PID, process name, full path, integrity level (plus downgrade note) |
| C5 | Confirmation only selects a PID | Selects the PID in the process table and shows a read-only box; **no dangerous action** |

## 2. Integrity level downgrade (user mode)

| ID | Requirement | Implementation |
| --- | --- | --- |
| I1 | Token chain | `OpenProcessToken` → `GetTokenInformation(TokenIntegrityLevel)` → `SetTokenInformation(TokenIntegrityLabel)` |
| I2 | Downgrade only | The target level must be lower than the current one (high → medium+ / medium / low); any escalation is refused |
| I3 | Refusal scope | Own process, PID 0 / 4, critical system processes (including processes flagged critical), protected processes (PPL) |
| I4 | SeDebugPrivilege required | Explicit prompt when not enabled; never a silent failure |
| I5 | Errors visible | Dialog lists `GetLastError` and `NTSTATUS` text |
| I6 | Confirmation + audit | Pick the target level, then confirm; the audit records source level, target level and result |

## 3. Delete the main image

| ID | Requirement | Implementation |
| --- | --- | --- |
| D1 | User mode first | `NtSetInformationFile(FileDispositionInformationEx)`, fallback `FileDispositionInformation`, then `MoveFileExW(MOVEFILE_DELAY_UNTIL_REBOOT)` |
| D2 | Refusal scope | Own process, critical / protected processes, Windows protected directories (`%SystemRoot%`, `Program Files`, `Program Files (x86)`), `\\?\` and `\\.\` prefixed paths |
| D3 | Confirmation with risks | Dialog shows path, PID, execution order and the risk (a locked file is only scheduled for deletion at next boot) |
| D4 | Failures explain themselves | Dialog reports `GetLastError` / `NTSTATUS` |
| D5 | No kernel delete by default | The kernel component does not provide a delete interface |

## 4. Ring 0 process termination (separate stage)

| ID | Requirement | Implementation |
| --- | --- | --- |
| K1 | Optional driver | `SudoNativeCore.sys` is optional: not built, not deployed, not loaded by default |
| K2 | Whitelisted interface | Only `IOCTL_SN_TERMINATE_PROCESS` (0x800) and `IOCTL_SN_QUERY_INFO`; the request has a single PID field |
| K3 | In-driver validation | `PsLookupProcessByProcessId` → refuse PID 0 / 4 / protected processes / non-whitelisted image names → `ObOpenObjectByPointer(PROCESS_TERMINATE)` → `ZwTerminateProcess`, returning `NTSTATUS` |
| K4 | Explicit enabling | Full mode + "allow kernel components" + deploy confirmation; all three are required |
| K5 | Limit hints | The UI explains the effect of test signing, HVCI and Secure Boot on unsigned drivers |
| K6 | Prohibitions | No arbitrary kernel memory access, no process hiding, no PatchGuard / DSE bypass, no fighting security products |

## 5. UI and safety

| ID | Requirement | Implementation |
| --- | --- | --- |
| S1 | Four action entry points | Both the process context menu and the toolbar danger menu contain: crosshair, integrity downgrade, delete main image, Ring 0 terminate |
| S2 | Red outline for dangerous items | The `danger` property drives a red QSS outline; disabled by default or behind a confirmation |
| S3 | Audit log | Adds `integrity-downgrade`, `integrity-refused`, `image-delete`, `image-delete-refused`, `kernel-terminate`, `kernel-terminate-refused`, `mode-change`, `kernel-enable`, `kernel-disable` |
| S4 | No sensitive data | Audit records time, operation, PID, path, result and error code only |
| S5 | Keep the v0.1 look | Light theme, blue-cyan accent, no emoji, default control opacity 75% |

## Staged delivery

1. Stage 0: control opacity, resource view, process details, resolution, settings, startup mode
   (no dangerous capability).
2. Stage 1: crosshair picker (selects a PID only).
3. Stage 2: integrity level downgrade (full mode + allow downgrade).
4. Stage 3: delete main image (full mode + allow image deletion).
5. Stage 4: Ring 0 terminate (full mode + allow kernel component + driver deployed).

When a stage is not enabled, its menu item is greyed out and the tooltip states which step is missing.

> Historical note: this file documents the 0.2.0-alpha baseline. Later releases (0.2.1 / 0.3.1)
> replace the per-item switches with a single full-mode gate; the hard refusals and confirmations above
> remain in force. See `REQUIREMENTS_V21.md`, `REQUIREMENTS_V22.md` and `ACCEPTANCE.md`.
