# ess-win7-agent (x86 / Win7 32位版)

Win7 32 位专用包。**纯 C++ / Win32，零运行时依赖**，无需 Python / Node / Rust / VC 运行库。

## 架构

```
ess-agent.exe (普通权限) ──命名管道──> ess-elevator.exe (SYSTEM 权限)
```

- 主程序建管道服务端，调节器用 NSudo（x86）或临时服务以高权限连上来
- 所有 shell / 文件操作都由调节器执行

## 使用

1. 解压到 `C:\ess-win7-agent\`（普通目录）
2. 改 `config.toml` 的 `api_key`
3. 双击 `ess-agent.exe`（或 `deploy-check.bat` 自检）

## 工具

`shell` / `read_file` / `write_file` / `edit_file` / `list_dir` / `grep` / `glob`

## 提权

`elevation_mode`：`T`=TrustedInstaller  `S`=System  `E`=Administrators
本包已内置 32 位 `NSudoLC_x86.exe`（同时放了 `NSudoLC.exe` 兼容名）

## 注意

- NSudo 常被 Defender 误报，加白即可
- Win7 开 UAC 时首次启动弹一次确认
- `ess-debug.log` 记录提权尝试步骤与错误码
