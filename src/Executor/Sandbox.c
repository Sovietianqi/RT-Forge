/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 命令白名单/安全检查/风险评估模块
 * 对用户或AI发起的命令进行多维度安全校验，包括命令白名单匹配、
 * Shell注入检测、目录遍历防护、路径边界检查等。
 */

#include "Executor/Sandbox.h"
#include "FS/FileOps.h"
#include <cjson/cJSON.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>

/* =========================================================================
 * 命令白名单规则表 —— 定义每个命令允许的选项参数
 * ========================================================================= */
/* 只读命令允许的标志 */
static const char* g_ls_flags[]       = {"-l", "-a", "-h", "-R", "-t", "-r", "-1", "--color", "-d", "-i", "-s", "-F", NULL};
static const char* g_cat_flags[]      = {"-n", "-b", "-s", "-A", "-v", "-E", "-T", NULL};
static const char* g_grep_flags[]     = {"-i", "-v", "-r", "-n", "-l", "-c", "-w", "-o", "-E", "-F", "-A", "-B", "-C", "--color", "--include", "--exclude", "-H", "-h", "-L", "-q", "-x", "-m", NULL};
static const char* g_find_flags[]     = {"-name", "-type", "-size", "-maxdepth", "-mindepth", "-iname", "-path", "-regex", "-perm", "-user", "-group", "-mtime", "-newer", "-print", "-print0", NULL};
static const char* g_diff_flags[]     = {"-u", "-r", "-N", "-w", "-b", "-q", "--unified", "-i", "-p", "-c", NULL};
/* 写操作命令允许的标志 */
static const char* g_touch_flags[]    = {"-c", "-a", "-m", "-t", "-d", NULL};
static const char* g_mkdir_flags[]    = {"-p", "-m", "-v", NULL};
static const char* g_cp_flags[]       = {"-r", "-v", "-i", "-p", "-a", "-u", "-n", "-l", "-L", NULL};
static const char* g_mv_flags[]       = {"-v", "-i", "-n", "-u", "-f", NULL};
static const char* g_rm_flags[]       = {"-r", "-f", "-v", "-i", "-d", NULL};
/* 构建工具允许的标志 */
static const char* g_make_flags[]     = {"-j", "-C", "-f", "-s", "-k", "-n", "-B", "-d", "-e", "-i", "-o", "-p", "-q", "-t", "-w", NULL};
static const char* g_cmake_flags[]    = {"-S", "-B", "-D", "-G", "-W", "-L", "-N", "-U", "--build", "--install", NULL};
/* 版本控制命令允许的标志 */
static const char* g_git_flags[]      = {"-C", "--no-pager", "--git-dir", "--work-tree", NULL};
/* 解释器和编译器允许的标志 */
static const char* g_python3_flags[]  = {"-c", "-m", "-I", "-B", "-E", "-s", "-S", "-W", "-O", "-u", "-v", NULL};
static const char* g_node_flags[]     = {"-e", "-p", "-r", "--require", "--check", "--eval", "--print", NULL};
static const char* g_npm_flags[]      = {"--prefix", "-g", "--save", "--save-dev", "--save-exact", "--save-optional", "--no-save", "--dry-run", NULL};
static const char* g_go_flags[]       = {"-C", "-o", "-v", "-x", "-race", "-mod", "-tags", "-buildmode", "-ldflags", "-p", "-work", NULL};
static const char* g_rustc_flags[]    = {"--crate-name", "--edition", "-L", "--extern", "-o", "-C", "-A", "-W", "-D", "-F", "--crate-type", "--target", NULL};
static const char* g_cargo_flags[]    = {"--manifest-path", "--target-dir", "--release", "-p", "-j", "--features", "--no-default-features", "--all-features", "--lib", "--bin", "--example", "--test", "--bench", NULL};

/* 各命令的禁止标志列表 —— 即使出现在白名单中也会被拦截 */
static const char* g_rm_blocked[]     = {"--no-preserve-root", "/", NULL};
static const char* g_git_blocked[]    = {"push", "--force", "-f", NULL};
static const char* g_cp_blocked[]     = {NULL};
static const char* g_grep_blocked[]   = {NULL};

/* =========================================================================
 * 完整的命令规则表 —— 包含18个白名单命令
 * 每个命令定义了: 名称、是否只读、是否需要构建权限、
 * 允许标志列表、禁止标志列表、是否允许文件参数、默认风险等级
 * ========================================================================= */
