# RT-Forge v3.1.0 — AI 编程代理

> **RT-Forge** 是一款生产级 AI 编程代理，运行在安全沙箱中，通过大语言模型驱动文件操作、命令执行和代码修改。
> 支持流式响应、工具调用、审查门控和原子文件操作。

---

## 版权信息

```
RT-Forge — AI Coding Agent
Copyright (C) 2026  RT Studio.  Design by sovietianqi.
Licensed under the GNU General Public License v3.0 (GPLv3)
```

## 系统要求

| 依赖 | 版本要求 | 用途 |
|------|----------|------|
| GCC / Clang | C11 支持 | 编译 |
| CMake | >= 3.16 | 构建系统 |
| libcurl | >= 7.0 | HTTP/HTTPS API 通信 |
| SQLite3 | >= 3.20 | 会话和消息持久化 |
| libcjson | >= 1.7 | JSON 解析和生成 |
| pthread | 系统自带 | 多线程 |

## 构建选项

| 选项 | 默认 | 说明 |
|------|------|------|
| `ENABLE_SANITIZERS` | OFF | ASan + UBSan + LeakSanitizer 构建（生产测试） |
| `ENABLE_FUZZING` | OFF | libFuzzer 模糊测试目标（需 clang） |
| `ENABLE_WERROR` | OFF | 将编译器警告视为错误（严格构建） |
| `ENABLE_TESTING` | ON | 构建并注册单元/集成测试（CTest） |

```bash
# 标准 Release 构建
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j$(nproc)

# 严格构建（零警告）
cmake -B build-strict -DCMAKE_BUILD_TYPE=Release -DENABLE_WERROR=ON

# 消毒器构建（内存安全验证）
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON

# 模糊测试构建（clang）
CC=clang cmake -B build-fuzz -DENABLE_FUZZING=ON -DENABLE_TESTING=OFF
```

## 测试

```bash
ctest --test-dir build --output-on-failure    # 运行全部测试
```

| 测试 | 类型 | 覆盖 |
|------|------|------|
| `test_sandbox` | 单元 | 命令白名单、参数过滤、路径边界、目录穿越、Shell 注入、敏感文件 |
| `test_fs` | 单元 | 安全读写、deny 模式、CoW 暂存、原子提交、备份、回滚 |
| `test_state_store` | 单元 | SQLite 持久化、工具调用消息协议、待审查操作、v1→v2 迁移 |
| `test_core` | 单元 | StrBuf/Arena/EventQueue/JsonHelper/Config |
| `test_tools` | 单元 | 8 个工具端到端执行、CoW→审查→原子提交全流程 |
| `integration_cli` | 集成 | init/status/config/tool/review/approve/reject/undo/recover |
| `integration_agent_mock_api` | 集成 | mock SSE 服务器驱动的完整 Agent 闭环（读/写/删/替换/取消/回滚） |

## 安全模型

## 快速开始

### 1. 安装依赖

```bash
# Ubuntu/Debian
sudo apt-get install -y build-essential cmake libcurl4-openssl-dev libsqlite3-dev libcjson-dev

# macOS
brew install cmake curl sqlite3 cjson
```

### 2. 编译

```bash
cd rt-forge
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
```

### 3. 初始化项目

```bash
# 设置 API Key
export OPENAI_API_KEY="sk-your-key-here"

# 在项目目录初始化
./rt-forge init
```

### 4. 开始使用

```bash
# 交互式询问
./rt-forge ask "帮我创建一个 Python Web 服务器"

# 信任模式（自动执行低风险操作）
./rt-forge run "修复 src/main.c 中的编译错误"

# 查看状态
./rt-forge status
```

## 命令参考

| 命令 | 功能 | 示例 |
|------|------|------|
| `init` | 初始化 .rt-forge 元数据目录 | `rt-forge init` |
| `ask <prompt>` | 向 AI 提问（需审查高风险操作） | `rt-forge ask "添加 REST API"` |
| `run <prompt>` | 信任模式运行（trust_level=1） | `rt-forge run "格式化代码"` |
| `review` | 列出待审查的操作 | `rt-forge review` |
| `approve <id>` | 批准待审查操作 | `rt-forge approve 0` |
| `reject <id>` | 拒绝待审查操作 | `rt-forge reject 0` |
| `undo <id>` | 回滚已提交的更改 | `rt-forge undo 0` |
| `status` | 显示项目状态 | `rt-forge status` |
| `config [key] [val]` | 读写配置 | `rt-forge config model gpt-4o` |
| `tool` | 列出所有可用工具 | `rt-forge tool` |
| `session` | 会话管理 | `rt-forge session` |
| `recover` | 崩溃恢复 | `rt-forge recover` |

## 全局选项

| 选项 | 简写 | 说明 |
|------|------|------|
| `--project-root <dir>` | `-p` | 指定项目根目录 |
| `--api-key <key>` | `-k` | 设置 API Key |
| `--model <name>` | `-m` | 指定模型（默认 gpt-4o-mini） |
| `--build` | | 启用构建命令 |
| `--no-stream` | | 禁用流式响应 |
| `--verbose` | `-v` | 详细输出 |
| `--quiet` | `-q` | 静默模式 |
| `--trust <level>` | `-t` | 信任级别（0-2） |
| `--help` | `-h` | 显示帮助 |

## 环境变量

| 变量 | 说明 |
|------|------|
| `OPENAI_API_KEY` | OpenAI API 密钥 |
| `OPENAI_API_BASE` | API 基础 URL（默认 https://api.openai.com/v1） |

