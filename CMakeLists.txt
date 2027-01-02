cmake_minimum_required(VERSION 3.21)

project(SudoNative VERSION 0.3.9 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# 版本标识（唯一口径，别处不要再手写）
#   V<主.次.修订> Build<构建序号>-<构建日期 YYMMDD>-<阶段>[_Portable]
# 例：V0.3.8 Build22-270102-Assessment
#     V0.3.8 Build22-270102-Beta_Portable   （_Portable = 不带环境库的版本）
# 构建序号默认取 git 提交数；构建日期默认取配置当天；阶段默认 Assessment；都可用 -D 覆盖。
# 阶段按"不稳定 -> 稳定"排序：Build < Alpha < Beta < Assessment < RC < Preview < Release
# ---------------------------------------------------------------------------
option(SN_PORTABLE "构建为无环境库的便携版（不随包附带 Qt / VC 运行库）" OFF)
set(SN_BUILD_DATE "" CACHE STRING "构建日期覆盖，格式 YYMMDD")
set(SN_BUILD_NUMBER "" CACHE STRING "构建序号覆盖（默认取 git 提交数）")
set(SN_STAGE "Assessment" CACHE STRING "版本阶段：Build | Alpha | Beta | Assessment | RC | Preview | Release")

set(SN_STAGE_ALLOWED Build Alpha Beta Assessment RC Preview Release)
string(STRIP "${SN_STAGE}" SN_STAGE)
string(TOUPPER "${SN_STAGE}" SN_STAGE_UPPER)
set(SN_STAGE_CANON "")
foreach(stage IN LISTS SN_STAGE_ALLOWED)
    string(TOUPPER "${stage}" stage_upper)
    if(stage_upper STREQUAL SN_STAGE_UPPER)
        set(SN_STAGE_CANON "${stage}")
    endif()
endforeach()
if(NOT SN_STAGE_CANON)
    message(FATAL_ERROR "SN_STAGE='${SN_STAGE}' 不是合法阶段；可用取值：${SN_STAGE_ALLOWED}")
endif()
set(SN_STAGE "${SN_STAGE_CANON}")

if(NOT SN_BUILD_DATE)
    string(TIMESTAMP SN_BUILD_DATE "%y%m%d")
endif()

if(NOT SN_BUILD_NUMBER)
    find_program(SN_GIT_EXECUTABLE NAMES git
        HINTS
            "$ENV{SN_GIT}"
            "$ENV{ProgramFiles}/Git/cmd"
            "$ENV{ProgramW6432}/Git/cmd"
            "C:/Program Files/Git/cmd"
            "C:/Program Files (x86)/Git/cmd")
    set(SN_BUILD_NUMBER 0)
    if(SN_GIT_EXECUTABLE)
        execute_process(
            COMMAND "${SN_GIT_EXECUTABLE}" rev-list --count HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE SN_BUILD_NUMBER
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE SN_GIT_RESULT)
        if(NOT SN_GIT_RESULT EQUAL 0 OR NOT SN_BUILD_NUMBER MATCHES "^[0-9]+$")
            message(WARNING "取不到 git 提交数，构建序号回退为 0（可用 -DSN_BUILD_NUMBER= 指定）")
            set(SN_BUILD_NUMBER 0)
        endif()
    endif()
endif()

set(SN_VERSION_DISPLAY "V${PROJECT_VERSION} Build${SN_BUILD_NUMBER}-${SN_BUILD_DATE}-${SN_STAGE}")
if(SN_PORTABLE)
    string(APPEND SN_VERSION_DISPLAY "_Portable")
endif()
message(STATUS "SudoNative 版本标识：${SN_VERSION_DISPLAY}")

# PE 版本资源（FILEVERSION / ProductVersion）跟运行时显示保持同一串
set(SN_FILEVER_COMMAS "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
set(SN_FILEVER_DOTTED "${PROJECT_VERSION}.0")
configure_file(res/version.rc.in "${CMAKE_BINARY_DIR}/gen/version.rc" @ONLY)

# ---------------------------------------------------------------------------
# SudoNative (Sn) v${PROJECT_VERSION}-Assessment
# Windows 原生调试/诊断工具箱 —— V2：分阶段放开危险能力 + 详细资源视图
# 构建要求：MSVC Build Tools 2022 x64 + Qt 6 Widgets (msvc2022_64, 动态链接)
# 可选：Windows Driver Kit（仅用于构建 Driver/SudoNativeCore 内核组件）
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(NOT WIN32)
    message(FATAL_ERROR "SudoNative 仅支持 Windows 构建。")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "SudoNative 仅支持 x64 构建（当前指针宽度不是 8 字节）。")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network)

