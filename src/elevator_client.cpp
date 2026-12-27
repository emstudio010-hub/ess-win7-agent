// elevator_client.cpp — 主程序侧：命名管道服务端 + NSudo 拉起调节器（带 lsass token 兜底）
#include "elevator_client.hpp"
#include <windows.h>
#include <tlhelp32.h>
#include <string>
#include <cstdarg>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace ess {

static void dbg(const char* msg) {
    FILE* f = nullptr;
    fopen_s(&f, "ess-debug.log", "a");
    if (f) { fprintf(f, "[%lu] %s\n", (unsigned long)GetTickCount64(), msg); fclose(f); }
}

static void dbgf(const char* fmt, ...) {
    char buf[512]; va_list ap; va_start(ap, fmt);
    vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    dbg(buf);
}

static HANDLE g_pipe = INVALID_HANDLE_VALUE;
static HANDLE g_proc = nullptr;   // NSudo 或 调节器进程句柄
static const char* g_mode = "";   // 实际生效的提权路径
static SC_HANDLE g_svc = nullptr; // 临时服务（服务提权路径）
static SC_HANDLE g_scm = nullptr;

const char* last_elevation_mode() { return g_mode; }

bool elevator_ready() { return g_pipe != INVALID_HANDLE_VALUE; }

static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char buf[8]; sprintf_s(buf, "\\u%04x", c); out += buf; }
                else out += (char)c;
        }
    }
    return out;
}

static std::string json_get(const std::string& line, const std::string& key) {
    std::string pat = "\"" + key + "\":\"";
    size_t p = line.find(pat);
    if (p == std::string::npos) return "";
    p += pat.size();
    std::string out;
    while (p < line.size()) {
        char c = line[p];
        if (c == '\\') {
            if (p + 1 >= line.size()) break;
            char n = line[p + 1];
            if (n == '"' || n == '\\') { out += n; p += 2; continue; }
            if (n == 'n') { out += '\n'; p += 2; continue; }
            if (n == 'r') { out += '\r'; p += 2; continue; }
            if (n == 't') { out += '\t'; p += 2; continue; }
            if (n == 'u' && p + 5 < line.size()) {
                unsigned cp = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = line[p + 2 + i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp += (h - '0');
                    else if (h >= 'a' && h <= 'f') cp += (h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp += (h - 'A' + 10);
                }
                out += (char)cp; p += 6; continue;
            }
            out += n; p += 2; continue;
        }
        if (c == '"') break;
        out += c; p += 1;
    }
    return out;
}

static int json_get_int(const std::string& line, const std::string& key) {
    std::string pat = "\"" + key + "\":";
    size_t p = line.find(pat);
    if (p == std::string::npos) return -1;
    p += pat.size();
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    if (p < line.size() && line[p] == 'n') return -1;
    int v = 0;
    while (p < line.size() && line[p] >= '0' && line[p] <= '9') { v = v * 10 + (line[p] - '0'); ++p; }
    return v;
}

static bool json_get_bool(const std::string& line, const std::string& key) {
    std::string pat = "\"" + key + "\":";
    size_t p = line.find(pat);
    if (p == std::string::npos) return false;
    p += pat.size();
    while (p < line.size() && line[p] == ' ') ++p;
    return line.compare(p, 4, "true") == 0;
}

// ---- 提权辅助 ----

static bool enable_privilege(const char* name) {
    HANDLE hTok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hTok)) return false;
    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueA(nullptr, name, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(hTok, FALSE, &tp, sizeof(tp), nullptr, nullptr) != 0;
    }
    CloseHandle(hTok);
    return ok;
}

static std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

static DWORD find_lsass_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"lsass.exe") == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

