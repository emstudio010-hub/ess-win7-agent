// elevator/main.cpp — 提权调节器（以 TrustedInstaller/System 身份运行）
// 纯透传执行主程序下发的 op：shell / read / write / list / grep / glob
// 作为命名管道【客户端】：主程序先建管道服务端，本进程连上去。
#include <windows.h>
#include <shlwapi.h>
#include <cstdio>
#include <string>
#include <vector>
#include "../common/json.hpp"

#pragma comment(lib, "shlwapi.lib")

using mj::Value;

static std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

// 把 cmd 输出（GBK/CP936）转成 UTF-8，保证回传给主程序的是合法 UTF-8
static std::string gbk_to_utf8(const std::string& in) {
    if (in.empty()) return in;
    int n = MultiByteToWideChar(936, 0, in.c_str(), (int)in.size(), nullptr, 0);
    if (n <= 0) return in;
    std::wstring w(n, 0);
    MultiByteToWideChar(936, 0, in.c_str(), (int)in.size(), &w[0], n);
    return narrow(w);
}

// ---------- 基础执行 ----------

static bool exec_cmd(const std::string& cmd, const std::string& cwd,
                     std::string& out, std::string& err, DWORD& exit_code) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hOutRd = nullptr, hOutWr = nullptr, hErrRd = nullptr, hErrWr = nullptr;
    if (!CreatePipe(&hOutRd, &hOutWr, &sa, 0)) return false;
    if (!CreatePipe(&hErrRd, &hErrWr, &sa, 0)) return false;
    SetHandleInformation(hOutRd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hErrRd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hOutWr;
    si.hStdError = hErrWr;
    si.hStdInput = INVALID_HANDLE_VALUE;

    // 注意：不能加 chcp 65001（会破坏管道行为），输出保持 GBK，由上层转码
    std::string full = "cmd.exe /c " + cmd;
    std::string mutable_cmd = full;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, &mutable_cmd[0], nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr,
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);

    CloseHandle(hOutWr);
    CloseHandle(hErrWr);

    if (!ok) {
        CloseHandle(hOutRd);
        CloseHandle(hErrRd);
        return false;
    }

    char buf[8192];
    DWORD n = 0;
    while (ReadFile(hOutRd, buf, sizeof(buf) - 1, &n, nullptr) && n > 0) {
        buf[n] = 0; out += buf;
    }
    while (ReadFile(hErrRd, buf, sizeof(buf) - 1, &n, nullptr) && n > 0) {
        buf[n] = 0; err += buf;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    exit_code = code;

    // 统一把输出转成 UTF-8 再回传（cmd 默认 GBK）
    out = gbk_to_utf8(out);
    err = gbk_to_utf8(err);

    CloseHandle(hOutRd);
    CloseHandle(hErrRd);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

// ---------- 文件操作 ----------

static bool read_file(const std::string& path, size_t max_bytes, std::string& out, std::string& error) {
    std::wstring wpath = widen(path);
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        char b[64]; sprintf_s(b, "open failed: %lu", GetLastError());
        error = b; return false;
    }
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    size_t want = (size_t)sz.QuadPart;
    if (want > max_bytes) want = max_bytes;

    out.clear();
    out.reserve(want);
    std::vector<char> buf(65536);
    size_t total = 0;
    DWORD n = 0;
    while (total < want && ReadFile(h, buf.data(), (DWORD)((want - total) > buf.size() ? buf.size() : (want - total)), &n, nullptr) && n > 0) {
        out.append(buf.data(), n);
        total += n;
    }
    CloseHandle(h);
    return true;
}

