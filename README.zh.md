# SudoNative（Sn）

> 中文 · English (default): [README.md](README.md)

SudoNative 是用 C++17 / Win32 / Qt 6 写的 Windows 原生 ARK（Anti-Rootkit）工具箱：
观察系统（进程、线程、句柄、内存、驱动、网络、注册表、窗口），并在**显式确认**之后做真实处置。

**当前版本：`0.3.1-Assessment`**（Copyright © 2026-2027 Creative Gears）

> 仅用于学术交流、系统诊断、经授权的软件调试；禁止反作弊绕过、未授权注入、外挂开发。
> 详见 [Docs/WARNING.zh.md](Docs/WARNING.zh.md) 与 [Docs/LEGAL.zh.md](Docs/LEGAL.zh.md)。

## 启动流程

`使用警告（首次）` → `启动菜单`（界面缩放 / 窗口尺寸 / 主题 / 保护模式 or 完全模式）→ `启动页（约 0.7s）` → `主界面`

- 启动菜单每次都问，选择只对本次运行生效；完全模式不写配置，重启回到保护模式。
- 保护模式 = 只读；完全模式 = 放开本机处置能力（仍需确认框）。

## 页面能力

### 主页

- 顶部「本机概览」合一视图：CPU / 内存 / 存储占用为**折线趋势图**（60 点），磁盘 I/O、网络吞吐、
  进程 / 线程 / 句柄并排；1 秒自动刷新，也可「立即刷新」。
- 三列卡片：系统（OS / 版本 / 架构 / 计算机名 / 用户 / 屏幕与 DPI / 系统目录 / 安装时间）、
  硬件（CPU 型号与核心、物理内存与提交量、页大小、频率、运行时间、启动时间）、
  网络适配器（链路速率与类型）、权限与安全（权限状态、完整性级别、SeDebugPrivilege、运行模式、毛玻璃后端）。

### 资源

5 个子页：CPU（总占用 + 逐逻辑核，各带折线）、GPU（DXGI 显存预算 / 用量，按 LUID 去重）、
内存（物理 / 提交 / 缓存 / 分页池）、磁盘（读写吞吐与明细，`IOCTL_DISK_PERFORMANCE`）、
网络（收发速率与口径说明）。每页各自套滚动区，小屏不越界。

### 进程

- **折叠分类树**：系统 / 活跃 / 前台 / 后台 / 运行 / 挂起 分组行横跨整列，展开才是明细行；
  PID 列宽按字体度量动态计算（含缩进与分支箭头），不会被折成省略号。
- 25 列：PID、PPID、父进程名、进程名、路径、命令行、架构、会话、完整性、保护、用户名、启动时间、
  CPU、工作集、私有字节、线程、句柄、GDI / USER、优先级、文件说明、公司、**数字签名**等。
- 1 / 2 / 5 秒采样、暂停刷新保留历史、搜索与排序、保留选中 PID 与滚动位置。
- 每个列表页（主页、资源、进程、网络、窗口、注册表）都有 **立即刷新**：不等下一个采样周期，马上采一次；
  采样间隔下拉框按文字自适应宽度，「1 秒」不会被裁掉。
- 进程详情：CPU / 磁盘（具体卷）/ 内存 / 网络 / 令牌 / 模块 / PEB 多页签（详见系统调试与 HookDriver 页）。

### 系统调试

- **持续调试会话**：把 `DebugActiveProcess` 与 `WaitForDebugEvent` 放在同一后台线程，
  可附加 / 分离，读线程寄存器、设 Dr0–Dr3 硬件断点；不再是"只画界面"的占位页。
- **内核模块与类型**：`EnumDeviceDrivers` 枚举内核模块，按驱动 / 类型分类显示。
- **WMI 系统监控**：`ROOT\CIMV2` 查询操作系统、处理器、内存条、磁盘属性。
- **ETW 会话**：`QueryAllTracesW` 列出活动跟踪会话。

### 编辑器

页签：`Hex` / `文件查看` / `文件校验` / `文件数字签名` / `常规文本编辑器`。

