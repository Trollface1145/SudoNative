# Tools/Deploy — 在目标机上安装内核组件

[English](README.md) | **简体中文**

这个目录只放**目标机侧**的两个 PowerShell 脚本，不放任何驱动二进制。`.sys` 和它的公钥证书来自
[`deploy\driver\`](../../Docs/DRIVER-SIGNING.md)（由 `Tools\New-DriverPackage.ps1` 生成），
在开发机上也可以直接用 `build\bin\Release\kernel\`。

分开存放的原因：脚本是源码，该进 Git；签名后的驱动是构建产物，每次重编重签都会变，所以留在仓库外
（`.gitignore` 的 `/deploy/`）。

## 文件

| 文件 | 作用 |
| --- | --- |
| `Install-Driver.ps1` | 安装器：验签 → 导入信任 → 策略复核 → 测试签名检查 → 拷贝 → 建服务 → 可选启动 |
| `Uninstall-Driver.ps1` | 薄包装，转发到 `Install-Driver.ps1 -Uninstall` |

`New-DriverPackage.ps1` 生成的包目录里还会有 `SudoNativeCore.sys`、`SudoNativeTestSigning.cer`、
`README.txt` 和 `package-manifest.txt`（`.sys` 与 `.cer` 的 SHA-256、证书主题与指纹、生成时间）。
这些文件不在 Git 里。

## 安装

```powershell
# 只读自查：文件是否带签名、证书是否已受信任、测试签名是否已开
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly

# 需要时开启测试签名，重启后再运行一次
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -EnableTestSigning

# 安装并加载
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -Start
```

`-AppDir` 必须是 `SudoNative.exe` 所在目录：主程序只在 exe 同目录和 `<exe>\kernel\` 里找驱动，
所以文件会被放到 `<AppDir>\kernel\SudoNativeCore.sys`，并以该路径注册 SCM 服务 `SudoNativeCore`
（demand 启动）。服务名与路径跟主程序自带的“部署内核组件”完全一致。

不加 `-Start` 时脚本只登记服务并保持 `STOPPED`——不会有任何东西进入 Ring 0。

## 卸载

```powershell
powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -RemoveFiles
```

## 参数 —— `Install-Driver.ps1`

| 参数 | 默认值 | 含义 |
| --- | --- | --- |
| `-SysPath` | 脚本同目录 `SudoNativeCore.sys` | 要安装的驱动 |
| `-CertPath` | 脚本同目录 `SudoNativeTestSigning.cer` | 要导入的公钥证书 |
| `-AppDir` | `%ProgramFiles%\SudoNative` | `SudoNative.exe` 所在目录 |
| `-ServiceName` | `SudoNativeCore` | 必须与主程序使用的服务名一致 |
| `-DisplayName` | `SudoNative Core (Test Signed)` | 显示在 `services.msc` 里的名字 |
| `-EnableTestSigning` | 关 | 执行 `bcdedit /set testsigning on`，打印 `TESTSIGNING_PENDING_REBOOT` 后停止 |
| `-Start` | 关 | 启动服务并等待进入 `Running` |
| `-VerifyOnly` | 关 | 只检查；不拷贝、不建服务、不加载任何东西 |
| `-Uninstall` | 关 | 停止并删除服务 |
| `-RemoveFiles` | 关 | 配合 `-Uninstall`，同时删掉已拷贝的 `.sys` |

`Uninstall-Driver.ps1` 接受 `-AppDir`、`-ServiceName`、`-RemoveFiles`。

## 结果行与退出码

最后一行是机器可读的，脚本可以直接 grep，不必去解析自然语言：

| 行 | 含义 |
| --- | --- |
| `VERIFY_RESULT=OK` | 已签名、证书已受信任、`testsigning = Yes` |
| `VERIFY_RESULT=FAILED` | 签名链在本机无效 |
| `VERIFY_RESULT=PENDING_TESTSIGNING` | 其余都正常，只是测试签名没开 |
| `TESTSIGNING_PENDING_REBOOT` | 已设置 `testsigning on`，需要重启 |
| `INSTALL_RESULT=OK` / `OK (not started)` | 服务已运行 / 已登记但保持停止 |
| `UNINSTALL_RESULT=OK` | 服务已删除 |

退出码：`0` 成功，`1` 复核或启动失败，`2` 文件不存在，`5` 未提权（或 `bcdedit` 被拒），
`577` 驱动未签名，其余为 `sc.exe` 的原始错误码。

## 安装器会解释的失败码

| 错误码 | 含义 | 处理 |
| --- | --- | --- |
| 577 | 未签名 / 签名无效 / 签名后文件被改动 | 回开发机重跑 `Tools\Sign-Driver.ps1`，重新打包 |
| 1275 | 驱动被系统阻止 | 检查内存完整性 / HVCI、驱动阻止列表、安全软件 |
| 1260 | 服务被策略禁用 | 组策略或安全软件 |
| 4551 | 命中 Windows 驱动策略（2026-04 更新后默认只认微软签名） | 改用虚拟机，或取得微软 attestation 签名 |
| 5 | 未提权，或 Secure Boot 拒绝了 `bcdedit` 修改 | 以管理员运行；必要时先在固件里关闭 Secure Boot |
| 1639 | `sc.exe` 命令行非法 | 本脚本不会出现——`binPath=` 永远拆成“键 = 值”两个 token |

## 安全边界

- 脚本不修改驱动签名策略、不关闭 DSE/HVCI、不删除任何 `CiTool`/WDAC 策略。命中 `4551` 只解释原因，
  不提供绕过手段。
- `-EnableTestSigning` 是唯一的持久系统改动（可用 `bcdedit /set testsigning off` 还原），会让桌面右下角
  出现 `Test Mode` 水印。
- `-Start` 是唯一让代码进入 Ring 0 的动作。按项目规则，实验性内核代码只在 VMware Windows 10 x64
  虚拟机里验证，不在宿主机上试。
- 覆盖一个正在加载的驱动会失败，脚本会提示先 `sc.exe stop SudoNativeCore`，而不是强行覆盖。

## 另见

- [`Docs/DRIVER-SIGNING.zh.md`](../../Docs/DRIVER-SIGNING.zh.md) —— 为什么开了测试签名仍要签名、
  怎么签、三条命令的完整流程。
- [`Driver/SudoNativeCore/README.zh.md`](../../Driver/SudoNativeCore/README.zh.md) —— 设备名、
  IOCTL 契约、ABI 版本与能力位。
