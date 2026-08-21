/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 12个子命令/getopt_long解析/CLI入口模块
 * RT-Forge的主入口，实现12个子命令的CLI接口：
 * init, ask, run, review, approve, reject, undo, status, config, tool, session, recover。
 * 使用 getopt_long 解析全局选项（项目根目录、API密钥、模型等）。
 */

#include "Common.h"
#include "Config/Config.h"
#include "Agent/AgentLoop.h"
#include "Agent/Session.h"
#include "DB/StateStore.h"
#include "FS/FileOps.h"
#include "FS/AtomicApply.h"
#include "UI/CliRender.h"
#include "UI/InputHandler.h"
#include "ToolRegistry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <limits.h>

/* —— 全局选项 —— */
/* 存储从命令行解析的所有全局选项 */
typedef struct {
    char project_root[PATH_MAX];  /* 项目根目录路径 */
    char api_key[256];            /* OpenAI API 密钥 */
    char model[128];              /* 模型名称 */
    bool build_enabled;           /* 是否启用构建命令 */
    bool no_stream;               /* 是否禁用流式输出 */
    bool verbose;                 /* 是否启用详细输出 */
    bool quiet;                   /* 是否启用静默模式 */
    int  trust_level;             /* 信任等级 (0-2) */
    char user_prompt[4096];       /* 用户提示 */
} GlobalOptions;

static GlobalOptions g_opts = {0};

/* —— print_help: 打印帮助信息 —— */
/*
 * print_help: 显示RT-Forge的使用说明和所有子命令
 * 参数: prog - 程序名称（argv[0]）
 */
static void print_help(const char* prog) {
    printf(
        "RT-Forge v3.1.0 -- AI Coding Agent\n"
        "\n"
        "Usage: %s <command> [options]\n"
        "\n"
        "Commands:\n"
        "  init              Initialize .rt-forge in project root\n"
        "  ask <prompt>      Ask AI to perform a task (with review)\n"
        "  run <prompt>      Run AI task with trust level 1\n"
        "  review            List pending reviews\n"
        "  approve <id>      Approve a pending review\n"
        "  reject <id>       Reject a pending review\n"
        "  undo <id>         Rollback a committed change\n"
        "  status            Show project status\n"
        "  config [key] [val] Read/write configuration\n"
        "  tool [list]       Tool management\n"
        "  session [list]    Session management\n"
        "  recover           Crash recovery\n"
        "\n"
        "Global Options:\n"
        "  -p, --project-root <dir>   Project root (default: cwd)\n"
        "  -k, --api-key <key>        OpenAI API key\n"
        "  -m, --model <model>        Model name\n"
        "  --build                    Enable build commands\n"
        "  --no-stream                Disable streaming\n"
        "  -v, --verbose              Verbose output\n"
        "  -q, --quiet                Quiet mode\n"
        "  -t, --trust <level>        Trust level (0-2)\n"
        "  -h, --help                 Show this help\n"
        "\n"
        "Environment:\n"
        "  OPENAI_API_KEY  OpenAI API key\n"
        "  OPENAI_API_BASE API base URL\n"
        "\n", prog);
}

/* —— parse_global_options: 解析全局命令行选项 —— */
/*
 * parse_global_options: 使用 getopt_long 解析全局选项
 * 参数: argc - 参数数量
 *       argv - 参数数组
 * 返回值: 解析后的 optind 索引（指向第一个非选项参数），错误返回-1
 *
 * 支持的选项:
 *   -p/--project-root: 项目根目录
 *   -k/--api-key: OpenAI API密钥
 *   -m/--model: 模型名称
 *   --build: 启用构建命令
 *   --no-stream: 禁用流式输出
 *   -v/--verbose: 详细输出
 *   -q/--quiet: 静默模式
 *   -t/--trust: 信任等级
 *   -h/--help: 显示帮助
 */