set(SN_CORE_SOURCES
    Core/Types.h
    Core/Types.cpp
    Core/AuditLog.h
    Core/AuditLog.cpp
    Core/Privilege.h
    Core/Privilege.cpp
    Core/SystemInfo.h
    Core/SystemInfo.cpp
    Core/ProcessSampler.h
    Core/ProcessSampler.cpp
    Core/ProcessActions.h
    Core/ProcessActions.cpp
    Core/ReadOnlyQueries.h
    Core/ReadOnlyQueries.cpp
    Core/Settings.h
    Core/Settings.cpp
    Core/Personalization.h
    Core/Personalization.cpp
    Core/Language.h
    Core/Language.cpp
    Core/NativeApi.h
    Core/NativeApi.cpp
    Core/GpuMetrics.h
    Core/GpuMetrics.cpp
    Core/SystemMetrics.h
    Core/SystemMetrics.cpp
    Core/IntegrityActions.h
    Core/IntegrityActions.cpp
    Core/FileActions.h
    Core/FileActions.cpp
    Core/FilePrivilege.h
    Core/FilePrivilege.cpp
    Core/KernelLink.h
    Core/KernelLink.cpp
    Core/WindowTarget.h
    Core/WindowTarget.cpp
    Core/HardwareInfo.h
    Core/HardwareInfo.cpp
    Core/SignatureCheck.h
    Core/SignatureCheck.cpp
    Core/LaunchHelper.h
    Core/LaunchHelper.cpp
    Core/WindowManager.h
    Core/WindowManager.cpp
    Core/RegistryBrowser.h
    Core/RegistryBrowser.cpp
    Core/ShellMenu.h
    Core/ShellMenu.cpp
    Core/ActionPolicy.h
    Core/ProcessDebug.h
    Core/ProcessDebug.cpp
    Core/ProcessIntrospect.h
    Core/ProcessIntrospect.cpp
    Core/NetExtra.h
    Core/NetExtra.cpp
    Core/PacketCapture.h
    Core/PacketCapture.cpp
    Core/FlowBlock.h
    Core/FlowBlock.cpp
    Core/KernelMonitor.h
    Core/KernelMonitor.cpp
    Core/DebugSession.h
    Core/DebugSession.cpp
    Core/Injection.h
    Core/Injection.cpp
    Core/RemoteHook.h
    Core/RemoteHook.cpp
    Core/DriverHost.h
    Core/DriverHost.cpp
    Core/Snapshot.h
    Core/Snapshot.cpp
    Core/ShadowDiff.h
    Core/ShadowDiff.cpp
    Core/Inspector.h
    Core/Inspector.cpp
    Core/SnTrace.h
    Core/SnTrace.cpp
    Core/NmfReport.h
    Core/NmfReport.cpp
    Core/SystemCheck.h
    Core/SystemCheck.cpp
    Core/Rules.h
    Core/Rules.cpp
)

