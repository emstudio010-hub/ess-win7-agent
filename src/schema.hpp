#pragma once
static Value build_tools() {
    Value tools = Value::make_array();

    auto add = [&](const char* name, const char* desc, Value props, Value required) {
        Value fn = Value::make_object();
        fn["name"] = Value(name);
        fn["description"] = Value(desc);
        Value schema = Value::make_object();
        schema["type"] = Value("object");
        schema["properties"] = props;
        schema["required"] = required;
        fn["parameters"] = schema;
        Value t = Value::make_object();
        t["type"] = Value("function");
        t["function"] = fn;
        tools.push(t);
    };

    add("system_status", "本机内存、处理器数量和系统盘剩余空间（不含标识符）", Value::make_object(),
        Value::make_array());
    // shell
    {
        Value props = Value::make_object();
        props["command"] = Value::make_object();
        props["command"]["type"] = Value("string");
        props["command"]["description"] = Value("要执行的 cmd 命令");
        props["cwd"] = Value::make_object();
        props["cwd"]["type"] = Value("string");
        props["cwd"]["description"] = Value("工作目录（可选）");
        Value req = Value::make_array();
        req.push(Value("command"));
        add("shell", "用 cmd.exe /c 执行命令，返回退出码、合并的标准输出及错误输出", props, req);
    }
    // read_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("文件路径（可含中文）");
        props["max_bytes"] = Value::make_object();
        props["max_bytes"]["type"] = Value("integer");
        props["max_bytes"]["description"] = Value("最多读取字节数（默认 32768）");
        Value req = Value::make_array();
        req.push(Value("path"));
        add("read_file", "读取文本文件内容（UTF-8 或本地编码）", props, req);
    }
    // write_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("文件路径");
        props["content"] = Value::make_object();
        props["content"]["type"] = Value("string");
        props["content"]["description"] = Value("要写入的完整内容");
        Value req = Value::make_array();
        req.push(Value("path"));
        req.push(Value("content"));
        add("write_file", "创建或覆盖写入文件（自动建目录由 shell 负责）", props, req);
    }
    // edit_file
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["old_string"] = Value::make_object();
        props["old_string"]["type"] = Value("string");
        props["new_string"] = Value::make_object();
        props["new_string"]["type"] = Value("string");
        props["replace_all"] = Value::make_object();
        props["replace_all"]["type"] = Value("boolean");
        Value req = Value::make_array();
        req.push(Value("path"));
        req.push(Value("old_string"));
        req.push(Value("new_string"));
        add("edit_file", "把文件中的 old_string 替换为 new_string（默认只替换一处）", props, req);
    }
    // list_dir
    {
        Value props = Value::make_object();
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        Value req = Value::make_array();
        req.push(Value("path"));
        add("list_dir", "列目录，每行：name<TAB>FILE|DIR<TAB>size", props, req);
    }
    // grep
    {
        Value props = Value::make_object();
        props["pattern"] = Value::make_object();
        props["pattern"]["type"] = Value("string");
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("搜索根目录（默认当前目录）");
        Value req = Value::make_array();
        req.push(Value("pattern"));
        add("grep", "递归搜索文本文件，返回 file:line: 匹配行", props, req);
    }
    // glob
    {
        Value props = Value::make_object();
        props["pattern"] = Value::make_object();
        props["pattern"]["type"] = Value("string");
        props["path"] = Value::make_object();
        props["path"]["type"] = Value("string");
        props["path"]["description"] = Value("搜索根目录（默认当前目录）");
        Value req = Value::make_array();
        req.push(Value("pattern"));
        add("glob", "按通配符（* ?）查找文件", props, req);
    }

    return tools;
}
