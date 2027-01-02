# SudoNative V2 需求（0.2.0-alpha）

> English (default): [REQUIREMENTS_V2.md](REQUIREMENTS_V2.md)


本文件是 V2 的需求基线，来自交付要求原文。实现必须逐条对应，不得扩展到清单之外的能力。
V1 需求书已随仓库提交，见仓库根目录 [`任务.txt`](../任务.txt)；V1 已交付的基线同时以 [README](../README.zh.md) 的「版本」表与 [ACCEPTANCE.zh.md](ACCEPTANCE.zh.md) 为准。V2 在 V1 基础上**分阶段放开**危险能力，不允许一次性全开。

## 0. 全局

| 编号 | 需求 | 实现约束 |
| --- | --- | --- |
| G1 | 透明度是**控件透明度**，不是窗口透明度 | 只调整按钮 / 输入框 / 顶栏背景的 alpha；窗口本身完全合成，不再调用 `setWindowOpacity`。提示从简，只让用户知道当前状态 |
| G2 | 系统资源视图要详细 | 总览卡（CPU / 内存 / 磁盘 / 网络）+ 逐逻辑核占用条 + 内存细分（物理、提交、缓存、内核分页、非分页）+ 进程 / 线程 / 句柄 + 运行时间 |
| G3 | 右键「查看进程详细信息」 | 进程右键菜单与危险操作菜单都能打开，18 项只读详情 + 可复制全部 |
| G4 | 分辨率调整 | 调整的是本程序界面缩放与窗口尺寸（预设 1280×800 / 1440×900 / 1600×1000 / 最大化 + 自定义宽高），**不修改 Windows 显示模式**，避免黑屏与远程会话断连 |
| G5 | 启动模式 | 安全模式（只读）与完全模式（需要内核组件时才具备 Ring 0 能力）。完全模式只在本次运行有效，每次启动强制回到安全模式 |
| G6 | 设置功能 | 外观（控件不透明度、界面缩放、显示与分辨率）、采样间隔、启动模式与三个危险开关、内核组件状态与部署、审计日志入口 |

## 1. 应用瞄准镜（用户态）

| 编号 | 需求 | 实现 |
| --- | --- | --- |
| C1 | 点击后进入透明准星拾取模式，Esc 取消 | 跨全部屏幕的单个 `Qt::Tool` 透明覆盖层，画笔自绘准星与信息卡；Esc / 右键取消并提示「已取消应用瞄准镜」 |
| C2 | 拾取链路 | `GetCursorPos` → `WindowFromPoint` → `GetAncestor(GA_ROOTOWNER)` → `GetWindowThreadProcessId` |
| C3 | 处理 DPI、多显示器、UWP 代理 | 覆盖层取全部屏幕的并集矩形；按屏幕 DPI 换算；`ApplicationFrameHost` 命中后回溯真实宿主进程并在卡片标注「UWP」 |
| C4 | 显示信息 | 窗口标题、类名、PID、进程名、完整路径、完整性级别（另附降级说明） |
| C5 | 确认后只选中 PID | 只在进程表选中该 PID 并弹只读信息框，**不触发任何危险动作** |

## 2. 降低完整性级别（用户态）

| 编号 | 需求 | 实现 |
| --- | --- | --- |
| I1 | 令牌链路 | `OpenProcessToken` → `GetTokenInformation(TokenIntegrityLevel)` → `SetTokenInformation(TokenIntegrityLabel)` |
| I2 | 只允许降级 | 目标级别必须是当前级别的更低一级（高 → 中+ / 中 / 低），UID 升权一律拒绝 |
| I3 | 拒绝范围 | 自身进程、PID 0 / 4、系统关键进程（含被标记为 critical 的进程）、受保护进程（PPL） |
| I4 | 需要 SeDebugPrivilege | 未启用时明确提示先启用，不静默失败 |
| I5 | 失败显示错误 | 弹窗列出 `GetLastError` 与 `NTSTATUS` 文本 |
| I6 | 二次确认 + 审计 | 先选目标级别，再确认；审计记录原级别、目标级别、结果 |

## 3. 删除主程序

| 编号 | 需求 | 实现 |
| --- | --- | --- |
| D1 | 优先用户态删除 | `NtSetInformationFile(FileDispositionInformationEx)`，失败退 `FileDispositionInformation`，再失败退 `MoveFileExW(MOVEFILE_DELAY_UNTIL_REBOOT)` |
| D2 | 拒绝范围 | 自身进程、系统关键 / 受保护进程、Windows 保护目录（`%SystemRoot%`、`Program Files`、`Program Files (x86)`）、`\\?\` 与 `\\.\` 前缀路径 |
| D3 | 二次确认并显示风险 | 确认框显示路径、PID、执行顺序与风险（文件被占用时只会排队到重启后删除） |
| D4 | 失败给原因 | 失败弹窗给出 `GetLastError` / `NTSTATUS` |
| D5 | 不默认走内核删除 | 内核组件不提供删除文件接口 |

## 4. Ring 0 结束进程（独立阶段）

| 编号 | 需求 | 实现 |
| --- | --- | --- |
| K1 | 可选驱动 | `SudoNativeCore.sys` 为可选项，默认不构建、不部署、不加载 |
| K2 | 白名单接口 | 仅 `IOCTL_SN_TERMINATE_PROCESS`（0x800）与 `IOCTL_SN_QUERY_INFO`；请求只有 PID 一个字段 |
| K3 | 驱动内校验 | `PsLookupProcessByProcessId` → 拒绝 PID 0 / 4 / 受保护进程 / 非白名单镜像名 → `ObOpenObjectByPointer(PROCESS_TERMINATE)` → `ZwTerminateProcess`，返回 `NTSTATUS` |
| K4 | 显式开启 | 需要完全模式 + 设置里勾选「允许内核组件」+ 部署确认，三步都满足才可用 |
| K5 | 限制提示 | 界面提示测试签名、HVCI、Secure Boot 对未签名驱动的影响 |
| K6 | 禁止项 | 不做任意内核内存读写、不隐藏进程、不绕过 PatchGuard / DSE、不对抗安全软件 |

## 5. UI 与安全

| 编号 | 需求 | 实现 |
| --- | --- | --- |
| S1 | 四项动作入口 | 进程右键菜单与工具栏「危险操作」菜单都包含：应用瞄准镜、降低完整性级别、删除主程序、Ring 0 结束进程 |
| S2 | 高危操作红色描边 | `danger` 属性驱动 QSS 红色描边；默认禁用或二次确认 |
| S3 | 审计日志 | 新增 `integrity-downgrade` / `integrity-refused` / `image-delete` / `image-delete-refused` / `kernel-terminate` / `kernel-terminate-refused` / `mode-change` / `kernel-enable` / `kernel-disable` |
| S4 | 不记录敏感信息 | 审计只写时间、操作、PID、路径、结果、错误码 |
| S5 | 保持 v0.1 外观 | 浅色、蓝青主题、无 Emoji；默认控件不透明度 75% |

## 分阶段交付

1. 阶段 0：控件透明度、资源视图、进程详情、分辨率、设置、启动模式（无危险能力）。
2. 阶段 1：应用瞄准镜（只选中 PID）。
3. 阶段 2：降低完整性级别（完全模式 + 允许降低完整性级别）。
4. 阶段 3：删除主程序（完全模式 + 允许删除主程序）。
5. 阶段 4：Ring 0 结束进程（完全模式 + 允许内核组件 + 驱动已部署）。

任一阶段未开启时，对应菜单项灰显并在提示里说明缺哪一步。