// 兜底提权：复制 lsass（SYSTEM）token，用它拉起调节器
static bool spawn_elevated_via_lsass(const std::string& elevator_path,
                                     const std::string& pipe_name,
                                     const std::string& workdir) {
    enable_privilege("SeDebugPrivilege");
    enable_privilege("SeAssignPrimaryTokenPrivilege");
    enable_privilege("SeIncreaseQuotaPrivilege");
    enable_privilege("SeImpersonatePrivilege");

    DWORD pid = find_lsass_pid();
    if (!pid) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProc) return false;

    HANDLE hTok = nullptr, hDup = nullptr;
    bool ok = false;
    if (OpenProcessToken(hProc, TOKEN_QUERY | TOKEN_DUPLICATE, &hTok)) {
        if (DuplicateTokenEx(hTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                             TokenPrimary, &hDup)) {
            std::wstring cmd = L"\"" + widen(elevator_path) + L"\" --pipe \"" + widen(pipe_name) + L"\"";
            std::wstring mutable_cmd = cmd;
            std::wstring wworkdir = widen(workdir);
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (CreateProcessAsUserW(hDup, nullptr, &mutable_cmd[0], nullptr, nullptr,
                                     FALSE, CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                     &si, &pi)) {
                g_proc = pi.hProcess;
                CloseHandle(pi.hThread);
                ok = true;
            } else if (CreateProcessWithTokenW(hDup, 0, nullptr, &mutable_cmd[0],
                                               CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                               &si, &pi)) {
                g_proc = pi.hProcess;
                CloseHandle(pi.hThread);
                ok = true;
            }
            CloseHandle(hDup);
        }
        CloseHandle(hTok);
    }
    CloseHandle(hProc);
    return ok;
}

// 兜底提权：枚举进程，找任意可打开的 SYSTEM token 拉起调节器
static bool spawn_elevated_via_system_token(const std::string& elevator_path,
                                            const std::string& pipe_name,
                                            const std::string& workdir) {
    enable_privilege("SeDebugPrivilege");
    enable_privilege("SeAssignPrimaryTokenPrivilege");
    enable_privilege("SeIncreaseQuotaPrivilege");
    enable_privilege("SeImpersonatePrivilege");

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    bool ok = false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            DWORD pid = pe.th32ProcessID;
            if (pid == 0 || pid == 4 || pid == GetCurrentProcessId()) continue;

            HANDLE hProc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
            if (!hProc) hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!hProc) continue;

            HANDLE hTok = nullptr;
            if (!OpenProcessToken(hProc, TOKEN_QUERY | TOKEN_DUPLICATE, &hTok)) {
                CloseHandle(hProc);
                continue;
            }

            BYTE tb[512];
            DWORD tl = 0;
            bool isSystem = false;
            if (GetTokenInformation(hTok, TokenUser, tb, sizeof(tb), &tl)) {
                TOKEN_USER* tu = (TOKEN_USER*)tb;
                isSystem = IsWellKnownSid(tu->User.Sid, WinLocalSystemSid) != 0;
            }

            if (isSystem) {
                HANDLE hDup = nullptr;
                if (DuplicateTokenEx(hTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                                     TokenPrimary, &hDup)) {
                    std::wstring cmd = L"\"" + widen(elevator_path) + L"\" --pipe \"" +
                                       widen(pipe_name) + L"\"";
                    std::wstring mutable_cmd = cmd;
                    std::wstring wworkdir = widen(workdir);
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    si.dwFlags = STARTF_USESHOWWINDOW;
                    si.wShowWindow = SW_HIDE;
                    PROCESS_INFORMATION pi{};
                    if (CreateProcessAsUserW(hDup, nullptr, &mutable_cmd[0], nullptr, nullptr,
                                             FALSE, CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                             &si, &pi) ||
                        CreateProcessWithTokenW(hDup, 0, nullptr, &mutable_cmd[0],
                                                CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                                &si, &pi)) {
                        g_proc = pi.hProcess;
                        CloseHandle(pi.hThread);
                        ok = true;
                        dbgf("sys: took token from pid=%lu (%ls)", pid, pe.szExeFile);
                    }
                    CloseHandle(hDup);
                }
            }

            CloseHandle(hTok);
            CloseHandle(hProc);
            if (ok) break;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return ok;
}

