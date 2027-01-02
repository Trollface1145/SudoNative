# SudoNative (Sn)

> English (default) · 中文: [README.zh.md](README.zh.md)

SudoNative is a native Windows ARK (anti-rootkit) toolbox written in C++17 / Win32 / Qt 6.
It observes the system (processes, threads, handles, memory, drivers, network, registry, windows)
and performs real actions only after **explicit confirmation**.

**Current version: `0.3.2-Assessment`** (Copyright © 2026-2027 Creative Gears)

> Intended for academic exchange, system diagnostics and authorized software debugging only.
> Anti-cheat bypass, unauthorized injection and cheat development are prohibited.
> See [Docs/WARNING.md](Docs/WARNING.md) and [Docs/LEGAL.md](Docs/LEGAL.md).

## Startup flow

`usage warning (first run)` → `startup menu` (UI scale / window size / theme / protected or full mode)
→ `splash (~0.7 s)` → `main window`

- The startup menu appears on every launch; the choice applies to the current run only.
  Full mode is never persisted, so a restart always returns to protected mode.
- Protected mode = read-only. Full mode = local remediation capabilities unlocked
  (every action still shows a confirmation dialog).

## Pages

Fifteen pages, eleven top-level entries: 主页 / 资源 / 进程 / 系统调试 / 编辑器 / 网络 /
内存Hook与驱动 / 小工具 / 稳定性 / 分析 / 体检. Three entries are groups — 稳定性 holds
"压力源 / 变速箱" and "故障闭环", 分析 holds 影子对比 / 应用检查器 / 时间线, 体检 holds
系统体检 / 只读规则 — their members appear in a second-level row under the navigation bar, which
only shows while a grouped page is open. Grouped this way the bar needs 1187 px, so it still fits a
1280-wide screen instead of clipping labels.

### Home

- A single "machine overview" band on top: CPU / memory / storage occupancy rendered as
  **line charts** (60 samples), side by side with disk I/O, network throughput and
  process / thread / handle counts; refreshed every second, plus a manual "Refresh now".
- Three columns of cards: system (OS, version, architecture, computer name, user, screen & DPI,
  system directory, install date), hardware (CPU model and cores, physical and committed memory,
  page size, frequency, uptime, boot time), network adapters (link speed and type),
  privilege & security (privilege state, integrity level, SeDebugPrivilege, run mode, glass backend).

### Resources

Five sub-pages: CPU (total plus per logical core, each with its own trend line),
GPU (DXGI video-memory budget / usage, de-duplicated by LUID),
memory (physical / committed / cache / paged pools), disk (read-write throughput and detail via
`IOCTL_DISK_PERFORMANCE`), network (throughput and measurement notes).
Every sub-page has its own scroll area so small screens never overflow.

### Processes

- **Collapsible category tree**: system / active / foreground / background / running / suspended.
  Group rows span the whole row; children appear when expanded. The PID column width is computed from
  font metrics (indentation and branch arrows included), so it is never elided.
- 25 columns: PID, PPID, parent name, name, path, command line, architecture, session, integrity,
  protection, user, start time, CPU, working set, private bytes, threads, handles, GDI / USER,
  priority, file description, company, **digital signature** and more.
- 1 / 2 / 5 s sampling, pause without losing history, search and sort, selected PID and scroll
  position preserved across refreshes.
- **Refresh now** on every list page (home, resources, processes, network, windows, registry) samples
  immediately instead of waiting for the next tick; the sampling interval box sizes itself to its text,
  so "1 s" is never clipped.
- Process details: CPU / disk (which volume) / memory / network / token / modules / PEB tabs.
- **Process identity, not just a PID**: the selection key is `{pid, createTime, imageName, instanceId}`
  (`instanceId` = `pid-createTime100ns`). When a refresh shows the same PID with a different creation
  time or image name, the selection and the three bottom charts are cleared with
  `原进程已退出，PID 已被复用` — the monitor never silently continues on `svchost.exe` or any other
  process that inherited the PID.
- **Terminate results are classified, not "ok / failed"**: `已终止` / `已退出（跳过）` /
  `PID 已复用（取消）` / `拒绝访问 / 保护锁定` / `准入拒绝` / `真正失败`; only `真正失败` counts as a
  failure, and a target that was already gone is reported as skipped.
