// agent.cpp — Codex CLI 风格 agent：工具定义 + 执行 + LLM 对话循环
#include "agent.hpp"
#include "elevator_client.hpp"
#include "http.hpp"
#include "../common/json.hpp"
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

using mj::Value;

namespace ess {

// ---------------- 控制台输出（编码自适应） ----------------

void ess_say(const std::string& utf8) {
    // 控制台：WriteConsoleW（不受代码页影响，Win7 中文系统也不乱码）
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
        std::wstring w(n > 0 ? n : 0, 0);
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), &w[0], n);
        w += L"\r\n";
        DWORD written = 0;
        WriteConsoleW(h, w.c_str(), (DWORD)w.size(), &written, nullptr);
        return;
    }
    // 重定向：按系统 ANSI 代码页
    std::string out = utf8;
    if (!out.empty()) {
        int n = MultiByteToWideChar(CP_UTF8, 0, out.c_str(), (int)out.size(), nullptr, 0);
        if (n > 0) {
            std::wstring w(n, 0);
            MultiByteToWideChar(CP_UTF8, 0, out.c_str(), (int)out.size(), &w[0], n);
            int m = WideCharToMultiByte(GetACP(), 0, w.c_str(), n, nullptr, 0, nullptr, nullptr);
            if (m > 0) {
                std::string s(m, 0);
                WideCharToMultiByte(GetACP(), 0, w.c_str(), n, &s[0], m, nullptr, nullptr);
                out = s;
            }
        }
    }
    std::fputs(out.c_str(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

// ---------------- 状态 ----------------

static Config g_cfg;
static std::string g_workdir = ".";
static Value g_history = Value::make_array();

static const char* kDefaultSystemPrompt =
    "你是 ess-agent，一个运行在 Windows 上的系统管理与运维助手。\n"
    "你通过一个高权限「调节器」执行所有操作（通常为 TrustedInstaller 或 SYSTEM 权限），"
    "可以直接修复系统、清理顽固病毒/服务、改注册表、结束受保护进程等。\n"
    "\n"
    "可用工具：\n"
    "- shell：用 cmd.exe 执行命令（可指定 cwd）\n"
    "- read_file / write_file / edit_file：读写文件\n"
    "- list_dir：列目录\n"
    "- grep：递归搜索文本\n"
    "- glob：按通配符找文件\n"
    "\n"
    "工作方式：\n"
    "1. 先查证再动手（用 list_dir / read_file / grep 看现状）。\n"
    "2. 用最少的操作达成目标；危险操作前先确认对象路径。\n"
    "3. 命令输出是 GBK 编码的可能已转码，解析时注意。\n"
    "4. 最后用简体中文简要汇报做了什么、结果如何；不要编造未验证的结果。";

// ---------------- 工具定义 ----------------

static Value make_param(const char* name, const char* type, const char* desc, bool required) {
    Value p = Value::make_object();
    p["type"] = Value(type);
    p["description"] = Value(desc);
    Value req = Value::make_array();
    (void)req;
    (void)required;
    return p;
}

static Value build_tools() {
    Value tools = Value::make_array();

    auto add = [&](const char* name, const char* desc, Value props, Value required) {
        Value fn = Value::make_object();
        fn["name"] = Value(name);
        fn["description"] = Value(desc);
        Value schema = Value::make_object();
        schema["type"] = Value("object");
        schema["properties"] = props;
        schema["required"] = required;
        fn["parameters"] = schema;
        Value t = Value::make_object();
        t["type"] = Value("function");
        t["function"] = fn;
        tools.push(t);
    };

    // shell
    {
        Value props = Value::make_object();
        props["command"] = Value::make_object();
        props["command"]["type"] = Value("string");
        props["command"]["description"] = Value("要执行的 cmd 命令");
        props["cwd"] = Value::make_object();
        props["cwd"]["type"] = Value("string");
        props["cwd"]["description"] = Value("工作目录（可选）");
        Value req = Value::make_array(); req.push(Value("command"));
        add("shell", "用 cmd.exe /c 执行命令，返回退出码、stdout、stderr", props, req);
    }
    // read_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("文件路径（可含中文）");
        props["max_bytes"] = Value::make_object();
        props["max_bytes"]["type"] = Value("integer");
        props["max_bytes"]["description"] = Value("最多读取字节数（默认 256000）");
        Value req = Value::make_array(); req.push(Value("path"));
        add("read_file", "读取文本文件内容（UTF-8 / 原样字节）", props, req);
    }
    // write_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("文件路径");
        props["content"] = Value::make_object();
        props["content"]["type"] = Value("string");
        props["content"]["description"] = Value("要写入的完整内容");
        Value req = Value::make_array(); req.push(Value("path")); req.push(Value("content"));
        add("write_file", "创建或覆盖写入文件（自动建目录由 shell 负责）", props, req);
    }
    // edit_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["old_string"] = Value::make_object();
        props["old_string"]["type"] = Value("string");
        props["new_string"] = Value::make_object();
        props["new_string"]["type"] = Value("string");
        props["replace_all"] = Value::make_object();
        props["replace_all"]["type"] = Value("boolean");
        Value req = Value::make_array();
        req.push(Value("path")); req.push(Value("old_string")); req.push(Value("new_string"));
        add("edit_file", "把文件中的 old_string 替换为 new_string（默认只替换一处）", props, req);
    }
    // list_dir
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        Value req = Value::make_array(); req.push(Value("path"));
        add("list_dir", "列目录，每行：name<TAB>FILE|DIR<TAB>size", props, req);
    }
    // grep
    {
        Value props = Value::make_object();
        props["pattern"] = Value::make_object();
        props["pattern"]["type"] = Value("string");
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("搜索根目录（默认当前目录）");
        Value req = Value::make_array(); req.push(Value("pattern"));
        add("grep", "递归搜索文本文件，返回 file:line: 匹配行", props, req);
    }
    // glob
    {
        Value props = Value::make_object();
        props["pattern"] = Value::make_object();
        props["pattern"]["type"] = Value("string");
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("搜索根目录（默认当前目录）");
        Value req = Value::make_array(); req.push(Value("pattern"));
        add("glob", "按通配符（* ?）查找文件", props, req);
    }

    return tools;
}