static int parse_global_options(int argc, char** argv) {
    static struct option long_opts[] = {
        {"project-root", required_argument, 0, 'p'},
        {"api-key",      required_argument, 0, 'k'},
        {"model",        required_argument, 0, 'm'},
        {"build",        no_argument,       0, 'B'},
        {"no-stream",    no_argument,       0, 'S'},
        {"verbose",      no_argument,       0, 'v'},
        {"quiet",        no_argument,       0, 'q'},
        {"trust",        required_argument, 0, 't'},
        {"help",         no_argument,       0, 'h'},
        {0, 0, 0, 0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "p:k:m:BSvqt:h", long_opts, NULL)) != -1) {
        switch (opt) {
        case 'p': strncpy(g_opts.project_root, optarg, PATH_MAX - 1); break;
        case 'k': strncpy(g_opts.api_key, optarg, 255); break;
        case 'm': strncpy(g_opts.model, optarg, 127); break;
        case 'B': g_opts.build_enabled = true; break;
        case 'S': g_opts.no_stream = true; break;
        case 'v': g_opts.verbose = true; break;
        case 'q': g_opts.quiet = true; break;
        case 't': g_opts.trust_level = atoi(optarg); break;
        case 'h': print_help(argv[0]); exit(0);
        default:  return -1;
        }
    }
    return optind;
}

/* —— cmd_init: 初始化RT-Forge项目 —— */
/*
 * cmd_init: 在项目根目录初始化 .rt-forge 元数据目录
 * 返回值: RTF_OK 表示成功，RTF_ERR_GENERIC/RTF_ERR_IO 表示失败
 *
 * 初始化内容:
 *   - 创建 .rt-forge 目录
 *   - 创建 staging 和 backups 子目录
 *   - 写入默认配置文件
 *   - 写入默认 deny_patterns 文件
 *   - 初始化 SQLite 数据库
 */
static int cmd_init(void) {
    char meta_path[PATH_MAX];
    snprintf(meta_path, sizeof(meta_path), "%s/%s", g_opts.project_root, RTF_PROJECT_META_DIR);

    struct stat st;
    if (stat(meta_path, &st) == 0) {
        fprintf(stderr, "Error: RT-Forge already initialized in %s\n", g_opts.project_root);
        return RTF_ERR_GENERIC;
    }

    if (mkdir(meta_path, 0700) != 0) {
        perror("mkdir");
        return RTF_ERR_IO;
    }

    /* 创建子目录 */
    char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s/%s", meta_path, RTF_STAGING_DIR_NAME);
    mkdir(buf, 0700);
    snprintf(buf, sizeof(buf), "%s/%s", meta_path, RTF_BACKUP_DIR_NAME);
    mkdir(buf, 0700);

    /* 写入默认配置文件 */
    Config* cfg = Config_New();
    if (cfg) {
        Config_Save(cfg, g_opts.project_root);
        Config_Free(cfg);
    }

    /* 写入默认 deny_patterns 文件 */
    snprintf(buf, sizeof(buf), "%s/%s", meta_path, RTF_DENY_PATTERNS_FILE);
    FILE* f = fopen(buf, "w");
    if (f) {
        fprintf(f, "# RT-Forge deny patterns\n");
        fprintf(f, ".git\n");
        fprintf(f, ".env\n");
        fprintf(f, "*.key\n");
        fprintf(f, "*.pem\n");
        fprintf(f, "credentials\n");
        fprintf(f, "secrets\n");
        fprintf(f, "node_modules\n");
        fclose(f);
    }

    /* 初始化数据库 */
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s", meta_path, RTF_DB_FILE);
    StateStore* store = StateStore_Open(db_path);
    if (store) StateStore_Close(store);

    printf("RT-Forge initialized in %s\n", g_opts.project_root);
    return RTF_OK;
}