static const CmdRule g_cmd_rules[] = {
    /* 只读命令 —— 不需要 build_enable 权限 */
    {"ls",      true,  false, g_ls_flags,       NULL,               true,  RiskTier_Low},
    {"cat",     true,  false, g_cat_flags,      NULL,               true,  RiskTier_Low},
    {"grep",    true,  false, g_grep_flags,     g_grep_blocked,     true,  RiskTier_Low},
    {"find",    true,  false, g_find_flags,     NULL,               true,  RiskTier_Low},
    {"diff",    true,  false, g_diff_flags,     NULL,               true,  RiskTier_Low},

    /* 写操作命令 —— 需要 build_enable 权限 */
    {"touch",   false, true,  g_touch_flags,    NULL,               true,  RiskTier_Low},
    {"mkdir",   false, true,  g_mkdir_flags,    NULL,               true,  RiskTier_Low},
    {"cp",      false, true,  g_cp_flags,       g_cp_blocked,       true,  RiskTier_Medium},
    {"mv",      false, true,  g_mv_flags,       NULL,               true,  RiskTier_Medium},
    {"rm",      false, true,  g_rm_flags,       g_rm_blocked,       true,  RiskTier_High},

    /* 构建命令 */
    {"make",    false, true,  g_make_flags,     NULL,               true,  RiskTier_Medium},
    {"cmake",   false, true,  g_cmake_flags,    NULL,               true,  RiskTier_Medium},

    /* 版本控制 —— git 操作 */
    {"git",     false, true,  g_git_flags,      g_git_blocked,      true,  RiskTier_Medium},

    /* 解释器和编译器 */
    {"python3", false, false, g_python3_flags,  NULL,               true,  RiskTier_Medium},
    {"node",    false, false, g_node_flags,     NULL,               true,  RiskTier_Medium},
    {"npm",     false, true,  g_npm_flags,      NULL,               true,  RiskTier_Medium},
    {"go",      false, true,  g_go_flags,       NULL,               true,  RiskTier_Medium},
    {"rustc",   false, true,  g_rustc_flags,    NULL,               true,  RiskTier_Medium},
    {"cargo",   false, true,  g_cargo_flags,    NULL,               true,  RiskTier_Medium},
};

/* 命令规则表条目数量 */
static const size_t g_cmd_rules_count = sizeof(g_cmd_rules) / sizeof(g_cmd_rules[0]);

/* =========================================================================
 * Shell注入检测模式 —— 检测并拦截常见的Shell注入攻击
 * 包含管道符、命令替换、重定向、危险命令等
 * ========================================================================= */
static const char* g_shell_injection_patterns[] = {
    "|", "&", ";", "`", "$(", "${", "&&", "||", ">", ">>", "<", "<<",
    "{", "}", "\\", "\"", "'", "%x", "%n", "\\x", "\\u",
    "/bin/bash", "/bin/sh", "/bin/zsh", "chmod", "chown", "sudo",
    "curl", "wget", "nc", "telnet", "ssh",
    NULL
};

/* =========================================================================
 * 内部辅助函数
 * ========================================================================= */

/*
 * find_rule: 根据命令名称查找对应的命令规则
 * 参数: cmd_name - 命令名称字符串
 * 返回值: 找到的规则指针，未找到返回NULL
 */
static const CmdRule* find_rule(const char* cmd_name) {
    if (!cmd_name) return NULL;
    for (size_t i = 0; i < g_cmd_rules_count; i++) {
        if (strcmp(g_cmd_rules[i].name, cmd_name) == 0)
            return &g_cmd_rules[i];
    }
    return NULL;
}

/*
 * flag_in_list: 检查指定标志是否在NULL结尾的标志列表中
 * 参数: flag - 待检查的标志字符串
 *       list - 以NULL结尾的标志字符串数组
 * 返回值: true表示在列表中，false表示不在
 */
static bool flag_in_list(const char* flag, const char** list) {
    if (!flag || !list) return false;
    for (size_t i = 0; list[i] != NULL; i++) {
        if (strcmp(flag, list[i]) == 0)
            return true;
    }
    return false;
}

/*
 * is_flag: 判断参数是否是一个命令行标志（以'-'开头）
 * 参数: arg - 待检查的参数
 * 返回值: true表示是标志，false表示不是
 */
static bool is_flag(const char* arg) {
    return arg && arg[0] == '-';
}

/*
 * contains_shell_injection: 检查字符串是否包含Shell注入特征
 * 参数: str - 待检查的字符串
 * 返回值: true表示检测到注入模式，false表示安全
 */
