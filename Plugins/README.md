# Plugin system (skeleton)

> English (default) · 中文: [README.zh.md](README.zh.md)

v0.1.0-alpha **loads no plugins**. This directory holds only the interface definition and the policy;
it is a reserved skeleton.

## Policy

| Rule | Description |
| --- | --- |
| Disabled by default | The host does not scan the directory on startup and does not accept CLI `--plugin` |
| Risk-level whitelist | Only `RiskLevel::ReadOnly` may be loaded (the loader is not opened in v0.1) |
| No high-risk exposure | Injection, memory writing and driver loading are not the plugin interface's job |
| ABI match | Plugins must be built with the same MSVC toolset, x64, and a matching `abiVersion` |
| Failure isolation | A future loader only logs and skips a failing plugin; host startup is unaffected |
| Trusted origin | Only DLLs the user placed explicitly and whose origin is known are loaded |

## Interface

See `PluginApi.h`:

- `Sn::Plugin::PluginInfo`: name, version, author, risk level
- `Sn::Plugin::RiskLevel`: ReadOnly / Diagnostics / Privileged / Dangerous
- Exported symbol: `SnGetPluginInfo`

## Roadmap

1. v0.2: read-only plugin loader (explicit path + risk-level check + optional signature check)
2. v0.3: diagnostic plugins (read-only, through the same Core sampling interfaces)
3. Any high-risk capability must pass an independent security review and explicit authorization, and
   is never enabled by default with a release
