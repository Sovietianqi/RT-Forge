/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 安全文件读写/deny_patterns 模块
 * 提供安全的文件读写操作，内置 deny 模式过滤机制，防止访问
 * 敏感文件（如 .git, .env, 密钥文件, 凭证文件等）。
 * 支持从配置文件加载自定义 deny 模式。
 */

#include "FS/FileOps.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <fnmatch.h>

/* =========================================================================
 * 内置 deny 模式 —— 这些路径永远不可访问
 *
 * 注意 fnmatch + FNM_PATHNAME 语义：
 *   - '*' 不跨 '/'（路径段边界）
 *   - '*' 不匹配以 '.' 开头的路径段（隐式 PERIOD 行为）
 * 因此对 .git/.env 等隐藏文件/目录，使用显式的 ".git" 与
 * 目录内容模式（如 ".git" 目录下的所有文件），而非 "*.git" 形式
 * （后者只匹配 foo.git 形式的目录）。
 * 匹配时还会尝试剥离前导 '/' 与 basename，保证绝对/相对路径均可命中。
 * ========================================================================= */
static const char* g_default_deny_patterns[] = {
    /* Git 仓库文件 */
    ".git",
    "*/.git",
    "*/.git/*",
    ".gitignore",
    "*/.gitignore",
    ".gitmodules",
    "*/.gitmodules",
    /* 环境变量文件 */
    ".env",
    "*/.env",
    ".env.*",
    "*/.env.*",
    /* 密钥和证书 */
    "*.key",
    "*.pem",
    "*.p12",
    "*.pfx",
    "*.cer",
    "*.crt",
    "*.der",
    /* 凭证文件 */
    "*credentials*",
    "*secrets*",
    "*secret*",
    "*password*",
    "*passwd*",
    "*token*",
    /* 依赖与构建目录 */
    "*node_modules",
    "*node_modules/*",
    /* SSH / GPG / AWS 配置 */
    ".ssh",
    "*/.ssh",
    "*/.ssh/*",
    ".gnupg",
    "*/.gnupg",
    "*/.gnupg/*",
    ".aws",
    "*/.aws",
    "*/.aws/*",
    "*/.config/*credentials*",
    /* RT-Forge 内部文件 */
    ".rt-forge/backups/*",
    "*/.rt-forge/backups/*",
    ".rt-forge/staging/*",
    "*/.rt-forge/staging/*",
    ".rt-forge/state.db",
    "*/.rt-forge/state.db",
    NULL
};

/* =========================================================================
 * FileOps_ReadFile: 读取整个文件到动态分配的缓冲区
 *
 * 参数: path - 文件路径
 *       out_len - 输出参数，返回读取的字节数（可为NULL）
 * 返回值: 动态分配的内容缓冲区（调用者负责释放），失败返回NULL
 *
 * 说明: 使用 realpath 解析路径，分配 size+1 字节缓冲区（末尾补'\0'），
 * 一次性读取整个文件内容。如果实际读取字节数少于文件大小，视为失败。
 * ========================================================================= */
char* FileOps_ReadFile(const char* path, size_t* out_len) {
    if (!path) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (out_len) *out_len = 0;

    /* 解析路径为规范绝对路径 */
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) {
        return NULL;
    }

    FILE* fp = fopen(resolved, "rb");
    if (!fp) return NULL;

    /* 获取文件大小 */
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long file_size = ftell(fp);
    if (file_size < 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp); /* 回到文件开头 */

    /* 分配缓冲区（多分配1字节用于'\0'结尾） */
    size_t size = (size_t)file_size;
    char* buf = malloc(size + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }

    /* 一次性读取整个文件 */
    size_t nread = fread(buf, 1, size, fp);
    fclose(fp);

    if (nread < size) {
        /* 实际读取字节数少于预期，视为失败 */
        free(buf);
        return NULL;
    }

    buf[nread] = '\0';
    if (out_len) *out_len = nread;
    return buf;
}

/* =========================================================================
 * FileOps_WriteFile: 将内容写入文件
 *
 * 参数: path - 目标文件路径
 *       content - 要写入的内容缓冲区
 *       len - 内容长度（字节）
 * 返回值: 0表示成功，-1表示失败
 *
 * 说明: 分块写入内容（每次最多8KB），写入完成后执行 fflush 和 fsync
 * 确保数据持久化到磁盘。
 * ========================================================================= */
