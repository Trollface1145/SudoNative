# Tools/Deploy — installing the kernel component on a target machine

**English** | [简体中文](README.zh.md)

This folder holds the **target-machine side** of the driver workflow: two PowerShell scripts and nothing
else. No driver binary lives here — the `.sys` and its public certificate come from
[`deploy\driver\`](../../Docs/DRIVER-SIGNING.md) (produced by `Tools\New-DriverPackage.ps1`) or, on a
development machine, straight from `build\bin\Release\kernel\`.

Why it is split this way: the scripts are source and belong in Git, while the signed driver is a build
artifact that changes with every rebuild and signature, so it stays out of the repository (`.gitignore`
line `/deploy/`).

## Files

| File | Role |
| --- | --- |
| `Install-Driver.ps1` | The installer: verify → trust → policy check → test-signing check → copy → create service → optional start |
| `Uninstall-Driver.ps1` | Thin wrapper that forwards to `Install-Driver.ps1 -Uninstall` |

A package directory produced by `New-DriverPackage.ps1` also contains `SudoNativeCore.sys`,
`SudoNativeTestSigning.cer`, `README.txt` and `package-manifest.txt` (SHA-256 of the `.sys` and `.cer`,
certificate subject and thumbprint, generation time). Those files are not in Git.

## Install

```powershell
# read-only self check: is the file signed, is the certificate trusted, is test signing on
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly

# turn test signing on when needed, then reboot and run again
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -EnableTestSigning

# install and load
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -Start
```

`-AppDir` must be the directory that contains `SudoNative.exe`: the application only looks for the driver
next to the executable and in `<exe>\kernel\`, so the file goes to `<AppDir>\kernel\SudoNativeCore.sys` and
the SCM service `SudoNativeCore` is registered with that path (demand start). The service name and path are
the same ones the application's own "deploy kernel component" button uses.

Without `-Start` the script only registers the service and leaves it `STOPPED` — nothing enters Ring 0.

## Uninstall

```powershell
powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -RemoveFiles
```

## Parameters — `Install-Driver.ps1`

| Parameter | Default | Meaning |
| --- | --- | --- |
| `-SysPath` | `SudoNativeCore.sys` next to the script | Driver to install |
| `-CertPath` | `SudoNativeTestSigning.cer` next to the script | Public certificate to import |
| `-AppDir` | `%ProgramFiles%\SudoNative` | Directory containing `SudoNative.exe` |
| `-ServiceName` | `SudoNativeCore` | Must match the name the application uses |
| `-DisplayName` | `SudoNative Core (Test Signed)` | Shown in `services.msc` |
| `-EnableTestSigning` | off | Run `bcdedit /set testsigning on`, print `TESTSIGNING_PENDING_REBOOT`, stop |
| `-Start` | off | Start the service and wait for `Running` |
| `-VerifyOnly` | off | Check only; never copies, creates a service or loads anything |
| `-Uninstall` | off | Stop and delete the service |
| `-RemoveFiles` | off | With `-Uninstall`, also delete the copied `.sys` |

`Uninstall-Driver.ps1` accepts `-AppDir`, `-ServiceName` and `-RemoveFiles`.

## Result lines and exit codes

The last line is machine-readable, so a script can grep it instead of parsing prose:

| Line | Meaning |
| --- | --- |
| `VERIFY_RESULT=OK` | Signed, certificate trusted, `testsigning = Yes` |
| `VERIFY_RESULT=FAILED` | The signature chain is not valid on this machine |
| `VERIFY_RESULT=PENDING_TESTSIGNING` | Everything else is fine, test signing is off |
| `TESTSIGNING_PENDING_REBOOT` | `testsigning on` was set, reboot required |
| `INSTALL_RESULT=OK` / `OK (not started)` | Service running / registered but stopped |
| `UNINSTALL_RESULT=OK` | Service removed |

Exit codes: `0` success, `1` verification or start failure, `2` file not found, `5` not elevated (or
`bcdedit` refused), `577` unsigned driver, otherwise the raw `sc.exe` error code.

## Failure codes the installer explains

| Code | Meaning | What to do |
| --- | --- | --- |
| 577 | Not signed, signature invalid, or the file changed after signing | Re-run `Tools\Sign-Driver.ps1` on the dev machine and re-package |
| 1275 | Driver blocked by the system | Check memory integrity / Hypervisor-enforced Code Integrity, driver blocklist, security software |
| 1260 | Service disabled by policy | Group policy or security software |
| 4551 | Rejected by the Windows driver policy (since the 2026-04 update only Microsoft-signed drivers pass by default) | Use a VM, or obtain a Microsoft attestation signature |
| 5 | Not elevated, or Secure Boot refused the `bcdedit` change | Run as administrator; disable Secure Boot in firmware if needed |
| 1639 | Invalid `sc.exe` command line | Should not happen with this script — `binPath=` is always split into key and value |

## Safety boundary

- The scripts never change driver-signing policy, never disable DSE/HVCI, and never remove a
  `CiTool`/WDAC policy. Code `4551` is explained, not worked around.
- `-EnableTestSigning` is the only persistent system change (and it is reversible with
  `bcdedit /set testsigning off`). It adds the `Test Mode` watermark to the desktop.
- `-Start` is the only action that puts code into Ring 0. Per project rules, experimental kernel code is
  verified in a VMware Windows 10 x64 VM, never on the host.
- Copying over a driver that is currently loaded fails; the script prints `sc.exe stop SudoNativeCore` as
  the remedy instead of forcing the file.

## See also

- [`Docs/DRIVER-SIGNING.md`](../../Docs/DRIVER-SIGNING.md) — why test signing still requires a signature,
  how to sign, three-command workflow.
- [`Driver/SudoNativeCore/README.md`](../../Driver/SudoNativeCore/README.md) — device name, IOCTL contract,
  ABI version and capabilities.