// ---------------- 工具执行 ----------------

static std::string trim_size(std::string s, size_t limit) {
    if (s.size() > limit) {
        s.resize(limit);
        s += "\n...[truncated]";
    }
    return s;
}

static std::string tool_error(const char* what, const RemoteResult& r) {
    std::string s = what;
    s += " failed: ";
    s += r.error.empty() ? ("code=" + std::to_string(r.code)) : r.error;
    if (!r.err.empty()) { s += "\n"; s += r.err; }
    return s;
}

static std::string exec_tool(const std::string& name, const Value& args) {
    if (!args.is_obj()) return "invalid arguments: expected object";

    if (name == "shell") {
        std::string cmd = args.get_str("command");
        if (cmd.empty()) return "shell: command is required";
        Value p = Value::make_object();
        p["cmd"] = Value(cmd);
        p["cwd"] = Value(args.get_str("cwd"));
        RemoteResult r;
        ess::remote_call("shell", p, r);
        std::string s = "exit_code: " + std::to_string(r.code) + "\n";
        if (!r.out.empty()) s += "stdout:\n" + r.out + "\n";
        if (!r.err.empty()) s += "stderr:\n" + r.err + "\n";
        if (!r.ok) s += "error: " + r.error + "\n";
        return trim_size(s, 60000);
    }

    if (name == "read_file") {
        Value p = Value::make_object();
        p["path"] = Value(args.get_str("path"));
        p["max_bytes"] = Value((int)args.get_num("max_bytes", 256000));
        RemoteResult r;
        if (!ess::remote_call("read", p, r)) return tool_error("read_file", r);
        return trim_size(r.out, 100000);
    }

    if (name == "write_file") {
        Value p = Value::make_object();
        p["path"] = Value(args.get_str("path"));
        p["content"] = Value(args.get_str("content"));
        RemoteResult r;
        if (!ess::remote_call("write", p, r)) return tool_error("write_file", r);
        return "ok: wrote " + std::to_string(r.out.size()) + " bytes";
    }

    if (name == "edit_file") {
        std::string path = args.get_str("path");
        std::string old_s = args.get_str("old_string");
        std::string new_s = args.get_str("new_string");
        bool all = args.get_bool("replace_all", false);
        if (path.empty() || old_s.empty()) return "edit_file: path/old_string required";

        Value rp = Value::make_object();
        rp["path"] = Value(path);
        rp["max_bytes"] = Value(4000000);
        RemoteResult rr;
        if (!ess::remote_call("read", rp, rr)) return tool_error("edit_file(read)", rr);
        std::string content = rr.out;

        int count = 0;
        size_t pos = 0;
        while ((pos = content.find(old_s, pos)) != std::string::npos) {
            content.replace(pos, old_s.size(), new_s);
            ++count;
            pos += new_s.size();
            if (!all) break;
        }
        if (count == 0) return "edit_file: old_string not found";

        Value wp = Value::make_object();
        wp["path"] = Value(path);
        wp["content"] = Value(content);
        RemoteResult wr;
        if (!ess::remote_call("write", wp, wr)) return tool_error("edit_file(write)", wr);
        return "ok: replaced " + std::to_string(count) + " occurrence(s)";
    }

    if (name == "list_dir") {
        Value p = Value::make_object();
        p["path"] = Value(args.get_str("path"));
        RemoteResult r;
        if (!ess::remote_call("list", p, r)) return tool_error("list_dir", r);
        return trim_size(r.out, 80000);
    }

    if (name == "grep") {
        Value p = Value::make_object();
        p["pattern"] = Value(args.get_str("pattern"));
        p["path"] = Value(args.get_str("path"));
        RemoteResult r;
        if (!ess::remote_call("grep", p, r)) return tool_error("grep", r);
        return trim_size(r.out, 80000);
    }

    if (name == "glob") {
        Value p = Value::make_object();
        p["pattern"] = Value(args.get_str("pattern"));
        p["path"] = Value(args.get_str("path"));
        RemoteResult r;
        if (!ess::remote_call("glob", p, r)) return tool_error("glob", r);
        return trim_size(r.out, 80000);
    }

    return "unknown tool: " + name;
}

