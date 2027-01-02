# Driver Signing And Deployment

[简体中文](DRIVER-SIGNING.zh.md) | **English**

SudoNative's Ring 0 component (`SudoNativeCore.sys`) is optional: when the driver is missing or
cannot load, the app still runs and every kernel-side surface reports `Kernel component unavailable`
with its buttons disabled. This document covers the signing and deployment path only; it does not
change any product behaviour.

## Why signing is needed even in test mode

On x64 Windows the kernel refuses a driver that carries no signature at all — `StartServiceW` /
`NtLoadDriver` return **577** (`ERROR_INVALID_IMAGE_HASH`). `bcdedit /set testsigning on` does **not**
relax that: it only tells the kernel that a driver signed by a *locally trusted* certificate may load.
So the minimum requirement is:

1. the `.sys` carries an embedded signature from a code-signing certificate;
2. that certificate (or its root) is installed in `LocalMachine\Root` **and**
   `LocalMachine\TrustedPublisher` on the target machine;
3. `testsigning` is `Yes` and the machine has been rebooted since it was set;
4. Secure Boot is off (a Secure Boot machine refuses to enable `testsigning`).

`signtool verify /kp` (kernel policy) fails for such a driver with
`Signing Cert does not chain to a Microsoft Root Cert`. That is expected: `/kp` describes the
*production* requirement (WHQL / attestation signing). Test signing is judged by the trusted root,
so the scripts check `/pa` plus the Authenticode chain and print `/kp` as information only.

Since the April 2026 Windows security update, machines enforcing the **Windows Driver Policy** only
accept WHPC-signed drivers; a self-signed driver then fails with **4551**
(`ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION`). The scripts report that code with its meaning and do not
offer any way to remove the policy.

## Three commands

### 1. Sign (development machine, admin PowerShell recommended)

```powershell
.\Tools\Sign-Driver.ps1
```

* reuses `.certs\SudoNativeTestSigning.pfx` if present, otherwise exports an already trusted
  certificate from the store, otherwise creates a new self-signed code-signing certificate
  (RSA 2048 / SHA-256 / Code Signing EKU / 10 years);
* imports the public certificate into `LocalMachine\Root` and `LocalMachine\TrustedPublisher`
  (non-admin runs can only touch `CurrentUser`, which is not enough for kernel loading — the script
  warns);
* signs `build\kernel\SudoNativeCore.sys` (SHA-256, DigiCert timestamp, falls back to no timestamp
  when offline) and re-signs the copy under `build\bin\Release\kernel\`;
* prints `SIGN_RESULT=OK` together with the certificate subject and thumbprint.

Add `-EnableTestSigning` to also run `bcdedit /set testsigning on` (reboot required).
`-RenewCertificate` forces a new certificate; every machine that already trusts the old one then
needs the new `.cer`.

### 2. Package (development machine)

```powershell
.\Tools\New-DriverPackage.ps1
```

Refuses to package an unsigned driver, then writes `deploy\driver\` containing the signed
`SudoNativeCore.sys`, the public `.cer`, `Install-Driver.ps1`, `Uninstall-Driver.ps1`,
`README.txt` and `package-manifest.txt` (hashes, certificate thumbprint, build time).
`deploy\` and `.certs\` are both gitignored.

To hand somebody a ready-to-use archive (or upload it as a Release asset):

```powershell
# zip + SHA256SUMS + unpack-and-verify, all under deploy\
.\Tools\Publish-DriverPackage.ps1

# same, then push the asset to a GitHub Release (needs a PAT with repo scope)
.\Tools\Publish-DriverPackage.ps1 -Upload -Token $env:GITHUB_TOKEN
```

The script re-runs the packaging step (so an unsigned driver still cannot slip through), writes
`deploy\SudoNativeCore-<version>-testsigned-x64.zip` plus `.sha256`, extracts the archive and
re-checks every hash inside it, and only then uploads. `-CreateRelease` creates a draft Release
when the tag has none yet.

### 3. Install (target machine, admin PowerShell)

```powershell
# read-only self check: signature, trust, testsigning state
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly

# enable test signing if needed, then reboot
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -EnableTestSigning

# install and load
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -Start
```

Every parameter, result line and exit code is documented in
[`Tools/Deploy/README.md`](../Tools/Deploy/README.md).

`-AppDir` must be the folder that contains `SudoNative.exe`: the app only looks for the driver next
to the executable and in `exe\kernel\`, so the file is copied to `<AppDir>\kernel\SudoNativeCore.sys`
and registered as the SCM kernel service `SudoNativeCore` (demand start), which is the same service
name and path the app's own *Deploy kernel component* action uses.

Without `-Start` the script only registers the service and leaves it `STOPPED`, so nothing enters
Ring 0. Uninstall with:

```powershell
powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -RemoveFiles
```

## Failure codes the installer explains

| Code | Meaning | Action |
| --- | --- | --- |
| 577 | no signature, or the file changed after signing | re-sign on the development machine, repackage |
| 1275 | driver blocked by the OS | check Memory integrity / vulnerable driver blocklist / security software |
| 1260 | the driver service is disabled by policy | group policy or security software |
| 4551 | Windows Driver Policy rejected the self-signed driver | use a VM, or obtain Microsoft attestation signing |
| 5 | not elevated | run as administrator |

## Known limits

* A test-signed driver keeps the desktop watermark `Test Mode` and is meant for lab machines.
* Secure Boot machines cannot enable `testsigning`; there is no supported workaround in these
  scripts, and adding one would weaken the host's integrity policy.
* Signing must be the **last** step: any rebuild of `SudoNativeCore.sys` invalidates the signature,
  so run `Sign-Driver.ps1` again after rebuilding. If the driver is currently loaded, the copy into
  `build\bin\Release\kernel\` fails; the script prints the `sc.exe stop SudoNativeCore` remedy.
* Verification of an actual load is a Ring 0 action. Per the project rule, experimental kernel code
  is validated in a VMware Windows 10 x64 guest with `testsigning` enabled, not on a host machine.
* Production distribution would require Microsoft attestation signing (EV certificate plus Partner
  Center submission), which also brings Microsoft's own constraints on what the driver may do.
