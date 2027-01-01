# SudoNative V2.2 修正说明

> English (default): [REQUIREMENTS_V22.md](REQUIREMENTS_V22.md)


对应版本：0.2.1-alpha。本轮按用户追加的 5 条修正（编号 0–4）逐条落地，并保留 V2 的分阶段安全边界。

## 1. 暗色模式补全

- 以前只有卡片与背景换了色，输入框、列表视图、滚动区、单选按钮仍是浅色。本轮补齐：
  `QPlainTextEdit / QTextEdit / QTextBrowser`、`QListView / QTreeView`、`QScrollArea`（含 viewport 透明）、
  `QRadioButton`（含选中蓝环）、`:disabled` 灰字，以及 `ChartWidget` 网格线改用 `Theme::border()`。
- 顶栏状态 chip（管理员 / 完全模式 / 安全模式）在深底上对比不足，暗色下单独给了一套配色：
  `ChipOk` 绿、`ChipWarn` 琥珀、`ChipDanger` 红、`ChipMuted` 灰蓝。
- 资源页全部子页、十六进制页、内存编辑对话框、进程表、启动向导均已在暗色下实机截图核对。

## 2. 主页与资源页信息量

主页新增：屏幕分辨率 / DPI / 缩放、系统目录、安装时间（注册表缺失时回退到 `kernel32.dll` 创建时间）、
提交内存（含百分比）、虚拟地址空间、页面大小 / 分配粒度、处理器频率。

资源页：

- 五个子页（CPU / GPU / 内存 / 磁盘 / 网络）全部加了折线图，120 点、1 秒一点：
  CPU 总占用 %、物理内存 %、磁盘读 / 写 MB/s、网络收 / 发 MB/s、显存用量 %。
- 每个子页套滚动区，内容再多也不会把窗口最小高度顶大（1280×768 小屏必需）。
- GPU 适配器按 LUID 与（描述 + 厂商 + 专用显存）双重去重，实机从 3 条降到 2 条
  （Intel HD 4600、Microsoft Basic Render Driver）。
- 显存用量明确标注为「本进程显存用量」（DXGI `QueryVideoMemoryInfo` 进程 0 的口径），不冒充整机占用。

## 3. 分辨率适配

- 窗口钳制改为按「可见边框」计算：`clampToScreen()` 用 `frameGeometry - size()` 求边框，再留 2 px 余量；
- 首次显示后再钳一次（`showEvent` + `QTimer::singleShot(0)`），因为原生边框要等窗口显示后才确定。
- 实机 1280×768、DPI 96 实测：客户区 1278×695，可见窗口 1280×729（可用区 1280×728），不再越界。
- 顶栏压缩：标题块最小宽 206→150，导航按钮内边距 11→8 px，权限 chip 文案缩短为「管理员 · SeDebug」
  （细节进工具提示与菜单）。

## 4. 去横幅 + 进程表信息量

- 管理员横幅彻底删除，改为顶栏「菜单 ▾」二级菜单：模式切换 / 启用 SeDebug / 提权重启 / 设置 /
  暗色 / 不透明度（75·85·100）/ 审计目录 / 关于。顶栏只保留权限 chip、模式 chip、菜单按钮。
- 进程表从 14 列扩到 25 列：PID、PPID、父进程名、进程名、路径、命令行、架构、会话 ID、完整性、
  保护（PPL）、用户名、启动时间、线程、句柄、GDI、USER、工作集、峰值工作集、私有字节、虚拟大小、
  页错误、CPU、优先级、文件说明、公司。
- 采样侧新增：`ProcessIdToSessionId`、`GetPriorityClass`、`NtQueryInformationProcess(ProcessVmCounters)`、
  `GetGuiResources`、版本信息（`GetFileVersionInfo`，按路径缓存）、PPID→进程名反查。
- 进程详细信息对话框同步扩到 23 项；进程页右键 / 危险操作菜单新增「内存查看 / 编辑…」。

## 5. 内存读取 / 枚举 / 修改（纯用户态）

新增 `UI/MemoryEditorDialog`：

- 枚举：`VirtualQueryEx` 全地址空间扫描，跳过空闲区、上限 2 万条，列出基址 / 大小 / 类型 / 状态 / 保护；
- 读取：`ReadProcessMemory` 读取选中区域前 16 KB，按 12 位偏移 + 16 字节 + ASCII 三列显示；
- 修改（v0.3.1 起改为原地编辑）：十六进制视图由 `UI/HexEditView`（`QAbstractScrollArea` 自绘）承担，
  点选字节后直接敲两位十六进制即改，`Tab` 在十六进制区 / ASCII 区之间切换，ASCII 区可直接输可打印字符，
  `Esc` 撤销当前字节；改过的字节在视图里用**黄色加粗**标出，只存在于本窗口，同时顶部提示「改动 N 字节」；
- 「保存并重载」：把改动按连续段合并成 `WriteProcessMemory` 写入目标进程 → 立即 `ReadProcessMemory` 回读整页刷新，
  并用回读内容逐字节比对，没生效（只读页 / 写时复制 / 被目标改回）的字节重新标黄，状态栏如实报告差异数；
  不再保留「编辑字节…」弹窗写法；「保存副本…」仍只导出当前页为本地 .bin，不动目标进程；
- 保护模式下「保存并重载」禁用并拒绝写入；切换区域 / 重载 / 重新枚举前若有未写入改动会先确认；
- 审计：`mem-enum` / `mem-read` / `mem-write` / `mem-save` 四类动作写入审计日志（每段连续写入单独一条）；
- 不提供内核级任意读写，也不改目标进程的页保护（不做 `VirtualProtectEx` 绕过）。

## UI 收敛

- 能进二级菜单的都进了：模式 / SeDebug / 提权 / 设置 / 主题 / 不透明度 / 审计目录 / 关于。
- 资源页的细分从「一张大卡片」改为五个子页 + 滚动区，页面之间不再互相挤高度。

## 仍未完成（下一阶段）

- 真正抓包：`SOCK_RAW + SIO_RCVALL` 的采集线程与 UI 尚未实现。
- 驱动管理：自有驱动的部署 / 启停 / 替换的可视化管理页尚未实现。
- 内核驱动 `SudoNativeCore.sys` 仍因本机无 WDK（且不允许装 C 盘）不参与构建，
  完全模式会提示「未找到 SudoNativeCore.sys」，Ring 0 结束进程不可用。

## 截图

`Docs/screenshots/`：`v22-startup-dark.png`、`v22-home-dark.png`、`v22-res-cpu-dark.png`、
`v22-res-gpu-dark.png`、`v22-res-mem-dark.png`、`v22-res-disk-dark.png`、`v22-res-net-dark.png`、
`v22-process-dark.png`、`v22-memory-editor-dark.png`。
