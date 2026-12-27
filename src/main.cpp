// main.cpp — 主程序（普通权限）：读配置 → 起调节器 → 跑 agent 循环
#include <windows.h>
#include <cstdio>
#include <string>
#include <iostream>
#include <vector>
#include "config.hpp"
#include "elevator_client.hpp"
#include "agent.hpp"

// 找 NSudo：优先 config 给的路径，其次 vendor\NSudo（按系统位数选 x86/x64），再其次 PATH
static std::string resolve_nsudo(const std::string& configured, const std::string& exe_dir) {
    std::vector<std::string> cands;
    if (!configured.empty()) {
        bool absolute = configured.find(':') != std::string::npos;
        cands.push_back(absolute ? configured : exe_dir + "\\" + configured);
    }

    // 64 位系统用 x64 版，32 位系统用 x86 版；找不到再退回另一个
    BOOL isWow64 = FALSE;
    IsWow64Process(GetCurrentProcess(), &isWow64);
    bool is64 = sizeof(void*) == 8 || isWow64;

    const char* x64_names[] = { "NSudoLC.exe", "NSudo.exe", "NSudoLC_x64.exe" };
    const char* x86_names[] = { "NSudoLC_x86.exe", "NSudoLC_Win32.exe", "NSudoWin32.exe" };

    auto add_set = [&](const char* names[], int n) {
        for (int i = 0; i < n; ++i) {
            cands.push_back(exe_dir + "\\vendor\\NSudo\\" + names[i]);
        }
    };
    if (is64) { add_set(x64_names, 3); add_set(x86_names, 3); }
    else      { add_set(x86_names, 3); add_set(x64_names, 3); }

    cands.push_back(exe_dir + "\\NSudoLC.exe");
    cands.push_back(exe_dir + "\\NSudo.exe");
    cands.push_back("NSudoLC.exe");
    cands.push_back("NSudo.exe");
    for (auto& c : cands) {
        if (GetFileAttributesA(c.c_str()) != INVALID_FILE_ATTRIBUTES) return c;
    }
    return "";
}

// GBK -> UTF-8（Win7 中文系统 cmd 输出是 CP936）
static std::string gbk_to_utf8(const std::string& in) {
    if (in.empty()) return in;
    int n = MultiByteToWideChar(936, 0, in.c_str(), (int)in.size(), nullptr, 0);
    if (n <= 0) return in;
    std::wstring w(n, 0);
    MultiByteToWideChar(936, 0, in.c_str(), (int)in.size(), &w[0], n);
    int m = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), n, nullptr, 0, nullptr, nullptr);
    if (m <= 0) return in;
    std::string out(m, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), n, &out[0], m, nullptr, nullptr);
    return out;
}

// ANSI(CP_ACP) -> UTF-8（命令行参数在中文系统上是 GBK）
static std::string ansi_to_utf8(const std::string& in) {
    if (in.empty()) return in;
    int n = MultiByteToWideChar(GetACP(), 0, in.c_str(), (int)in.size(), nullptr, 0);
    if (n <= 0) return in;
    std::wstring w(n, 0);
    MultiByteToWideChar(GetACP(), 0, in.c_str(), (int)in.size(), &w[0], n);
    int m = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), n, nullptr, 0, nullptr, nullptr);
    if (m <= 0) return in;
    std::string out(m, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), n, &out[0], m, nullptr, nullptr);
    return out;
}