// 兜底提权：启 TrustedInstaller 服务，拿它的进程 token 拉起调节器（Win10/11 可用）
static bool spawn_elevated_via_ti(const std::string& elevator_path,
                                  const std::string& pipe_name,
                                  const std::string& workdir) {
    enable_privilege("SeDebugPrivilege");
    enable_privilege("SeAssignPrimaryTokenPrivilege");
    enable_privilege("SeIncreaseQuotaPrivilege");
    enable_privilege("SeImpersonatePrivilege");

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { dbgf("ti: OpenSCManager err=%lu", GetLastError()); return false; }

    SC_HANDLE svc = OpenServiceW(scm, L"TrustedInstaller",
                                 SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) { dbgf("ti: OpenService err=%lu", GetLastError()); CloseServiceHandle(scm); return false; }

    StartServiceW(svc, 0, nullptr);
    // 等服务进入 RUNNING，再取 PID
    SERVICE_STATUS_PROCESS ssp{};
    DWORD bytes = 0;
    DWORD pid = 0;
    for (int i = 0; i < 50; ++i) {
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, (LPBYTE)&ssp,
                                 sizeof(ssp), &bytes)) {
            if (ssp.dwCurrentState == SERVICE_RUNNING && ssp.dwProcessId != 0) {
                pid = ssp.dwProcessId;
                break;
            }
        }
        Sleep(100);
    }

    bool ok = false;
    dbgf("ti: pid=%lu", pid);
    if (pid) {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) dbgf("ti: OpenProcess err=%lu", GetLastError());
        if (hProc) {
            HANDLE hTok = nullptr, hDup = nullptr;
            if (!OpenProcessToken(hProc, TOKEN_QUERY | TOKEN_DUPLICATE, &hTok)) dbgf("ti: OpenProcessToken err=%lu", GetLastError());
            if (hTok) {
                if (DuplicateTokenEx(hTok, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation,
                                     TokenPrimary, &hDup)) {
                    std::wstring cmd = L"\"" + widen(elevator_path) + L"\" --pipe \"" +
                                       widen(pipe_name) + L"\"";
                    std::wstring mutable_cmd = cmd;
                    std::wstring wworkdir = widen(workdir);
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    si.dwFlags = STARTF_USESHOWWINDOW;
                    si.wShowWindow = SW_HIDE;
                    PROCESS_INFORMATION pi{};
                    if (CreateProcessAsUserW(hDup, nullptr, &mutable_cmd[0], nullptr, nullptr,
                                             FALSE, CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                             &si, &pi) ||
                        CreateProcessWithTokenW(hDup, 0, nullptr, &mutable_cmd[0],
                                                CREATE_NO_WINDOW, nullptr, wworkdir.c_str(),
                                                &si, &pi)) {
                        g_proc = pi.hProcess;
                        CloseHandle(pi.hThread);
                        ok = true;
                    }
                    if (!ok) dbgf("ti: CreateProcess err=%lu", GetLastError());
                    CloseHandle(hDup);
                } else dbgf("ti: DuplicateTokenEx err=%lu", GetLastError());
                CloseHandle(hTok);
            }
            CloseHandle(hProc);
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

// ---- 管道服务端 ----

static HANDLE create_pipe_server(const std::string& pipe_name) {
    std::string full = "\\\\.\\pipe\\" + pipe_name;
    return CreateNamedPipeA(
        full.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1, 65536, 65536, 0, nullptr);
}

struct ConnectCtx {
    HANDLE hPipe;
    HANDLE hEvent;
};

static DWORD WINAPI connect_thread(LPVOID p) {
    ConnectCtx* c = (ConnectCtx*)p;
    BOOL ok = ConnectNamedPipe(c->hPipe, nullptr);
    if (ok || GetLastError() == ERROR_PIPE_CONNECTED) SetEvent(c->hEvent);
    return 0;
}

// 在 timeout_ms 内等调节器连上来。spawned_proc 可传进程句柄，进程提前退出则立刻结束等待。
static HANDLE wait_for_client(HANDLE hPipe, DWORD timeout_ms, HANDLE spawned_proc) {
    HANDLE hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!hEvent) { CloseHandle(hPipe); return INVALID_HANDLE_VALUE; }

    ConnectCtx ctx{ hPipe, hEvent };
    HANDLE th = CreateThread(nullptr, 0, connect_thread, &ctx, 0, nullptr);

    bool connected = false;
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (WaitForSingleObject(hEvent, 100) == WAIT_OBJECT_0) { connected = true; break; }
        if (spawned_proc) {
            DWORD code = 0;
            if (GetExitCodeProcess(spawned_proc, &code) && code != STILL_ACTIVE) break;
        }
        if (GetTickCount64() - start > timeout_ms) break;
    }

    if (!connected) {
        CancelSynchronousIo(th);   // 取消阻塞在 ConnectNamedPipe 的线程
        WaitForSingleObject(th, 2000);
    }
    CloseHandle(th);
    CloseHandle(hEvent);

    if (!connected) {
        CloseHandle(hPipe);
        return INVALID_HANDLE_VALUE;
    }
    return hPipe;
}

