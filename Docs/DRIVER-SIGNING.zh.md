# 驱动签名与部署

[English](DRIVER-SIGNING.md) | **简体中文**

SudoNative 的内核组件（`SudoNativeCore.sys`）是可选的：驱动缺失或加载失败时，主程序照常运行，
所有内核相关界面显示「内核组件不可用」并禁用对应按钮。本文只讲签名与部署这条链路，不涉及任何
产品行为改动。

## 为什么开了测试模式也仍然需要签名

x64 Windows 内核对"完全没有签名"的驱动一律拒绝——`StartServiceW` / `NtLoadDriver` 返回 **577**
（`ERROR_INVALID_IMAGE_HASH`）。`bcdedit /set testsigning on` 并不能放宽这条：它只是告诉内核，
"由本机信任的证书签过的驱动"可以加载。因此最低要求是：

1. `.sys` 带有代码签名证书的内嵌签名；
2. 该证书（或其根）已装入目标机的 `LocalMachine\Root` 与 `LocalMachine\TrustedPublisher`；
3. `testsigning = Yes`，且设置之后重启过；
4. Secure Boot 已关闭（开着 Secure Boot 的机器无法开启 `testsigning`）。

对这种自签驱动，`signtool verify /kp`（内核策略）会报
`Signing Cert does not chain to a Microsoft Root Cert`。这是预期结果：`/kp` 描述的是**正式发行**
的要求（WHQL / attestation 签名），测试签名按"受信任根"判定，所以脚本检查 `/pa` 与 Authenticode
链，只把 `/kp` 当参考信息打印。

2026 年 4 月的 Windows 安全更新之后，启用了 **Windows 驱动策略** 的机器只认 WHPC 签名的驱动，
自签驱动会失败并返回 **4551**（`ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION`）。脚本会把该错误码连
同含义一起报出来，且不提供任何拆除该策略的入口。

## 三条命令

### 1. 签名（开发机，建议管理员 PowerShell）

```powershell
.\Tools\Sign-Driver.ps1
```

* 有 `.certs\SudoNativeTestSigning.pfx` 就复用；没有则先从证书库里导出已有且受信任的同主题证书；
  再没有才新建一张自签代码签名证书（RSA 2048 / SHA-256 / Code Signing EKU / 10 年）；
* 把公钥证书导入 `LocalMachine\Root` 与 `LocalMachine\TrustedPublisher`（非管理员只能写
  `CurrentUser`，这对内核加载不够，脚本会明确警告）；
* 给 `build\kernel\SudoNativeCore.sys` 签名（SHA-256 + DigiCert 时间戳，离线时自动退回不带时间戳），
  并重新签名 `build\bin\Release\kernel\` 下的副本；
* 输出 `SIGN_RESULT=OK` 和证书主题、指纹。

加 `-EnableTestSigning` 会顺带执行 `bcdedit /set testsigning on`（需重启）。`-RenewCertificate`
强制换新证书——换过之后，所有已部署机器都要重新导入新的 `.cer`。

### 2. 打包（开发机）

```powershell
.\Tools\New-DriverPackage.ps1
```

驱动没签名就拒绝打包，然后生成 `deploy\driver\`：已签名 `SudoNativeCore.sys`、公钥 `.cer`、
`Install-Driver.ps1`、`Uninstall-Driver.ps1`、`README.txt`、`package-manifest.txt`（哈希、证书指纹、
生成时间）。`deploy\` 与 `.certs\` 都在 .gitignore 里。

要把"现成的已签名驱动"直接发给别人（或传成 Release 附件）：

```powershell
# 打 zip + 生成 SHA256SUMS + 解压自检，全部在 deploy\ 下完成
.\Tools\Publish-DriverPackage.ps1

# 同上，顺带把附件直传 GitHub Release（需要 repo 权限的 PAT）
.\Tools\Publish-DriverPackage.ps1 -Upload -Token $env:GITHUB_TOKEN
```

脚本会先重跑打包（未签名的驱动照样过不去），写出 `deploy\SudoNativeCore-<版本>-testsigned-x64.zip`
和同名 `.sha256`，解压后逐个核对包内哈希，全部一致才上传。标签还没有 Release 时加 `-CreateRelease`
会先建一个草稿 Release。

### 3. 安装（目标机，管理员 PowerShell）

```powershell
# 只读自查：签名 / 信任 / 测试签名状态
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -VerifyOnly

# 需要时开启测试签名，随后重启
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -EnableTestSigning

# 安装并加载
powershell -ExecutionPolicy Bypass -File .\Install-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -Start
```

每个参数、结果行与退出码见 [`Tools/Deploy/README.zh.md`](../Tools/Deploy/README.zh.md)。

`-AppDir` 必须是 `SudoNative.exe` 所在目录：主程序只在 exe 同目录和 `exe\kernel\` 两处找驱动，
所以文件会被放到 `<AppDir>\kernel\SudoNativeCore.sys`，并注册为 SCM 内核服务 `SudoNativeCore`
（demand 启动）——服务名和路径与主程序「部署内核组件」用的是同一个。

不加 `-Start` 时脚本只登记服务并保持 `STOPPED`，不会有任何东西进入 Ring 0。卸载：

```powershell
powershell -ExecutionPolicy Bypass -File .\Uninstall-Driver.ps1 -AppDir "C:\Program Files\SudoNative" -RemoveFiles
```

## 安装器会解释的失败码

| 错误码 | 含义 | 处理 |
| --- | --- | --- |
| 577 | 未签名，或签名后文件被改动 | 回开发机重签、重新打包 |
| 1275 | 驱动被系统阻止 | 检查内存完整性 / 驱动阻止列表 / 安全软件 |
| 1260 | 驱动服务被策略禁用 | 组策略或安全软件 |
| 4551 | Windows 驱动策略拒绝自签驱动 | 改用虚拟机，或取得微软 attestation 签名 |
| 5 | 未提权 | 以管理员身份运行 |

## 已知限制

* 测试签名驱动会让桌面右下角常驻 `Test Mode` 水印，只适合实验机。
* Secure Boot 开着的机器无法开启 `testsigning`；脚本不提供任何绕过手段，加一个就等于削弱宿主的
  完整性策略。
* 签名必须是**最后一步**：任何一次重编 `SudoNativeCore.sys` 都会让签名失效，重编后要再跑一次
  `Sign-Driver.ps1`。若驱动正在加载，复制到 `build\bin\Release\kernel\` 会失败，脚本会打印
  `sc.exe stop SudoNativeCore` 这条解法。
* "真的能加载"属于 Ring 0 动作。按项目规则，实验性内核代码在启用了 `testsigning` 的
  VMware Windows 10 x64 虚拟机里验证，不在宿主机上试。
* 正式分发需要微软 attestation 签名（EV 证书 + Partner Center 提交），同时也就接受微软对驱动
  行为的约束。