- **Handle-level terminate with creation-time check**: one `OpenProcess` → verify image/mtime →
  `TerminateProcess` on the same handle → wait for the real exit (no "success" while the window is
  still there). Ring 0 terminate follows the same rule: the IOCTL carries creation time + image name
  and the driver compares them against the target `EPROCESS` (fail closed when it cannot verify).
- **Kill tree re-samples first**: before `结束进程树` the whole tree is re-enumerated, every node is
  re-checked by creation time, dead nodes become `已退出（跳过）`, and the result dialog lists every
  node with its own status instead of one generic failure.

### System debug

- **Persistent debug session**: `DebugActiveProcess` and `WaitForDebugEvent` run on the same worker
  thread, so attach / detach actually works; read thread registers and set Dr0–Dr3 hardware breakpoints.
- **Kernel modules and types**: `EnumDeviceDrivers` results grouped by driver / type.
- **WMI monitoring**: `ROOT\CIMV2` queries for OS, processor, memory modules and disk properties.
- **ETW sessions**: `QueryAllTracesW` lists active trace sessions.

### Editor

Tabs: `Hex` / `file viewer` / `file checksum` / `file signature` / `plain text editor`.

- The hex view (`UI/HexEditView`, a self-painted `QAbstractScrollArea`) supports **in-place editing**:
  select a byte and type two hex digits, `Tab` switches between hex and ASCII panes, `Esc` reverts the
  current byte. Modified bytes are highlighted in **bold yellow**; `Save and reload` writes them back and
  immediately re-reads the page for verification, reporting the exact number of bytes that did not stick.
  Also: `Save copy…`, `Jump to module`, `Find next`.
- File checksum: MD5 / SHA-1 / SHA-256. File signature: Authenticode signer and timestamp.

### Network

Connection table (protocol / local / remote / state / PID / process), **packet details**
(5-tuple plus owning process and image path), ARP cache (`GetIpNetTable2`, IPv4 + IPv6),
DNS client cache (`Get-DnsClientCache`, resolved to readable name / type / data / TTL; the query runs
on a worker thread because a cold PowerShell start takes 5–8 s), live-host ICMP (`IcmpSendEcho`: RTT / TTL).

- **Packet capture**: raw socket + `SIO_RCVALL` on a chosen adapter (administrator required, IPv4
  unicast only, loopback is not visible). Every packet is decoded to IPv4 / TCP / UDP / ICMP headers
  plus application hints (HTTP request/response line, TLS record type — *not* decrypted, DNS question
  name, plain-text detection). Selecting one shows the full field breakdown, and the raw bytes can be
  exported as `.bin`.
- **Rewrite and replay**: edit the transport payload in hex or UTF-8, IP and TCP/UDP checksums are
  recomputed, then export or send it with `IP_HDRINCL`. Complete mode + administrator are required to
  send; failures report the Win32 error instead of pretending success.
- **Block a flow**: a dynamic Windows Filtering Platform session installs a `protocol + remote port`
  block filter on `ALE_AUTH_CONNECT_V4` (outbound, machine-wide). **No signed driver is needed.** Rules
  disappear when SudoNative exits or when "Remove all blocks" is pressed.
- Kernel side (optional): `SnCapture.sys` (WFP capture) and `SnFlow.sys` (flow rules).

### Kernel / drivers (HookDriver)

- `SudoNativeCore.sys`: whitelisted kernel interface (terminate with identity verification, MSR
  read/write, frequency snapshot, kernel file delete, kernel process enumeration).
- Kernel ABI is now **4**: `IOCTL_SN_TERMINATE_PROCESS` takes
  `SN_TERMINATE_REQUEST{Pid, Reserved, CreateTimeQuad, ImageName[16]}` and answers with
  `VerifyFlags` (creation time checked / image name checked / PID reused) and `PidReused`. The driver
  refuses to terminate when it cannot read the target creation time (`STATUS_NOT_SUPPORTED`), so a
  stale client can never fall back to "kill whatever owns this PID now". Capability bit
  `SN_CAP_TERMINATE_VERIFY` (0x10) advertises it.