/* —— cmd_ask: 以审核模式执行AI任务 —— */
/*
 * cmd_ask: 请求AI执行任务（需要用户审核）
 * 参数: prompt - 用户提示文本
 * 返回值: AgentLoop 执行结果
 *
 * 说明: 创建 AgentLoop 实例，使用默认信任等级（0），
 * 用户可以通过 --trust 选项覆盖信任等级。
 */
static int cmd_ask(const char* prompt) {
    if (!prompt || !prompt[0]) {
        fprintf(stderr, "Usage: rt-forge ask <prompt>\n");
        return RTF_ERR_GENERIC;
    }

    AgentLoop* loop = AgentLoop_New(g_opts.project_root, g_opts.model[0] ? g_opts.model : NULL);
    if (!loop) {
        fprintf(stderr, "Failed to initialize AgentLoop (is the project initialized? run 'rt-forge init')\n");
        return RTF_ERR_GENERIC;
    }

    /* 校验 API Key */
    if (!loop->config->api_key || !loop->config->api_key[0]) {
        fprintf(stderr, "Error: OPENAI_API_KEY is not set. Export it or use --api-key.\n");
        AgentLoop_Free(loop);
        return RTF_ERR_CONFIG;
    }

    /* 透传命令行全局选项到配置 */
    if (g_opts.api_key[0]) { free(loop->config->api_key); loop->config->api_key = strdup(g_opts.api_key); }
    if (g_opts.trust_level > 0) loop->config->trust_level = g_opts.trust_level;
    if (g_opts.build_enabled) loop->config->build_enabled = true;
    if (g_opts.no_stream) loop->config->no_stream = true;

    int ret = AgentLoop_Run(loop, prompt);
    AgentLoop_Free(loop);
    return ret;
}

/* —— cmd_run: 以信任等级1执行AI任务 —— */
/*
 * cmd_run: 以信任等级1运行AI任务（跳过审核）
 * 参数: prompt - 用户提示文本
 * 返回值: AgentLoop 执行结果
 *
 * 说明: 强制设置信任等级为1，意味着低风险操作将自动执行，无需用户审核。
 */
static int cmd_run(const char* prompt) {
    if (!prompt || !prompt[0]) {
        fprintf(stderr, "Usage: rt-forge run <prompt>\n");
        return RTF_ERR_GENERIC;
    }

    AgentLoop* loop = AgentLoop_New(g_opts.project_root, g_opts.model[0] ? g_opts.model : NULL);
    if (!loop) {
        fprintf(stderr, "Failed to initialize AgentLoop (is the project initialized? run 'rt-forge init')\n");
        return RTF_ERR_GENERIC;
    }

    /* 校验 API Key */
    if (!loop->config->api_key || !loop->config->api_key[0]) {
        fprintf(stderr, "Error: OPENAI_API_KEY is not set. Export it or use --api-key.\n");
        AgentLoop_Free(loop);
        return RTF_ERR_CONFIG;
    }

    if (g_opts.api_key[0]) { free(loop->config->api_key); loop->config->api_key = strdup(g_opts.api_key); }
    loop->config->trust_level = 1;  /* 信任等级1: 自动执行低风险操作 */
    if (g_opts.build_enabled) loop->config->build_enabled = true;
    if (g_opts.no_stream) loop->config->no_stream = true;

    int ret = AgentLoop_Run(loop, prompt);
    AgentLoop_Free(loop);
    return ret;
}

/* —— cmd_review: 列出待审核项目 —— */
/*
 * cmd_review: 列出所有已记录的操作（pending/committed）
 * 返回值: RTF_OK 表示成功
 *
 * 说明: 从 pending_operations 表查询所有审计记录并显示其 ID、工具、
 * 目标路径、风险与状态。
 */
