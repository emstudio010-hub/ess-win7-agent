// agent.hpp — LLM 对话循环 + 工具集（Codex CLI 风格）
#pragma once
#include <string>
#include "config.hpp"

namespace ess {

// 初始化（读取配置、准备系统提示）
void agent_init(const Config& cfg, const std::string& workdir);

// 跑一轮完整任务：发用户消息 → LLM → 调工具 → 回填 → 直到给出最终回答
std::string agent_ask(const std::string& user_prompt);

// 清空对话历史
void agent_reset();

// 按控制台编码输出一行文本（UTF-8 输入，自动适配）
void ess_say(const std::string& utf8);

} // namespace ess