- `SnStable.sys`: kernel stress sources (non-paged pool churn, spin-lock contention).
- `SnCapture.sys` / `SnFlow.sys`: capture and flow rewriting.
- Each driver card reports "present / not registered / running" and offers real deploy / uninstall.
- Everything is subject to test signing, Secure Boot and HVCI; the UI shows those three machine states
  and reports `GetLastError` plus `NTSTATUS` on failure.

### Tools

- **Window management**: enumerate top-level windows (HWND / PID / process / title / class / state /
  rect), window class info, window properties, `SetWinEventHook` event listening,
  focus / minimize / restore / close.
  **Thumbnails are collapsed by default** so the list keeps its height; click "Thumbnails" to capture
  real screenshots asynchronously, and close the strip whenever you want.
- **Context menu management**: read `ContextMenuHandlers`, block / restore by CLSID.
- **Registry**: browse from the root, edit values, create / delete, search, export `.reg`.
- **File privileges**: take ownership of any file or folder, add a "current user = full control" ACE,
  remove deny ACEs. **Only the selected object is processed by default**; recursion must be enabled
  explicitly (capped at 5000 objects, reparse points are not followed) and runs on a worker thread so the
  UI never freezes. Also "launch a new program as" (UAC / current user / named account).

### Stability (formerly "experimental")

- **Stress sources and drivers**: `SnStable.sys` kernel pool stress (duration / chunks / chunk size) and
  spin-lock contention stress; parameters sit on a two-row grid so labels and buttons are never clipped.
  Below: deploy / uninstall cards for the three drivers plus an operation log.
- **Planetary gearbox**: read/write `IA32_PERF_CTL` / `IA32_HWP_REQUEST` through the whitelisted MSR
  channel of `SudoNativeCore.sys` to raise or lower the system clock as kernel identity; a warning
  confirmation precedes every write, and defaults can be restored at any time.

### Shadow Diff (snapshot + kernel view)

- **Baseline / current snapshot**: a read-only capture of processes (PID, PPID, path, command line,
  user, integrity, protection, thread/handle counts, module count, signature), kernel modules,
  services, startup items, TCP endpoints and top-level windows. Saved as versioned JSONL
  (`meta` first line) under `%LOCALAPPDATA%\SudoNative\snapshots`; a redaction switch masks paths,
  user names and window titles before they ever hit disk.
- **Honesty rule**: anything that cannot be opened is marked `拒绝访问` (access denied) with
  `handleCountKnown = false` — no fake zeros, no invented data.
- **Shadow diff**: compare current vs baseline for processes (paired by name + path, so PID churn is not
  a "change"; multi-instance names such as `svchost.exe` compare their attribute distribution), services,
  startup items, listening ports and drivers. Every row shows baseline value, current value and an
  evidence path. Differences are coloured by kind and are explicitly labelled "a difference is not
  malware"; double-click a row to jump to that PID in the process table.
- **Kernel view**: the kernel process table comes from a real `IOCTL_SN_ENUM_PROCESS`
  (`NtQuerySystemInformation(SystemProcessInformation)` inside the driver, read-only, paged); the module
  table from `EnumDeviceDrivers`. When the driver is not loaded the whole kernel pane is hidden and the
  page states why — it never echoes user-mode data as if it were kernel data. Processes that appear on
  only one side are listed as "view differences" (`only in kernel` / `only in user mode`), which the page
  labels as a lead, not as malware.

### App Inspector (read-only card)

- **Pick, then read**: the transparent crosshair resolves the window under the cursor (DPI and
  multi-monitor aware, UWP `ApplicationFrameHost` proxied to the real process) and fills a card with
  window title / class name, PID / PPID / parent name, image name / path / command line, signature
  state, integrity level and protection class, architecture, thread and handle counts, working set,
  module summary (first modules only), TCP connections of that PID and its direct children.
- **Nothing dangerous happens here**: the card only offers "select in process table", "open process
  detail" and "add to SnTrace". High-integrity, protected (PPL) and security-product processes are
  shown read-only with the reason in `operableReason`.
- Fields that cannot be read (for example `csrss.exe`) say `拒绝访问` instead of showing zeros, and the
  last 30 inspected targets stay in the history list (double-click to re-inspect).

