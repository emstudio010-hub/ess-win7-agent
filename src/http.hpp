// http.hpp — 极简 WinHTTP POST（Win7 自带，零依赖）
#pragma once
#include <string>

namespace ess {

// POST JSON；成功返回 true，resp 为响应体
bool http_post_json(const std::string& url,
                    const std::string& bearer,
                    const std::string& body,
                    std::string& resp,
                    std::string& err,
                    int* status_code = nullptr);

} // namespace ess