static bool write_file(const std::string& path, const std::string& content, std::string& error) {
    std::wstring wpath = widen(path);
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        char b[64]; sprintf_s(b, "open failed: %lu", GetLastError());
        error = b; return false;
    }
    DWORD written = 0;
    BOOL ok = TRUE;
    size_t off = 0;
    while (off < content.size()) {
        DWORD chunk = (DWORD)((content.size() - off) > 0x10000 ? 0x10000 : (content.size() - off));
        ok = WriteFile(h, content.data() + off, chunk, &written, nullptr);
        if (!ok) break;
        off += written;
    }
    CloseHandle(h);
    if (!ok) { error = "write failed"; return false; }
    return true;
}

static bool list_dir(const std::string& path, std::string& out, std::string& error) {
    std::wstring dir = widen(path);
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    std::wstring pattern = dir + L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        char b[64]; sprintf_s(b, "list failed: %lu", GetLastError());
        error = b; return false;
    }
    out.clear();
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        char sizebuf[32];
        ULONGLONG sz = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        sprintf_s(sizebuf, "%llu", (unsigned long long)sz);
        out += narrow(name);
        out += "\t";
        out += (is_dir ? "DIR" : "FILE");
        out += "\t";
        out += sizebuf;
        out += "\n";
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

static bool wildcard_match(const std::wstring& pat, const std::wstring& s) {
    // 简化的 * ? 通配符匹配
    size_t pi = 0, si = 0, star = std::wstring::npos, mark = 0;
    while (si < s.size()) {
        if (pi < pat.size() && (pat[pi] == L'?' || towlower(pat[pi]) == towlower(s[si]))) {
            ++pi; ++si;
        } else if (pi < pat.size() && pat[pi] == L'*') {
            star = pi++; mark = si;
        } else if (star != std::wstring::npos) {
            pi = star + 1; si = ++mark;
        } else return false;
    }
    while (pi < pat.size() && pat[pi] == L'*') ++pi;
    return pi == pat.size();
}