### SnTrace timeline / replay

- **Sampling timeline, not ETW**: every `intervalMs` (100–5000 ms) the recorder takes one read-only
  snapshot of the target PID (optionally its child tree) and turns appear / disappear / change into
  events: `SessionStart/Stop`, `ProcessStart/Exit`, `ThreadChange`, `ModuleLoad/Unload`,
  `ConnectionAdd/Remove`. The source column says `采样` (sampling) — events are inferred, never claimed
  to be kernel ETW records; exception and debug events need a separate debugger and are not faked.
- **Bounded and non-blocking**: sampling runs on a `std::thread`, events live in a ring buffer
  (default 4000, capped 20000), the UI polls every 500 ms and renders at most the last 800 visible
  rows, so a busy process cannot freeze the window.
- **Save / replay**: `.sntrace` files are JSONL with a versioned `meta` first line (`kSnTraceVersion`),
  followed by `event` and `sample` rows. Replay never touches the target: zoom (1–30×) and position
  sliders pick a window, the event table and the CPU / working-set / handle charts follow that window,
  and the kind filter applies to both live and replayed data.

### Not my fault fault lab

- **Nine deliberate faults**: null-pointer / illegal instruction, heap overflow, stack overflow,
  memory leak (128 MB cap), handle leak (4000 events), thread leak (200 sleeping threads),
  deadlock wait and divide by zero. Each one runs inside its own `SnFaultChild.exe` child process and
  its own isolated `run-<timestamp>-<kind>` directory under `SnFaultChild`'s work root
  (`%LOCALAPPDATA%\SudoNative\SudoNative\fault-lab` by default). The host never injects into any other
  process and never touches the target's memory.
- **Host only observes**: child exit code, exception code, exception module + offset (computed from a
  Toolhelp module snapshot), peak working set, peak handle and thread counts, CPU time and a minidump
  written by the child itself. A deadlock or a hung child is terminated by the host timeout
  (8 s, 4 s for deadlock) and reported as `超时（已终止）` instead of being silently dropped.
- **Report**: HTML / JSON / TXT export with fault kind, expected outcome, exit and exception codes,
  module offset, resource peaks and the evidence chain. Every report states in plain text that the
  crash was injected on purpose and does not mean SudoNative itself crashed.
- If `SnFaultChild.exe` is missing, the page disables the run buttons and says which build target is
  needed — it never fakes a result.

### System check / one-click diagnosis

- **Read-only sweep**: startup items, services (binary path, auto-start + signature state, first 150
  services), driver signatures, scheduled tasks (XML `<Command>` targets, read-only walk of
  `%SystemRoot%\System32\Tasks`), proxy and Hosts entries, listening ports, unsigned / non-system
  modules loaded in user sessions (module scan bounded to the first 24 openable processes and 60
  signature checks), abnormal permissions (high-integrity or SYSTEM process running from a
  user-writable directory), thread / handle outliers, orphan processes and handle growth against the
  newest baseline snapshot.
- Every finding carries severity, a category, evidence and an advice line; the report can be exported
  as HTML / JSON / TXT with an optional path-and-user redaction switch. The run ends with an explicit
  note: read-only check, nothing is cleaned, no process is killed, no configuration is modified, and
  every count that was capped says so.

### Read-only rules

- **Six default rules**: unsigned module with outbound connections, sustained handle growth, orphan
  process, new listening port, new startup item and new service. Each rule can be enabled, disabled
  and (for the threshold rules) given a threshold; the rule set lives in
  `%LOCALAPPDATA%\SudoNative\SudoNative\rules.json` and falls back to the defaults when the file is
  missing or malformed.
- **Alert only**: evaluation captures a read-only snapshot, compares it with the newest baseline when
  one exists, and records hits with rule, subject and evidence. Rules that need a baseline say
  `需要基线快照，本次跳过` instead of inventing a result. Nothing is terminated, removed or disabled;
  the system check merges the hits as one aggregated row per rule so the finding table stays readable.

## Privilege and safety

1. The manifest is `asInvoker`; no forced UAC at startup. Basic information is visible without elevation.
2. Protected mode (read-only) disables every remediation button; full mode unlocks them, each still
   behind a confirmation dialog.