static bool contains_shell_injection(const char* str) {
    if (!str) return false;
    for (int i = 0; g_shell_injection_patterns[i] != NULL; i++) {
        if (strstr(str, g_shell_injection_patterns[i]) != NULL)
            return true;
    }
    return false;
}

/*
 * contains_traversal: 检查路径是否包含目录遍历攻击特征
 * 参数: path - 待检查的路径字符串
 * 返回值: true表示检测到遍历攻击，false表示安全
 */
static bool contains_traversal(const char* path) {
    if (!path) return false;
    return (strstr(path, "../") != NULL ||
            strstr(path, "/..") != NULL ||
            strcmp(path, "..") == 0);
}

/*
 * check_path_arg: 检查路径参数是否在项目根目录范围内
 * 参数: arg - 路径参数
 *       project_root - 项目根目录路径
 * 返回值: true表示路径合法，false表示非法
 */
static bool check_path_arg(const char* arg, const char* project_root) {
    if (!arg || !project_root) return true;

    /* 跳过标志参数 —— 它们不是路径 */
    if (is_flag(arg)) return true;
    /* stdin/stdout 标记 */
    if (strcmp(arg, "-") == 0 || strcmp(arg, "/dev/null") == 0) return true;

    /* 在调用 realpath 之前先检查目录遍历 */
    if (contains_traversal(arg)) return false;

    PathCheckResult path_res = Sandbox_CheckPath(arg, project_root);
    return path_res.allowed;
}

/*
 * flag_takes_param: 判断一个标志是否需要一个参数值
 * 参数: flag - 标志字符串（如 "-A"、"--include"）
 * 返回值: true表示需要参数，false表示不需要
 */
static bool flag_takes_param(const char* flag) {
    if (!flag) return false;
    /* 需要后跟参数值的标志列表 */
    const char* param_flags[] = {
        "-A", "-B", "-C", "-j", "-p", "-m", "-name", "-type",
        "-size", "-maxdepth", "-mindepth", "-iname", "-path",
        "-regex", "-perm", "-user", "-group", "-o", "-C",
        "-D", "-G", "-S", "-B", "-W", "-L", "-t", "-d",
        "--include", "--exclude", "--prefix", "--require",
        "--git-dir", "--work-tree", "--crate-name",
        "--edition", "--extern", "--manifest-path",
        "--target-dir", "--features", "--mod", "--tags",
        "--buildmode", "--ldflags", "--crate-type", "--target",
        NULL
    };
    for (int i = 0; param_flags[i] != NULL; i++) {
        if (strcmp(flag, param_flags[i]) == 0)
            return true;
    }
    return false;
}

/* =========================================================================
 * 公共API实现
 * ========================================================================= */

/*
 * Sandbox_CheckCommand: 对命令进行全面安全检查
 * 参数: cmd - 命令名称
 *       argv - 命令参数数组（以NULL结尾）
 *       project_root - 项目根目录路径
 *       build_enabled - 是否启用构建命令
 * 返回值: CmdCheckResult 结构体，包含是否允许、原因、清理后的参数和风险等级
 *
 * 检查流程:
 *   0. 检测命令名本身是否包含Shell注入
 *   1. 在命令白名单中查找该命令
 *   2. 检查是否需要构建权限
 *   3. 逐个验证每个标志和参数
 *   4. 验证文件路径是否在项目根目录内
 *   5. 构建清理后的参数副本
 */