static int cmd_review(void) {
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             g_opts.project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    PendingOperation* ops = NULL;
    int count = 0;
    StateStore_GetPendingOps(store, &ops, &count);

    if (count == 0) {
        printf("No operations recorded.\n");
    } else {
        printf("Recorded operations (%d):\n", count);
        for (int i = 0; i < count; i++) {
            const char* risk_str = "LOW";
            if (ops[i].risk == RiskTier_Medium) risk_str = "MEDIUM";
            if (ops[i].risk == RiskTier_High) risk_str = "HIGH";
            printf("  [%d] %-18s %-10s %-6s %s\n",
                   ops[i].id, ops[i].tool_name, ops[i].status, risk_str,
                   ops[i].target_path ? ops[i].target_path : ops[i].args_json);
        }
    }

    StateStore_FreePendingOps(ops, count);
    StateStore_Close(store);
    return RTF_OK;
}

/* —— cmd_approve: 批准审核 —— */
/*
 * cmd_approve: 提交一个 pending 状态的待审查操作
 * 参数: op_id - 操作ID（来自 review 列表）
 * 返回值: RTF_OK 表示成功
 *
 * 说明: 若记录存在且为 pending 状态，尝试用其 staging 文件执行
 * AtomicApply_Commit 提交到目标路径，然后更新状态为 committed。
 * 已 committed/rejected 的记录给出提示。
 */
static int cmd_approve(int op_id) {
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             g_opts.project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    PendingOperation* ops = NULL;
    int count = 0;
    StateStore_GetPendingOps(store, &ops, &count);

    PendingOperation* target = NULL;
    for (int i = 0; i < count; i++) {
        if (ops[i].id == op_id) { target = &ops[i]; break; }
    }

    if (!target) {
        fprintf(stderr, "Operation #%d not found\n", op_id);
        StateStore_FreePendingOps(ops, count);
        StateStore_Close(store);
        return RTF_ERR_NOT_FOUND;
    }

    if (strcmp(target->status, "pending") != 0) {
        printf("Operation #%d is already %s; nothing to approve.\n", op_id, target->status);
        StateStore_FreePendingOps(ops, count);
        StateStore_Close(store);
        return RTF_OK;
    }

    int rc = RTF_ERR_GENERIC;
    if (target->staging_path && target->target_path) {
        char backup_dir[PATH_MAX];
        snprintf(backup_dir, sizeof(backup_dir), "%s/%s/%s",
                 g_opts.project_root, RTF_PROJECT_META_DIR, RTF_BACKUP_DIR_NAME);
        BackupRecord rec = {0};
        rc = AtomicApply_Commit(target->staging_path, target->target_path, backup_dir, &rec);
        if (rc == RTF_OK) {
            StateStore_SaveBackup(store, rec.original_path, rec.backup_path, rec.timestamp);
            free(rec.backup_path);
            free(rec.original_path);
        }
    }

    if (rc == RTF_OK) {
        StateStore_UpdatePendingStatus(store, op_id, "committed");
        printf("Approved and committed operation #%d\n", op_id);
    } else {
        fprintf(stderr, "Failed to commit operation #%d\n", op_id);
    }

    StateStore_FreePendingOps(ops, count);
    StateStore_Close(store);
    return rc;
}

/* —— cmd_reject: 拒绝审核 —— */
/*
 * cmd_reject: 拒绝一个 pending 状态的待审查操作
 * 参数: op_id - 操作ID（来自 review 列表）
 * 返回值: RTF_OK 表示成功
 *
 * 说明: 清理 staging 文件（若存在），标记状态为 rejected。
 */
