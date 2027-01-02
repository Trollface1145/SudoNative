# Kernel-driver test bed: Hyper-V (preferred) or VMware

> 中文: [KERNEL-TEST-VM.zh.md](KERNEL-TEST-VM.zh.md)

`SudoNativeCore.sys` is a real kernel driver: it can bugcheck the machine (that is exactly how the 0x3B
`SYSTEM_SERVICE_EXCEPTION` on the Haswell host was found). Never test a freshly built driver on the host you
work on — use a throwaway guest.

## 1. Pick the hypervisor

| | Hyper-V | VMware Workstation |
|---|---|---|
| Cost | built into Windows 10 Pro | separate install |
| Guest speed with 8 GB host | good (4 GB / 4 vCPU is plenty) | noticeably slower once a hypervisor is already running on the host (VBS / Device Guard / WSL2 / Sandbox) |
| Kernel-driver testing | fine, `testsigning` works | fine |
| Caveat | needs Secure Boot **off** on a Gen2 VM | — |

If `(Get-CimInstance Win32_ComputerSystem).HypervisorPresent` is `True`, VMware Workstation drops to its slow
ULM path — so a laggy VMware guest usually means "a hypervisor is already there", and Hyper-V is then the
cheaper option. Do not run both at once expecting both to be fast.

## 2. Create the Hyper-V guest

Host, elevated PowerShell:

```powershell
Enable-WindowsOptionalFeature -Online -FeatureName Microsoft-Hyper-V-All -All -NoRestart
# reboot, then:
New-VM -Name SnTest -MemoryStartupBytes 4GB -Generation 2 -NewVHDPath D:\vm\SnTest.vhdx -NewVHDSizeBytes 60GB
Set-VMProcessor -VMName SnTest -Count 4
Set-VMMemory   -VMName SnTest -DynamicMemoryEnabled $false
# Gen2 + Secure Boot must be off, otherwise testsigning is ignored
Set-VMFirmware -VMName SnTest -EnableSecureBoot Off
Add-VMScsiController -VMName SnTest
Add-VMDvdDrive  -VMName SnTest -Path D:\iso\Win10.iso
Set-VMFirmware -VMName SnTest -FirstBootDevice (Get-VMDvdDrive -VMName SnTest)
Start-VM -Name SnTest
```

Keep dynamic memory off: a driver test that suddenly loses RAM looks like a driver bug.

In the GUI wizard, **Generation 1** is the cheaper choice for a driver test: BIOS firmware, no Secure Boot, so
testsigning just works. If you pick Generation 2, run Set-VMFirmware -VMName SnTest -EnableSecureBoot Off before
the first boot, otherwise the guest ignores testsigning.

## 3. Prepare the guest

Inside the guest, elevated PowerShell:

```powershell
bcdedit /set testsigning on
# reboot — the desktop must show the "Test Mode" watermark
```

Build a self-contained app folder on the host and copy that in — copying only `SudoNative.exe` fails with `MSVCP140.dll` / `Qt6Core.dll` missing, because neither the Qt runtime nor the VC runtime is installed in the guest:

```powershell
.\Tools\Make-AppBundle.ps1      # deploy\SudoNative-V<ver>-Build<n>-<yymmdd>-Assessment-win64.zip, Qt + VC runtime + driver inside
```

Then copy the app and the driver package in (shared folder, ISO, or `Copy-VMFile`):

```powershell
# from the release zip / deploy\driver
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\SudoNative" -Start
sc.exe query SudoNativeCore    # expect STATE: 4 RUNNING
```

## 4. Acceptance items for this driver

1. `行星齿轮变速箱` opens without a bugcheck (this is the Haswell 0x3B regression). The panel must say
   "本机 CPU 无 HWP（不读取）" when the guest CPU has no HWP — Hyper-V guests normally do not expose
   `CPUID.06H:EAX[7]`, so the no-HWP path is what gets exercised.
2. `影子对比` kernel view either shows processes or says "内核组件不可用"; it must never fabricate rows.
3. Event Viewer → System: no new `BugCheck` (1001) / `Kernel-Power` 41 entries after each step.
4. `SnSmoke` inside the guest: 全部通过（失败 0 项）.

## 5. When it does crash, collect the evidence

```powershell
# enable a small kernel dump once, then reboot
wmic recoveros set DebugInfoType = 3
wmic recoveros set AutoReboot = False
```

Default location: `C:\Windows\Minidump\*.dmp`. Without a dump the bugcheck report only names the driver,
which is what happened on the host machine (both `Minidump` and `MEMORY.DMP` were empty).

## 6. Rules that do not change with the hypervisor

- The driver is test-signed, so `signtool verify /pa` passing is enough; `/kp` failing is expected.
- Never turn off Secure Boot, memory integrity or the driver blocklist on a real machine just to load it.
- The guest is disposable: snapshot before loading a new build, roll back after the run.
