#include "base.hpp"
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")

static string status() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    if (!GlobalMemoryStatusEx(&m))
        throw Error(winerr("内存状态"));
    wchar_t sys[MAX_PATH]{};
    GetWindowsDirectoryW(sys, MAX_PATH);
    sys[3] = 0;
    ULARGE_INTEGER free{};
    string s = "逻辑处理器：" + std::to_string(si.dwNumberOfProcessors) + "\n可用内存：" +
               std::to_string(m.ullAvailPhys >> 20) + " / " + std::to_string(m.ullTotalPhys >> 20) + " MiB";
    if (GetDiskFreeSpaceExW(sys, &free, nullptr, nullptr))
        s += "\n系统盘可用空间：" + std::to_string(free.QuadPart >> 20) + " MiB";
    return s;
}
static wstring localPath(const string& s) {
    if (s.empty() || s.find('\0') != string::npos || s.size() > 2048)
        throw Error("本地路径无效");
    wchar_t buf[4096];
    DWORD n = GetFullPathNameW(wide(s).c_str(), 4096, buf, nullptr);
    if (n < 3 || n >= 4096 || buf[1] != ':' || buf[2] != '\\' || wcschr(buf + 2, L':'))
        throw Error("只接受本地磁盘路径");
    wstring p(buf);
    if (GetDriveTypeW(p.substr(0, 3).c_str()) != DRIVE_FIXED)
        throw Error("仅支持本地固定磁盘上的文件");
    return p;
}
static bool excluded(const wstring& path) {
    auto base = PathFindFileNameW(path.c_str());
    return PathMatchSpecW(base,
                          L"config.toml*;.env*;*.key;*.pem;*.pfx;*.p12;id_rsa*;id_ed25519*;*.kdbx;*.lock") ||
           StrStrIW(path.c_str(), L"\\EssAgent\\sessions\\") || StrStrIW(path.c_str(), L"\\.ssh\\");
}
struct Search {
    HANDLE h;
    ~Search() {
        if (h != INVALID_HANDLE_VALUE)
            FindClose(h);
    }
};
static string scan(const string& op, const wstring& root, const string& pattern, Hooks& hooks) {
    std::vector<std::pair<wstring, int>> stack = {{root, 0}};
    wstring mask = wide(pattern);
    string out;
    unsigned seen = 0;
    ULONGLONG start = GetTickCount64();
    size_t bytes = 0;
    while (!stack.empty()) {
        auto entry = stack.back();
        stack.pop_back();
        wstring dir = entry.first;
        if (dir.back() != L'\\')
            dir += L'\\';
        WIN32_FIND_DATAW fd{};
        Search search{FindFirstFileW((dir + L"*").c_str(), &fd)};
        if (search.h == INVALID_HANDLE_VALUE) {
            if (!entry.second)
                throw Error(winerr("列目录"));
            continue;
        }
        do {
            if (hooks.stop)
                throw Error("搜索已取消");
            if (++seen > 12000 || bytes > 32 * 1024 * 1024 || out.size() > 32000 ||
                GetTickCount64() - start > 10000)
                return clip(out, 32000) + "\n[已达搜索限制]";
            wstring name = fd.cFileName, p = dir + name;
            if (name == L"." || name == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                continue;
            bool sub = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (op == "list_dir") {
                out += utf8(name) + (sub ? "\tDIR\n" : "\tFILE\n");
                continue;
            }
            if (sub) {
                if (entry.second < 10 && name != L".git" && name != L".ssh")
                    stack.push_back({p, entry.second + 1});
                continue;
            }
            if (op == "glob") {
                if (PathMatchSpecW(name.c_str(), mask.c_str()) ||
                    PathMatchSpecW(p.substr(root.size() + (root.back() == L'\\' ? 0 : 1)).c_str(),
                                   mask.c_str()))
                    out += utf8(p) + "\n";
                continue;
            }
            if (excluded(p) || fd.nFileSizeHigh || fd.nFileSizeLow > 512 * 1024)
                continue;
            try {
                string text = readBytes(p, 512 * 1024);
                bytes += text.size();
                if (text.find('\0') != string::npos)
                    continue;
                text = decode(text);
                size_t pos = 0;
                int line = 0;
                while (pos < text.size() && out.size() < 32000) {
                    size_t nl = text.find('\n', pos);
                    if (nl == string::npos)
                        nl = text.size();
                    ++line;
                    string part = text.substr(pos, nl - pos);
                    if (part.find(pattern) != string::npos)
                        out += utf8(p) + ":" + std::to_string(line) + ": " + clip(part, 512) + "\n";
                    pos = nl + 1;
                }
            } catch (const Error&) {
            }
        } while (FindNextFileW(search.h, &fd));
    }
    return out.empty() ? "[无结果]" : out;
}
// One user-approved command per job. Never connect to a privileged service or retry a command.
static string shell(const string& command, const wstring& cwd, Hooks& hooks) {
    if (!ordinaryUser())
        throw Error("请使用普通用户启动，不在管理员窗口执行命令");
    if (command.empty() || command.size() > 8000 || command.find_first_of("\r\n") != string::npos ||
        command.find('\0') != string::npos)
        throw Error("只接受单行命令");
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw Error(winerr("无法建立任务边界"));
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle rd, wr;
    if (!CreatePipe(&rd.h, &wr.h, &sa, 0) || !SetHandleInformation(rd.h, HANDLE_FLAG_INHERIT, 0))
        throw Error(winerr("创建输出管道"));
    Handle nul(
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    if (!nul)
        throw Error(winerr("创建输入"));
    wchar_t dir[MAX_PATH]{};
    if (!GetSystemDirectoryW(dir, MAX_PATH))
        throw Error(winerr("系统目录"));
    wstring cmd = wstring(dir) + L"\\cmd.exe", line = L"\"" + cmd + L"\" /d /s /c \"" + wide(command) + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul.h;
    si.hStdError = si.hStdOutput = wr.h;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(cmd.c_str(), &line[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, cwd.c_str(), &si, &pi))
        throw Error(winerr("启动命令"));
    Handle proc(pi.hProcess), thread(pi.hThread);
    wr.reset();
    nul.reset();
    if (!AssignProcessToJobObject(job.h, proc.h) || ResumeThread(thread.h) == (DWORD)-1) {
        DWORD e = GetLastError();
        TerminateProcess(proc.h, 1);
        throw Error(winerr("任务无法隔离，已终止", e));
    }
    ULONGLONG started = GetTickCount64();
    string out;
    bool truncated = false, finished = false;
    for (;;) {
        if (hooks.stop || GetTickCount64() - started > 60000)
            throw Error(hooks.stop ? "命令已取消，请核对已发生的修改" : "命令超过 60 秒，已终止；未自动重试");
        DWORD avail = 0;
        if (!PeekNamedPipe(rd.h, nullptr, 0, nullptr, &avail, nullptr) && GetLastError() != ERROR_BROKEN_PIPE)
            throw Error(winerr("检查命令输出"));
        if (avail) {
            char b[8192];
            DWORD n = 0;
            if (!ReadFile(rd.h, b, std::min<DWORD>(sizeof(b), avail), &n, nullptr))
                throw Error(winerr("读取命令输出"));
            size_t take = std::min<size_t>(n, 32768 - out.size());
            out.append(b, take);
            if (take < n)
                truncated = true;
            continue;
        }
        if (finished)
            break;
        DWORD rc = WaitForSingleObject(proc.h, 15);
        if (rc == WAIT_FAILED)
            throw Error(winerr("等待命令"));
        finished = rc == WAIT_OBJECT_0;
    }
    DWORD code = 0;
    if (!GetExitCodeProcess(proc.h, &code))
        throw Error(winerr("命令退出码"));
    return "exit_code: " + std::to_string(code) + (truncated ? " [输出已截断]" : "") + "\n" +
           decode(out, CP_OEMCP);
}
string runTool(const string& op, const Value& args, Hooks& hooks) {
    if (op == "system_status")
        return status();
    bool isShell = op == "shell", write = op == "write_file" || op == "edit_file",
         search = op == "grep" || op == "glob" || op == "list_dir";
    if (!isShell && !search && !write && op != "read_file")
        throw Error("不支持的工具");
    if ((isShell || write) && !ordinaryUser())
        throw Error("当前进程已提升权限。请以普通用户打开，命令和写入已禁用。");
    string raw = args.get_str(isShell ? "cwd" : "path");
    if (raw.empty() && (isShell || search))
        raw = ".";
    wstring p = localPath(raw);
    if (!isShell && excluded(p))
        throw Error("不允许直接访问配置、会话或密钥文件");
    string pattern = args.get_str("pattern");
    if ((op == "grep" || op == "glob") && pattern.empty())
        throw Error("缺少 pattern");
    if (args.dump().find("\\u0000") != string::npos)
        throw Error("参数不能包含空字符");
    string details = op + "\n路径：" + utf8(p) + "\n参数：" + args.dump();
    if (details.size() > 3500)
        throw Error("参数过长，无法完整展示给用户确认，请拆分操作");
    if (hooks.stop || !hooks.confirm || !hooks.confirm(details) || hooks.stop)
        throw Error("用户未批准，未执行。不要重试。");
    if (isShell)
        return shell(args.get_str("command"), p, hooks);
    if (search)
        return scan(op, p, pattern, hooks);
    if (!write) {
        size_t n = (size_t)std::max(1.0, std::min(32768.0, args.get_num("max_bytes", 32768)));
        string b = readBytes(p, n + 1, true);
        if (b.find('\0') != string::npos)
            throw Error("不是文本文件");
        return clip(decode(b), n);
    }
    bool exists = GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
    string content;
    if (op == "write_file") {
        auto v = args.find("content");
        if (!v || !v->is_str())
            throw Error("缺少 content");
        content = v->str;
    } else {
        string old = args.get_str("old_string");
        auto v = args.find("new_string");
        if (old.empty() || !v || !v->is_str())
            throw Error("缺少替换参数");
        content = readBytes(p, 1024 * 1024);
        if (content.find('\0') != string::npos || decode(content) != content)
            throw Error("仅编辑完整 UTF-8 文本");
        size_t pos = 0, count = 0;
        while ((pos = content.find(old, pos)) != string::npos) {
            content.replace(pos, old.size(), v->str);
            pos += v->str.size();
            ++count;
            if (content.size() > 2 * 1024 * 1024 || count > 50000)
                throw Error("替换量过大，未写入");
            if (!args.get_bool("replace_all"))
                break;
        }
        if (!count)
            throw Error("找不到待替换内容，未写入");
    }
    wstring bak = p + L".bak-" + wide(uid());
    if (exists && !CopyFileW(p.c_str(), bak.c_str(), TRUE))
        throw Error(winerr("无法备份，取消写入"));
    atomicSave(p, content, exists);
    if (readBytes(p, 2 * 1024 * 1024) != content)
        throw Error("写入后校验失败，请核对原件备份");
    return "已写入 " + std::to_string(content.size()) + " 字节" + (exists ? "；备份：" + utf8(bak) : "");
}