static int cmd_reject(int op_id) {
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             g_opts.project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    PendingOperation* ops = NULL;
    int count = 0;
    StateStore_GetPendingOps(store, &ops, &count);

    PendingOperation* target = NULL;
    for (int i = 0; i < count; i++) {
        if (ops[i].id == op_id) { target = &ops[i]; break; }
    }

    if (!target) {
        fprintf(stderr, "Operation #%d not found\n", op_id);
        StateStore_FreePendingOps(ops, count);
        StateStore_Close(store);
        return RTF_ERR_NOT_FOUND;
    }

    if (strcmp(target->status, "pending") != 0) {
        printf("Operation #%d is already %s; nothing to reject.\n", op_id, target->status);
        StateStore_FreePendingOps(ops, count);
        StateStore_Close(store);
        return RTF_OK;
    }

    /* 清理 staging 文件 */
    if (target->staging_path && access(target->staging_path, F_OK) == 0) {
        unlink(target->staging_path);
    }

    StateStore_UpdatePendingStatus(store, op_id, "rejected");
    printf("Rejected operation #%d\n", op_id);

    StateStore_FreePendingOps(ops, count);
    StateStore_Close(store);
    return RTF_OK;
}

/* —— cmd_undo: 回滚变更 —— */
/*
 * cmd_undo: 回滚已提交的变更
 * 参数: backup_id - 备份记录ID
 * 返回值: RTF_OK 表示成功，RTF_ERR_NOT_FOUND 表示备份不存在
 *
 * 说明: 从数据库查询备份记录，调用 AtomicApply_Rollback 恢复文件。
 */
static int cmd_undo(int backup_id) {
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             g_opts.project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    BackupRecord* records = NULL;
    int count = 0;
    StateStore_GetBackups(store, &records, &count);

    if (backup_id < 0 || backup_id >= count) {
        fprintf(stderr, "Invalid backup ID: %d\n", backup_id);
        StateStore_FreeBackups(records, count);
        StateStore_Close(store);
        return RTF_ERR_NOT_FOUND;
    }

    int ret = AtomicApply_Rollback(records[backup_id].backup_path,
                                    records[backup_id].original_path);
    if (ret == RTF_OK) {
        printf("Rolled back: %s\n", records[backup_id].original_path);
        /* 回滚成功后清理数据库备份记录 */
        StateStore_DeleteBackup(store, records[backup_id].backup_path);
    } else {
        fprintf(stderr, "Rollback failed\n");
    }

    StateStore_FreeBackups(records, count);
    StateStore_Close(store);
    return ret;
}

/* —— cmd_status: 显示项目状态 —— */
/*
 * cmd_status: 显示RT-Forge项目的当前状态
 * 返回值: RTF_OK
 *
 * 显示内容: 版本号、项目根目录、初始化状态、模型、端点、信任等级。
 */
static int cmd_status(void) {
    printf("RT-Forge v%d.%d.%d\n", RTF_VERSION_MAJOR, RTF_VERSION_MINOR, RTF_VERSION_PATCH);
    printf("Project root: %s\n", g_opts.project_root);

    char meta_path[PATH_MAX];
    snprintf(meta_path, sizeof(meta_path), "%s/%s", g_opts.project_root, RTF_PROJECT_META_DIR);

    struct stat st;
    if (stat(meta_path, &st) != 0) {
        printf("Status: Not initialized. Run 'rt-forge init' first.\n");
        return RTF_OK;
    }

    printf("Status: Initialized\n");

    Config* cfg = Config_Load(g_opts.project_root);
    if (cfg) {
        printf("Model: %s\n", cfg->model ? cfg->model : "(default)");
        printf("Endpoint: %s\n", cfg->endpoint ? cfg->endpoint : "(default)");
        printf("Trust level: %d\n", cfg->trust_level);
        Config_Free(cfg);
    }

    return RTF_OK;
}

/* —— cmd_config: 读取或修改配置 —— */
/*
 * cmd_config: 读取或修改RT-Forge配置
 * 参数: argc - 剩余参数数量
 *       argv - 剩余参数数组
 * 返回值: RTF_OK 表示成功，RTF_ERR_CONFIG 表示配置错误
 *
 * 用法:
 *   rt-forge config            显示当前配置
 *   rt-forge config <key> <val>  设置配置项
 *
 * 支持的配置项: model, trust_level
 */
