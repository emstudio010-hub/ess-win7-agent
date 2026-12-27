// elevator_client.hpp — 主程序侧命名管道服务端 + 调节器拉起
#pragma once
#include <string>
#include "../common/json.hpp"

namespace ess {

struct RemoteResult {
    bool ok = false;
    std::string out;      // 输出（shell: stdout；read: 文件内容；list/grep/glob: 文本）
    std::string err;      // stderr
    std::string error;    // 失败原因
    int code = 0;         // 退出码
};

// 建管道服务端 → 用 NSudo 拉起调节器 → 等它连上来
bool start_elevator(const std::string& nsudo_path,
                    const std::string& elevator_path,
                    const std::string& priv,
                    const std::string& pipe_name,
                    const std::string& workdir);

// 通用调用：op = shell/read/write/list/grep/glob
bool remote_call(const std::string& op, const mj::Value& params, RemoteResult& res);

// 便捷：执行 shell 命令
bool run_remote(const std::string& cmd,
                std::string& out_stdout,
                std::string& out_stderr,
                int* out_exit_code,
                std::string& out_error);

void stop_elevator();

// 当前是否已连接
bool elevator_ready();

// 实际生效的提权路径：nsudo / ti / lsass / system-token / direct
const char* last_elevation_mode();

} // namespace ess
