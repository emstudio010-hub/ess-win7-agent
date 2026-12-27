// config.hpp — 极简 INI/TOML 风格配置读取（无第三方依赖）
#pragma once
#include <string>
#include <fstream>
#include <algorithm>

struct Config {
    std::string api_key;
    std::string base_url = "https://api.openai.com/v1";
    std::string model = "gpt-4o-mini";
    std::string elevation_mode = "T"; // 旧配置兼容字段，不改变运行身份
    std::string nsudo_path = "vendor\\NSudo\\NSudoLC.exe";
    std::string elevator_path = "ess-elevator.exe";
    std::string pipe_suffix;
    std::string system_prompt;    // 可选：自定义系统提示
    int max_turns = 40;           // 单轮任务里最多多少次 LLM 往返
    std::string reasoning_effort; // 思考强度：low / medium / high（留空不发）
    bool show_reasoning = true;   // 是否显示请求进度
};

inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// 解析 "key = value" 行，支持引号包裹的值，忽略 # 注释与空行
inline bool load_config(const std::wstring& path, Config& cfg) {
    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file)
        return false;
    std::string line;
    while (std::getline(file, line)) {
        if (line.compare(0, 3, "\xef\xbb\xbf") == 0)
            line.erase(0, 3);
        char quote = 0;
        for (size_t i = 0; i < line.size(); ++i) {
            char c = line[i];
            if (!quote && c == '#') {
                line.resize(i);
                break;
            }
            if (quote == '"' && c == '\\') {
                ++i;
                continue;
            }
            if (quote && c == quote)
                quote = 0;
            else if (!quote && (c == '"' || c == 39))
                quote = c;
        }
        std::string s = trim(line);
        if (s.empty() || s[0] == '#' || s[0] == '[')
            continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos)
            continue;
        std::string k = trim(s.substr(0, eq));
        std::string v = trim(s.substr(eq + 1));
        if (v.size() >= 2 &&
            ((v.front() == '"' && v.back() == '"') || (v.front() == '\'' && v.back() == '\''))) {
            bool basic = v[0] == '"';
            v = v.substr(1, v.size() - 2);
            if (basic) {
                std::string decoded;
                for (size_t i = 0; i < v.size(); ++i) {
                    if (v[i] == '\\' && i + 1 < v.size() && (v[i + 1] == '\\' || v[i + 1] == '"'))
                        ++i;
                    decoded.push_back(v[i]);
                }
                v.swap(decoded);
            }
        }

        if (k == "api_key")
            cfg.api_key = v;
        else if (k == "base_url")
            cfg.base_url = v;
        else if (k == "model")
            cfg.model = v;
        else if (k == "elevation_mode")
            cfg.elevation_mode = v;
        else if (k == "nsudo_path")
            cfg.nsudo_path = v;
        else if (k == "elevator_path")
            cfg.elevator_path = v;
        else if (k == "pipe_suffix")
            cfg.pipe_suffix = v;
        else if (k == "system_prompt")
            cfg.system_prompt = v;
        else if (k == "max_turns")
            cfg.max_turns = atoi(v.c_str());
        else if (k == "reasoning_effort")
            cfg.reasoning_effort = v;
        else if (k == "show_reasoning") {
            cfg.show_reasoning = !(v == "false" || v == "0" || v == "no" || v == "off");
        }
    }
    if (cfg.api_key.rfind("sk-replace", 0) == 0 || cfg.api_key.rfind("sk-REPLACE", 0) == 0)
        cfg.api_key.clear();
    if (cfg.max_turns <= 0)
        cfg.max_turns = 40;
    if (cfg.max_turns > 100)
        cfg.max_turns = 100;
    return !file.bad();
}