set(SN_UI_SOURCES
    UI/Theme.h
    UI/Theme.cpp
    UI/GlassHelper.h
    UI/GlassHelper.cpp
    UI/NavBar.h
    UI/NavBar.cpp
    UI/ChartWidget.h
    UI/ChartWidget.cpp
    UI/ProcessTableModel.h
    UI/ProcessTableModel.cpp
    UI/ProcessGroupModel.h
    UI/ProcessGroupModel.cpp
    UI/ProcessFilterProxy.h
    UI/ProcessFilterProxy.cpp
    UI/Dialogs.h
    UI/Dialogs.cpp
    UI/DangerDialogs.h
    UI/DangerDialogs.cpp
    UI/HomePage.h
    UI/HomePage.cpp
    UI/ResourcePage.h
    UI/ResourcePage.cpp
    UI/ProcessPage.h
    UI/ProcessPage.cpp
    UI/ProcessDetailDialog.h
    UI/ProcessDetailDialog.cpp
    UI/MemoryEditorDialog.h
    UI/MemoryEditorDialog.cpp
    UI/HexEditView.h
    UI/HexEditView.cpp
    UI/Sparkline.h
    UI/Sparkline.cpp
    UI/CrosshairPicker.h
    UI/CrosshairPicker.cpp
    UI/ResolutionDialog.h
    UI/ResolutionDialog.cpp
    UI/HexEditorPage.h
    UI/HexEditorPage.cpp
    UI/EditorPage.h
    UI/EditorPage.cpp
    UI/ShadowDiffPage.h
    UI/ShadowDiffPage.cpp
    UI/InspectorPage.h
    UI/InspectorPage.cpp
    UI/SnTracePage.h
    UI/SnTracePage.cpp
    UI/NmfPage.h
    UI/NmfPage.cpp
    UI/SystemCheckPage.h
    UI/SystemCheckPage.cpp
    UI/RulesPage.h
    UI/RulesPage.cpp
    UI/StartupDialog.h
    UI/StartupDialog.cpp
    UI/SettingsDialog.h
    UI/SettingsDialog.cpp
    UI/PersonalizePage.h
    UI/PersonalizePage.cpp
    UI/ColorPickerDialog.h
    UI/ColorPickerDialog.cpp
    UI/SplashView.h
    UI/SplashView.cpp
    UI/UiText.cpp
    UI/QuickChips.h
    UI/QuickChips.cpp
    UI/BackdropLayer.h
    UI/BackdropLayer.cpp
    UI/ReadOnlyPages.h
    UI/ReadOnlyPages.cpp
    UI/ToolsPages.h
    UI/ToolsPages.cpp
    UI/GearboxDialog.h
    UI/GearboxDialog.cpp
    UI/MainWindow.h
    UI/MainWindow.cpp
    main.cpp
)

add_executable(SudoNative WIN32
    ${SN_CORE_SOURCES}
    ${SN_UI_SOURCES}
    res/app.rc
    res/app.qrc
    ${CMAKE_BINARY_DIR}/gen/version.rc
)

