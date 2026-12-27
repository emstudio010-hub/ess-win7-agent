#include "base.hpp"
#include "http.hpp"
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
namespace ess {
struct Internet {
    HINTERNET h;
    explicit Internet(HINTERNET v) : h(v) {}
    ~Internet() {
        if (h)
            WinHttpCloseHandle(h);
    }
    Internet(const Internet&) = delete;
    operator HINTERNET() const { return h; }
};
bool http_post_json(const string& url, const string& key, const string& body, string& resp, string& err,
                    int* status) {
    resp.clear();
    err.clear();
    if (status)
        *status = 0;
    auto fail = [&](const char* where) {
        DWORD e = GetLastError();
        err = winerr(where, e);
        if (e == 12002)
            err += "：请求超时，请检查网络、代理和服务响应时间。";
        if (e == 12175)
            err += "：安全连接失败，请核对系统时间、证书链和 TLS 支持。";
        return false;
    };
    wstring w = wide(url);
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof(u);
    u.dwHostNameLength = u.dwUrlPathLength = u.dwUserNameLength = u.dwPasswordLength = u.dwExtraInfoLength =
        (DWORD)-1;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u))
        return fail("URL");
    wstring host(u.lpszHostName, u.dwHostNameLength), path(u.lpszUrlPath, u.dwUrlPathLength);
    bool secure = u.nScheme == INTERNET_SCHEME_HTTPS;
    if (u.dwUserNameLength || u.dwPasswordLength || u.dwExtraInfoLength ||
        (!secure && !(u.nScheme == INTERNET_SCHEME_HTTP && host == L"127.0.0.1"))) {
        err = "base_url 请使用 HTTPS，或本机 127.0.0.1 HTTP；不得包含密码、查询或片段";
        return false;
    }
    Internet session(WinHttpOpen(L"EssAgent/2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0));
    if (!session.h)
        return fail("WinHttpOpen");
    if (!WinHttpSetTimeouts(session, 10000, 15000, 30000, 90000))
        return fail("设置超时");
    DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    if (secure && !WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof(tls)))
        return fail("TLS 1.2");
    Internet connection(WinHttpConnect(session, host.c_str(), u.nPort, 0));
    if (!connection.h)
        return fail("连接");
    Internet request(WinHttpOpenRequest(connection, L"POST", path.c_str(), nullptr, nullptr, nullptr,
                                        secure ? WINHTTP_FLAG_SECURE : 0));
    if (!request.h)
        return fail("创建请求");
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)))
        return fail("重定向设置");
    wstring headers = L"Content-Type: application/json\r\nAuthorization: Bearer " + wide(key) + L"\r\n";
    if (!WinHttpSendRequest(request, headers.c_str(), (DWORD)headers.size(), (LPVOID)body.data(),
                            (DWORD)body.size(), (DWORD)body.size(), 0))
        return fail("发送");
    if (!WinHttpReceiveResponse(request, nullptr))
        return fail("接收");
    DWORD code = 0, len = sizeof(code);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code,
                             &len, nullptr))
        return fail("响应状态");
    if (status)
        *status = code;
    if (code != 200) {
        err = "HTTP " + std::to_string(code);
        if (code == 401 || code == 403)
            err += "：检查密钥和模型访问权限";
        return false;
    }
    char buf[16384];
    DWORD n;
    ULONGLONG start = GetTickCount64();
    for (;;) {
        if (!WinHttpReadData(request, buf, sizeof(buf), &n))
            return fail("响应中断");
        if (!n)
            break;
        if (resp.size() + n > 4 * 1024 * 1024 || GetTickCount64() - start > 120000) {
            err = "响应过大或耗时过长";
            return false;
        }
        resp.append(buf, n);
    }
    return true;
}
} // namespace ess