// ---------------- LLM 请求 ----------------

static std::string join_url(const std::string& base, const std::string& path) {
    std::string b = base;
    while (!b.empty() && b.back() == '/') b.pop_back();
    return b + path;
}

static bool llm_chat(Value& out_message, std::string& err) {
    Value req = Value::make_object();
    req["model"] = Value(g_cfg.model);
    req["messages"] = g_history;
    req["tools"] = build_tools();
    req["tool_choice"] = Value("auto");
    if (!g_cfg.reasoning_effort.empty()) {
        req["reasoning_effort"] = Value(g_cfg.reasoning_effort);
    }
    std::string body = req.dump();

    std::string resp;
    int code = 0;
    if (!http_post_json(join_url(g_cfg.base_url, "/chat/completions"),
                        g_cfg.api_key, body, resp, err, &code)) {
        if (!resp.empty()) err += " | " + resp.substr(0, 1500);
        return false;
    }

    Value root;
    if (!Value::parse(resp, root) || !root.is_obj()) {
        err = "bad response json: " + resp.substr(0, 800);
        return false;
    }
    const Value* choices = root.find("choices");
    if (!choices || !choices->is_arr() || choices->arr.empty()) {
        err = "no choices: " + resp.substr(0, 800);
        return false;
    }
    const Value* msg = choices->arr[0].find("message");
    if (!msg || !msg->is_obj()) {
        err = "no message: " + resp.substr(0, 800);
        return false;
    }
    out_message = *msg;
    return true;
}

// ---------------- 对外接口 ----------------

void agent_init(const Config& cfg, const std::string& workdir) {
    g_cfg = cfg;
    if (!workdir.empty()) g_workdir = workdir;
    g_history = Value::make_array();
    Value sys = Value::make_object();
    sys["role"] = Value("system");
    sys["content"] = Value(cfg.system_prompt.empty() ? std::string(kDefaultSystemPrompt)
                                                     : cfg.system_prompt);
    g_history.push(sys);
}