target_include_directories(SudoNative PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_compile_definitions(SudoNative PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A000000
    SN_VERSION_STRING="${SN_VERSION_DISPLAY}"
)

target_link_libraries(SudoNative PRIVATE
    Qt6::Widgets
    Qt6::Network
    psapi
    advapi32
    shell32
    dwmapi
    iphlpapi
    ws2_32
    user32
    ole32
    dxgi
    version
    wintrust
    crypt32
    bcrypt
    powrprof
    fwpuclnt
)

if(MSVC)
    target_compile_options(SudoNative PRIVATE /W4 /permissive- /utf-8 /EHsc)
endif()

set_target_properties(SudoNative PROPERTIES
    OUTPUT_NAME "SudoNative"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# ---------------------------------------------------------------------------
# 故障实验室子进程：故意制造崩溃 / 泄漏 / 卡死，由宿主隔离观测
# ---------------------------------------------------------------------------
add_executable(SnFaultChild Tools/fault_child.cpp)
if(MSVC)
    target_compile_options(SnFaultChild PRIVATE /W4 /permissive- /utf-8)
endif()
target_compile_definitions(SnFaultChild PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A000000
)
set_target_properties(SnFaultChild PROPERTIES
    OUTPUT_NAME "SnFaultChild"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# ---------------------------------------------------------------------------
# 冒烟测试（可选）：Tests/smoke.cpp
# ---------------------------------------------------------------------------
option(SN_BUILD_TESTS "构建 SudoNative 冒烟测试" ON)
if(SN_BUILD_TESTS)
    enable_testing()
    add_executable(SnSmoke
        Tests/smoke.cpp
        Core/Types.cpp
        Core/AuditLog.cpp
        Core/Privilege.cpp
        Core/SystemInfo.cpp
        Core/ProcessSampler.cpp
        Core/ProcessActions.cpp
        Core/ReadOnlyQueries.cpp
        Core/Settings.cpp
        Core/Personalization.cpp
        Core/Language.cpp
        Core/NativeApi.cpp
        Core/SystemMetrics.cpp
        Core/IntegrityActions.cpp
        Core/FileActions.cpp
        Core/FilePrivilege.cpp
        Core/KernelLink.cpp
        Core/KernelMonitor.cpp
        Core/DebugSession.cpp
        Core/WindowTarget.cpp
        Core/NetExtra.cpp
        Core/PacketCapture.cpp
        Core/FlowBlock.cpp
        Core/Snapshot.cpp
        Core/ShadowDiff.cpp
        Core/Inspector.cpp
        Core/SnTrace.cpp
        Core/NmfReport.cpp
        Core/SystemCheck.cpp
        Core/Rules.cpp
        Core/ProcessIntrospect.cpp
        Core/RemoteHook.cpp
        Core/Injection.cpp
        Core/SignatureCheck.cpp
        Core/WindowManager.cpp
    )
    target_include_directories(SnSmoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(SnSmoke PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A000000
        SN_VERSION_STRING="${SN_VERSION_DISPLAY}"
    )
    target_link_libraries(SnSmoke PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        psapi
        advapi32
        shell32
        iphlpapi
        ws2_32
        version
        wbemuuid
        ole32
        oleaut32
        fwpuclnt
        dwmapi
    )
    if(MSVC)
        target_compile_options(SnSmoke PRIVATE /W4 /permissive- /utf-8 /EHsc)
    endif()
    add_test(NAME sn_smoke COMMAND SnSmoke)

    # 分组模型自检：不需要窗口系统，纯模型层
    add_executable(SnGroupTest
        Tests/group_model_test.cpp
        Core/Types.cpp
        Core/Settings.cpp
        Core/SignatureCheck.cpp
        Core/Language.cpp
        UI/Theme.cpp
        UI/ProcessTableModel.cpp
        UI/ProcessFilterProxy.cpp
        UI/ProcessGroupModel.cpp
    )
    target_include_directories(SnGroupTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(SnGroupTest PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A000000
        SN_VERSION_STRING="${SN_VERSION_DISPLAY}"
    )
    target_link_libraries(SnGroupTest PRIVATE Qt6::Gui Qt6::Core wintrust crypt32 version)
    if(MSVC)
        target_compile_options(SnGroupTest PRIVATE /W4 /permissive- /utf-8 /EHsc)
    endif()
    add_test(NAME sn_group_model COMMAND SnGroupTest)

    # UI 冒烟：离屏构造主窗口，逐页切换并抓图（只读模式，不写系统状态）
    set(SN_UI_SOURCES_NO_MAIN ${SN_UI_SOURCES})
    list(REMOVE_ITEM SN_UI_SOURCES_NO_MAIN main.cpp)
    add_executable(SnUiSmoke
        Tests/ui_smoke.cpp
        ${SN_CORE_SOURCES}
        ${SN_UI_SOURCES_NO_MAIN}
    )
    target_include_directories(SnUiSmoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(SnUiSmoke PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A000000
        SN_VERSION_STRING="${SN_VERSION_DISPLAY}"
    )
    target_link_libraries(SnUiSmoke PRIVATE
        Qt6::Widgets
        Qt6::Network
        psapi
        advapi32
        shell32
        dwmapi
        iphlpapi
        ws2_32
        user32
        ole32
        dxgi
        version
        wintrust
        crypt32
        bcrypt
        powrprof
        fwpuclnt
    )
    if(MSVC)
        target_compile_options(SnUiSmoke PRIVATE /W4 /permissive- /utf-8 /EHsc)
    endif()
    set_target_properties(SnUiSmoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
endif()

# ---------------------------------------------------------------------------
# 内核组件（可选）：Driver/SudoNativeCore/SudoNativeCore.c
# 仅当检测到 WDK 的 km 目录时才尝试构建；缺失时跳过并提示，不影响主程序。
# ---------------------------------------------------------------------------
option(SN_BUILD_DRIVER "尝试构建 SudoNativeCore 内核驱动（需要 WDK）" ON)

if(SN_BUILD_DRIVER)
    set(SN_WDK_CANDIDATES
        "$ENV{WindowsSdkDir}Include"
        "E:/WindowsKits/10/Include"
        "C:/Program Files (x86)/Windows Kits/10/Include"
        "C:/Program Files/Windows Kits/10/Include"
    )

    set(SN_WDM_INCLUDE "")
    foreach(candidate IN LISTS SN_WDK_CANDIDATES)
        if(candidate AND EXISTS "${candidate}")
            file(GLOB version_dirs LIST_DIRECTORIES true "${candidate}/10.*")
            list(SORT version_dirs COMPARE NATURAL ORDER DESCENDING)
            foreach(version_dir IN LISTS version_dirs)
                if(EXISTS "${version_dir}/km/wdm.h")
                    set(SN_WDM_INCLUDE "${version_dir}/km")
                    break()
                endif()
            endforeach()
        endif()
        if(SN_WDM_INCLUDE)
            break()
        endif()
    endforeach()

    if(NOT SN_WDM_INCLUDE)
        message(STATUS "SudoNativeCore: 未检测到 WDK 的 km 目录，跳过内核驱动构建（主程序不受影响）。")
        message(STATUS "SudoNativeCore: 安装 Windows Driver Kit 后重新配置即可生成 SudoNativeCore.sys。")
    else()
        message(STATUS "SudoNative: 使用 WDM 头文件目录 ${SN_WDM_INCLUDE}")

        # 内核库目录：<Kits>/Lib/<ver>/km/x64（由头文件目录推导，避免再写死盘符）
        string(REPLACE "/Include/" "/Lib/" SN_WDK_LIB_DIR "${SN_WDM_INCLUDE}")
        set(SN_WDK_LIB_DIR "${SN_WDK_LIB_DIR}/x64")

        # sn_add_kernel_driver(<target> <sources...> [EXTRA_LIBS lib...])
        function(sn_add_kernel_driver target)
            cmake_parse_arguments(ARG "" "" "SOURCES;EXTRA_LIBS" ${ARGN})
            add_library(${target} MODULE ${ARG_SOURCES})
            target_include_directories(${target} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}
                ${SN_WDM_INCLUDE}
            )
            target_compile_definitions(${target} PRIVATE
                _WIN32_WINNT=0x0A00
                WINVER=0x0A00
                NTDDI_VERSION=0x0A000000
                POOL_NX_OPTIN=1
                _AMD64_
                _WIN64
            )
            if(MSVC)
                target_compile_options(${target} PRIVATE /W4 /utf-8 /GS- /kernel)
                target_link_options(${target} PRIVATE /DRIVER /ENTRY:DriverEntry /SUBSYSTEM:NATIVE
                    /NODEFAULTLIB /INTEGRITYCHECK /MANIFEST:NO)
            endif()

            if(EXISTS "${SN_WDK_LIB_DIR}/ntoskrnl.lib")
                target_link_directories(${target} PRIVATE "${SN_WDK_LIB_DIR}")
                target_link_libraries(${target} PRIVATE ntoskrnl.lib BufferOverflowK.lib ${ARG_EXTRA_LIBS})
            else()
                message(STATUS "${target}: 未找到 ${SN_WDK_LIB_DIR}/ntoskrnl.lib")
            endif()

            set_target_properties(${target} PROPERTIES
                OUTPUT_NAME "${target}"
                PREFIX ""
                SUFFIX ".sys"
                OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/kernel"
                LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/kernel"
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/kernel"
                LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/kernel"
            )

            # 驱动需要可写句柄才能部署；同时复制到程序目录旁的 kernel\ 子目录
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SudoNative>/kernel"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${target}>"
                        "$<TARGET_FILE_DIR:SudoNative>/kernel/${target}.sys"
                COMMENT "复制 ${target}.sys 到程序目录 kernel\\ 子目录"
            )
        endfunction()

        sn_add_kernel_driver(SudoNativeCore
            SOURCES
                Driver/SudoNativeCore/SudoNativeCore.c
                Driver/SudoNativeCore/Public.h
                Driver/Common/SnCommon.h
        )
        message(STATUS "SudoNativeCore: 链接内核库 ${SN_WDK_LIB_DIR}")

        # 稳定性测试驱动：纯内核池 + 自旋锁压力，不需要额外内核库
        sn_add_kernel_driver(SnStable
            SOURCES
                Driver/SnStable/SnStable.c
                Driver/SnStable/SnStablePublic.h
                Driver/Common/SnCommon.h
        )

        # 流量改写（WFP 规则阻断）与流级抓包：需要 WFP 内核客户端库
        if(EXISTS "${SN_WDK_LIB_DIR}/fwpkclnt.lib")
            sn_add_kernel_driver(SnFlow
                SOURCES
                    Driver/SnFlow/SnFlow.c
                    Driver/SnFlow/SnFlowPublic.h
                    Driver/Common/SnCommon.h
                EXTRA_LIBS fwpkclnt.lib
            )
            sn_add_kernel_driver(SnCapture
                SOURCES
                    Driver/SnCapture/SnCapture.c
                    Driver/SnCapture/SnCapturePublic.h
                    Driver/Common/SnCommon.h
                EXTRA_LIBS fwpkclnt.lib
            )
        else()
            message(STATUS "SnFlow/SnCapture: 未找到 fwpkclnt.lib，跳过 WFP 驱动构建。")
        endif()
    endif()
endif()