CmdCheckResult Sandbox_CheckCommand(const char* cmd, char* const argv[],
                                     const char* project_root, bool build_enabled) {
    CmdCheckResult result = {0};
    result.allowed = false;
    result.reason = "Unknown command";
    result.sanitized_args = NULL;
    result.risk = RiskTier_High;

    if (!cmd || !project_root) {
        result.reason = "Invalid arguments to Sandbox_CheckCommand";
        return result;
    }

    /* 0. 检查命令名本身是否包含Shell注入模式 */
    if (contains_shell_injection(cmd)) {
        result.reason = "Shell injection pattern detected in command name";
        return result;
    }

    /* 1. 在命令白名单中查找该命令 */
    const CmdRule* rule = find_rule(cmd);
    if (!rule) {
        result.reason = "Command not in whitelist";
        return result;
    }

    /* 2. 检查是否需要 build_enabled 权限 */
    if (rule->requires_build_enable && !build_enabled) {
        result.reason = "Command requires --build flag to be enabled";
        return result;
    }

    /* 3. 逐个验证标志和参数 */
    if (argv) {
        for (int i = 0; argv[i] != NULL; i++) {
            const char* arg = argv[i];

            /* 对每个参数进行Shell注入检测 */
            if (contains_shell_injection(arg)) {
                result.reason = "Shell injection pattern detected in arguments";
                return result;
            }

            /* 首先检查是否为禁止标志 */
            if (is_flag(arg) && rule->blocked_flags) {
                if (flag_in_list(arg, rule->blocked_flags)) {
                    result.reason = "Blocked flag detected";
                    return result;
                }
            }

            /* 如果是标志，检查是否在允许标志列表中 */
            if (is_flag(arg) && rule->allowed_flags) {
                if (!flag_in_list(arg, rule->allowed_flags)) {
                    result.reason = "Disallowed flag detected";
                    return result;
                }
                /* 如果该标志需要参数值，跳过下一个参数（不进行路径检查） */
                if (flag_takes_param(arg) && argv[i + 1] != NULL) {
                    i++; /* 跳过标志的参数值 */
                    continue;
                }
            }

            /* 4. 检查文件参数路径是否在项目根目录内 */
            if (rule->allows_file_args && !is_flag(arg)) {
                if (!check_path_arg(arg, project_root)) {
                    result.reason = "File argument outside project root";
                    return result;
                }
            }
        }
    }

    /* 5. 构建清理后的参数副本（深拷贝argv） */
    if (argv) {
        int argc = 0;
        while (argv[argc]) argc++;
        result.sanitized_args = calloc((size_t)(argc + 1), sizeof(char*));
        if (!result.sanitized_args) {
            result.reason = "Memory allocation failed";
            result.allowed = false;
            return result;
        }
        for (int i = 0; i < argc; i++) {
            result.sanitized_args[i] = strdup(argv[i]);
            if (!result.sanitized_args[i]) {
                Sandbox_FreeCheckResult(&result);
                result.reason = "Memory allocation failed";
                result.allowed = false;
                return result;
            }
        }
        result.sanitized_args[argc] = NULL;
    }

    result.allowed = true;
    result.reason = "OK";
    result.risk = rule->default_risk;
    return result;
}

/*
 * Sandbox_GetToolRisk: 根据工具名称获取其风险等级
 * 参数: tool_name - 工具名称（如 "read_file", "run_command" 等）
 *       args_json - 工具参数的JSON字符串（用于深度检测）
 *       project_root - 项目根目录
 * 返回值: RiskTier 枚举值，表示低/中/高风险
 */
RiskTier Sandbox_GetToolRisk(const char* tool_name, const char* args_json,
                              const char* project_root) {
    (void)project_root;
    (void)args_json;

    if (!tool_name) return RiskTier_High;

    /* 根据 RT-Forge 风险等级体系将工具名称映射到风险等级 */
    if (strcmp(tool_name, "read_file") == 0)       return RiskTier_Low;
    if (strcmp(tool_name, "list_directory") == 0)  return RiskTier_Low;
    if (strcmp(tool_name, "search_files") == 0)    return RiskTier_Low;
    if (strcmp(tool_name, "file_info") == 0)       return RiskTier_Low;

    if (strcmp(tool_name, "run_command") == 0) {
        /* 解析 args_json 中的 command 字段，对其做注入检测（避免 JSON 语法本身误判） */
        if (args_json) {
            cJSON* root = cJSON_Parse(args_json);
            if (root) {
                cJSON* cmd_item = cJSON_GetObjectItem(root, "command");
                if (cmd_item && cJSON_IsString(cmd_item) && cmd_item->valuestring) {
                    if (contains_shell_injection(cmd_item->valuestring))
                        return RiskTier_High;
                }
                cJSON_Delete(root);
            }
        }
        return RiskTier_Medium;
    }

    if (strcmp(tool_name, "write_file") == 0)      return RiskTier_High;
    if (strcmp(tool_name, "delete_file") == 0)     return RiskTier_High;
    if (strcmp(tool_name, "replace_content") == 0) return RiskTier_High;

    return RiskTier_Medium;
}

/*
 * Sandbox_CheckPath: 检查文件路径是否在项目根目录内且安全
 * 参数: path - 待检查的路径
 *       project_root - 项目根目录路径
 * 返回值: PathCheckResult 结构体，包含是否允许和原因
 *
 * 检查流程:
 *   0. 检测目录遍历攻击
 *   0.5 检测路径中Shell注入
 *   1. 使用 realpath 解析为规范路径
 *   2. 解析项目根目录为规范路径
 *   3. 确保解析后的路径以项目根目录为前缀
 *   3.5 确保前缀边界正确（防止 /root-other 这类匹配）
 *   4. 检查符号链接是否逃逸项目根目录
 *   5. 检查 deny 模式
 *   6. 检查是否为敏感路径
 */
