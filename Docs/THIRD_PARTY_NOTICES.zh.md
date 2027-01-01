# 第三方组件声明（Third-Party Notices）

> English (default): [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)


## Qt 6

- 组件：Qt 6 Widgets / Qt 6 Core（版本 6.8.3，msvc2022_64）
- 许可证：**GNU Lesser General Public License v3（LGPLv3）**
- 官网：https://www.qt.io/
- 许可文本：https://www.gnu.org/licenses/lgpl-3.0.html

### 合规方式

1. **动态链接**：SudoNative.exe 通过 `Qt6Core.dll` / `Qt6Gui.dll` / `Qt6Widgets.dll`
   动态链接 Qt，未做静态链接，也未修改 Qt 源码。
2. **可替换性**：用户可用自行编译或官方发布的同版本 Qt DLL 替换程序目录中的 DLL，
   程序仍可运行（Qt 公共 ABI 保持一致）。因此满足 LGPLv3 第 4 条「重新链接」要求。
3. **声明保留**：本文件随程序一并分发；Qt 的版权与许可信息不做任何修改。

### 分发时的 Qt DLL 清单

构建脚本 `build.bat` 使用 `windeployqt` 把下列运行库复制到 exe 同目录：

- Qt6Core.dll
- Qt6Gui.dll
- Qt6Widgets.dll
- 以及 windeployqt 判定必需的平台插件（`platforms/qwindows.dll`）与依赖的 MSVC 运行库

若自行分发，请保持这些 DLL 与 `Docs/` 目录一同提供。

## Microsoft Visual C++ 运行库

- 组件：MSVC 2022 x64 Redistributable（由 Qt 构建与 windeployqt 带入）
- 许可：Microsoft 可再分发组件条款

## Windows API

仅调用操作系统公开 API（kernel32 / psapi / advapi32 / iphlpapi / dwmapi / shell32），
不包含任何第三方闭源库，不包含内核驱动。