static void walk_dir(const std::wstring& dir, int depth,
                     std::vector<std::wstring>& files) {
    if (depth > 12 || files.size() > 20000) return;
    std::wstring pattern = dir + L"*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        std::wstring full = dir + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            walk_dir(full + L"\\", depth + 1, files);
        } else {
            files.push_back(full);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static bool glob_files(const std::string& pattern, const std::string& path,
                       std::string& out, std::string& error) {
    std::wstring root = widen(path);
    if (root.empty()) root = L".";
    if (root.back() != L'\\' && root.back() != L'/') root += L'\\';
    std::wstring wpat = widen(pattern);
    // 把 pattern 中的正斜杠统一成反斜杠
    for (auto& c : wpat) if (c == L'/') c = L'\\';

    std::vector<std::wstring> files;
    walk_dir(root, 0, files);

    out.clear();
    for (auto& f : files) {
        std::wstring rel = f.substr(root.size());
        // 同时匹配“相对路径”和“文件名”
        size_t slash = rel.find_last_of(L'\\');
        std::wstring base = slash == std::wstring::npos ? rel : rel.substr(slash + 1);
        if (wildcard_match(wpat, rel) || wildcard_match(wpat, base)) {
            out += narrow(f);
            out += "\n";
        }
    }
    if (out.empty()) error = "no match";
    return true;
}

static bool grep_files(const std::string& pattern, const std::string& path,
                       bool case_sensitive, std::string& out, std::string& error) {
    if (pattern.empty()) { error = "empty pattern"; return false; }
    std::wstring root = widen(path);
    if (root.empty()) root = L".";
    if (root.back() != L'\\' && root.back() != L'/') root += L'\\';

    std::vector<std::wstring> files;
    walk_dir(root, 0, files);

    std::string pat = pattern;
    if (!case_sensitive) {
        for (auto& c : pat) c = (char)tolower((unsigned char)c);
    }

    out.clear();
    int hits = 0;
    for (auto& f : files) {
        if (hits >= 200) break;
        std::string content, err;
        if (!read_file(narrow(f), 2 * 1024 * 1024, content, err)) continue;
        // 只查文本（跳过明显二进制：含 NUL）
        if (content.find('\0') != std::string::npos) continue;

        size_t pos = 0;
        int lineno = 0;
        while (pos <= content.size()) {
            size_t nl = content.find('\n', pos);
            if (nl == std::string::npos) nl = content.size();
            std::string line = content.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            ++lineno;

            std::string hay = line;
            if (!case_sensitive) {
                for (auto& c : hay) c = (char)tolower((unsigned char)c);
            }
            if (hay.find(pat) != std::string::npos) {
                out += narrow(f);
                out += ":";
                out += std::to_string(lineno);
                out += ": ";
                out += line;
                out += "\n";
                if (++hits >= 200) break;
            }
            if (nl >= content.size()) break;
            pos = nl + 1;
        }
    }
    if (out.empty()) error = "no match";
    return true;
}

// ---------- 管道协议 ----------

static std::string json_escape(const std::string& s) {
    std::string out;
    Value::escape_into(s, out);
    return out.substr(1, out.size() - 2); // 去掉引号
}

static std::string make_response(bool ok, const std::string& out, const std::string& err,
                                 DWORD code, const std::string& error) {
    std::string r = "{\"ok\":";
    r += ok ? "true" : "false";
    r += ",\"out\":\"" + json_escape(out) + "\"";
    r += ",\"err\":\"" + json_escape(err) + "\"";
    r += ",\"code\":" + std::to_string((unsigned long)code);
    r += ",\"error\":\"" + json_escape(error) + "\"}";
    return r;
}

static HANDLE connect_pipe_client(const std::string& pipe_name) {
    std::string full = "\\\\.\\pipe\\" + pipe_name;
    for (;;) {
        HANDLE h = CreateFileA(full.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) { WaitNamedPipeA(full.c_str(), 500); continue; }
        Sleep(200);
    }
}

static void serve(HANDLE hPipe) {
    std::string pending;
    char buf[8192];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(hPipe, buf, sizeof(buf), &got, nullptr) || got == 0) return;
        pending.append(buf, got);

        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            while (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            Value req;
            std::string resp;
            if (!mj::Value::parse(line, req) || !req.is_obj()) {
                resp = make_response(false, "", "", 1, "bad request json");
            } else {
                std::string op = req.get_str("op", "shell");
                std::string out, err, error;
                bool ok = false;
                DWORD code = 0;

                if (op == "shell") {
                    std::string cmd = req.get_str("cmd");
                    std::string cwd = req.get_str("cwd");
                    ok = exec_cmd(cmd, cwd, out, err, code);
                    if (!ok) error = "spawn failed";
                } else if (op == "read") {
                    size_t maxb = (size_t)req.get_num("max_bytes", 256000);
                    ok = read_file(req.get_str("path"), maxb, out, error);
                } else if (op == "write") {
                    ok = write_file(req.get_str("path"), req.get_str("content"), error);
                } else if (op == "list") {
                    ok = list_dir(req.get_str("path"), out, error);
                } else if (op == "grep") {
                    ok = grep_files(req.get_str("pattern"), req.get_str("path"), true, out, error);
                } else if (op == "glob") {
                    ok = glob_files(req.get_str("pattern"), req.get_str("path"), out, error);
                } else {
                    error = "unknown op: " + op;
                }
                resp = make_response(ok, out, err, code, error);
            }
            resp += "\n";
            DWORD written = 0;
            if (!WriteFile(hPipe, resp.c_str(), (DWORD)resp.size(), &written, nullptr)) return;
        }
    }
}

int main(int argc, char** argv) {
    std::string pipe_name;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--pipe" && i + 1 < argc) pipe_name = argv[++i];
    }
    if (pipe_name.empty()) {
        fprintf(stderr, "ess-elevator: missing --pipe\n");
        return 2;
    }

    HANDLE hPipe = connect_pipe_client(pipe_name);
    serve(hPipe);
    CloseHandle(hPipe);
    return 0;
}