PathCheckResult Sandbox_CheckPath(const char* path, const char* project_root) {
    PathCheckResult result = {0};
    result.allowed = false;
    result.reason = "Unknown error";

    if (!path || !project_root) {
        result.reason = "Invalid arguments";
        return result;
    }

    /* 0. 检测目录遍历攻击 */
    if (contains_traversal(path)) {
        result.reason = "Directory traversal detected";
        return result;
    }

    /* 0.5 检测路径中的Shell注入模式 */
    if (contains_shell_injection(path)) {
        result.reason = "Shell injection pattern in path";
        return result;
    }

    /* 1. 使用 realpath 解析路径为规范绝对路径 */
    char resolved_path[PATH_MAX];
    char* rp = realpath(path, resolved_path);
    if (!rp) {
        /* 如果文件尚不存在（例如写操作），
         * 解析父目录并构造完整路径 */
        char path_copy[PATH_MAX];
        strncpy(path_copy, path, sizeof(path_copy) - 1);
        path_copy[sizeof(path_copy) - 1] = '\0';

        char* last_slash = strrchr(path_copy, '/');
        if (last_slash && last_slash != path_copy) {
            *last_slash = '\0';
            char parent_resolved[PATH_MAX];
            char* pr = realpath(path_copy, parent_resolved);
            if (!pr) {
                result.reason = "Cannot resolve parent path";
                return result;
            }
            snprintf(resolved_path, sizeof(resolved_path), "%s/%s",
                     parent_resolved, last_slash + 1);
        } else {
            /* 相对路径且无目录部分 —— 使用当前工作目录拼接 */
            char cwd[PATH_MAX];
            if (!getcwd(cwd, sizeof(cwd))) {
                result.reason = "Cannot get current working directory";
                return result;
            }
            snprintf(resolved_path, sizeof(resolved_path), "%s/%s", cwd, path);
        }
    }

    /* 2. 将项目根目录解析为规范路径 */
    char resolved_root[PATH_MAX];
    char* rr = realpath(project_root, resolved_root);
    if (!rr) {
        result.reason = "Cannot resolve project root";
        return result;
    }

    size_t root_len = strlen(resolved_root);

    /* 3. 确保解析后的路径以项目根目录为前缀 */
    if (strncmp(resolved_path, resolved_root, root_len) != 0) {
        result.reason = "Path outside project root";
        return result;
    }

    /* 3.5 确保前缀边界后的下一个字符是 '/' 或 '\0'，防止类似路径绕过 */
    if (resolved_path[root_len] != '/' && resolved_path[root_len] != '\0') {
        result.reason = "Path outside project root (directory boundary)";
        return result;
    }

    /* 4. 如果路径存在，检查符号链接是否逃逸项目根目录 */
    struct stat st;
    if (lstat(resolved_path, &st) == 0 && S_ISLNK(st.st_mode)) {
        /* 符号链接 —— 解析目标并再次检查 */
        char symlink_target[PATH_MAX];
        ssize_t link_len = readlink(resolved_path, symlink_target, sizeof(symlink_target) - 1);
        if (link_len > 0) {
            symlink_target[link_len] = '\0';
            /* 递归检查符号链接目标 */
            PathCheckResult link_res = Sandbox_CheckPath(symlink_target, project_root);
            if (!link_res.allowed) {
                result.reason = "Symlink target outside project root";
                return result;
            }
        }
    }

    /* 5. 检查 deny 模式（如 .git, node_modules, .env 等） */
    if (!FileOps_CheckDenyPatterns(resolved_path)) {
        result.reason = "Path matches deny pattern";
        return result;
    }

    /* 6. 检查路径本身是否为敏感位置 */
    if (FileOps_IsSensitivePath(resolved_path, project_root)) {
        result.reason = "Path is a sensitive location";
        return result;
    }

    result.allowed = true;
    result.reason = "OK";
    return result;
}

/*
 * Sandbox_FreeCheckResult: 释放命令检查结果中分配的内存
 * 参数: res - 命令检查结果指针
 * 说明: 释放 sanitized_args 数组及其中的每个字符串
 */
void Sandbox_FreeCheckResult(CmdCheckResult* res) {
    if (!res || !res->sanitized_args) return;
    for (int i = 0; res->sanitized_args[i] != NULL; i++) {
        free(res->sanitized_args[i]);
    }
    free(res->sanitized_args);
    res->sanitized_args = NULL;
}