static std::string current_dir() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf);
    size_t pos = p.find_last_of("\\/");
    return pos == std::string::npos ? "." : p.substr(0, pos);
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);

    std::string exe_dir = current_dir();
    std::string cfg_path = exe_dir + "\\config.toml";
    bool skip_nsudo = false;
    bool selftest = false;
    std::string prompt;
    std::string effort_override;
    bool hide_think = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = ansi_to_utf8(argv[i]);
        if (a == "--config" && i + 1 < argc) { cfg_path = ansi_to_utf8(argv[++i]); continue; }
        if (a == "--no-nsudo") { skip_nsudo = true; continue; }
        if (a == "--selftest") { selftest = true; continue; }
        if (a == "--prompt" && i + 1 < argc) { prompt = ansi_to_utf8(argv[++i]); continue; }
        if (a == "--effort" && i + 1 < argc) { effort_override = ansi_to_utf8(argv[++i]); continue; }
        if (a == "--hide-think") { hide_think = true; continue; }
        if (!a.empty() && a[0] != '-') {
            if (!prompt.empty()) prompt += " ";
            prompt += a;
        }
    }

    Config cfg;
    if (!load_config(cfg_path, cfg)) {
        std::printf("[ess] 读不到配置: %s\n", cfg_path.c_str());
        return 1;
    }
    if (trim(cfg.api_key).empty()) {
        std::printf("[ess] config.toml 里 api_key 是空的\n");
        return 1;
    }

    if (!effort_override.empty()) cfg.reasoning_effort = effort_override;
    if (hide_think) cfg.show_reasoning = false;

    // 管道名：唯一，按进程号
    std::string pipe = "ess-elevator-";
    pipe += cfg.pipe_suffix.empty() ? std::to_string((long)GetCurrentProcessId()) : cfg.pipe_suffix;

    std::string nsudo = skip_nsudo ? "" : resolve_nsudo(cfg.nsudo_path, exe_dir);
    std::string elev = cfg.elevator_path;
    if (elev.find(':') == std::string::npos) elev = exe_dir + "\\" + elev;

    std::printf("[ess] 启动调节器 (mode=%s, nsudo=%s) ...\n",
                cfg.elevation_mode.c_str(),
                nsudo.empty() ? "跳过" : nsudo.c_str());
    if (!ess::start_elevator(nsudo, elev, cfg.elevation_mode, pipe, exe_dir)) {
        std::printf("[ess] 启动失败：调节器没能连上管道（%s）\n", elev.c_str());
        return 1;
    }
    std::printf("[ess] 调节器已连接（提权路径: %s）\n", ess::last_elevation_mode());

    // 连接后自检：确认调节器实际身份
    {
        std::string o, e, err; int code = -1;
        if (ess::run_remote("whoami", o, e, &code, err)) {
            std::string who = trim(gbk_to_utf8(o));
            std::printf("[ess] 调节器身份: %s\n", who.c_str());
        }
    }

    ess::agent_init(cfg, exe_dir);

    // 工具自检：不经 LLM，直接验证调节器的各项 op
    if (selftest) {
        using mj::Value;
        auto dump = [](const char* tag, const std::string& s, size_t n = 200) {
            std::string t = s;
            if (t.size() > n) t = t.substr(0, n) + "...";
            std::printf("\n[%s]\n%s\n", tag, t.c_str());
        };
        { std::string o, e, err; int code = -1;
          ess::run_remote("whoami", o, e, &code, err);
          dump("shell whoami", trim(gbk_to_utf8(o))); }
        { Value p = Value::make_object(); p["path"] = Value(exe_dir); ess::RemoteResult r;
          ess::remote_call("list", p, r); dump("list_dir", r.out); }
        { Value p = Value::make_object(); p["path"] = Value(exe_dir + "\\README.md"); p["max_bytes"] = Value(120); ess::RemoteResult r;
          ess::remote_call("read", p, r); dump("read_file", r.out); }
        { Value p = Value::make_object(); p["path"] = Value(exe_dir); p["pattern"] = Value("*.md"); ess::RemoteResult r;
          ess::remote_call("glob", p, r); dump("glob", r.out); }
        { Value p = Value::make_object(); p["path"] = Value(exe_dir); p["pattern"] = Value("NSudo"); ess::RemoteResult r;
          ess::remote_call("grep", p, r); dump("grep", r.out); }
        { std::string tmp = exe_dir + "\\_selftest.txt";
          Value p = Value::make_object(); p["path"] = Value(tmp); p["content"] = Value("selftest-content-123"); ess::RemoteResult r;
          ess::remote_call("write", p, r);
          std::printf("\n[write_file]\nok=%d err=%s\n", (int)r.ok, r.error.c_str());
          Value rp = Value::make_object(); rp["path"] = Value(tmp); ess::RemoteResult rr;
          ess::remote_call("read", rp, rr); dump("read back", rr.out);
          DeleteFileA(tmp.c_str()); }
        ess::stop_elevator();
        return 0;
    }

    if (!prompt.empty()) {
        std::string r = ess::agent_ask(prompt);
        std::printf("\n%s\n", r.c_str());
        ess::stop_elevator();
        return 0;
    }

    std::printf("\n[ess] 输入任务描述（空行退出，reset 清空对话）\n");
    for (;;) {
        std::printf("you> ");
        std::fflush(stdout);
        std::string line;
        if (!std::getline(std::cin, line)) break;
        line = trim(line);
        if (line.empty()) break;
        if (line == "reset" || line == "/reset") { ess::agent_reset(); std::printf("[ess] 已清空对话\n"); continue; }
        if (line == "exit" || line == "quit") break;

        std::string r = ess::agent_ask(line);
        std::printf("\n%s\n\n", r.c_str());
    }

    ess::stop_elevator();
    return 0;
}
