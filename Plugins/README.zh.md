# 插件系统（骨架）

> 中文 · English (default): [README.md](README.md)

v0.1.0-alpha **不加载任何插件**。本目录只有接口定义与策略说明，属于预留骨架。

## 策略

| 规则 | 说明 |
| --- | --- |
| 默认禁用 | 宿主启动不扫描目录，不接受命令行 `--plugin` |
| 白名单风险等级 | 只有 `RiskLevel::ReadOnly` 才允许加载（v0.1 未开放加载器） |
| 高危不暴露 | 注入、内存写入、驱动加载不属于插件接口的职责 |
| ABI 一致 | 插件必须用同一 MSVC 工具集、x64 编译，`abiVersion` 必须匹配 |
| 失败隔离 | 将来加载失败只记日志并跳过，不影响宿主启动 |
| 可信来源 | 仅加载用户明确放置且已知来源的 DLL |

## 接口

见 `PluginApi.h`：

- `Sn::Plugin::PluginInfo`：名称、版本、作者、风险等级
- `Sn::Plugin::RiskLevel`：ReadOnly / Diagnostics / Privileged / Dangerous
- 导出符号名：`SnGetPluginInfo`

## 后续版本计划

1. v0.2：只读插件加载器（显式路径 + 风险等级校验 + 签名校验可选）
2. v0.3：诊断增强插件（仅读，走同一套 Core 采样接口）
3. 任何高危能力都必须经过独立的安全评审与明确授权，不随版本默认开启
