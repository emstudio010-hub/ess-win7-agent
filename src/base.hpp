#pragma once
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "config.hpp"
#include "../common/json.hpp"
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
using mj::Value;
using std::string;
using std::wstring;
using Error = std::runtime_error;
struct Handle {
    HANDLE h;
    explicit Handle(HANDLE v = nullptr) : h(v) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
    void reset(HANDLE v = nullptr) {
        if (*this)
            CloseHandle(h);
        h = v;
    }
};
inline string winerr(const string& where, DWORD code = GetLastError()) {
    return where + " (Win32 " + std::to_string(code) + ")";
}
inline wstring wide(const string& s, UINT cp = CP_UTF8) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    if (n)
        MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
inline string utf8(const wstring& w) {
    if (w.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string s(n, 0);
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline string decode(const string& s, UINT alt = CP_ACP) {
    if (s.empty())
        return {};
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0))
        return s;
    return utf8(wide(s, alt));
}
inline string clip(const string& s, size_t limit) {
    if (s.size() <= limit)
        return s;
    while (limit && (s[limit] & 0xc0) == 0x80)
        --limit;
    return s.substr(0, limit) + "\n[内容过长，已截断]";
}
inline wstring exeDir() {
    wchar_t path[32768] = {};
    GetModuleFileNameW(nullptr, path, 32768);
    wstring p(path);
    return p.substr(0, p.find_last_of(L"\\/"));
}
inline string uid() {
    GUID g{};
    if (FAILED(CoCreateGuid(&g)))
        throw Error("无法生成会话 ID");
    wchar_t b[48];
    StringFromGUID2(g, b, 48);
    return utf8(wstring(b + 1, 36));
}
inline void atomicSave(const wstring& path, const string& bytes, bool replace = true) {
    wstring tmp = path + L"." + wide(uid()) + L".tmp";
    Handle f(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f)
        throw Error(winerr("无法创建临时文件"));
    DWORD wrote = 0;
    bool ok = WriteFile(f.h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size() &&
              FlushFileBuffers(f.h);
    DWORD e = GetLastError();
    f.reset();
    if (ok && MoveFileExW(tmp.c_str(), path.c_str(),
                          MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
        return;
    if (ok)
        e = GetLastError();
    DeleteFileW(tmp.c_str());
    throw Error(winerr("文件保存失败", e));
}
inline string readBytes(const wstring& path, size_t limit, bool truncate = false) {
    Handle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f)
        throw Error(winerr("无法读取文件"));
    LARGE_INTEGER size{};
    if (GetFileType(f.h) != FILE_TYPE_DISK || !GetFileSizeEx(f.h, &size) || size.QuadPart < 0)
        throw Error("不是普通文件");
    if (size.QuadPart > (LONGLONG)limit && !truncate)
        throw Error("文件超出大小限制，未修改");
    string s((size_t)std::min<LONGLONG>(size.QuadPart, limit), 0);
    DWORD got = 0;
    if (!s.empty() && (!ReadFile(f.h, &s[0], (DWORD)s.size(), &got, nullptr) || got != s.size()))
        throw Error(winerr("文件读取不完整"));
    return s;
}
inline bool ordinaryUser() {
    Handle token;
    TOKEN_ELEVATION el{};
    DWORD bytes = 0;
    return OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.h) &&
           GetTokenInformation(token.h, TokenElevation, &el, sizeof(el), &bytes) && !el.TokenIsElevated;
}
struct Hooks {
    std::function<void(const string&)> log;
    std::function<bool(const string&)> confirm;
    std::atomic<bool> stop{false};
};
string runTool(const string&, const Value&, Hooks&);