// 启动 NSudo 拉起调节器（不 -Wait，让它后台跑）
static bool spawn_via_nsudo(const std::string& nsudo,
                            const std::string& elevator,
                            const std::string& priv,
                            const std::string& pipe_name,
                            const std::string& workdir) {
    // NSudo 语法：选项在前，第一个非选项 token 起为命令行（不带 --）
    std::string cmd = "\"" + nsudo + "\" -U:" + priv +
                      " -ShowWindowMode:Hide -CurrentDirectory \"" + workdir +
                      "\" \"" + elevator + "\" --pipe \"" + pipe_name + "\"";
    std::string mutable_cmd = cmd;

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (CreateProcessA(nullptr, &mutable_cmd[0], nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi)) {
        g_proc = pi.hProcess;
        CloseHandle(pi.hThread);
        return true;
    }

    // UAC 场景：NSudo 需要管理员，CreateProcess 会返回 ERROR_ELEVATION_REQUIRED
    if (GetLastError() == ERROR_ELEVATION_REQUIRED) {
        std::wstring wparams = widen("-U:" + priv +
                                     " -ShowWindowMode:Hide -CurrentDirectory \"" + workdir +
                                     "\" \"" + elevator + "\" --pipe \"" + pipe_name + "\"");
        std::wstring wfile = widen(nsudo);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"runas";
        sei.lpFile = wfile.c_str();
        sei.lpParameters = wparams.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            g_proc = sei.hProcess;
            return true;
        }
    }
    return false;
}

// 兜底提权：创建临时服务（SCM 以 SYSTEM 身份拉起调节器）
static DWORD WINAPI start_service_thread(LPVOID p) {
    SC_HANDLE svc = (SC_HANDLE)p;
    StartServiceW(svc, 0, nullptr);
    return 0;
}

static bool spawn_elevated_via_service(const std::string& elevator_path,
                                       const std::string& pipe_name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!scm) { dbgf("svc: OpenSCManager err=%lu", GetLastError()); return false; }

    wchar_t name[80];
    swprintf_s(name, L"ess-elev-%lu", (unsigned long)GetCurrentProcessId());

    std::wstring bin = L"\"" + widen(elevator_path) + L"\" --pipe \"" +
                       widen(pipe_name) + L"\"";
    SC_HANDLE svc = CreateServiceW(
        scm, name, name, SERVICE_ALL_ACCESS | DELETE,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE,
        bin.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc) {
        dbgf("svc: CreateService err=%lu", GetLastError());
        CloseServiceHandle(scm);
        return false;
    }

    // StartService 可能阻塞到 SCM 超时，放到后台线程
    HANDLE th = CreateThread(nullptr, 0, start_service_thread, svc, 0, nullptr);
    if (th) CloseHandle(th);

    g_svc = svc;
    g_scm = scm;
    return true;
}

static void stop_service() {
    if (g_svc) {
        SERVICE_STATUS ss{};
        ControlService(g_svc, SERVICE_CONTROL_STOP, &ss);
        DeleteService(g_svc);
        CloseServiceHandle(g_svc);
        g_svc = nullptr;
    }
    if (g_scm) {
        CloseServiceHandle(g_scm);
        g_scm = nullptr;
    }
}

static void close_proc() {
    if (g_proc) { TerminateProcess(g_proc, 0); CloseHandle(g_proc); g_proc = nullptr; }
}