static int cmd_config(int argc, char** argv) {
    Config* cfg = Config_Load(g_opts.project_root);
    if (!cfg) { fprintf(stderr, "Cannot load config\n"); return RTF_ERR_CONFIG; }

    if (argc < 2) {
        /* 无额外参数: 显示当前配置 */
        printf("Configuration:\n");
        printf("  model: %s\n", cfg->model ? cfg->model : "(default)");
        printf("  endpoint: %s\n", cfg->endpoint ? cfg->endpoint : "(default)");
        printf("  timeout_sec: %d\n", cfg->timeout_sec);
        printf("  max_output_bytes: %d\n", cfg->max_output_bytes);
        printf("  trust_level: %d\n", cfg->trust_level);
        printf("  build_enabled: %s\n", cfg->build_enabled ? "yes" : "no");
        printf("  no_stream: %s\n", cfg->no_stream ? "yes" : "no");
        if (cfg->enabled_tools_count > 0) {
            printf("  enabled_tools:");
            for (int i = 0; i < cfg->enabled_tools_count; i++)
                printf(" %s", cfg->enabled_tools[i]);
            printf("\n");
        }
        if (cfg->disabled_tools_count > 0) {
            printf("  disabled_tools:");
            for (int i = 0; i < cfg->disabled_tools_count; i++)
                printf(" %s", cfg->disabled_tools[i]);
            printf("\n");
        }
    } else if (argc == 3) {
        /* 设置配置值 */
        const char* key = argv[1];
        const char* val = argv[2];
        if (strcmp(key, "model") == 0) {
            free(cfg->model); cfg->model = strdup(val);
        } else if (strcmp(key, "endpoint") == 0) {
            free(cfg->endpoint); cfg->endpoint = strdup(val);
        } else if (strcmp(key, "timeout_sec") == 0) {
            int v = atoi(val);
            if (v >= 5 && v <= 3600) { cfg->timeout_sec = v; }
            else { fprintf(stderr, "timeout_sec must be in [5, 3600]\n"); Config_Free(cfg); return RTF_ERR_CONFIG; }
        } else if (strcmp(key, "max_output_bytes") == 0) {
            int v = atoi(val);
            if (v >= 1024 && v <= 65536) { cfg->max_output_bytes = v; }
            else { fprintf(stderr, "max_output_bytes must be in [1024, 65536]\n"); Config_Free(cfg); return RTF_ERR_CONFIG; }
        } else if (strcmp(key, "trust_level") == 0) {
            int v = atoi(val);
            if (v >= 0 && v <= 2) { cfg->trust_level = v; }
            else { fprintf(stderr, "trust_level must be in [0, 2]\n"); Config_Free(cfg); return RTF_ERR_CONFIG; }
        } else if (strcmp(key, "build_enabled") == 0) {
            cfg->build_enabled = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0 || strcmp(val, "yes") == 0);
        } else if (strcmp(key, "no_stream") == 0) {
            cfg->no_stream = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0 || strcmp(val, "yes") == 0);
        } else if (strcmp(key, "api_key") == 0) {
            free(cfg->api_key); cfg->api_key = strdup(val);
        } else {
            printf("Unknown config key: %s (valid: model, endpoint, timeout_sec, max_output_bytes, trust_level, build_enabled, no_stream, api_key)\n", key);
            Config_Free(cfg);
            return RTF_ERR_CONFIG;
        }
        Config_Save(cfg, g_opts.project_root);
        printf("Config updated.\n");
    } else {
        fprintf(stderr, "Usage: rt-forge config [key] [value]\n");
        Config_Free(cfg);
        return RTF_ERR_GENERIC;
    }

    Config_Free(cfg);
    return RTF_OK;
}

/* —— cmd_tool: 工具管理 —— */
/*
 * cmd_tool: 显示可用的工具列表
 * 参数: argc - 剩余参数数量
 *       argv - 剩余参数数组
 * 返回值: RTF_OK
 *
 * 显示每个工具的名称、读写属性、风险等级和描述。
 */
