# SudoNative usage warning

> 中文: [WARNING.zh.md](WARNING.zh.md)

SudoNative (Sn) is a native Windows debugging / diagnostic toolbox whose goal is a defensive ARK tool.
**v0.3.2-Assessment is a real ARK toolbox: it observes the system and, after explicit confirmation,
actually remediates** (terminate processes, adjust ACLs, edit memory in place, load optional kernel
components).

## Allowed use

- academic exchange, teaching demonstrations, technical research
- system diagnosis and performance troubleshooting on your own machine
- software debugging with explicit authorization (scope must cover the target machine and processes)

## Forbidden use

- game anti-cheat bypass, cheat development
- unauthorized memory injection or remote control
- hiding processes or drivers
- bypassing kernel protections such as PatchGuard or DSE
- fighting security products
- any form of malicious behaviour

Abuse may violate local law and software terms of service. **Abusers bear full legal responsibility.**

## Capabilities and gating (v0.3.1)

| Capability | Default | How to enable |
| --- | --- | --- |
| Observe everything (processes, memory, network, drivers, windows, registry) | available | — |
| Terminate process / process tree | disabled | full mode + confirmation |
| Crosshair target picker | available (selects a PID only) | — |
| Integrity level downgrade | disabled | full mode + confirmation |
| Delete main image | disabled | full mode + confirmation |
| Memory read / in-place edit / save and reload | disabled | full mode + confirmation (writes audited, re-read verified) |
| File ownership / ACL elevation (file or folder) | disabled | full mode; recursion must be opted in |
| Window management, context-menu and registry editing | available | full mode for writes |
| Kernel drivers (`SudoNativeCore`, `SnStable`, `SnCapture`, `SnFlow`) | disabled | full mode + explicit deploy of an existing `.sys` |
| Clock adjust via MSR (planetary gearbox) | disabled | full mode + kernel component + warning confirmation |

Full mode applies to the current run only; restarting returns to protected mode.

**Only protected / safe mode is read-only.** In full mode, features are operable by default instead of
being locked one by one, but every dangerous action still opens a confirmation dialog and writes audit
records.

## Explicitly not implemented

| Capability | Status |
| --- | --- |
| Arbitrary kernel memory read/write | not implemented |
| Silent escalation to SYSTEM / TrustedInstaller (token hijack) | not implemented |
| Hiding processes or drivers | not implemented |
| Bypassing PatchGuard / DSE | not implemented |
| Cheat templates, anti-cheat evasion | not implemented |
| Fighting security products | not implemented |
| Remote shell / network reporting channel | not implemented |
| Changing the Windows display mode | not implemented |

## Safeguards around dangerous actions

1. Dangerous actions require full mode plus a confirmation dialog; they are disabled and outlined in
   red while protected.
2. Every dangerous action is written to the audit log: time, operation, PID / path, result, error code.
   **Passwords and tokens are never recorded.**
3. Refused unconditionally: the tool's own process, PID 0, PID 4, System, Registry, protected processes
   (PPL), critical system processes (smss / csrss / wininit / winlogon / services / lsass, …) and
   Windows protected directories.
4. No UAC prompt at startup; the system UAC appears only when the user clicks "restart as administrator".
5. Kernel components expose purpose-built whitelisted interfaces only, require explicit deployment, and
   are constrained by test signing / Secure Boot / HVCI. The UI shows those three states and reports
   `NTSTATUS` on failure.
