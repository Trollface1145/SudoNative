# Requirements V2.2 (0.2.1-alpha): correction notes

> 中文: [REQUIREMENTS_V22.zh.md](REQUIREMENTS_V22.zh.md)

Corresponds to 0.2.1-alpha. The five corrections (numbered 0–4) requested after V2.1 were implemented one
by one, keeping the staged safety boundaries.

## 1. Completing dark mode

- Previously only cards and the background changed colour; inputs, list views, scroll areas and radio
  buttons stayed light. Now covered: `QPlainTextEdit / QTextEdit / QTextBrowser`,
  `QListView / QTreeView`, `QScrollArea` (transparent viewport), `QRadioButton` (including the checked blue
  ring), `:disabled` grey text, and `ChartWidget` grid lines switched to `Theme::border()`.
- Top-bar status chips (administrator / full mode / safe mode) lacked contrast on dark backgrounds, so dark
  mode got its own palette: `ChipOk` green, `ChipWarn` amber, `ChipDanger` red, `ChipMuted` grey-blue.
- Every resource sub-page, the hex page, the memory editor dialog, the process table and the startup wizard
  were verified with real dark-mode screenshots.

## 2. Information density on the home and resource pages

Home adds: screen resolution / DPI / scale, system directory, install date (falling back to the
`kernel32.dll` creation time when the registry value is missing), committed memory (with percentage),
virtual address space, page size / allocation granularity and processor frequency.

Resource page:

- All five sub-pages (CPU / GPU / memory / disk / network) gained line charts: 120 points, one per second —
  CPU total %, physical memory %, disk read / write MB/s, network receive / send MB/s, video memory usage %.
- Each sub-page lives in a scroll area so long content cannot raise the window's minimum height
  (essential on 1280×768 screens).
- GPU adapters are de-duplicated by LUID and by (description + vendor + dedicated memory); the real machine
  went from three entries to two (Intel HD 4600, Microsoft Basic Render Driver).
- Video memory usage is explicitly labelled "this process's video memory usage"
  (DXGI `QueryVideoMemoryInfo` for process 0) and never pretends to be whole-machine usage.

## 3. Resolution adaptation

- Window clamping now works from the **visible frame**: `clampToScreen()` derives the frame from
  `frameGeometry - size()` and keeps a 2 px margin.
- Clamping runs once more after the first show (`showEvent` + `QTimer::singleShot(0)`), because the native
  frame is only final once the window is shown.
- Measured on 1280×768 at DPI 96: client area 1278×695, visible window 1280×729 (available area 1280×728),
  no overflow.
- Top bar compression: title block minimum width 206 → 150, navigation button padding 11 → 8 px, privilege
  chip shortened to "Administrator · SeDebug" (details moved into tooltips and menus).

## 4. Banner removal + process table density

- The administrator banner was removed entirely and replaced by a top-bar "Menu ▾" with a second level:
  mode switch / enable SeDebug / restart elevated / settings / dark mode / opacity (75·85·100) / audit
  directory / about. The top bar keeps only the privilege chip, mode chip and menu button.
- The process table grew from 14 to 25 columns: PID, PPID, parent name, name, path, command line,
  architecture, session ID, integrity, protection (PPL), user, start time, threads, handles, GDI, USER,
  working set, peak working set, private bytes, virtual size, page faults, CPU, priority, file description,
  company.
- Sampling additions: `ProcessIdToSessionId`, `GetPriorityClass`,
  `NtQueryInformationProcess(ProcessVmCounters)`, `GetGuiResources`, version info
  (`GetFileVersionInfo`, cached by path), PPID → process name lookup.
- The process detail dialog grew to 23 fields; the process page context menu and the danger menu gained
  "view / edit memory…".

## 5. Memory read / enumerate / modify (pure user mode)

New `UI/MemoryEditorDialog`:

- Enumerate: `VirtualQueryEx` over the whole address space, skipping free regions, capped at 20 000
  entries, listing base address / size / type / state / protection.
- Read: `ReadProcessMemory` reads the first 16 KB of the selected region, shown as 12-digit offset +
  16 bytes + ASCII.
- Modify (in-place editing since v0.3.1): the hex view is `UI/HexEditView`
  (a self-painted `QAbstractScrollArea`). Select a byte and type two hex digits to change it, `Tab` switches
  between the hex and ASCII panes, the ASCII pane accepts printable characters directly, `Esc` reverts the
  current byte. Changed bytes are shown **bold yellow**, exist only inside the dialog, and the header shows
  "N bytes changed".
- "Save and reload": merges changes into contiguous runs, writes them with `WriteProcessMemory`, then
  immediately `ReadProcessMemory`s the whole page, compares byte by byte, re-marks bytes that did not stick
  (read-only page / copy-on-write / rewritten by the target) and reports the difference count honestly.
  The old "edit bytes…" dialog is gone. "Save copy…" still exports the current page to a local `.bin` and
  never touches the target process.
- In protected mode "save and reload" is disabled and writes are refused; switching region, reloading or
  re-enumerating with pending changes asks for confirmation first.
- Audit: `mem-enum` / `mem-read` / `mem-write` / `mem-save`, one record per contiguous write.
- No kernel-level arbitrary read/write, and page protection is never changed (no `VirtualProtectEx` bypass).

## UI consolidation

- Anything that fits a second level went there: mode / SeDebug / elevation / settings / theme / opacity /
  audit directory / about.
- The resource page went from one big card to five sub-pages with scroll areas, so pages no longer compete
  for height.

## Still missing at that time (next stage)

- Real packet capture: the `SOCK_RAW + SIO_RCVALL` capture thread and UI were not implemented.
  Later replaced by `SnCapture.sys` (WFP).
- Driver management: the visual page for deploying / starting / stopping / replacing the project's own
  drivers did not exist yet; it exists as of v0.3.1.
- `SudoNativeCore.sys` was not part of the build (no WDK on that machine and C: was off limits), so full
  mode reported "SudoNativeCore.sys not found" and Ring 0 termination was unavailable.

## Screenshots

`Docs/screenshots/`: `v22-startup-dark.png`, `v22-home-dark.png`, `v22-res-cpu-dark.png`,
`v22-res-gpu-dark.png`, `v22-res-mem-dark.png`, `v22-res-disk-dark.png`, `v22-res-net-dark.png`,
`v22-process-dark.png`, `v22-memory-editor-dark.png`.
