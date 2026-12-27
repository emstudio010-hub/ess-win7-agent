# ess-win7-agent

基于 Codex CLI 思路重构的 Win7 便携 Agent，**纯 C++ / Win32，零运行时依赖**。
目标机不需要 Python / Node / Rust / VC 运行库，单 exe 双击即跑。

内含 LLM 对话循环（OpenAI 兼容 chat/completions）与 Codex CLI 风格工具集，
所有工具调用都由高权限「调节器」执行。

## 架构（调节器模型）

```
ess-agent.exe (普通权限，常驻)
   │  ① 建命名管道服务端  \\.\pipe\ess-elevator-<pid>
   │  ② 用 NSudo 拉起调节器（-U:T TrustedInstaller 身份）
   │  ③ LLM 对话循环：发请求 → 收 tool_calls → 执行 → 回填 → 再请求
   ▼
ess-elevator.exe (高权限，常驻，管道客户端)
   │  收到 op 就执行：shell / read / write / list / grep / glob
   └─ 结果 → 主程序 → 回填给 LLM
```

- 主程序**不碰特权**：只负责读配置、建管道、跑 LLM 循环、转发工具调用
- 调节器**纯执行**：不做策略判断，来什么 op 执行什么
- 「结束 SYSTEM 进程 / 删被锁文件 / 改注册表 / 清理顽固病毒」这类事，全走调节器

## 工具集（Codex CLI 风格）

| 工具 | 作用 |
|---|---|
| `shell` | `cmd.exe /c` 执行命令，返回退出码 + stdout + stderr |
| `read_file` | 读取文件（可限 max_bytes） |
| `write_file` | 新建 / 覆盖写文件 |
| `edit_file` | `old_string` → `new_string` 替换（可 replace_all） |
| `list_dir` | 列目录（name / DIR|FILE / size） |
| `grep` | 递归搜索文本，返回 `file:line: 内容` |
| `glob` | 按 `* ?` 通配符找文件 |

全部工具经调节器执行，即调用时已是 TrustedInstaller / SYSTEM 权限。

## 用法

```bat
:: 单次任务
ess-agent.exe --prompt "清理 SYSTEM 权限的恶意服务 xxx，并删掉 C:\Windows\Temp\xxx.exe"

:: 交互模式（多轮，reset 清空对话）
ess-agent.exe
you> 看看当前用户是谁
you> 把 C:\test\a.txt 里的 foo 改成 bar
```

其他参数：`--config <路径>`、`--no-nsudo`、`--selftest`（不经 LLM 直接验证各工具）、
`--effort low|medium|high`（覆盖思考强度）、`--hide-think`（不显示思考链）。

### 思考链显示

- 请求带 `reasoning_effort`（OpenAI 兼容）
- 响应里的 `reasoning_content` / `reasoning` / `thinking` 字段，或 content 里的 ` thinking...` 标签，
  都会以 `[思考] ... [思考结束]` 段打印出来
- 思考内容不回填进历史（避免部分服务商报错）

## 提权链路（按顺序尝试，先成功先用）

| 顺序 | 路径 | 说明 |
|---|---|---|
| 1 | `nsudo` | **Win7 主力**：NSudoLC `-U:<T/S/E> -ShowWindowMode:Hide`；UAC 下自动 `runas` |
| 2 | `service` | 建临时服务，SCM 以 SYSTEM 身份拉起调节器（Win10/11 上绕 PPL 限制） |
| 3 | `ti` | 启动 TrustedInstaller 服务，取其进程 token |
| 4 | `lsass` | 复制 lsass（SYSTEM）token |
| 5 | `system-token` | 枚举任意可打开的 SYSTEM token |
| 6 | `direct` | 不提权直起（调试用） |

启动后打印：`[ess] 调节器已连接（提权路径: nsudo）` 与 `[ess] 调节器身份: ...`。

## 配置

```toml
api_key = "sk-..."                 # 改成你自己的
base_url = "https://api.openai.com/v1"
model = "gpt-4o-mini"
elevation_mode = "T"               # T=TrustedInstaller  S=System  E=Administrators
nsudo_path = "vendor\\NSudo\\NSudoLC.exe"
elevator_path = "ess-elevator.exe"
pipe_suffix = ""
max_turns = 40                     # 单轮任务最多 LLM 往返次数
reasoning_effort = "medium"        # 思考强度：low / medium / high（留空不发）
show_reasoning = true              # 是否显示思考链
```

## 文件

| 文件 | 说明 |
|---|---|
| `ess-agent.exe` | 主程序（普通权限）：LLM 循环 + 工具定义 + 管道服务端 |
| `ess-elevator.exe` | 调节器（高权限）：执行 shell / 文件操作 |
| `config.toml` | 配置 |
| `vendor/NSudo/NSudoLC.exe` | NSudo（已随包） |
| `common/json.hpp` | 极简 JSON（两边共用） |
| `src/` | 主程序源码（main / agent / http / elevator_client / config） |
| `elevator/` | 调节器源码 |
| `build.bat` | MSVC 编译 |
| `deploy-check.bat` | 部署自检 |

## 兼容性

- Win7 SP1 x64（PE 头 OS/子系统版本 6.1；依赖仅 `KERNEL32.dll` + `WINHTTP.dll` + `ADVAPI32.dll` + `SHELL32.dll` + `SHLWAPI.dll`，均为系统自带）
- 中文：命令行参数自动 GBK→UTF-8，cmd 输出 GBK→UTF-8，JSON 全程 UTF-8
- 若目标机是 x86：`build.bat` 里 `vcvars64.bat` 改 `vcvars32.bat` 重编

## 注意

- NSudo 常被 Defender 误报，需加白
- 未签名 exe 首次运行可能被 SmartScreen 拦，加白即可
- Win7 开 UAC 时首次启动弹一次 UAC 确认
- 新版 Windows（Win11 24H2+）lsass/TrustedInstaller 为 PPL 保护，前几条提权路径会失败并退到 `direct`（预期行为）
- 同目录 `ess-debug.log` 记录每次提权尝试的步骤与错误码