int FileOps_WriteFile(const char* path, const char* content, size_t len) {
    if (!path || !content) return -1;

    /* 以二进制写入模式打开文件 */
    FILE* fp = fopen(path, "wb");
    if (!fp) return -1;

    /* 分块写入，避免一次性大块写入失败 */
    size_t written = 0;
    while (written < len) {
        size_t chunk = len - written;
        if (chunk > 8192) chunk = 8192; /* 每次最多写入8KB */
        size_t n = fwrite(content + written, 1, chunk, fp);
        if (n == 0 && ferror(fp)) {
            fclose(fp);
            return -1;
        }
        written += n;
    }

    /* 刷新并同步到磁盘 */
    if (fflush(fp) != 0) {
        fclose(fp);
        return -1;
    }
    if (fsync(fileno(fp)) != 0) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    return 0;
}

/* =========================================================================
 * 项目级 deny 模式缓存
 * 从 .rt-forge/deny_patterns 加载用户自定义屏蔽规则，按项目根目录缓存。
 * ========================================================================= */
static char** g_project_patterns = NULL;
static int g_project_pattern_count = 0;
static char g_cached_root[PATH_MAX] = {0};

/**
 * ensure_project_patterns — 确保项目级 deny 模式已加载（按根目录缓存）
 */
static void ensure_project_patterns(const char* project_root) {
    if (!project_root) return;
    /* 缓存命中 */
    if (g_cached_root[0] && strcmp(g_cached_root, project_root) == 0) return;

    /* 释放旧缓存 */
    for (int i = 0; i < g_project_pattern_count; i++) free(g_project_patterns[i]);
    free(g_project_patterns);
    g_project_patterns = NULL;
    g_project_pattern_count = 0;

    /* 加载新项目模式 */
    char** patterns = NULL;
    int count = 0;
    if (FileOps_LoadDenyPatterns(project_root, &patterns, &count) == 0) {
        g_project_patterns = patterns;
        g_project_pattern_count = count;
        snprintf(g_cached_root, sizeof(g_cached_root), "%s", project_root);
    }
}

/**
 * match_project_patterns — 用项目级 deny 模式匹配路径
 * @return true 表示匹配（拒绝），false 表示通过
 */
static bool match_project_patterns(const char* path) {
    for (int i = 0; i < g_project_pattern_count; i++) {
        if (fnmatch(g_project_patterns[i], path, FNM_PATHNAME) == 0) return true;
        const char* basename = strrchr(path, '/');
        if (basename) {
            if (fnmatch(g_project_patterns[i], basename + 1, 0) == 0) return true;
        }
    }
    return false;
}

/* =========================================================================
 * FileOps_IsSensitivePath: 检查路径是否位于敏感位置
 *
 * 参数: path - 待检查的路径
 *       project_root - 项目根目录（可为NULL）
 * 返回值: true表示是敏感路径，false表示安全
 *
 * 检查内容:
 *   1. 检查 deny 模式（内置 + 项目级）
 *   2. 如果提供了 project_root，检查路径是否在项目根目录内
 *   3. 对相对路径部分也检查 deny 模式
 * ========================================================================= */
bool FileOps_IsSensitivePath(const char* path, const char* project_root) {
    if (!path) return true;

    /* 检查内置 deny 模式 */
    if (!FileOps_CheckDenyPatterns(path)) return true;

    if (project_root) {
        /* 加载并检查项目级 deny 模式 */
        ensure_project_patterns(project_root);
        if (match_project_patterns(path)) return true;

        char resolved[PATH_MAX];
        if (realpath(path, resolved)) {
            char resolved_root[PATH_MAX];
            if (realpath(project_root, resolved_root)) {
                size_t root_len = strlen(resolved_root);
                /* 检查路径是否在项目根目录内 */
                if (strncmp(resolved, resolved_root, root_len) != 0) {
                    return true; /* 路径在项目根目录外 */
                }

                /* 提取相对路径部分 */
                const char* rel = resolved + root_len;
                if (*rel == '/') rel++;

                /* 对相对路径也检查内置与项目级 deny 模式 */
                if (!FileOps_CheckDenyPatterns(rel)) return true;
                if (match_project_patterns(rel)) return true;
            }
        }
    }

    return false;
}

