#include "../src/base.hpp"
#include <cstdio>
static void require(bool ok) {
    if (!ok)
        throw Error("unexpected result");
}
int wmain() {
    try {
        wchar_t tmp[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, tmp))
            return 1;
        wstring dir = wstring(tmp) + L"ess-test-" + wide(uid());
        if (!CreateDirectoryW(dir.c_str(), nullptr))
            return 1;
        wstring file = dir + L"\\中文.txt";
        atomicSave(file, "line 1\n第二行\n", false);
        Hooks h;
        h.confirm = [](const string&) { return true; };
        Value a = Value::make_object();
        a["path"] = utf8(dir);
        require(runTool("list_dir", a, h).find("中文.txt") != string::npos);
        a["pattern"] = "*.txt";
        require(runTool("glob", a, h).find("中文.txt") != string::npos);
        a["pattern"] = "第二行";
        require(runTool("grep", a, h).find(":2: 第二行") != string::npos);
        a["path"] = utf8(file);
        require(runTool("read_file", a, h) == "line 1\n第二行\n");
        h.confirm = [](const string&) { return false; };
        bool refused = false;
        try {
            runTool("read_file", a, h);
        } catch (const Error&) {
            refused = true;
        }
        require(refused);
        h.confirm = [](const string&) { return true; };
        Value cmd = Value::make_object();
        cmd["cwd"] = utf8(dir);
        cmd["command"] = "echo ordinary-user-test";
        if (!ordinaryUser()) {
            bool blocked = false;
            try {
                runTool("shell", cmd, h);
            } catch (const Error&) {
                blocked = true;
            }
            require(blocked);
            puts("PASS: list, glob, grep, read, denial, elevation guard; command/write skipped in elevated "
                 "test host");
        } else {
            require(runTool("shell", cmd, h).find("ordinary-user-test") != string::npos);
            cmd["command"] = "for /L %i in (1,1,5000) do @echo stderr-%i 1>&2";
            require(runTool("shell", cmd, h).find("输出已截断") != string::npos);
            a["old_string"] = "第二行";
            a["new_string"] = "changed";
            runTool("edit_file", a, h);
            require(readBytes(file, 200) == "line 1\nchanged\n");
            wstring extra = dir + L"\\new.txt";
            a["path"] = utf8(extra);
            a["content"] = "new";
            runTool("write_file", a, h);
            require(readBytes(extra, 100) == "new");
            DeleteFileW(extra.c_str());
            WIN32_FIND_DATAW fd{};
            HANDLE find = FindFirstFileW((file + L".bak-*").c_str(), &fd);
            require(find != INVALID_HANDLE_VALUE);
            FindClose(find);
            wstring bak = dir + L"\\" + fd.cFileName;
            require(readBytes(bak, 200) == "line 1\n第二行\n");
            DeleteFileW(bak.c_str());
            puts("PASS: list, glob, grep, read, denial, edit, write, backup, command and high-volume stderr");
        }
        DeleteFileW(file.c_str());
        RemoveDirectoryW(dir.c_str());
        return 0;
    } catch (const std::exception& e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
