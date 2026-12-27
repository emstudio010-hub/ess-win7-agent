#include "agent.hpp"
#include <iostream>
#include <process.h>
#include <shellapi.h>
#include <commctrl.h>
#include <imm.h>
#include <fcntl.h>
#include <io.h>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "imm32.lib")
struct Options {
    wstring config = exeDir() + L"\\config.toml", dir;
    string id, prompt, effort;
    bool hide = false, list = false, selftest = false, last = false;
    Options(int argc, wchar_t** argv) {
        for (int i = 1; i < argc; ++i) {
            string a = utf8(argv[i]);
            auto value = [&]() {
                if (++i >= argc)
                    throw Error("缺少参数：" + a);
                return argv[i];
            };
            if (a == "--config")
                config = value();
            else if (a == "--session-dir")
                dir = value();
            else if (a == "--session")
                id = utf8(value());
            else if (a == "--last")
                last = true;
            else if (a == "--prompt")
                prompt = utf8(value());
            else if (a == "--effort")
                effort = utf8(value());
            else if (a == "--hide-think")
                hide = true;
            else if (a == "--list")
                list = true;
            else if (a == "--selftest")
                selftest = true;
            else if (a == "--no-nsudo")
                continue;
            else if (a.size() && a[0] == '-')
                throw Error("不支持的参数：" + a);
            else {
                if (!prompt.empty())
                    prompt += " ";
                prompt += a;
            }
        }
    }
    void configure(Agent& a) {
        if (!load_config(config, a.cfg))
            throw Error("找不到配置，请复制 config.toml.example 为 config.toml：" + utf8(config));
        if (!effort.empty())
            a.cfg.reasoning_effort = effort;
        if (hide)
            a.cfg.show_reasoning = false;
    }
    void select(Agent& a, bool resume) {
        auto& s = a.session;
        if (!id.empty()) {
            s.open(id);
            return;
        }
        if (resume || last) {
            auto ids = s.list();
            if (!ids.empty()) {
                s.open(ids[0], false);
                return;
            }
        }
        s.open(Session::fresh(), true, true);
    }
};
#ifdef ESS_CLI
static bool console(DWORD which) {
    DWORD flags;
    return !!GetConsoleMode(GetStdHandle(which), &flags);
}
static void print(const string& text, bool newline = true) {
    string s = text + (newline ? "\n" : "");
    if (!console(STD_OUTPUT_HANDLE)) {
        fwrite(s.data(), 1, s.size(), stdout);
        fflush(stdout);
        return;
    }
    wstring w = wide(s);
    for (size_t pos = 0; pos < w.size();) {
        DWORD n = 0;
        if (!WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), w.data() + pos,
                           (DWORD)std::min<size_t>(8192, w.size() - pos), &n, nullptr) ||
            !n)
            break;
        pos += n;
    }
}
static bool input(string& line) {
    if (!console(STD_INPUT_HANDLE)) {
        if (!std::getline(std::cin, line))
            return false;
        line = decode(line);
        return true;
    }
    wstring text;
    wchar_t buf[1024];
    DWORD n = 0;
    for (;;) {
        if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buf, 1024, &n, nullptr) || !n)
            return false;
        text.append(buf, n);
        if (text.back() == L'\n' || text.back() == L'\r')
            break;
    }
    line = utf8(text);
    return true;
}
struct ConsoleMode {
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD orig = 0;
    bool ok = false;
    ConsoleMode() {
        if (GetConsoleMode(h, &orig))
            ok = !!SetConsoleMode(h, orig | ENABLE_EXTENDED_FLAGS | ENABLE_QUICK_EDIT_MODE | ENABLE_LINE_INPUT |
                                         ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
    }
    ~ConsoleMode() {
        if (ok)
            SetConsoleMode(h, orig);
    }
};
int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdout), _O_BINARY);
    ConsoleMode mode;
    try {
        Options opt(argc, argv);
        Agent a(opt.dir);
        auto& s = a.session;
        if (opt.list) {
            for (auto& id : s.list())
                print(id);
            return 0;
        }
        if (opt.selftest) {
            print(runTool("system_status", Value::make_object(), a.hooks));
            return 0;
        }
        opt.configure(a);
        opt.select(a, opt.prompt.empty());
        a.hooks.log = [](const string& s) { print(s); };
        a.hooks.confirm = [](const string& details) {
            if (!console(STD_INPUT_HANDLE) || !console(STD_OUTPUT_HANDLE))
                return false;
            print("工具结果将发送给配置的模型。确认以下操作？\n" + details +
                      "\n输入 YES 批准本次，其他输入拒绝：",
                  false);
            string line;
            return input(line) && trim(line) == "YES";
        };
        if (!opt.prompt.empty())
            return a.ask(opt.prompt) ? 0 : 2;
        print("Ess Agent 2  /new [ID]  /list  /switch ID  /history  /status  /exit");
        print("[会话] " + s.id);
        if (!s.turns.arr.empty())
            print(s.transcript());
        if (!ordinaryUser())
            print("[提示] 当前权限已提升，命令和写入禁用。请从普通用户桌面启动。");
        string line;
        bool ok = true;
        for (;;) {
            if (console(STD_INPUT_HANDLE))
                print("you> ", false);
            if (!input(line))
                break;
            line = trim(line);
            if (line.empty())
                continue;
            if (line == "exit" || line == "quit" || line == "/exit")
                break;
            try {
                if (line == "/list") {
                    for (auto& id : s.list())
                        print((s.id == id ? "* " : "  ") + id);
                    continue;
                }
                if (line == "/history") {
                    print(s.transcript());
                    continue;
                }
                if (line == "/status") {
                    print(runTool("system_status", Value::make_object(), a.hooks));
                    continue;
                }
                if (line == "reset" || line == "/reset" || line == "/new" || !line.compare(0, 5, "/new ")) {
                    s.open(line.rfind("/new ", 0) == 0 ? trim(line.substr(5)) : Session::fresh(), true, true);
                    print("[会话] " + s.id);
                    continue;
                }
                if (!line.compare(0, 8, "/switch ")) {
                    s.open(trim(line.substr(8)), false);
                    print("[会话] " + s.id + "\n" + s.transcript());
                    continue;
                }
                if (!a.ask(line))
                    ok = false;
            } catch (const std::exception& e) {
                print(e.what());
                ok = false;
            }
        }
        return ok ? 0 : 2;
    } catch (const std::exception& e) {
        print(e.what());
        return 1;
    }
}
#else
namespace {
constexpr UINT LOG = WM_APP + 1, CONFIRM = WM_APP + 2, DONE = WM_APP + 3;
enum { NEW = 101, PICK, SEND, STOP, COPY, INPUT, OUTPUT, STATE, LABEL, CHECK };
struct Window {
    Agent& a;
    Options& opt;
    HWND win{}, input{}, out{}, pick{}, state{}, send{}, stop{}, create{}, copy{}, label{}, check{};
    HFONT font{};
    bool busy = false, closing = false, composing = false;
    Handle worker;
    string pending;
    std::vector<string> ids;
    Window(Agent& a, Options& opt) : a(a), opt(opt) {}
    static LRESULT CALLBACK editProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        Window* self = (Window*)data;
        if (m == WM_IME_STARTCOMPOSITION)
            self->composing = true;
        if (m == WM_IME_ENDCOMPOSITION)
            self->composing = false;
        if (m == WM_KEYDOWN && w == 'A' && GetKeyState(VK_CONTROL) < 0) {
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        if (h == self->input && m == WM_CHAR && w == L'\r' && !self->composing && GetKeyState(VK_SHIFT) >= 0) {
            SendMessageW(self->win, WM_COMMAND, SEND, 0);
            return 0;
        }
        return DefSubclassProc(h, m, w, l);
    }
    HWND control(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
        HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, win,
                                 (HMENU)(INT_PTR)id, nullptr, nullptr);
        if (!h)
            throw Error(winerr("创建控件"));
        SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
        return h;
    }
    static wstring lines(const string& s) {
        wstring result;
        for (wchar_t c : wide(s)) {
            if (c == '\r')
                continue;
            if (c == '\n')
                result += L'\r';
            result += c ? c : L' ';
        }
        return result;
    }
    void append(const string& s) {
        wstring w = lines(s + "\n\n");
        int n = GetWindowTextLengthW(out);
        DWORD first = 0, last = 0;
        SendMessageW(out, EM_GETSEL, (WPARAM)&first, (LPARAM)&last);
        if (n > 600000) {
            first = last = 0;
            SendMessageW(out, EM_SETSEL, 0, n - 300000);
            SendMessageW(out, EM_REPLACESEL, FALSE, (LPARAM)L"");
        }
        SendMessageW(out, EM_SETSEL, GetWindowTextLengthW(out), -1);
        SendMessageW(out, EM_REPLACESEL, FALSE, (LPARAM)w.c_str());
        if (first != last)
            SendMessageW(out, EM_SETSEL, first, last);
        else
            SendMessageW(out, EM_SCROLLCARET, 0, 0);
    }
    void status(const wstring& s) { SetWindowTextW(state, s.c_str()); }
    void idle() {
        status(!ordinaryUser() ? L"管理员窗口：命令和写入已禁用，请以普通用户打开。"
                               : L"Enter 发送   ·   Shift+Enter 换行   ·   Ctrl+A / C / V 选择、复制、粘贴");
    }
    void refresh() {
        ids = a.session.list();
        SendMessageW(pick, CB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < ids.size(); ++i) {
            SendMessageW(pick, CB_ADDSTRING, 0, (LPARAM)wide(ids[i]).c_str());
            if (ids[i] == a.session.id)
                SendMessageW(pick, CB_SETCURSEL, i, 0);
        }
        SetWindowTextW(out, lines(a.session.transcript()).c_str());
        SendMessageW(out, EM_SETSEL, GetWindowTextLengthW(out), -1);
        SendMessageW(out, EM_SCROLLCARET, 0, 0);
        if (a.session.turns.arr.empty())
            append("输入要排查的问题，或点击「本机状态」查看内存与磁盘。\n会话保存在本机，关闭后可从上方列表继"
                   "续。选择工具前请核对操作内容。");
        if (a.cfg.api_key.empty())
            append("请先在 config.toml 中填写 api_key，保存后直接发送即可。");
        idle();
        SetFocus(input);
    }
    void init() {
        font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                           L"Microsoft YaHei UI");
        label = control(L"STATIC", L"会话", SS_CENTERIMAGE, LABEL);
        pick = control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, PICK);
        create = control(L"BUTTON", L"新建会话", WS_TABSTOP, NEW);
        copy = control(L"BUTTON", L"复制记录", WS_TABSTOP, COPY);
        check = control(L"BUTTON", L"本机状态", WS_TABSTOP, CHECK);
        out = control(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL,
                      OUTPUT, WS_EX_CLIENTEDGE);
        input = control(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                        INPUT, WS_EX_CLIENTEDGE);
        SendMessageW(out, EM_SETLIMITTEXT, 1500000, 0);
        SendMessageW(input, EM_SETLIMITTEXT, 65536, 0);
        for (HWND h : {out, input}) {
            SetWindowSubclass(h, editProc, 1, (DWORD_PTR)this);
            SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(9, 9));
        }
        send = control(L"BUTTON", L"发送", BS_DEFPUSHBUTTON | WS_TABSTOP, SEND);
        stop = control(L"BUTTON", L"停止", WS_TABSTOP, STOP);
        EnableWindow(stop, FALSE);
        state = control(L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS, STATE);
        a.hooks.log = [this](const string& s) { SendMessageW(win, LOG, 0, (LPARAM)&s); };
        a.hooks.confirm = [this](const string& s) {
            return SendMessageW(win, CONFIRM, 0, (LPARAM)&s) == IDYES;
        };
        refresh();
        if (!opt.prompt.empty()) {
            SetWindowTextW(input, wide(opt.prompt).c_str());
            PostMessageW(win, WM_COMMAND, SEND, 0);
        }
    }
    void layout(int w, int h) {
        if (!input)
            return;
        auto move = [](HWND c, int x, int y, int cx, int cy) { MoveWindow(c, x, y, cx, cy, TRUE); };
        move(label, 16, 13, 46, 32);
        move(pick, 64, 14, w - 402, 360);
        move(create, w - 328, 12, 100, 34);
        move(check, w - 222, 12, 100, 34);
        move(copy, w - 116, 12, 100, 34);
        move(out, 16, 58, w - 32, h - 214);
        move(state, 17, h - 151, w - 34, 29);
        move(input, 16, h - 116, w - 148, 100);
        move(send, w - 120, h - 116, 104, 46);
        move(stop, w - 120, h - 62, 104, 46);
    }
    void setBusy(bool b) {
        busy = b;
        for (HWND h : {send, create, pick, check})
            EnableWindow(h, !b);
        EnableWindow(stop, b);
    }
    static unsigned __stdcall askWorker(void* context) {
        auto self = static_cast<Window*>(context);
        bool ok = false;
        try {
            ok = self->a.ask(self->pending);
        } catch (...) {
        }
        PostMessageW(self->win, DONE, ok, 0);
        return 0;
    }
    void submit() {
        if (busy)
            return;
        wstring w(GetWindowTextLengthW(input) + 1, 0);
        w.resize(GetWindowTextW(input, &w[0], (int)w.size()));
        string q = trim(utf8(w));
        if (q.empty())
            return;
        a.cfg = Config{};
        opt.configure(a);
        if (a.cfg.api_key.empty()) {
            status(L"请填写 config.toml 的 api_key，保存后重新发送。");
            return;
        }
        a.hooks.stop = false;
        setBusy(true);
        status(L"处理中  ·  可继续输入或复制记录");
        SetWindowTextW(input, L"");
        append("你 › " + q);
        try {
            pending = q;
            worker.reset(reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, askWorker, this, 0, nullptr)));
            if (!worker)
                throw Error("无法创建工作线程");
        } catch (...) {
            setBusy(false);
            SetWindowTextW(input, w.c_str());
            throw;
        }
        SetFocus(input);
    }
    LRESULT handle(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
        case WM_GETMINMAXINFO:
            ((MINMAXINFO*)l)->ptMinTrackSize = {650, 460};
            return 0;
        case WM_SIZE:
            if (w != SIZE_MINIMIZED)
                layout(LOWORD(l), HIWORD(l));
            return 0;
        case WM_SETFOCUS:
            if (input)
                SetFocus(input);
            return 0;
        case LOG:
            append(*(const string*)l);
            return 0;
        case CONFIRM: {
            if (a.hooks.stop)
                return IDNO;
            wstring text = L"仅批准这一次？结果会发送给配置的模型。\n\n" + wide(*(const string*)l);
            return MessageBoxW(win, text.c_str(), L"核对工具调用", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        }
        case DONE:
            if (worker) {
                WaitForSingleObject(worker.h, INFINITE);
                worker.reset();
                pending.clear();
            }
            setBusy(false);
            if (closing) {
                DestroyWindow(win);
                return 0;
            }
            if (w)
                idle();
            else
                status(L"任务未完成，请查看上方提示。可继续发送。");
            return 0;
        case WM_COMMAND:
            switch (LOWORD(w)) {
            case NEW:
                if (!busy) {
                    a.session.open(Session::fresh(), true, true);
                    SetWindowTextW(input, L"");
                    refresh();
                }
                return 0;
            case PICK:
                if (!busy && HIWORD(w) == CBN_SELCHANGE) {
                    size_t i = SendMessageW(pick, CB_GETCURSEL, 0, 0);
                    if (i < ids.size()) {
                        try {
                            a.session.open(ids[i], false);
                            SetWindowTextW(input, L"");
                        } catch (...) {
                            refresh();
                            throw;
                        }
                        refresh();
                    }
                }
                return 0;
            case CHECK:
                if (!busy)
                    append(runTool("system_status", Value::make_object(), a.hooks));
                return 0;
            case COPY:
                SendMessageW(out, EM_SETSEL, 0, -1);
                SendMessageW(out, WM_COPY, 0, 0);
                SetFocus(out);
                return 0;
            case SEND:
                submit();
                return 0;
            case STOP:
                a.hooks.stop = true;
                EnableWindow(stop, FALSE);
                status(L"停止中：网络请求返回后结束，不再执行下一项。");
                return 0;
            }
            break;
        case WM_CLOSE:
            if (busy) {
                int result = MessageBoxW(
                    win, L"任务仍在进行。\n是：最小化窗口并继续\n否：停止任务后退出\n取消：返回窗口",
                    L"Ess Agent", MB_YESNOCANCEL | MB_ICONQUESTION);
                if (!busy) {
                    if (result != IDCANCEL)
                        DestroyWindow(win);
                    return 0;
                }
                if (result == IDYES)
                    ShowWindow(win, SW_MINIMIZE);
                else if (result == IDNO) {
                    closing = true;
                    a.hooks.stop = true;
                    status(L"正在停止，完成后关闭窗口…");
                }
                return 0;
            }
            DestroyWindow(win);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(win, m, w, l);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto self = (Window*)((CREATESTRUCTW*)l)->lpCreateParams;
            self->win = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        }
        auto self = (Window*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (!self)
            return DefWindowProcW(h, m, w, l);
        try {
            return self->handle(m, w, l);
        } catch (const std::exception& e) {
            MessageBoxW(h, wide(e.what()).c_str(), L"Ess Agent", MB_ICONERROR);
            return 0;
        }
    }
};
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    try {
        int argc = 0;
        auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        Options opt(argc, argv);
        LocalFree(argv);
        Agent a(opt.dir);
        opt.configure(a);
        string warning;
        try {
            opt.select(a, true);
        } catch (const std::exception& e) {
            warning = e.what();
            a.session.open(Session::fresh(), true, true);
        }
        SetProcessDPIAware();
        INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&cc);
        Window window(a, opt);
        WNDCLASSW wc{};
        wc.lpfnWndProc = Window::proc;
        wc.hInstance = instance;
        wc.lpszClassName = L"EssAgent.Native.2";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        if (!RegisterClassW(&wc))
            throw Error(winerr("注册窗口"));
        HWND win = CreateWindowW(wc.lpszClassName, L"Ess Agent  ·  Windows 维护助手",
                                 WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 920, 690,
                                 nullptr, nullptr, instance, &window);
        if (!win)
            throw Error(winerr("打开窗口"));
        window.init();
        RECT r{};
        GetClientRect(win, &r);
        window.layout(r.right, r.bottom);
        if (!warning.empty())
            window.append("[已另开会话] " + warning);
        ShowWindow(win, show);
        UpdateWindow(win);
        SetFocus(window.input);
        MSG m{};
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && GetKeyState(VK_CONTROL) >= 0) {
                SetFocus(GetNextDlgTabItem(win, GetFocus(), GetKeyState(VK_SHIFT) < 0));
                continue;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (window.worker)
            ExitProcess(0);
        DeleteObject(window.font);
        return 0;
    } catch (const std::exception& e) {
        MessageBoxW(nullptr, wide(e.what()).c_str(), L"Ess Agent", MB_ICONERROR);
        return 1;
    }
}
#endif