- Hex 视图（`UI/HexEditView`，`QAbstractScrollArea` 自绘）：**原地编辑**，点选字节直接敲两位十六进制即改，
  `Tab` 在十六进制区 / ASCII 区切换，`Esc` 撤销当前字节；改动字节**黄色加粗**标出，
  `保存并重载` 写回并立即回读校验，差异数如实报告；另有 `保存副本…`、`跳到模块`、`查找下一个`。
- 文件校验：MD5 / SHA-1 / SHA-256；文件数字签名：读 Authenticode 签名者与时间戳。

### 网络

连接表（协议 / 本地 / 远端 / 状态 / PID / 进程）、**包详细信息**（五元组 + 所属进程 + 镜像路径）、
ARP 缓存（`GetIpNetTable2`，IPv4 + IPv6）、DNS 客户端缓存（`Get-DnsClientCache`，解析成可读的名称 / 类型 /
数据 / TTL；冷启动 PowerShell 要 5–8 秒，所以查询放在工作线程里）、活主机 ICMP（`IcmpSendEcho`：往返时间 / TTL）。

- **包级抓包**：在选定网卡上用 RAW socket + `SIO_RCVALL`（需要管理员，只抓 IPv4 单播，看不到回环）。
  每个报文都解到 IPv4 / TCP / UDP / ICMP 头部，并识别应用层特征（HTTP 请求行 / 响应行、TLS 记录类型
  —— **不解密**、DNS 问题名、明文特征）。选中一个报文可看完整字段分析，原始字节可导出 `.bin`。
- **改写并重放**：用十六进制或 UTF-8 编辑传输层载荷，自动重算 IP 与 TCP/UDP 校验和，然后导出或用
  `IP_HDRINCL` 发出。发送需要完全模式 + 管理员；失败会如实报 Win32 错误，不假装成功。
- **阻断连接**：用动态 Windows 过滤平台（WFP）会话在 `ALE_AUTH_CONNECT_V4` 层挂「协议 + 远端端口」的
  出站阻断过滤器（作用范围本机全部进程），**不需要签名驱动**。SudoNative 退出或点「解除全部阻断」即撤销。
- 内核侧另有可选 `SnCapture.sys`（WFP 抓包）与 `SnFlow.sys`（流规则）。

### 内核 / 驱动（HookDriver 页）

- `SudoNativeCore.sys`：白名单内核接口（按 PID 结束进程、MSR 读写、频率快照、内核删除文件）。
- `SnStable.sys`：内核压力源（非分页池批量分配 / 自旋锁竞争）。
- `SnCapture.sys` / `SnFlow.sys`：抓包与流量改写。
- 每个驱动卡片显示「已就位 / 未注册 / 运行中」，提供真实「部署驱动 / 卸载驱动」。
- 受测试签名、Secure Boot、HVCI 约束；界面显示本机这三项状态，失败给 `GetLastError` 与 `NTSTATUS`。

### 小工具

- **窗口管理**：枚举顶层窗口（HWND / PID / 进程 / 标题 / 类名 / 状态 / 位置）、窗口类信息、窗口属性、
  `SetWinEventHook` 事件监听、切换到该窗口 / 最小化 / 恢复 / 关闭。
  **缩略图默认收起**（不挤占列表），点右上角「缩略图」才逐个异步抓真截图，可随时关掉。
- **右键菜单管理**：读 `ContextMenuHandlers`，按 CLSID 屏蔽 / 恢复。
- **注册表管理**：从根目录浏览，支持修改键值、新建 / 删除、搜索、导出 `.reg`。
- **文件提权**：对任意文件 / 文件夹取所有权、补「当前用户完全控制」ACE、删拒绝 ACE；
  **默认只处理当前对象**，递归需显式勾选（上限 5000 个对象，不跟随目录联接），操作在后台线程执行，
  界面不假死；另有「以指定身份启动新程序」（UAC / 当前用户 / 指定账号）。

### 稳定性（旧称实验性）