## 项目结构

```
rt-forge/
├── CMakeLists.txt              # CMake 构建配置
├── LICENSE                     # GPLv3 许可证
├── README.md                   # 使用说明
├── include/
│   ├── Common.h                # 全局类型定义、错误码、状态枚举
│   ├── ToolRegistry.h          # 工具注册表接口
│   ├── Agent/                  # Agent 模块头文件
│   │   ├── AgentLoop.h         # 主事件循环
│   │   ├── ApiClient.h         # 非阻塞 HTTP/SSE 客户端
│   │   ├── Session.h           # 会话管理
│   │   ├── PromptBuilder.h     # 提示构建器
│   │   └── ModelRouter.h       # 模型路由
│   ├── Config/                 # 配置模块
│   │   ├── Config.h            # 配置加载/保存
│   │   └── Defaults.h          # 默认值常量
│   ├── DB/                     # 数据库模块
│   │   ├── StateStore.h        # SQLite 状态持久化
│   │   └── Schema.h            # 数据库表结构定义
│   ├── Executor/               # 执行器模块
│   │   ├── Sandbox.h           # 安全沙箱、命令白名单
│   │   ├── Subprocess.h        # 子进程管理
│   │   └── Pty.h               # 伪终端
│   ├── FS/                     # 文件系统模块
│   │   ├── Cow.h               # 写时复制 (Copy-on-Write)
│   │   ├── AtomicApply.h       # 原子提交 / 回滚 / 恢复
│   │   └── FileOps.h           # 安全文件读写
│   ├── UI/                     # 用户界面模块
│   │   ├── CliRender.h         # 终端渲染
│   │   └── InputHandler.h      # 非阻塞输入处理
│   └── Util/                   # 工具库
│       ├── StrBuf.h            # 动态字符串缓冲区
│       ├── Arena.h             # 区域分配器
│       ├── JsonHelper.h        # cJSON 安全访问封装
│       └── EventQueue.h        # 环形缓冲区事件队列
└── src/                        # 源文件（与 include 结构对应）
    ├── main.c
    ├── ToolRegistry.c
    ├── Agent/
    ├── Config/
    ├── DB/
    ├── Executor/
    ├── FS/
    ├── UI/
    └── Util/
```

## 架构概览

```
用户输入  →  main.c  →  AgentLoop  →  ApiClient（非阻塞 HTTP/SSE）
                 ↓           ↓
            Config     PromptBuilder  →  Session  →  StateStore（SQLite）
                            ↓
                       ToolRegistry  →  Sandbox（安全检查）
                            ↓
                       Subprocess  →  Cow  →  AtomicApply
                            ↓
                       CliRender / InputHandler（终端交互）
```

## 安全模型

### 三级风险等级

| 等级 | 说明 | 行为 |
|------|------|------|
| **Low** | 只读操作 | trust_level >= 1 时自动执行 |
| **Medium** | 潜在危险 | 需要用户审查 |
| **High** | 破坏性操作 | 需要用户双重确认（输入 YES） |

### 沙箱保障

- **命令白名单**：18 条预定义命令，每条含允许/禁止标志列表
- **资源限制**：CPU 30s、内存 256MB、文件大小 10MB
- **路径限制**：所有操作限定在项目根目录内
- **Shell 注入检测**：拦截分号、管道、反引号等危险字符
- **目录穿越拦截**：检测 `..` 路径和符号链接逃逸
- **拒绝模式**：自动拦截 `.git`、`.env`、`*.key`、`*.pem` 等敏感文件

### 原子文件操作

- **写时复制 (CoW)**：先硬链接原文件到 staging 区域，再修改副本
- **原子提交**：fsync 目录 + rename 原子替换，保证崩溃安全
- **自动备份**：每次提交前自动创建带时间戳的硬链接备份
- **崩溃恢复**：`recover` 命令扫描备份目录并恢复

## 可用工具

RT-Forge 内置 8 个工具，AI 可以根据任务自动选择和调用：

| 工具 | 类型 | 风险 | 说明 |
|------|------|------|------|
| `read_file` | 只读 | LOW | 读取文件内容，支持图片 |
| `write_file` | 写入 | HIGH | 写入文件（覆盖） |
| `delete_file` | 写入 | HIGH | 删除文件（支持批量） |
| `list_directory` | 只读 | LOW | 列出目录内容 |
| `search_files` | 只读 | LOW | 正则搜索文件内容 |
| `run_command` | 混合 | MEDIUM | 执行沙箱化命令 |
| `file_info` | 只读 | LOW | 获取文件元信息 |
| `replace_content` | 写入 | HIGH | 精确字符串替换 |

## 常见问题

**Q: 如何更换模型？**
```bash
rt-forge config model gpt-4o
```

**Q: 如何设置信任级别？**
```bash
rt-forge config trust_level 1
# 0 = 所有操作需审查，1 = 低风险自动执行，2 = 中低风险自动执行
```

**Q: 如何恢复误操作？**
```bash
rt-forge review     # 查看备份列表
rt-forge undo 0     # 回滚指定备份
```

**Q: 编译失败怎么办？**
确保已安装所有依赖：`sudo apt-get install build-essential cmake libcurl4-openssl-dev libsqlite3-dev libcjson-dev`

---

*RT-Forge v3.1.0 — Copyright (C) 2026 RT Studio. Design by sovietianqi. GPLv3 Licensed.*