3. **Only safe / protected mode is read-only**; new features are operable by default.
4. Every action is written to the audit log (time, operation, PID, path, result, error code) —
   never passwords or tokens.
5. Hard refusals: the tool's own process, PID 0 / 4, critical system processes, protected processes (PPL)
   and Windows protected directories.

## Out of scope

Arbitrary kernel memory read/write, process or driver hiding, PatchGuard / DSE bypass,
fighting security products, token-hijack escalation to SYSTEM / TrustedInstaller, remote shells,
and changing the Windows display mode.

## Build

```bat
:: configure (Qt 6.8.3 msvc2022_64 required)
"E:\CMake\bin\cmake.exe" -S . -B build -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64
:: build
"E:\CMake\bin\cmake.exe" --build build --config Release --target SudoNative SnSmoke SnUiSmoke SnFaultChild
```

- Output: `build\bin\Release\SudoNative.exe` (drivers land in `build\bin\Release\kernel\`).
- Requirements: Windows 10 1809+ / 11 x64, MSVC 2022, CMake 3.21+, Qt 6.8.3 `msvc2022_64`.
  Drivers additionally need the WDK; without it the driver targets are skipped and the app still builds.
- Smoke tests: `SnSmoke.exe` (core logic) and `SnUiSmoke.exe -o build\ui_real -light`
  (renders all 15 pages, runs one fault / one system check / one rule evaluation and saves screenshots).
- Details in [BUILD.md](Docs/BUILD.md); acceptance list in [ACCEPTANCE.md](Docs/ACCEPTANCE.md).
- Kernel driver signing & deployment (test signing, three commands: sign → package → install):
  [DRIVER-SIGNING.md](Docs/DRIVER-SIGNING.md).

## Layout

```
Core/        native capabilities: process / memory / network / registry / driver / debug / monitoring
UI/          Qt pages, custom widgets (ChartWidget / Sparkline / HexEditView), theme, dialogs
Driver/      optional kernel components: SudoNativeCore, SnStable, SnFlow, SnCapture
Docs/        requirements, warning, legal, third-party notices, build, kernel, acceptance
             (English is the default: `X.md`; Chinese counterparts: `X.zh.md`)
Tests/       SnSmoke (core) and SnUiSmoke (UI)
res/         manifest, icon (icon.ico), version resources
```

## Technical notes

- C++17 + Win32 + Qt 6 Widgets (LGPLv3, dynamically linked — see [THIRD_PARTY_NOTICES.md](Docs/THIRD_PARTY_NOTICES.md)).
- Sampling happens on dedicated threads; data that cannot be read shows "access denied" and is never
  faked as zero.
- Tables are model/view virtualized; the process page is a `QTreeView` with a custom grouping model.
- Theme: light `#F5F7FA` / dark `#0B1120`, accent `#2563EB → #06B6D4`, danger `#DC2626`;
  10 px radii, 27 px rows, no emoji.
- Glass: DWM Mica with rounded corners on Windows 11; an opaque light theme on Windows 10.

## Versions

| Version | Theme |
| --- | --- |
| 0.1.0-alpha | Highest-privilege task manager with a Qt 6 shell |
| 0.2.0-alpha | Staged user-mode danger capabilities; Ring 0 terminate as an optional kernel component |
| 0.2.1-alpha | Startup wizard, dark theme, resource sub-pages, hex editor, memory editing |
| 0.3.1-Assessment | ARK work: collapsible process tree, window manager, registry, file privileges, real debug sessions, kernel modules / WMI / ETW, overview line charts |
| 0.3.2-Assessment | Driver ABI 5: MSR access gated by CPUID (no more 0x3B SYSTEM_SERVICE_EXCEPTION on Haswell / non-Intel), kernel module sizes filled from the driver file, shadow-diff layout no longer squeezes headers, one-step driver package publishing |
| 0.3.1-Assessment (stage A/B) | Snapshot data model + Shadow Diff page: read-only baseline capture saved as versioned JSONL, current-vs-baseline diff for processes / services / startup / listeners / drivers, honest kernel view (no fabricated kernel data) |