- **压力源与驱动**：`SnStable.sys` 内核池压测（时长 / 块数 / 块大小）与自旋锁竞争压测，参数区两行网格，
  文字不再被挤扁；下方是三个驱动的部署 / 卸载卡片与操作日志。
- **行星齿轮变速箱**：经 `SudoNativeCore.sys` 的白名单 MSR 通道读写 `IA32_PERF_CTL` / `IA32_HWP_REQUEST`，
  以内核身份调高或调低系统时钟，写入前有警告确认，随时可恢复默认。

### 影子对比（快照 + 内核视图）

- **基线 / 当前快照**：只读采集进程（PID、父 PID、路径、命令行、用户、完整性、保护分类、线程数、
  句柄数、模块数、签名）、内核模块、服务、启动项、TCP 端点与顶层窗口。以带版本号的 JSONL
  （首行 `meta`）存在 `%LOCALAPPDATA%\SudoNative\snapshots`；脱敏开关会在落盘前就把路径、
  用户名、窗口标题打码。
- **诚实原则**：打不开的对象一律标记「拒绝访问」并置 `handleCountKnown = false`，绝不填 0、
  绝不编造数据。
- **影子对比**：当前 vs 基线，覆盖进程（按「名称 + 路径」配对，PID 抖动不算变化；`svchost.exe`
  这类同名多实例改为比属性分布）、服务、启动项、监听端口、驱动。每行给出基线值、当前值与证据路径，
  按变化类型着色，并明确标注「差异不等于恶意」；双击可在进程表里跳转选中该 PID。
- **内核视图**：内核进程表来自真实的 `IOCTL_SN_ENUM_PROCESS`（驱动内 `NtQuerySystemInformation
  (SystemProcessInformation)`，只读、分页拉取），内核模块表来自 `EnumDeviceDrivers`。驱动未加载时
  整块不显示数据并在页面上写明原因，绝不用用户态数据冒充内核数据；只在一边出现的进程会列为
  「视图差异」（仅内核可见 / 仅用户态可见），页面明确标注这是线索而不是恶意判定。

### 应用检查器（只读卡片）

- **先瞄准再读**：透明准星解析光标下的窗口（处理 DPI、多显示器、UWP 的 `ApplicationFrameHost`
  代理），命中后卡片显示窗口标题 / 类名、PID / 父 PID / 父进程名、映像名 / 路径 / 命令行、
  签名状态、完整性级别与保护分类、架构、线程数与句柄数、工作集、模块摘要（只列前若干个）、
  该 PID 的 TCP 连接与其直接子进程。
- **这里不做任何危险动作**：卡片只有「在进程表中选中」「打开进程详情」「加入时间线」三个跳转。
  高完整性、受保护（PPL）与安全软件进程一律只读展示，原因写在 `operableReason` 里。
- 读不到的字段（例如 `csrss.exe`）显示「拒绝访问」而不是 0；最近 30 个检查目标保留在历史列表里，
  双击即可重新检查。

### 时间线 / 回放（SnTrace）

- **采样型时间线，不是 ETW**：每 `intervalMs`（100–5000 ms）对目标 PID（可含子进程树）做一次
  只读快照，把「出现 / 消失 / 变化」变成事件：`SessionStart/Stop`、`ProcessStart/Exit`、
  `ThreadChange`、`ModuleLoad/Unload`、`ConnectionAdd/Remove`。来源列写「采样」——事件是推断出来的，
  不冒充内核 ETW 记录；异常与调试事件需要单独附加调试器，这里不伪造。
- **有界且不阻塞**：采样跑在 `std::thread` 上，事件进环形缓冲（默认 4000，上限 20000），
  UI 每 500 ms 取一次并最多渲染最近 800 条可见行，进程再忙也拖不卡窗口。
- **保存 / 回放**：`.sntrace` 是 JSONL，首行是带版本号的 `meta`（`kSnTraceVersion`），后面是
  `event` 与 `sample` 行。回放完全不碰目标：缩放（1–30 倍）与位置滑块选一段区间，
  事件表和 CPU / 工作集 / 句柄曲线跟着这段区间走，类型过滤对实时与回放同时生效。

## 权限与安全