bool start_elevator(const std::string& nsudo_path,
                    const std::string& elevator_path,
                    const std::string& priv,
                    const std::string& pipe_name,
                    const std::string& workdir) {
    if (GetFileAttributesA(elevator_path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    // 1) NSudo 拉起调节器（Win7 主力路径）
    bool have_nsudo = !nsudo_path.empty() &&
                      GetFileAttributesA(nsudo_path.c_str()) != INVALID_FILE_ATTRIBUTES;
    dbg("start: try nsudo");
    if (have_nsudo) {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE &&
            spawn_via_nsudo(nsudo_path, elevator_path, priv, pipe_name, workdir)) {
            dbg("nsudo spawned");
            HANDLE c = wait_for_client(hPipe, 15000, g_proc);
            dbg("nsudo wait done");
            if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "nsudo"; return true; }
            close_proc();
        } else if (hPipe != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipe);
            dbg("nsudo spawn failed");
        }
    }

    // 2) 临时服务提权：SCM 以 SYSTEM 身份拉起调节器（Win11 上绕 PPL 限制）
    dbg("try service");
    {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE) {
            bool sp = spawn_elevated_via_service(elevator_path, pipe_name);
            dbg(sp ? "service created" : "service create failed");
            if (sp) {
                HANDLE c = wait_for_client(hPipe, 12000, nullptr);
                dbg("service wait done");
                if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "service"; return true; }
                stop_service();
            } else {
                CloseHandle(hPipe);
            }
        }
    }

    // 3) TrustedInstaller 服务 token 提权（Win10/11 上 NSudo 的 WTS 枚举会失败）
    dbg("try ti");
    {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE) {
            bool sp = spawn_elevated_via_ti(elevator_path, pipe_name, workdir);
            dbg(sp ? "ti spawned" : "ti spawn failed");
            if (sp) {
                HANDLE c = wait_for_client(hPipe, 15000, g_proc);
                dbg("ti wait done");
                if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "ti"; return true; }
                close_proc();
            } else {
                CloseHandle(hPipe);
            }
        }
    }

    // 3) 兜底：lsass token 提权
    dbg("try lsass");
    {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE) {
            bool sp = spawn_elevated_via_lsass(elevator_path, pipe_name, workdir);
            dbg(sp ? "lsass spawned" : "lsass spawn failed");
            if (sp) {
            HANDLE c = wait_for_client(hPipe, 15000, g_proc);
            dbg("lsass wait done");
            if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "lsass"; return true; }
            close_proc();
            } else {
                CloseHandle(hPipe);
            }
        }
    }

    // 4) 兜底：任意 SYSTEM token
    dbg("try system token");
    {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE) {
            bool sp = spawn_elevated_via_system_token(elevator_path, pipe_name, workdir);
            dbg(sp ? "system token spawned" : "system token failed");
            if (sp) {
                HANDLE c = wait_for_client(hPipe, 15000, g_proc);
                dbg("system token wait done");
                if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "system-token"; return true; }
                close_proc();
            } else {
                CloseHandle(hPipe);
            }
        }
    }

    // 3) 测试/调试：本机直起（不提权）
    {
        HANDLE hPipe = create_pipe_server(pipe_name);
        if (hPipe != INVALID_HANDLE_VALUE) {
            std::string cmd = "\"" + elevator_path + "\" --pipe \"" + pipe_name + "\"";
            std::string mutable_cmd = cmd;
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (CreateProcessA(nullptr, &mutable_cmd[0], nullptr, nullptr, FALSE,
                               CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi)) {
                g_proc = pi.hProcess;
                CloseHandle(pi.hThread);
                HANDLE c = wait_for_client(hPipe, 10000, g_proc);
                if (c != INVALID_HANDLE_VALUE) { g_pipe = hPipe; g_mode = "direct"; return true; }
                close_proc();
            } else {
                CloseHandle(hPipe);
            }
        }
    }

    return false;
}

bool remote_call(const std::string& op, const mj::Value& params, RemoteResult& res) {
    res = RemoteResult{};
    if (g_pipe == INVALID_HANDLE_VALUE) { res.error = "elevator not connected"; return false; }

    mj::Value req = mj::Value::make_object();
    req["op"] = mj::Value(op);
    if (params.is_obj()) {
        for (auto& kv : params.obj) req[kv.first] = kv.second;
    }
    std::string line_out = req.dump();
    line_out += "\n";

    DWORD written = 0;
    if (!WriteFile(g_pipe, line_out.c_str(), (DWORD)line_out.size(), &written, nullptr)) {
        res.error = "WriteFile failed";
        return false;
    }

    // 按行读响应
    std::string line;
    char ch;
    DWORD rn = 0;
    while (ReadFile(g_pipe, &ch, 1, &rn, nullptr) && rn == 1) {
        if (ch == '\n') break;
        if (ch != '\r') line += ch;
    }
    if (line.empty()) { res.error = "ReadFile failed"; return false; }

    mj::Value resp;
    if (!mj::Value::parse(line, resp) || !resp.is_obj()) {
        res.error = "bad response json";
        return false;
    }
    res.ok = resp.get_bool("ok", false);
    res.out = resp.get_str("out");
    res.err = resp.get_str("err");
    res.error = resp.get_str("error");
    res.code = (int)resp.get_num("code", 0);
    return res.ok;
}

bool run_remote(const std::string& cmd,
                std::string& out_stdout,
                std::string& out_stderr,
                int* out_exit_code,
                std::string& out_error) {
    mj::Value p = mj::Value::make_object();
    p["cmd"] = mj::Value(cmd);
    RemoteResult r;
    bool ok = remote_call("shell", p, r);
    out_stdout = r.out;
    out_stderr = r.err;
    out_error = r.error;
    if (out_exit_code) *out_exit_code = r.code;
    return ok;
}
void stop_elevator() {
    if (g_pipe != INVALID_HANDLE_VALUE) {
        DisconnectNamedPipe(g_pipe);
        CloseHandle(g_pipe);
        g_pipe = INVALID_HANDLE_VALUE;
    }
    close_proc();
    stop_service();
}

} // namespace ess






