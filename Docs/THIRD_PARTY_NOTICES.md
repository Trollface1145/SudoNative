# Third-party notices

> 中文: [THIRD_PARTY_NOTICES.zh.md](THIRD_PARTY_NOTICES.zh.md)

## Qt 6

- Components: Qt 6 Widgets / Qt 6 Core (version 6.8.3, msvc2022_64)
- Licence: **GNU Lesser General Public License v3 (LGPLv3)**
- Website: https://www.qt.io/
- Licence text: https://www.gnu.org/licenses/lgpl-3.0.html

### How compliance is achieved

1. **Dynamic linking**: `SudoNative.exe` links Qt through `Qt6Core.dll` / `Qt6Gui.dll` /
   `Qt6Widgets.dll`. No static linking, no modification of Qt sources.
2. **Replaceability**: any compatible Qt DLL of the same version (self-built or official) can replace
   the ones next to the executable and the program still runs, satisfying the LGPLv3 §4 relinking
   requirement.
3. **Notice retention**: this file is distributed with the program; Qt copyright and licence
   information is left untouched.

### Qt DLLs shipped with a distribution

`build.bat` uses `windeployqt` to copy the following next to the executable:

- Qt6Core.dll
- Qt6Gui.dll
- Qt6Widgets.dll
- the platform plugin `platforms/qwindows.dll` plus the MSVC runtime that `windeployqt` deems necessary

If you redistribute the program, keep these DLLs together with the `Docs/` directory.

## Microsoft Visual C++ runtime

- Component: MSVC 2022 x64 redistributable (pulled in by the Qt build and `windeployqt`)
- Licence: Microsoft redistributable component terms

## Windows API

Only documented operating-system APIs are used (kernel32 / psapi / advapi32 / iphlpapi / dwmapi /
shell32 / wbemuuid / dxgi, and the WDK for the optional drivers). No third-party closed-source library,
no bundled third-party kernel driver.