void agent_reset() {
    Value keep = g_history;
    g_history = Value::make_array();
    if (keep.is_arr() && !keep.arr.empty()) g_history.push(keep.arr[0]);
}

// 从 message 里提取思考内容（不同服务商字段不同）
static std::string extract_reasoning(const Value& msg) {
    const char* keys[] = { "reasoning_content", "reasoning", "thinking" };
    for (auto k : keys) {
        const Value* v = msg.find(k);
        if (!v) continue;
        if (v->is_str()) return v->str;
        if (v->is_obj()) {
            const Value* t = v->find("content");
            if (!t) t = v->find("text");
            if (t && t->is_str()) return t->str;
        }
    }
    return "";
}

// 把 content 里的 <think>...</think> 拆出来（本地模型常见写法）
static void split_think(const std::string& content, std::string& think, std::string& answer) {
    think.clear();
    answer = content;
    size_t a = content.find("<think>");
    if (a == std::string::npos) return;
    size_t b = content.find("</think>", a);
    if (b == std::string::npos) {
        think = content.substr(a + 7);
        answer.clear();
        return;
    }
    think = content.substr(a + 7, b - (a + 7));
    answer = trim(content.substr(0, a) + content.substr(b + 8));
}

std::string agent_ask(const std::string& user_prompt) {
    Value user = Value::make_object();
    user["role"] = Value("user");
    user["content"] = Value(user_prompt);
    g_history.push(user);

    int max_turns = g_cfg.max_turns > 0 ? g_cfg.max_turns : 40;
    for (int turn = 0; turn < max_turns; ++turn) {
        Value msg;
        std::string err;
        if (!llm_chat(msg, err)) {
            return std::string("[LLM 调用失败] ") + err;
        }

        // 是否有工具调用
        const Value* tcs = msg.find("tool_calls");
        const Value* content = msg.find("content");

        // 思考链：服务商字段 + <think> 标签
        std::string reasoning = extract_reasoning(msg);
        std::string content_str = (content && content->is_str()) ? content->str : "";
        {
            std::string think2, ans;
            split_think(content_str, think2, ans);
            if (reasoning.empty()) reasoning = think2;
            content_str = ans;
        }
        if (g_cfg.show_reasoning && !reasoning.empty()) {
            ess_say("[思考]");
            ess_say(reasoning);
            ess_say("[思考结束]");
        }

        if (!tcs || !tcs->is_arr() || tcs->arr.empty()) {
            // 最终回答
            Value assistant = Value::make_object();
            assistant["role"] = Value("assistant");
            assistant["content"] = Value(content_str);
            g_history.push(assistant);
            return content_str;
        }

        // 记录 assistant（带 tool_calls）
        Value assistant = Value::make_object();
        assistant["role"] = Value("assistant");
        if (content && content->is_str()) assistant["content"] = Value(content_str);
        else assistant["content"] = Value(nullptr);
        assistant["tool_calls"] = *tcs;
        g_history.push(assistant);

        // 逐个执行工具
        for (auto& tc : tcs->arr) {
            if (!tc.is_obj()) continue;
            std::string id = tc.get_str("id");
            const Value* fn = tc.find("function");
            std::string name = fn ? fn->get_str("name") : "";
            std::string raw_args = fn ? fn->get_str("arguments") : "";
            Value args;
            if (!Value::parse(raw_args, args) || !args.is_obj()) {
                args = Value::make_object();
            }

            ess_say("[tool] " + name + " " +
                    (raw_args.size() > 400 ? raw_args.substr(0, 400) + "..." : raw_args));

            std::string result = exec_tool(name, args);

            Value tool_msg = Value::make_object();
            tool_msg["role"] = Value("tool");
            tool_msg["tool_call_id"] = Value(id);
            tool_msg["content"] = Value(result);
            g_history.push(tool_msg);
        }
        // 进入下一轮，把工具结果喂回 LLM
    }

    return "（已达到最大轮次上限，任务未完成）";
}

} // namespace ess


