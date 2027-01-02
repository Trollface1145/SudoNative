# 构建说明（SudoNative V0.3.8-Assessment）

> English (default): [BUILD.md](BUILD.md)

## 版本标识

产物只认一个由 CMake 生成的串，别处不要手写版本：

`V<主.次.修订> Build<序号>-<YYMMDD>-Assessment[_Portable]`，例如 `V0.3.8 Build22-270102-Assessment`

| 组成 | 来源 | 覆盖方式 |
| --- | --- | --- |
| `主.次.修订` | `CMakeLists.txt` 的 `project(... VERSION ...)` | 改文件 |
| `Build<序号>` | 配置时 `git rev-list --count HEAD` | `-DSN_BUILD_NUMBER=NNN` |
| `YYMMDD` | 配置当天日期 | `-DSN_BUILD_DATE=YYMMDD` |
| `<阶段>` | `-DSN_STAGE=`（默认 `Assessment`） | `Build`、`Alpha`、`Beta`、`Assessment`、`RC`、`Preview`、`Release`，按不稳定到稳定排序；小写也认（`rc` → `RC`），其它值配置阶段直接报错 |
| `_Portable` | 仅在 `-DSN_PORTABLE=ON` 时出现（不随包附带 Qt / VC 运行库） | 该选项 |

CMake 把它写进 `build/gen/version.rc`（PE 的 `FileVersion` / `ProductVersion`），并通过
`SN_VERSION_STRING` 编译宏给启动页、"关于"、审计日志头使用。`Tools\Make-AppBundle.ps1` 的包名直接取
PE 里的串，`-Portable` 打的就是无运行库版本。

## 环境要求

| 项目 | 要求 |
| --- | --- |
| 操作系统 | Windows 10 1809+ / Windows 11（x64） |
| 编译器 | MSVC Build Tools 2022，x64 工具集（`vcvars64.bat`） |
| CMake | 3.21 及以上 |
| Qt | Qt 6.8.3 **msvc2022_64**（动态链接，勿用 mingw 版本） |
| 架构 | 仅 x64（CMake 会显式校验指针宽度） |
| WDK（可选） | Windows Driver Kit 10.0.22621，用于四个内核组件 |

## 可选：内核组件

四个内核组件默认都不构建、不部署、不加载，没有它们主程序功能完整
（相关入口灰显并说明缺什么）：

| 组件 | 作用 |
| --- | --- |
| `SudoNativeCore.sys` | 按 PID 结束进程、MSR 读写、CPU 频率快照、内核删除文件 |
| `SnStable.sys` | 内核压力源（非分页池批量分配 / 自旋锁竞争） |
| `SnCapture.sys` | WFP 抓包 |
| `SnFlow.sys` | 按协议 + 目标端口阻断流量 |

CMake 提供开关 `SN_BUILD_DRIVER`（默认 ON），配置阶段会探测 WDK 的 `km\wdm.h`：

- 找到 WDK：正常编译，产物自动复制到 `build\bin\Release\kernel\`；
- 找不到：打印「未检测到 WDK 的 km 目录，跳过内核驱动构建」，主程序与冒烟测试照常构建。

也可以把别处用 WDK 编好的 `.sys` 放进主程序目录或 `kernel\` 子目录，主程序会自动找。
接口与限制见 [KERNEL.zh.md](KERNEL.zh.md)。

## 一键构建

```bat
build.bat
```

脚本依次执行：

1. 自动定位 Qt（默认搜索 `D:\Qt_Famework\6.8.3\msvc2022_64`，可用环境变量 `QT_ROOT` 覆盖）
2. 从 `vswhere` 找到 VS 2022 Build Tools 并 `call vcvars64.bat`
3. `cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH=<Qt>`
4. `cmake --build build --config Release --parallel`
5. `windeployqt` 把 Qt DLL 部署到 `build\bin\Release\`

调试版：`build.bat debug`；清理重建：`build.bat clean`。

脚本内提示信息为纯 ASCII（避免不同控制台代码页把中文命令行拆坏），中文说明以本文件为准。

## CMake Presets

```bat
set QT_ROOT=D:\Qt_Famework\6.8.3\msvc2022_64
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release --output-on-failure
```

## 手动构建（本仓库实际使用的方式）

```bat
:: 先关掉正在运行的 SudoNative.exe，否则链接报 LNK1104（文件被占用）
"E:\CMake\bin\cmake.exe" -S D:\SudoNative -B D:\SudoNative\build -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_PREFIX_PATH=D:\Qt_Famework\6.8.3\msvc2022_64
"E:\CMake\bin\cmake.exe" --build D:\SudoNative\build --config Release ^
    --target SudoNative SnSmoke SnUiSmoke SnFaultChild
