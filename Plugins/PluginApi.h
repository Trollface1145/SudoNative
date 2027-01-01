#pragma once

// SudoNative 插件骨架（v0.1.0-alpha）
//
// 设计原则：
// 1. 插件默认**不加载**。宿主启动时不扫描任何目录，也不接受命令行传入的 DLL。
// 2. 高危能力（内存写入、线程注入、驱动加载）不通过插件接口暴露，
//    后续版本即使开放也必须先通过「风险等级 + 用户显式授权」双重校验。
// 3. 插件必须与宿主使用同一 MSVC 工具集与 x64 架构编译，ABI 保持一致。

#include <cstdint>

namespace Sn {
namespace Plugin {

constexpr std::uint32_t kPluginAbiVersion = 1;

// 风险等级：宿主只允许加载 ReadOnly 级别；其余等级在 v0.1.0-alpha 中一律拒绝。
enum class RiskLevel : std::uint32_t {
    ReadOnly = 0,      // 只读查询（可加载）
    Diagnostics = 1,   // 诊断增强（暂不加载）
    Privileged = 2,    // 需要额外权限（不加载）
    Dangerous = 3      // 内存写入 / 注入 / 驱动（永不隐式加载）
};

struct PluginInfo {
    std::uint32_t abiVersion = kPluginAbiVersion;
    const wchar_t* name = nullptr;
    const wchar_t* version = nullptr;
    const wchar_t* author = nullptr;
    RiskLevel riskLevel = RiskLevel::Dangerous;
};

// 宿主提供给插件的只读回调表（第一版为空，占位用）。
struct HostApi {
    std::uint32_t abiVersion = kPluginAbiVersion;
    void* reserved = nullptr;
};

} // namespace Plugin
} // namespace Sn

// 插件导出约定（第一版仅作为骨架，宿主不加载任何插件）
#define SN_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#define SN_PLUGIN_ENTRY_NAME "SnGetPluginInfo"