/* =========================================================================
 * FileOps_CheckDenyPatterns: 根据 deny 模式检查路径
 *
 * 参数: path - 待检查的路径
 * 返回值: true表示路径通过检查（安全），false表示匹配 deny 模式
 *
 * 匹配策略:
 *   1. 使用 fnmatch + FNM_PATHNAME 匹配完整路径
 *   2. 使用 fnmatch 匹配路径的基本名称部分
 *   3. 任何匹配都导致路径被拒绝
 * ========================================================================= */
bool FileOps_CheckDenyPatterns(const char* path) {
    if (!path) return false;

    for (int i = 0; g_default_deny_patterns[i] != NULL; i++) {
        const char* pattern = g_default_deny_patterns[i];

        /* 1. 尝试匹配完整路径（FNM_PATHNAME 下 '*' 不跨 '/'） */
        if (fnmatch(pattern, path, FNM_PATHNAME) == 0) {
            return false; /* 匹配 deny 模式，拒绝访问 */
        }

        /* 2. 绝对路径剥掉前导 '/' 再匹配 */
        if (path[0] == '/') {
            if (fnmatch(pattern, path + 1, FNM_PATHNAME) == 0) {
                return false;
            }
        }

        /* 3. 逐段后缀匹配：对路径的每个目录后缀尝试匹配，覆盖任意深度
         *    （如 "a/b/.git/config" 尝试 "b/.git/config"、".git/config"），
         *    使 "任意目录下的 .git 目录内容" 这类模式对深层路径同样生效 */
        const char* sp = path;
        while (*sp) {
            if (fnmatch(pattern, sp, FNM_PATHNAME) == 0) {
                return false;
            }
            const char* slash = strchr(sp, '/');
            if (!slash) break;
            sp = slash + 1; /* 移到下一段 */
        }

        /* 4. 尝试仅匹配路径的基本名称 */
        const char* basename = strrchr(path, '/');
        if (basename) {
            basename++; /* 跳过 '/' */
            if (fnmatch(pattern, basename, 0) == 0) {
                return false;
            }
        } else {
            /* 路径中没有 '/'，直接匹配 */
            if (fnmatch(pattern, path, 0) == 0) {
                return false;
            }
        }
    }

    return true;
}

/* =========================================================================
 * FileOps_LoadDenyPatterns: 从配置文件加载额外的 deny 模式
 *
 * 参数: project_root - 项目根目录
 *       out_patterns - 输出参数，返回模式字符串数组
 *       out_count - 输出参数，返回模式数量
 * 返回值: 0表示成功，-1表示失败
 *
 * 说明: 从 .rt-forge/deny_patterns 文件中读取用户自定义的 deny 模式。
 * 每行一个模式，支持 '#' 开头的注释行和空行。如果配置文件不存在，返回空列表。
 * ========================================================================= */
int FileOps_LoadDenyPatterns(const char* project_root, char*** out_patterns,
                              int* out_count) {
    if (!project_root || !out_patterns || !out_count) return -1;

    *out_patterns = NULL;
    *out_count = 0;

    char config_path[PATH_MAX];
    snprintf(config_path, sizeof(config_path), "%s/.rt-forge/deny_patterns", project_root);

    FILE* fp = fopen(config_path, "r");
    if (!fp) {
        /* 没有自定义模式文件 —— 这是正常情况 */
        return 0;
    }

    char line[1024];
    int count = 0;
    char** patterns = NULL;

    while (fgets(line, sizeof(line), fp)) {
        /* 去除行尾的换行符 */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }

        /* 跳过空行和注释行 */
        if (len == 0 || line[0] == '#') continue;

        /* 动态扩展模式数组 */
        char** new_patterns = realloc(patterns, (size_t)(count + 1) * sizeof(char*));
        if (!new_patterns) {
            /* 分配失败，清理已分配的内存 */
            for (int i = 0; i < count; i++) free(patterns[i]);
            free(patterns);
            fclose(fp);
            return -1;
        }
        patterns = new_patterns;

        patterns[count] = strdup(line);
        if (!patterns[count]) {
            /* strdup 失败，清理 */
            for (int i = 0; i < count; i++) free(patterns[i]);
            free(patterns);
            fclose(fp);
            return -1;
        }
        count++;
    }

    fclose(fp);

    *out_patterns = patterns;
    *out_count = count;
    return 0;
}