#pragma once
#include "base.hpp"
#include <cctype>
struct Session {
    wstring dir;
    string id;
    Handle lock;
    Value turns = Value::make_array();
    explicit Session(wstring root = L"") {
        if (root.empty()) {
            wchar_t buf[MAX_PATH];
            if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buf)))
                throw Error("无法访问本地应用数据目录");
            root = wstring(buf) + L"\\EssAgent\\sessions";
        }
        dir = root;
        int rc = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        if (rc != ERROR_SUCCESS && rc != ERROR_ALREADY_EXISTS && rc != ERROR_FILE_EXISTS)
            throw Error(winerr("无法创建会话目录", rc));
    }
    static bool valid(const string& s) {
        return !s.empty() && s.size() <= 64 &&
               s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                   string::npos;
    }
    static string fresh() {
        SYSTEMTIME t;
        GetLocalTime(&t);
        char b[40];
        sprintf_s(b, "%04d%02d%02d-%02d%02d%02d-", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        return string(b) + uid().substr(0, 6);
    }
    wstring path(const string& name) const { return dir + L"\\s-" + wide(name) + L".json"; }
    std::vector<string> list() const {
        std::vector<std::pair<ULONGLONG, string>> rows;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((dir + L"\\s-*.json").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                string s = utf8(fd.cFileName);
                if (s.size() < 8)
                    continue;
                s = s.substr(2, s.size() - 7);
                if (valid(s))
                    rows.push_back({((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) |
                                        fd.ftLastWriteTime.dwLowDateTime,
                                    s});
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(rows.rbegin(), rows.rend());
        std::vector<string> ids;
        for (auto& r : rows)
            ids.push_back(r.second);
        return ids;
    }
    void open(string name, bool create = true, bool mustNew = false) {
        if (!valid(name))
            throw Error("会话名限 1–64 位英文字母、数字、短横线或下划线");
        if (!id.empty() && !_stricmp(name.c_str(), id.c_str())) {
            if (mustNew)
                throw Error("会话已存在");
            return;
        }
        wstring p = path(name);
        Handle next(CreateFileW((p + L".lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        if (!next)
            throw Error(winerr("会话被其他窗口占用或不可写"));
        Value v = Value::make_array();
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (mustNew)
                throw Error("会话已存在，请用 /switch 切换");
            if (!Value::parse(readBytes(p, 8 * 1024 * 1024), v) || !v.is_arr())
                throw Error("会话文件损坏，原件已保留，请新建会话");
            for (auto& row : v.arr)
                if (!row.is_obj() || row.get_str("q").empty())
                    throw Error("会话格式错误，原件已保留");
        } else {
            if (!create || GetLastError() != ERROR_FILE_NOT_FOUND)
                throw Error("会话不存在或不可读");
            atomicSave(p, "[]", false);
        }
        lock.reset(next.h);
        next.h = nullptr;
        id = std::move(name);
        turns = std::move(v);
    }
    void save() {
        string data = turns.dump();
        while (turns.arr.size() > 1 && (turns.arr.size() > 200 || data.size() > 4 * 1024 * 1024)) {
            turns.arr.erase(turns.arr.begin());
            data = turns.dump();
        }
        if (data.size() > 8 * 1024 * 1024)
            throw Error("单轮记录过大，无法保存");
        atomicSave(path(id), data);
    }
    void start(const string& q) {
        Value row = Value::make_object();
        row["q"] = q;
        row["state"] = "pending";
        turns.push(std::move(row));
        save();
    }
    void finish(const string& a, bool ok) {
        auto& row = turns.arr.back();
        row["a"] = clip(a, 262144);
        row["state"] = ok ? "done" : "failed";
        save();
    }
    string transcript() const {
        string text;
        for (auto it = turns.arr.rbegin(); it != turns.arr.rend() && text.size() < 180000; ++it) {
            string a = it->get_str("a", "[上次任务中断，未自动重跑，请先核对结果。]");
            text = "你 › " + it->get_str("q") + "\n\n" +
                   (it->get_str("state") == "done" ? "助手 › " : "状态 › ") + a + "\n\n" + text;
        }
        return text;
    }
};
struct Agent {
    Config cfg;
    Session session;
    Hooks hooks;
    explicit Agent(wstring root = L"") : session(root) {}
    bool ask(const string& prompt);
    string request(const string& prompt);
};