```

新增 `.cpp` 后必须重跑 configure，因为源文件清单写在 `CMakeLists.txt` 里。

## 运行

```bat
build\bin\Release\SudoNative.exe
```

首次运行会显示使用警告，确认后写入 `%APPDATA%\SudoNative\SudoNative.ini`
（`legal/warningAccepted=true`）。

启动顺序：`启动菜单`（界面缩放 / 窗口尺寸 / 主题 / 保护模式 or 完全模式）→ `启动页（约 0.7 秒）`
→ `主界面`。

- 普通权限启动：只查看基础进程信息，不请求 UAC。
- 点击「以管理员重启」→ 应用内确认 → 系统 UAC → 管理员实例。
- 管理员实例启动后仍在安全模式（只读）；横幅提供「启用 SeDebug」与「进入完全模式」，
  进入完全模式需确认，且只在本次运行有效，重启后回到安全模式。
- 完全模式下所有处置能力默认可用，但每个动作仍有确认框与审计记录。

## 冒烟测试

```bat
:: 核心逻辑（需要 Qt 的 bin 在 PATH 里）
set PATH=D:\Qt_Famework\6.8.3\msvc2022_64\bin;%PATH%
build\Release\SnSmoke.exe

:: 界面：逐页渲染并截图
set QT_PLUGIN_PATH=D:\Qt_Famework\6.8.3\msvc2022_64\plugins
set QT_QPA_PLATFORM=windows
build\bin\Release\SnUiSmoke.exe -light -o build\ui_real
build\bin\Release\SnUiSmoke.exe -dark  -o build\ui_dark
```

`SnSmoke` 覆盖：权限查询、系统信息、进程采样、保护规则、进程树顺序、审计日志、只读查询
（驱动 / TCP）、NTSTATUS 文本、完整性 SID 映射、Windows 保护目录判定、瞄准镜窗口解析、
内核组件路径、资源采样（CPU / 内存 / 磁盘 / 网络）、设置文件路径、持续调试会话、
内核模块与类型、WMI、ETW。

`SnUiSmoke` 逐页渲染 15 个页面，注入假进程样本验证分组树，验证窗口页缩略图「默认收起 → 点开 →
再收起」且选中窗口不崩，输出 `page_0..page_14.png`。第 12 / 13 / 14 页还会真跑一遍：一次故障注入、
一次系统体检、一次规则评估，分别存成 `page_12_filled.png` / `page_13_filled.png` /
`page_14_filled.png`。退出码 = 失败页面数（0 为全部通过）。

`SnFaultChild`（`Tools/fault_child.cpp`）是「故障闭环」用的纯 Win32 子进程，产物在
`build\bin\Release\SnFaultChild.exe`；缺它时故障页会禁用运行按钮并写明这个目标名。

## 目录结构

```
SudoNative/
├─ Core/        进程枚举与采样、权限、审计、系统信息、原生 API、完整性、文件删除、内核链路、设置
├─ UI/          Qt 主窗口、导航、模型/代理、自绘曲线、页面、瞄准镜、危险动作对话框、设置、主题
├─ Driver/      可选内核组件 SudoNativeCore（WDM，默认不构建）
├─ Plugins/     插件骨架（默认不加载，高危能力不开放）
├─ Docs/        需求、警告、法律、第三方许可、构建、内核组件、验收
├─ Tests/       冒烟测试
├─ res/         manifest（asInvoker）、版本资源
├─ CMakeLists.txt / CMakePresets.json / build.bat
```

## 常见问题

**CMake 找不到 Qt6**
设置 `QT_ROOT` 指向 `...\6.8.3\msvc2022_64`，或删除 `build/` 后重跑 `build.bat`。
mingw 版 Qt 与 MSVC 不兼容（ABI 不同），必须用 `msvc2022_64`。

**运行时报缺少 Qt6Core.dll**
执行 `windeployqt build\bin\Release\SudoNative.exe`，或临时把 Qt 的 `bin` 加入 PATH。

**结束进程提示「拒绝访问」**
普通权限下对系统进程无权限，属预期行为；管理员 + SeDebugPrivilege 后可读取更多信息。
受保护进程（PPL）与系统关键进程始终会被拒绝，这是安全设计。

**内核组件显示「不可用（未部署）」**
本机未安装 WDK 时属于预期：配置阶段跳过了驱动构建。需要 Ring 0 能力时，用装有 WDK 的机器
按 [KERNEL.zh.md](KERNEL.zh.md) 构建 `SudoNativeCore.sys`，放到程序目录或 `kernel\` 子目录，再在
设置里勾选「允许内核组件」并部署。签名、Secure Boot 与 HVCI 的限制同样适用。