static int cmd_tool(int argc, char** argv) {
    (void)argc; (void)argv;

    int count = 0;
    const ToolDef* tools = ToolRegistry_GetAllTools(&count);

    printf("Available tools (%d):\n", count);
    for (int i = 0; i < count; i++) {
        const char* risk_str = "LOW";
        if (tools[i].risk_if_write == RiskTier_Medium) risk_str = "MEDIUM";
        if (tools[i].risk_if_write == RiskTier_High) risk_str = "HIGH";
        printf("  %-20s %s  %s  %s\n",
               tools[i].name,
               tools[i].is_write ? "WRITE" : "READ ",
               risk_str,
               tools[i].description);
    }

    return RTF_OK;
}

/* —— cmd_session: 会话管理 —— */
/*
 * cmd_session: 管理会话
 * 参数: argc - 剩余参数数量
 *       argv - 剩余参数数组
 * 返回值: RTF_OK 表示成功
 *
 * 用法:
 *   rt-forge session          列出所有会话
 *   rt-forge session list     列出所有会话（同默认）
 *   rt-forge session resume <id>  显示指定会话的完整对话历史
 */
static int cmd_session(int argc, char** argv) {
    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             g_opts.project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    const char* subcmd = (argc >= 2) ? argv[1] : "list";

    if (strcmp(subcmd, "list") == 0) {
        /* 列出所有会话（含消息数） */
        sqlite3_stmt* stmt = NULL;
        const char* sql =
            "SELECT s.session_id, s.created_at, s.updated_at, "
            "(SELECT COUNT(*) FROM messages m WHERE m.session_id = s.session_id) AS msg_count "
            "FROM sessions s ORDER BY s.updated_at DESC";
        if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            fprintf(stderr, "Cannot query sessions\n");
            StateStore_Close(store);
            return RTF_ERR_GENERIC;
        }
        printf("Sessions:\n");
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            printf("  %-36s  created=%lld  msgs=%d\n",
                   (const char*)sqlite3_column_text(stmt, 0),
                   (long long)sqlite3_column_int64(stmt, 1),
                   sqlite3_column_int(stmt, 3));
        }
        sqlite3_finalize(stmt);
    } else if (strcmp(subcmd, "resume") == 0 && argc >= 3) {
        const char* session_id = argv[2];
        Message* msgs = NULL;
        int count = 0;
        if (StateStore_GetMessages(store, session_id, &msgs, &count) == RTF_OK) {
            printf("Session %s (%d messages):\n", session_id, count);
            for (int i = 0; i < count; i++) {
                /* 截断超长消息避免刷屏 */
                char preview[1024];
                snprintf(preview, sizeof(preview), "%.1000s", msgs[i].content);
                printf("[%s] %s\n", msgs[i].role, preview);
            }
            StateStore_FreeMessages(msgs, count);
        } else {
            fprintf(stderr, "Cannot load session %s\n", session_id);
        }
    } else {
        fprintf(stderr, "Usage: rt-forge session [list|resume <session-id>]\n");
        StateStore_Close(store);
        return RTF_ERR_GENERIC;
    }

    StateStore_Close(store);
    return RTF_OK;
}

/* —— cmd_recover: 崩溃恢复 —— */
/*
 * cmd_recover: 执行崩溃恢复操作
 * 返回值: RTF_OK 表示成功
 *
 * 说明: 扫描备份目录，通过数据库记录匹配并恢复未提交的备份文件。
 * 调用 AtomicApply_Recover 执行实际的恢复逻辑。
 */