1. manifest 为 `asInvoker`，启动不强制 UAC；普通权限即可查看基础信息。
2. 保护模式（只读）下所有处置按钮禁用；完全模式才放开，且每个动作仍有确认框。
3. **只有"安全模式 / 保护模式"才是只读**，新功能默认做成可操作。
4. 每个动作写审计日志（时间、操作、PID、路径、结果、错误码），不含密码与令牌。
5. 硬性拒绝：自身进程、PID 0 / 4、系统关键进程、受保护进程（PPL）、Windows 保护目录。

## 明确不做

任意内核内存读写、隐藏进程 / 隐藏驱动、绕过 PatchGuard 与 DSE、对抗安全软件、
令牌劫持式提权到 SYSTEM / TrustedInstaller、远程 shell、修改系统显示模式。

## 构建

```bat
:: 配置（需 Qt 6.8.3 msvc2022_64）
"E:\CMake\bin\cmake.exe" -S . -B build -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64
:: 构建
"E:\CMake\bin\cmake.exe" --build build --config Release --target SudoNative SnSmoke SnUiSmoke
```

- 产物：`build\bin\Release\SudoNative.exe`（驱动在 `build\bin\Release\kernel\`）。
- 要求：Windows 10 1809+ / 11 x64、MSVC 2022、CMake 3.21+、Qt 6.8.3 `msvc2022_64`；
  驱动另需 WDK（未装则跳过驱动构建，主程序照常可用）。
- 冒烟：`SnSmoke.exe`（核心逻辑）与 `SnUiSmoke.exe -o build\ui_real`（9 个页面逐页渲染 + 截图）。
- 详细步骤见 [Docs/BUILD.zh.md](Docs/BUILD.zh.md)，验收项见 [Docs/ACCEPTANCE.zh.md](Docs/ACCEPTANCE.zh.md)。

## 目录

```
Core/        进程 / 内存 / 网络 / 注册表 / 驱动 / 调试 / 监控等原生能力
UI/          Qt 页面、自绘控件（ChartWidget / Sparkline / HexEditView）、主题、对话框
Driver/      可选内核组件：SudoNativeCore、SnStable、SnFlow、SnCapture
Docs/        需求、警告、法律、第三方许可、构建、内核、验收（英文为默认 `X.md`，中文为 `X.zh.md`）
Tests/       SnSmoke（核心）与 SnUiSmoke（界面）
res/         manifest、图标（icon.ico）、版本资源
```

## 技术要点

- C++17 + Win32 + Qt 6 Widgets（LGPLv3，动态链接，见 [Docs/THIRD_PARTY_NOTICES.zh.md](Docs/THIRD_PARTY_NOTICES.zh.md)）。
- 采样在独立线程；无权限的数据显示「拒绝访问」，绝不伪造 0。
- 表格用模型 / 视图虚拟化；进程页是 `QTreeView` + 自定义分组模型。
- 主题：浅色 `#F5F7FA` / 暗色 `#0B1120`，主色 `#2563EB → #06B6D4`，危险 `#DC2626`；
  圆角 10px，行高 27px，无 Emoji。
- 毛玻璃：Win11 请求 DWM Mica + 圆角；Win10 降级为不透明浅色主题。

## 版本

| 版本 | 主题 |
| --- | --- |
| 0.1.0-alpha | 最高权限任务管理器 + Qt 6 外壳 |
| 0.2.0-alpha | 分阶段放开用户态危险能力；Ring 0 结束进程做成可选内核组件 |
| 0.2.1-alpha | 启动向导、暗色主题、资源页细分、十六进制编辑器、内存编辑 |
| 0.3.1-Assessment | ARK 化：折叠进程树、窗口管理、注册表、文件提权、系统调试会话、内核模块 / WMI / ETW、概览折线图 |
| 0.3.1-Assessment（阶段 A/B） | 快照数据模型 + 影子对比页：只读基线采集并存为带版本号的 JSONL，支持当前 vs 基线对比进程 / 服务 / 启动项 / 监听端口 / 驱动，内核视图如实说明不可用、不伪造 |
