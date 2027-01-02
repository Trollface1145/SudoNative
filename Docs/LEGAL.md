# Legal notice and scope of use

> 中文: [LEGAL.zh.md](LEGAL.zh.md)

## 1. Positioning

SudoNative (Sn) is a **defensive ARK tool** and **system diagnostic toolbox**: it observes system state
(processes, threads, handles, memory, drivers, connections) rather than tampering with someone else's
machine.

v0.3.2-Assessment adds local, explicitly confirmed control capabilities to the earlier observation-only
scope: terminate process, integrity level downgrade, image deletion, in-place memory editing,
file ownership / ACL work, window / registry management, and optional kernel components.
Every control capability acts on the local machine only, requires full mode, and always shows a
confirmation dialog first.

## 2. Code of conduct

- Run it only on **your own machine** or on a machine you have **written authorization** for.
- With authorization, the scope must be explicit: target machine, time window, allowed operation types.
- Do not use the tool to circumvent security products, anti-cheat systems or access control.
- Do not turn the tool into an injector, cheat, backdoor or remote-control client.

## 3. Data handling

- The audit log is written to `%LOCALAPPDATA%\SudoNative\audit\audit-YYYYMMDD.log`.
- Fixed fields: time, operation, PID, path, result, error code, remark.
- **Never collected or recorded**: passwords, tokens, credentials, clipboard, keystrokes, screen content.
- The application has no network channel: no telemetry upload, no remote shell.

## 4. Disclaimer

The software is provided "as is", without warranty of any kind. Data damage, system instability,
service interruption or legal risk arising from its use is the user's responsibility.

## 5. Licensing

- Repository source code: decided by the project author (no open-source licence file in this revision).
- Third-party components: Qt 6 under LGPLv3 — see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