static int cmd_recover(void) {
    char meta_path[PATH_MAX];
    snprintf(meta_path, sizeof(meta_path), "%s/%s", g_opts.project_root, RTF_PROJECT_META_DIR);

    char backup_dir[PATH_MAX];
    snprintf(backup_dir, sizeof(backup_dir), "%s/%s", meta_path, RTF_BACKUP_DIR_NAME);

    char db_path[PATH_MAX];
    snprintf(db_path, sizeof(db_path), "%s/%s", meta_path, RTF_DB_FILE);

    StateStore* store = StateStore_Open(db_path);
    if (!store) { fprintf(stderr, "Cannot open database\n"); return RTF_ERR_GENERIC; }

    char staging_root[PATH_MAX];
    snprintf(staging_root, sizeof(staging_root), "%s/%s", meta_path, RTF_STAGING_DIR_NAME);

    int ret = AtomicApply_Recover(backup_dir, staging_root, store);
    if (ret == RTF_OK) {
        printf("Recovery completed successfully.\n");
    } else {
        fprintf(stderr, "Recovery failed.\n");
    }

    StateStore_Close(store);
    return ret;
}

/* —— main: RT-Forge 主入口 —— */
/*
 * main: RT-Forge CLI主入口函数
 * 参数: argc - 命令行参数数量
 *       argv - 命令行参数数组
 * 返回值: 0表示成功，非0表示失败
 *
 * 执行流程:
 *   1. 设置默认项目根目录为当前工作目录
 *   2. 读取环境变量 OPENAI_API_KEY
 *   3. 解析全局选项
 *   4. 分发到对应的子命令处理函数
 *
 * 支持的12个子命令:
 *   init, ask, run, review, approve, reject, undo, status, config, tool, session, recover
 */
int main(int argc, char** argv) {
    /* 默认项目根目录为当前工作目录 */
    if (!getcwd(g_opts.project_root, PATH_MAX)) {
        strcpy(g_opts.project_root, ".");
    }

    /* 读取环境变量 */
    const char* env_key = getenv("OPENAI_API_KEY");
    if (env_key) strncpy(g_opts.api_key, env_key, 255);

    /* 解析全局选项 */
    int idx = parse_global_options(argc, argv);
    if (idx < 0) return 1;

    /* 没有子命令时显示帮助 */
    if (idx >= argc) {
        print_help(argv[0]);
        return 0;
    }

    const char* subcmd = argv[idx];

    /* 子命令分发 */
    if (strcmp(subcmd, "init") == 0) {
        return cmd_init();
    } else if (strcmp(subcmd, "ask") == 0) {
        const char* prompt = (idx + 1 < argc) ? argv[idx + 1] : NULL;
        return cmd_ask(prompt);
    } else if (strcmp(subcmd, "run") == 0) {
        const char* prompt = (idx + 1 < argc) ? argv[idx + 1] : NULL;
        return cmd_run(prompt);
    } else if (strcmp(subcmd, "review") == 0) {
        return cmd_review();
    } else if (strcmp(subcmd, "approve") == 0) {
        int id = (idx + 1 < argc) ? atoi(argv[idx + 1]) : -1;
        return cmd_approve(id);
    } else if (strcmp(subcmd, "reject") == 0) {
        int id = (idx + 1 < argc) ? atoi(argv[idx + 1]) : -1;
        return cmd_reject(id);
    } else if (strcmp(subcmd, "undo") == 0) {
        int id = (idx + 1 < argc) ? atoi(argv[idx + 1]) : -1;
        return cmd_undo(id);
    } else if (strcmp(subcmd, "status") == 0) {
        return cmd_status();
    } else if (strcmp(subcmd, "config") == 0) {
        return cmd_config(argc - idx, argv + idx);
    } else if (strcmp(subcmd, "tool") == 0) {
        return cmd_tool(argc - idx, argv + idx);
    } else if (strcmp(subcmd, "session") == 0) {
        return cmd_session(argc - idx, argv + idx);
    } else if (strcmp(subcmd, "recover") == 0) {
        return cmd_recover();
    } else {
        fprintf(stderr, "Unknown command: %s\n", subcmd);
        print_help(argv[0]);
        return RTF_ERR_GENERIC;
    }
}