# 内核驱动测试环境：Hyper-V（推荐）或 VMware

> English: [KERNEL-TEST-VM.md](KERNEL-TEST-VM.md)

`SudoNativeCore.sys` 是真内核驱动，能把整机搞蓝屏（Haswell 那台机器的 0x3B
`SYSTEM_SERVICE_EXCEPTION` 就是这么发现的）。刚编出来的驱动绝不要在干活用的实体机上加载，用一次性虚拟机。

## 1. 选哪个虚拟机

| | Hyper-V | VMware Workstation |
|---|---|---|
| 成本 | Win10 专业版自带 | 需另装 |
| 8 GB 主机上的客户机速度 | 好（4 GB / 4 vCPU 足够） | 主机已有 hypervisor（VBS / Device Guard / WSL2 / Sandbox）时会掉到 ULM 慢速路径 |
| 内核驱动测试 | 可以，testsigning 正常 | 可以 |
| 注意 | Gen2 虚拟机必须**关安全启动** | — |

如果 `(Get-CimInstance Win32_ComputerSystem).HypervisorPresent` 是 `True`，VMware Workstation 会退到很慢的
ULM 模式——所以 VMware 卡，通常说明主机上已经有 hypervisor 在跑，这种时候 Hyper-V 反而更省。别指望两个同时开
都快。

## 2. 建 Hyper-V 虚拟机

主机管理员 PowerShell：

```powershell
Enable-WindowsOptionalFeature -Online -FeatureName Microsoft-Hyper-V-All -All -NoRestart
# 重启后：
New-VM -Name SnTest -MemoryStartupBytes 4GB -Generation 2 -NewVHDPath D:\vm\SnTest.vhdx -NewVHDSizeBytes 60GB
Set-VMProcessor -VMName SnTest -Count 4
Set-VMMemory   -VMName SnTest -DynamicMemoryEnabled $false
# Gen2 必须关安全启动，否则 testsigning 直接被忽略
Set-VMFirmware -VMName SnTest -EnableSecureBoot Off
Add-VMScsiController -VMName SnTest
Add-VMDvdDrive  -VMName SnTest -Path D:\iso\Win10.iso
Set-VMFirmware -VMName SnTest -FirstBootDevice (Get-VMDvdDrive -VMName SnTest)
Start-VM -Name SnTest
```

动态内存务必关掉：跑到一半突然少内存，看起来就像驱动出 bug。

图形向导里驱动测试选**第一代**更省事：BIOS 固件、没有安全启动，testsigning 直接生效。选第二代就必须在首次启动前执行
Set-VMFirmware -VMName SnTest -EnableSecureBoot Off，否则客户机会忽略 testsigning。

## 3. 准备客户机

客户机管理员 PowerShell：

```powershell
bcdedit /set testsigning on
# 重启 —— 桌面右下角必须出现「测试模式」水印
```

先在主机上打成自带运行库的绿色包，再整包拷进去——只拷 `SudoNative.exe` 必然报 `MSVCP140.dll`、`Qt6Core.dll` 缺失，因为客户机里没装 Qt 运行库和 VC++ 运行库：

```powershell
.\Tools\Make-AppBundle.ps1      # 生成 deploy\SudoNative-V<版本>-Build<序号>-<YYMMDD>-Assessment-win64.zip，内含 Qt + VC 运行库 + 驱动
```

然后把程序和驱动包拷进去（共享文件夹、ISO 或 `Copy-VMFile`）：

```powershell
# 用 release zip 或 deploy\driver 里的文件
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\SudoNative" -Start
sc.exe query SudoNativeCore    # 期望 STATE: 4 RUNNING
```

## 4. 这次要验收的项

1. 打开 `行星齿轮变速箱` 不蓝屏（这就是 Haswell 的 0x3B 回归项）。客户机 CPU 没有 HWP 时，面板必须显示
   「本机 CPU 无 HWP（不读取）」——Hyper-V 客户机一般不会暴露 `CPUID.06H:EAX[7]`，所以正好把无 HWP 分支跑一遍。
2. `影子对比` 内核视图要么真有进程，要么明说「内核组件不可用」，绝不能凭空造行。
3. 事件查看器 → 系统：每一步之后都不能出现新的 `BugCheck`(1001) / `Kernel-Power` 41。
4. 客户机里跑 `SnSmoke`：全部通过（失败 0 项）。

## 5. 真崩了怎么留证据

```powershell
# 开一次小内存转储，然后重启
wmic recoveros set DebugInfoType = 3
wmic recoveros set AutoReboot = False
```

默认落点：`C:\Windows\Minidump\*.dmp`。没有转储时蓝屏报告只会点名驱动——主机上那两次就是这样，`Minidump` 和
`MEMORY.DMP` 都是空的。

## 6. 与虚拟机无关、依然生效的规矩

- 驱动是测试签名：`signtool verify /pa` 通过就够，`/kp` 失败属预期。
- 不要为了装它去关实体机的安全启动、内存完整性或驱动阻止列表。
- 客户机是一次性的：加载新构建前打快照，跑完回滚。
