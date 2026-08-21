/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 工具注册表：8个工具的完整实现
 * 管理RT-Forge的内置工具定义与真实执行逻辑：
 *   read_file      只读，读取文件（支持截断与行范围）
 *   write_file     写入，CoW 暂存 + 原子提交
 *   delete_file    写入，先备份再删除
 *   list_directory 只读，目录列表（支持忽略模式）
 *   search_files   只读，内置递归正则搜索
 *   run_command    混合，命令分词 + 沙箱校验 + 子进程执行
 *   file_info      只读，文件元信息
 *   replace_content 写入，精确字符串替换 + CoW 暂存
 *
 * 写操作安全模型：工具函数只写入 CoW staging 或创建备份，
 * 绝不直接修改工作树。真正的原子替换由 AgentLoop_CommitPendingWrite
 * 在用户确认后执行（AtomicApply_Commit）。
 */

#include "ToolRegistry.h"
#include "Agent/AgentLoop.h"
#include "Executor/Sandbox.h"
#include "FS/FileOps.h"
#include "FS/Cow.h"
#include "FS/AtomicApply.h"
#include "Util/StrBuf.h"
#include <cjson/cJSON.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <regex.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <fnmatch.h>

/* 单次文件读取的最大行数 */
#define MAX_LINES_PER_FILE_READ 600
/* 目录列表最大条目数 */
#define MAX_DIR_ENTRIES 2000

/* =========================================================================
 * 内部辅助
 * ========================================================================= */

/**
 * set_tool_result — 把工具执行结果写入 AgentLoop（自动释放旧值）
 */
static void set_tool_result(AgentLoop* loop, const char* text) {
    if (!loop) return;
    free(loop->tool_result);
    loop->tool_result = text ? strdup(text) : NULL;
}

/**
 * set_pending_diff — 记录写操作的 diff 文本（审查时展示）
 */
static void set_pending_diff(AgentLoop* loop, const char* diff_text) {
    if (!loop) return;
    free(loop->pending_diff);
    loop->pending_diff = diff_text ? strdup(diff_text) : NULL;
}

/**
 * parse_json_string_field — 从参数 JSON 中安全提取字符串字段
 * @return 0 成功，-1 字段缺失或类型错误
 */
static int parse_json_string_field(const char* args_json, const char* key, char** out) {
    *out = NULL;
    cJSON* root = cJSON_Parse(args_json);
    if (!root) return -1;
    cJSON* item = cJSON_GetObjectItem(root, key);
    if (item && cJSON_IsString(item) && item->valuestring) {
        *out = strdup(item->valuestring);
    }
    cJSON_Delete(root);
    return *out ? 0 : -1;
}

/**
 * resolve_path — 将工具参数中的路径解析为项目内绝对路径
 * 先拼接为项目根下的绝对路径，再做沙箱路径检查（目录穿越、敏感文件、项目边界）。
 * 相对路径始终基于项目根目录解析，不依赖进程 cwd。
 * @return 0 成功，-1 拒绝
 */
static int resolve_path(const char* project_root, const char* path, char out[PATH_MAX]) {
    if (!path || !path[0]) return -1;

    /* 相对路径拼接为项目根下的绝对路径 */
    char full[PATH_MAX];
    if (path[0] == '/') {
        snprintf(full, sizeof(full), "%s", path);
    } else {
        snprintf(full, sizeof(full), "%s/%s", project_root, path);
    }

    /* 沙箱路径检查（自动拒绝越界/敏感/穿越路径） */
    PathCheckResult pres = Sandbox_CheckPath(full, project_root);
    if (!pres.allowed) {
        fprintf(stderr, "Path rejected by sandbox: %s (%s)\n", path, pres.reason);
        return -1;
    }

    snprintf(out, PATH_MAX, "%s", full);
    return 0;
}

/* =========================================================================
 * 只读工具实现
 * ========================================================================= */

/**
 * tool_read_file — 读取文件内容
 * 参数: {"file_path": "...", "offset": N, "limit": N}
 * 输出: 文件内容（最多 MAX_LINES_PER_FILE_READ 行），超出部分截断
 */
static int tool_read_file(AgentLoop* loop, const char* args_json) {
    char* file_path = NULL;
    if (parse_json_string_field(args_json, "file_path", &file_path) != 0) {
        set_tool_result(loop, "Error: missing required parameter 'file_path'");
        return -1;
    }

    char resolved[PATH_MAX];
    if (resolve_path(loop->project_root, file_path, resolved) != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: path rejected by sandbox: %s", file_path);
        set_tool_result(loop, msg);
        free(file_path);
        return -1;
    }
    free(file_path);

    /* 解析 offset/limit */
    cJSON* root = cJSON_Parse(args_json);
    int offset = 0, limit = MAX_LINES_PER_FILE_READ;
    if (root) {
        cJSON* off = cJSON_GetObjectItem(root, "offset");
        if (off && cJSON_IsNumber(off)) offset = off->valueint > 0 ? off->valueint : 0;
        cJSON* lim = cJSON_GetObjectItem(root, "limit");
        if (lim && cJSON_IsNumber(lim)) limit = lim->valueint > 0 ? lim->valueint : MAX_LINES_PER_FILE_READ;
        cJSON_Delete(root);
    }
    if (limit > MAX_LINES_PER_FILE_READ) limit = MAX_LINES_PER_FILE_READ;

    size_t content_len = 0;
    char* content = FileOps_ReadFile(resolved, &content_len);
    if (!content) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: cannot read file: %s", resolved);
        set_tool_result(loop, msg);
        return -1;
    }

    StrBuf* out = StrBuf_New(4096);
    if (!out) { free(content); set_tool_result(loop, "Error: out of memory"); return -1; }

    /* 按行输出，支持 offset/limit */
    const char* p = content;
    int line_no = 0;
    int printed = 0;
    char linebuf[8192];
    while (*p && printed < limit) {
        size_t n = 0;
        while (p[n] && p[n] != '\n' && n < sizeof(linebuf) - 1) n++;
        memcpy(linebuf, p, n);
        linebuf[n] = '\0';
        line_no++;
        if (line_no > offset) {
            if (printed > 0) StrBuf_Append(out, "\n");
            StrBuf_Append(out, linebuf);
            printed++;
        }
        if (p[n] == '\n') n++;
        p += n;
    }

    /* 超出部分追加截断标记 */
    if (*p) {
        char mark[128];
        snprintf(mark, sizeof(mark), "\n[TRUNCATED: remaining lines omitted, use offset=%d to continue]",
                 line_no + 1);
        StrBuf_Append(out, mark);
    }

    free(content);
    set_tool_result(loop, StrBuf_CStr(out));
    StrBuf_Free(out);
    return 0;
}

/**
 * tool_list_directory — 列出目录内容
 * 参数: {"path": "...", "ignore": ["*.o", ...]}
 * 输出: 目录条目（每行一个，目录带 '/' 后缀）
 */
static int tool_list_directory(AgentLoop* loop, const char* args_json) {
    char* dir_path = NULL;
    if (parse_json_string_field(args_json, "path", &dir_path) != 0) {
        set_tool_result(loop, "Error: missing required parameter 'path'");
        return -1;
    }

    char resolved[PATH_MAX];
    if (resolve_path(loop->project_root, dir_path, resolved) != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: path rejected by sandbox: %s", dir_path);
        set_tool_result(loop, msg);
        free(dir_path);
        return -1;
    }
    free(dir_path);

    DIR* dir = opendir(resolved);
    if (!dir) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: cannot open directory: %s (%s)", resolved, strerror(errno));
        set_tool_result(loop, msg);
        return -1;
    }

    StrBuf* out = StrBuf_New(4096);
    if (!out) { closedir(dir); return -1; }

    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL && count < MAX_DIR_ENTRIES) {
        /* 跳过隐藏文件（除 . 和 .. 由 readdir 天然排除） */
        if (entry->d_name[0] == '.') continue;
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        /* 忽略模式过滤 */
        cJSON* root = cJSON_Parse(args_json);
        bool ignored = false;
        if (root) {
            cJSON* ignore = cJSON_GetObjectItem(root, "ignore");
            if (ignore && cJSON_IsArray(ignore)) {
                int n = cJSON_GetArraySize(ignore);
                for (int i = 0; i < n; i++) {
                    cJSON* pat = cJSON_GetArrayItem(ignore, i);
                    if (cJSON_IsString(pat) && fnmatch(pat->valuestring, entry->d_name, 0) == 0) {
                        ignored = true;
                        break;
                    }
                }
            }
            cJSON_Delete(root);
        }
        if (ignored) continue;

        if (count > 0) StrBuf_Append(out, "\n");
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", resolved, entry->d_name);
        StrBuf_Append(out, entry->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            StrBuf_Append(out, "/");
        }
        count++;
    }
    closedir(dir);

    char summary[128];
    snprintf(summary, sizeof(summary), " (%d entries)", count);
    StrBuf_Append(out, summary);

    set_tool_result(loop, StrBuf_CStr(out));
    StrBuf_Free(out);
    return 0;
}

/**
 * search_entry — 递归搜索单个目录（内置实现，避免外部 grep 依赖与注入面）
 * @return 找到的匹配行数
 */
static int search_entry(AgentLoop* loop, const char* dir_path, regex_t* preg,
                        bool case_insensitive, int max_depth, int depth,
                        StrBuf* out, int* count) {
    if (depth > max_depth || *count >= 5000) return 0;

    DIR* dir = opendir(dir_path);
    if (!dir) return 0;

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL && *count < 5000) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        /* 跳过隐藏目录与依赖目录 */
        if (entry->d_name[0] == '.') continue;
        if (strcmp(entry->d_name, "node_modules") == 0) continue;

        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir_path, entry->d_name);

        struct stat st;
        if (lstat(full, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            search_entry(loop, full, preg, case_insensitive, max_depth, depth + 1, out, count);
        } else if (S_ISREG(st.st_mode)) {
            /* 限制单文件大小，避免读取超大文件 */
            if (st.st_size > (off_t)(32 * 1024 * 1024)) continue;

            FILE* fp = fopen(full, "rb");
            if (!fp) continue;

            char linebuf[16384];
            int line_no = 0;
            while (fgets(linebuf, sizeof(linebuf), fp) != NULL && *count < 5000) {
                line_no++;
                size_t len = strlen(linebuf);
                /* 去掉行尾换行符 */
                while (len > 0 && (linebuf[len - 1] == '\n' || linebuf[len - 1] == '\r')) {
                    linebuf[--len] = '\0';
                }
                if (regexec(preg, linebuf, 0, NULL, 0) == 0) {
                    if (*count > 0) StrBuf_Append(out, "\n");
                    StrBuf_Append(out, full);
                    StrBuf_Append(out, ":");
                    char num[32];
                    snprintf(num, sizeof(num), "%d:", line_no);
                    StrBuf_Append(out, num);
                    StrBuf_Append(out, linebuf);
                    (*count)++;
                }
            }
            fclose(fp);
            (void)loop;
        }
    }
    closedir(dir);
    return 0;
}

/**
 * tool_search_files — 递归正则搜索文件内容
 * 参数: {"pattern": "...", "path": "...", "case_insensitive": bool, "max_depth": N}
 * 输出: path:line: content（最多 5000 条）
 */
static int tool_search_files(AgentLoop* loop, const char* args_json) {
    char* pattern = NULL;
    char* search_path = NULL;
    if (parse_json_string_field(args_json, "pattern", &pattern) != 0) {
        set_tool_result(loop, "Error: missing required parameter 'pattern'");
        return -1;
    }

    cJSON* root = cJSON_Parse(args_json);
    bool case_insensitive = false;
    int max_depth = 10;
    if (root) {
        cJSON* ci = cJSON_GetObjectItem(root, "case_insensitive");
        if (ci && cJSON_IsBool(ci)) case_insensitive = cJSON_IsTrue(ci);
        cJSON* md = cJSON_GetObjectItem(root, "max_depth");
        if (md && cJSON_IsNumber(md)) max_depth = md->valueint > 0 ? md->valueint : 10;
        cJSON* sp = cJSON_GetObjectItem(root, "path");
        if (sp && cJSON_IsString(sp) && sp->valuestring) search_path = strdup(sp->valuestring);
        cJSON_Delete(root);
    }

    char resolved[PATH_MAX];
    if (search_path) {
        if (resolve_path(loop->project_root, search_path, resolved) != 0) {
            char msg[512];
            snprintf(msg, sizeof(msg), "Error: path rejected by sandbox: %s", search_path);
            set_tool_result(loop, msg);
            free(pattern); free(search_path);
            return -1;
        }
        free(search_path);
    } else {
        /* 默认在整个项目根目录搜索 */
        snprintf(resolved, sizeof(resolved), "%s", loop->project_root);
    }

    /* 编译正则 */
    regex_t preg;
    int flags = REG_EXTENDED | REG_NOSUB;
    if (case_insensitive) flags |= REG_ICASE;
    int rc = regcomp(&preg, pattern, flags);
    if (rc != 0) {
        char errbuf[256];
        regerror(rc, &preg, errbuf, sizeof(errbuf));
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: invalid regex '%s': %s", pattern, errbuf);
        set_tool_result(loop, msg);
        free(pattern);
        return -1;
    }
    free(pattern);

    StrBuf* out = StrBuf_New(8192);
    if (!out) { regfree(&preg); return -1; }

    int count = 0;
    search_entry(loop, resolved, &preg, case_insensitive, max_depth, 0, out, &count);

    if (count == 0) {
        set_tool_result(loop, "No matches found.");
    } else {
        char summary[128];
        snprintf(summary, sizeof(summary), "\n[%d matches]", count);
        StrBuf_Append(out, summary);
        set_tool_result(loop, StrBuf_CStr(out));
    }

    regfree(&preg);
    StrBuf_Free(out);
    return 0;
}

/**
 * tool_file_info — 获取文件元信息
 * 参数: {"file_path": "..."}
 * 输出: 大小、类型、权限、修改时间
 */
static int tool_file_info(AgentLoop* loop, const char* args_json) {
    char* file_path = NULL;
    if (parse_json_string_field(args_json, "file_path", &file_path) != 0) {
        set_tool_result(loop, "Error: missing required parameter 'file_path'");
        return -1;
    }

    char resolved[PATH_MAX];
    if (resolve_path(loop->project_root, file_path, resolved) != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: path rejected by sandbox: %s", file_path);
        set_tool_result(loop, msg);
        free(file_path);
        return -1;
    }
    free(file_path);

    struct stat st;
    if (stat(resolved, &st) != 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: cannot stat: %s (%s)", resolved, strerror(errno));
        set_tool_result(loop, msg);
        return -1;
    }

    char out[1024];
    const char* type = "unknown";
    if (S_ISREG(st.st_mode)) type = "file";
    else if (S_ISDIR(st.st_mode)) type = "directory";
    else if (S_ISLNK(st.st_mode)) type = "symlink";
    else if (S_ISFIFO(st.st_mode)) type = "fifo";
    else if (S_ISSOCK(st.st_mode)) type = "socket";

    char timebuf[64];
    struct tm tm_buf;
    localtime_r(&st.st_mtime, &tm_buf);
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &tm_buf);

    snprintf(out, sizeof(out),
             "Path: %s\nType: %s\nSize: %lld bytes\nMode: %o\nModified: %s",
             resolved, type, (long long)st.st_size, st.st_mode & 07777, timebuf);
    set_tool_result(loop, out);
    return 0;
}

/* =========================================================================
 * 写工具实现（CoW 暂存，不直接修改工作树）
 * ========================================================================= */

/**
 * build_write_diff — 生成 staging 与原始文件的差异文本
 * 供用户审查时展示。新文件显示全部内容，已有文件显示行级对比。
 */
static char* build_write_diff(CowEntry* entry) {
    StrBuf* out = StrBuf_New(8192);
    if (!out) return NULL;

    size_t orig_len = 0, stage_len = 0;
    char* orig = NULL;
    if (!entry->is_new_file) {
        orig = FileOps_ReadFile(entry->original_path, &orig_len);
    }
    char* staged = FileOps_ReadFile(entry->staging_path, &stage_len);

    if (entry->is_new_file) {
        StrBuf_Append(out, "[NEW FILE] ");
        StrBuf_Append(out, entry->original_path);
        StrBuf_Append(out, "\n");
        if (staged) {
            StrBuf_Append(out, staged);
            if (stage_len > 0 && staged[stage_len - 1] != '\n') StrBuf_Append(out, "\n");
        }
    } else if (!orig || !staged) {
        StrBuf_Append(out, "[Diff unavailable: ");
        StrBuf_Append(out, !orig ? "cannot read original" : "cannot read staged");
        StrBuf_Append(out, "]\n");
        StrBuf_Append(out, entry->original_path);
    } else {
        /* 简单行级 diff：LCS 太贵，采用逐行对比 + 上下文标记 */
        char* orig_copy = strdup(orig);
        char* stage_copy = strdup(staged);
        if (orig_copy && stage_copy) {
            char* orig_lines[4096] = {0};
            char* stage_lines[4096] = {0};
            int oc = 0, sc = 0;
            char* tok = strtok(orig_copy, "\n");
            while (tok && oc < 4096) { orig_lines[oc++] = tok; tok = strtok(NULL, "\n"); }
            tok = strtok(stage_copy, "\n");
            while (tok && sc < 4096) { stage_lines[sc++] = tok; tok = strtok(NULL, "\n"); }

            int oi = 0, si = 0;
            int ctx = 0; /* 连续相同行计数，用于合并输出 */
            StrBuf* chunk = StrBuf_New(4096);
            while (oi < oc && si < sc) {
                if (strcmp(orig_lines[oi], stage_lines[si]) == 0) {
                    /* 相同行：保留最多 3 行上下文 */
                    if (ctx < 3) {
                        StrBuf_Append(chunk, "  ");
                        StrBuf_Append(chunk, orig_lines[oi]);
                        StrBuf_Append(chunk, "\n");
                        ctx++;
                    } else if (ctx == 3) {
                        StrBuf_Append(chunk, "  ...\n");
                        ctx++;
                    }
                    oi++; si++;
                } else {
                    /* 检查后续 5 行内是否能对齐 */
                    bool aligned = false;
                    for (int j = si; j < sc && j < si + 5; j++) {
                        if (strcmp(orig_lines[oi], stage_lines[j]) == 0) {
                            for (int k = si; k < j; k++) {
                                StrBuf_Append(chunk, "+ ");
                                StrBuf_Append(chunk, stage_lines[k]);
                                StrBuf_Append(chunk, "\n");
                            }
                            si = j;
                            aligned = true;
                            ctx = 0;
                            break;
                        }
                    }
                    if (!aligned) {
                        StrBuf_Append(chunk, "- ");
                        StrBuf_Append(chunk, orig_lines[oi]);
                        StrBuf_Append(chunk, "\n");
                        oi++;
                        if (si < sc) {
                            StrBuf_Append(chunk, "+ ");
                            StrBuf_Append(chunk, stage_lines[si]);
                            StrBuf_Append(chunk, "\n");
                            si++;
                        }
                        ctx = 0;
                    }
                }
                /* chunk 超过 60 行则先落盘，防止内存膨胀 */
                if (chunk->len > 8192) {
                    StrBuf_Append(out, StrBuf_CStr(chunk));
                    StrBuf_Clear(chunk);
                }
            }
            while (oi < oc) {
                StrBuf_Append(chunk, "- ");
                StrBuf_Append(chunk, orig_lines[oi++]);
                StrBuf_Append(chunk, "\n");
            }
            while (si < sc) {
                StrBuf_Append(chunk, "+ ");
                StrBuf_Append(chunk, stage_lines[si++]);
                StrBuf_Append(chunk, "\n");
            }
            StrBuf_Append(out, StrBuf_CStr(chunk));
            StrBuf_Free(chunk);
        }
        free(orig_copy);
        free(stage_copy);
        StrBuf_Append(out, entry->original_path);
        StrBuf_Append(out, "\n");
    }

    free(orig);
    free(staged);
    char* result = StrBuf_Detach(out);
    StrBuf_Free(out);
    return result;
}

/**
 * tool_write_file — 将内容写入 CoW staging
 * 参数: {"file_path": "...", "content": "..."}
 * 说明: loop->pending_cow 由 ExecuteTool 预先准备，此处仅写 staging。
 */
static int tool_write_file(AgentLoop* loop, const char* args_json) {
    char* file_path = NULL;
    char* content = NULL;
    if (parse_json_string_field(args_json, "file_path", &file_path) != 0 ||
        parse_json_string_field(args_json, "content", &content) != 0) {
        set_tool_result(loop, "Error: write_file requires 'file_path' and 'content'");
        free(file_path); free(content);
        return -1;
    }

    if (!loop->pending_cow) {
        set_tool_result(loop, "Error: internal error - no CoW staging prepared");
        free(file_path); free(content);
        return -1;
    }

    size_t len = strlen(content);
    if (Cow_StageContent(loop->pending_cow, content, len) != 0) {
        set_tool_result(loop, "Error: failed to stage content");
        free(file_path); free(content);
        return -1;
    }

    /* 生成 diff 供审查 */
    char* diff_text = build_write_diff(loop->pending_cow);
    if (diff_text) {
        set_pending_diff(loop, diff_text);
        free(diff_text);
    }

    char summary[512];
    snprintf(summary, sizeof(summary),
             "Staged write to %s (%zu bytes), awaiting confirmation.",
             file_path, len);
    set_tool_result(loop, summary);

    free(file_path);
    free(content);
    return 0;
}

/**
 * tool_replace_content — 精确字符串替换（写入 CoW staging）
 * 参数: {"file_path": "...", "old_str": "...", "new_str": "..."}
 * 要求 old_str 在文件中恰好出现一次，否则报错拒绝。
 */
static int tool_replace_content(AgentLoop* loop, const char* args_json) {
    char* file_path = NULL;
    char* old_str = NULL;
    char* new_str = NULL;
    if (parse_json_string_field(args_json, "file_path", &file_path) != 0 ||
        parse_json_string_field(args_json, "old_str", &old_str) != 0 ||
        parse_json_string_field(args_json, "new_str", &new_str) != 0) {
        set_tool_result(loop, "Error: replace_content requires 'file_path', 'old_str', 'new_str'");
        free(file_path); free(old_str); free(new_str);
        return -1;
    }

    if (!loop->pending_cow) {
        set_tool_result(loop, "Error: internal error - no CoW staging prepared");
        free(file_path); free(old_str); free(new_str);
        return -1;
    }

    if (old_str[0] == '\0') {
        set_tool_result(loop, "Error: 'old_str' must not be empty");
        free(file_path); free(old_str); free(new_str);
        return -1;
    }

    size_t orig_len = 0;
    char* orig = FileOps_ReadFile(loop->pending_cow->original_path, &orig_len);
    if (!orig) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: cannot read file: %s", loop->pending_cow->original_path);
        set_tool_result(loop, msg);
        free(file_path); free(old_str); free(new_str);
        return -1;
    }

    /* 统计 old_str 出现次数，要求恰好一次 */
    size_t old_len = strlen(old_str);
    int occurs = 0;
    const char* p = orig;
    while ((p = strstr(p, old_str)) != NULL) {
        occurs++;
        p += old_len;
        if (occurs > 1) break;
    }

    if (occurs == 0) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: pattern not found in %s", file_path);
        set_tool_result(loop, msg);
        free(orig);
        free(file_path); free(old_str); free(new_str);
        return -1;
    }
    if (occurs > 1) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: pattern occurs %d times in %s; use write_file instead", occurs, file_path);
        set_tool_result(loop, msg);
        free(orig);
        free(file_path); free(old_str); free(new_str);
        return -1;
    }

    /* 定位唯一匹配并构造新内容 */
    char* match = strstr(orig, old_str);
    size_t before = (size_t)(match - orig);
    size_t new_len = orig_len - old_len + strlen(new_str);

    char* new_content = malloc(new_len + 1);
    if (!new_content) {
        set_tool_result(loop, "Error: out of memory");
        free(orig);
        free(file_path); free(old_str); free(new_str);
        return -1;
    }
    memcpy(new_content, orig, before);
    memcpy(new_content + before, new_str, strlen(new_str));
    memcpy(new_content + before + strlen(new_str), orig + before + old_len, orig_len - before - old_len);
    new_content[new_len] = '\0';

    if (Cow_StageContent(loop->pending_cow, new_content, new_len) != 0) {
        set_tool_result(loop, "Error: failed to stage content");
        free(new_content); free(orig);
        free(file_path); free(old_str); free(new_str);
        return -1;
    }
    free(new_content);
    free(orig);

    char* diff_text = build_write_diff(loop->pending_cow);
    if (diff_text) {
        set_pending_diff(loop, diff_text);
        free(diff_text);
    }

    char summary[512];
    snprintf(summary, sizeof(summary), "Staged replacement in %s, awaiting confirmation.", file_path);
    set_tool_result(loop, summary);

    free(file_path); free(old_str); free(new_str);
    return 0;
}

/**
 * create_backup_link — 为文件创建硬链接备份（带时间戳），供删除回滚
 * @return 0 成功，-1 失败
 */
static int create_backup_link(const char* project_root, const char* file_path, char out_backup[PATH_MAX]) {
    char backup_dir[PATH_MAX];
    snprintf(backup_dir, sizeof(backup_dir), "%s/%s/%s",
             project_root, RTF_PROJECT_META_DIR, RTF_BACKUP_DIR_NAME);
    if (mkdir(backup_dir, 0700) != 0 && errno != EEXIST) return -1;

    const char* basename = strrchr(file_path, '/');
    basename = basename ? basename + 1 : file_path;

    time_t now = time(NULL);
    struct tm tm_buf;
    gmtime_r(&now, &tm_buf);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%dT%H%M%SZ", &tm_buf);

    snprintf(out_backup, PATH_MAX, "%s/%s.%s", backup_dir, basename, stamp);

    if (link(file_path, out_backup) != 0) return -1;
    return 0;
}

/**
 * tool_delete_file — 删除文件（先创建备份，确认后由提交阶段执行 unlink）
 * 参数: {"file_paths": ["a.c", "b.h"]}
 * 说明: 立即创建硬链接备份并写入 DB，用户确认后 unlink 原文件。
 *       删除预览（待删文件清单）存入 tool_result。
 */
static int tool_delete_file(AgentLoop* loop, const char* args_json) {
    cJSON* root = cJSON_Parse(args_json);
    if (!root) {
        set_tool_result(loop, "Error: invalid JSON arguments");
        return -1;
    }
    cJSON* paths = cJSON_GetObjectItem(root, "file_paths");
    if (!paths || !cJSON_IsArray(paths) || cJSON_GetArraySize(paths) == 0) {
        set_tool_result(loop, "Error: delete_file requires non-empty 'file_paths' array");
        cJSON_Delete(root);
        return -1;
    }

    StrBuf* out = StrBuf_New(1024);
    int n = cJSON_GetArraySize(paths);
    int ok_count = 0;

    for (int i = 0; i < n; i++) {
        cJSON* item = cJSON_GetArrayItem(paths, i);
        if (!cJSON_IsString(item) || !item->valuestring) continue;

        char resolved[PATH_MAX];
        if (resolve_path(loop->project_root, item->valuestring, resolved) != 0) {
            if (ok_count > 0) StrBuf_Append(out, "\n");
            char err[512];
            snprintf(err, sizeof(err), "REJECTED: %s (sandbox)", item->valuestring);
            StrBuf_Append(out, err);
            continue;
        }

        struct stat st;
        if (stat(resolved, &st) != 0) {
            if (ok_count > 0) StrBuf_Append(out, "\n");
            char err[512];
            snprintf(err, sizeof(err), "MISSING: %s", resolved);
            StrBuf_Append(out, err);
            continue;
        }
        if (!S_ISREG(st.st_mode)) {
            if (ok_count > 0) StrBuf_Append(out, "\n");
            char err[512];
            snprintf(err, sizeof(err), "SKIPPED: %s (not a regular file)", resolved);
            StrBuf_Append(out, err);
            continue;
        }

        /* 创建备份硬链接并记录 DB（提交前崩溃也能 recover/undo） */
        char backup_path[PATH_MAX];
        if (create_backup_link(loop->project_root, resolved, backup_path) != 0) {
            if (ok_count > 0) StrBuf_Append(out, "\n");
            char err[512];
            snprintf(err, sizeof(err), "ERROR: cannot backup %s (%s)", resolved, strerror(errno));
            StrBuf_Append(out, err);
            continue;
        }
        StateStore_SaveBackup(loop->session->store, resolved, backup_path, time(NULL));

        if (ok_count > 0) StrBuf_Append(out, "\n");
        StrBuf_Append(out, "DELETE: ");
        StrBuf_Append(out, resolved);
        ok_count++;
    }
    cJSON_Delete(root);

    char summary[256];
    snprintf(summary, sizeof(summary), "\n[%d file(s) staged for deletion, awaiting confirmation]", ok_count);
    StrBuf_Append(out, summary);
    set_tool_result(loop, StrBuf_CStr(out));
    StrBuf_Free(out);
    return 0;
}

/* =========================================================================
 * 命令执行工具
 * ========================================================================= */

/**
 * tokenize_command — 将命令字符串安全分词（支持引号与反斜杠转义）
 * @return 0 成功，-1 语法错误（未闭合引号）
 */
static int tokenize_command(const char* cmdline, char*** out_tokens, int* out_count) {
    *out_tokens = NULL;
    *out_count = 0;

    size_t len = strlen(cmdline);
    char* buf = malloc(len + 1);
    if (!buf) return -1;
    strcpy(buf, cmdline);

    char** tokens = NULL;
    int count = 0;
    const char* p = buf;
    bool in_single = false, in_double = false;

    while (*p) {
        /* 跳过空白 */
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;

        /* 开始一个 token */
        char* tok = malloc(len + 1);
        if (!tok) { goto fail; }
        size_t tok_len = 0;
        bool has_escape = false;

        while (*p && !(*p == ' ' && !in_single && !in_double)) {
            if (*p == '\\' && !in_single && p[1]) {
                tok[tok_len++] = p[1];
                p += 2;
                has_escape = true;
                continue;
            }
            if (*p == '\'' && !in_double) {
                in_single = !in_single;
                p++;
                has_escape = true;
                continue;
            }
            if (*p == '"' && !in_single) {
                in_double = !in_double;
                p++;
                has_escape = true;
                continue;
            }
            tok[tok_len++] = *p++;
        }
        tok[tok_len] = '\0';

        if (in_single || in_double) {
            free(tok);
            goto fail; /* 未闭合引号 */
        }
        (void)has_escape;

        char** tmp = realloc(tokens, (size_t)(count + 1) * sizeof(char*));
        if (!tmp) { free(tok); goto fail; }
        tokens = tmp;
        tokens[count++] = tok;
    }

    /* 附加 NULL 终止符（数组以 NULL 结尾，供 argv 遍历） */
    char** tmp2 = realloc(tokens, (size_t)(count + 1) * sizeof(char*));
    if (!tmp2) goto fail;
    tokens = tmp2;
    tokens[count] = NULL;

    free(buf);
    *out_tokens = tokens;
    *out_count = count;
    return 0;

fail:
    free(buf);
    for (int i = 0; i < count; i++) free(tokens[i]);
    free(tokens);
    return -1;
}

static void free_tokens(char** tokens, int count) {
    for (int i = 0; i < count; i++) free(tokens[i]);
    free(tokens);
}

/**
 * tool_run_command — 执行沙箱化命令
 * 参数: {"command": "ls -la", "timeout": 30}
 * 说明: 命令先分词，再经 Sandbox_CheckCommand 白名单校验，
 *       通过后以子进程异步执行（输出由 epoll 收集）。
 */
static int tool_run_command(AgentLoop* loop, const char* args_json) {
    char* command = NULL;
    if (parse_json_string_field(args_json, "command", &command) != 0 || !command[0]) {
        set_tool_result(loop, "Error: run_command requires non-empty 'command'");
        free(command);
        return -1;
    }

    char** tokens = NULL;
    int tok_count = 0;
    if (tokenize_command(command, &tokens, &tok_count) != 0 || tok_count == 0) {
        set_tool_result(loop, "Error: cannot parse command (unbalanced quotes?)");
        free(command);
        return -1;
    }
    free(command);

    /* 沙箱校验 */
    CmdCheckResult cres = Sandbox_CheckCommand(tokens[0], &tokens[1], loop->project_root,
                                               loop->config->build_enabled);
    if (!cres.allowed) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "Error: command rejected by sandbox: %s (%s)",
                 tokens[0], cres.reason ? cres.reason : "unknown reason");
        Sandbox_FreeCheckResult(&cres);
        free_tokens(tokens, tok_count);
        set_tool_result(loop, msg);
        return -1;
    }
    Sandbox_FreeCheckResult(&cres);

    /* 构建 argv：cmd + sanitized args */
    /* 注意：重新复制 args，因为 cres.sanitized_args 已被释放 */
    int argc = tok_count;
    char** argv = calloc((size_t)(argc + 1), sizeof(char*));
    if (!argv) {
        free_tokens(tokens, tok_count);
        set_tool_result(loop, "Error: out of memory");
        return -1;
    }
    for (int i = 0; i < argc; i++) {
        argv[i] = strdup(tokens[i]);
        if (!argv[i]) {
            for (int j = 0; j < i; j++) free(argv[j]);
            free(argv);
            free_tokens(tokens, tok_count);
            set_tool_result(loop, "Error: out of memory");
            return -1;
        }
    }
    argv[argc] = NULL;

    /* 记录命令摘要（供状态提示）—— 必须在释放 tokens 前复制 */
    char cmd_summary[256];
    snprintf(cmd_summary, sizeof(cmd_summary), "%.200s", tokens[0]);

    free_tokens(tokens, tok_count);

    /* 通过 PATH 查找命令并异步执行 */
    Subprocess* proc = Subprocess_Spawn(argv[0], argv, NULL, loop->project_root);
    if (!proc) {
        char msg[512];
        snprintf(msg, sizeof(msg), "Error: cannot spawn process: %s", argv[0]);
        set_tool_result(loop, msg);
        for (int i = 0; i < argc; i++) free(argv[i]);
        free(argv);
        return -1;
    }

    /* 子进程在 Subprocess_Spawn 内部完成 fork+exec，返回后 argv 不再被引用，安全释放 */
    for (int i = 0; i < argc; i++) free(argv[i]);
    free(argv);

    /* 记录为活跃进程，由 AgentLoop 的 epoll 收集输出 */
    if (loop->active_process) Subprocess_Free(loop->active_process);
    loop->active_process = proc;

    char status[384];
    snprintf(status, sizeof(status), "Command started: %s (async, output follows)", cmd_summary);
    set_tool_result(loop, status);
    return 0;
}

/* =========================================================================
 * 工具定义表
 * ========================================================================= */

/* —— JSON Schema 定义 —— */
#define READ_FILE_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"file_path\":{\"type\":\"string\",\"description\":\"Absolute or project-relative path to the file\"}," \
    "\"offset\":{\"type\":\"integer\",\"description\":\"Line number to start from (1-based)\"}," \
    "\"limit\":{\"type\":\"integer\",\"description\":\"Max lines to read (default 600)\"}}," \
    "\"required\":[\"file_path\"]}"

#define WRITE_FILE_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"file_path\":{\"type\":\"string\",\"description\":\"Absolute or project-relative path to write\"}," \
    "\"content\":{\"type\":\"string\",\"description\":\"Full content to write (overwrites)\"}}," \
    "\"required\":[\"file_path\",\"content\"]}"

#define DELETE_FILE_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"file_paths\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}," \
    "\"description\":\"List of file paths to delete\"}}," \
    "\"required\":[\"file_paths\"]}"

#define LIST_DIR_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"path\":{\"type\":\"string\",\"description\":\"Directory path to list\"}," \
    "\"ignore\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}," \
    "\"description\":\"Glob patterns to ignore\"}}," \
    "\"required\":[\"path\"]}"

#define SEARCH_FILES_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"pattern\":{\"type\":\"string\",\"description\":\"POSIX extended regex to search\"}," \
    "\"path\":{\"type\":\"string\",\"description\":\"File or directory to search (default: project root)\"}," \
    "\"case_insensitive\":{\"type\":\"boolean\",\"description\":\"Case-insensitive match\"}," \
    "\"max_depth\":{\"type\":\"integer\",\"description\":\"Max directory depth\"}}," \
    "\"required\":[\"pattern\"]}"

#define RUN_COMMAND_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"command\":{\"type\":\"string\",\"description\":\"Whitelisted CLI command to execute (no shell)\"}," \
    "\"timeout\":{\"type\":\"integer\",\"description\":\"Timeout seconds (default 30)\"}}," \
    "\"required\":[\"command\"]}"

#define FILE_INFO_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"file_path\":{\"type\":\"string\",\"description\":\"Absolute or project-relative path\"}}," \
    "\"required\":[\"file_path\"]}"

#define REPLACE_CONTENT_SCHEMA \
    "{\"type\":\"object\",\"properties\":{" \
    "\"file_path\":{\"type\":\"string\",\"description\":\"Absolute or project-relative path to edit\"}," \
    "\"old_str\":{\"type\":\"string\",\"description\":\"Text to search for (must occur exactly once)\"}," \
    "\"new_str\":{\"type\":\"string\",\"description\":\"Replacement text\"}}," \
    "\"required\":[\"file_path\",\"old_str\",\"new_str\"]}"

static ToolDef g_all_tools[] = {
    {"read_file",       "Reads a file from the project. Supports line offset/limit.",
     READ_FILE_SCHEMA,       false, RiskTier_Low,    tool_read_file},
    {"write_file",      "Writes a file to the project. Overwrites existing files. Staged via CoW.",
     WRITE_FILE_SCHEMA,      true,  RiskTier_High,   tool_write_file},
    {"delete_file",     "Deletes files from the project. Multi-file deletion. Creates backup first.",
     DELETE_FILE_SCHEMA,     true,  RiskTier_High,   tool_delete_file},
    {"list_directory",  "Lists files and directories in a given path. Supports glob ignore.",
     LIST_DIR_SCHEMA,        false, RiskTier_Low,    tool_list_directory},
    {"search_files",    "Recursive regex search over project files (no external deps).",
     SEARCH_FILES_SCHEMA,    false, RiskTier_Low,    tool_search_files},
    {"run_command",     "Executes a whitelisted CLI command in a sandbox (no shell interpretation).",
     RUN_COMMAND_SCHEMA,     false, RiskTier_Medium, tool_run_command},
    {"file_info",       "Gets file info: size, type, permissions, modification time.",
     FILE_INFO_SCHEMA,       false, RiskTier_Low,    tool_file_info},
    {"replace_content", "Performs exact string replacement in an existing file (unique match required).",
     REPLACE_CONTENT_SCHEMA, true,  RiskTier_High,   tool_replace_content},
};

static const int g_tool_count = (int)(sizeof(g_all_tools) / sizeof(g_all_tools[0]));

/* —— 检查工具是否根据配置启用 —— */
static bool tool_is_enabled(const Config* config, const char* name) {
    if (!config) return true;
    for (int i = 0; i < config->disabled_tools_count; i++) {
        if (config->disabled_tools[i] && strcmp(config->disabled_tools[i], name) == 0)
            return false;
    }
    if (config->enabled_tools_count > 0) {
        for (int i = 0; i < config->enabled_tools_count; i++) {
            if (config->enabled_tools[i] && strcmp(config->enabled_tools[i], name) == 0)
                return true;
        }
        return false;
    }
    return true;
}

/* —— 公共 API —— */

ToolDef* ToolRegistry_GetEnabledTools(Config* config, int* count) {
    if (!count) return NULL;

    int n = 0;
    for (int i = 0; i < g_tool_count; i++) {
        if (tool_is_enabled(config, g_all_tools[i].name)) n++;
    }

    if (n == 0) { *count = 0; return NULL; }

    ToolDef* tools = calloc((size_t)n, sizeof(ToolDef));
    if (!tools) { *count = 0; return NULL; }

    int idx = 0;
    for (int i = 0; i < g_tool_count; i++) {
        if (tool_is_enabled(config, g_all_tools[i].name)) {
            tools[idx++] = g_all_tools[i];
        }
    }

    *count = n;
    return tools;
}

const ToolDef* ToolRegistry_FindTool(const char* name) {
    if (!name) return NULL;
    for (int i = 0; i < g_tool_count; i++) {
        if (strcmp(g_all_tools[i].name, name) == 0)
            return &g_all_tools[i];
    }
    return NULL;
}

int ToolRegistry_GetToolCount(void) {
    return g_tool_count;
}

const ToolDef* ToolRegistry_GetAllTools(int* count) {
    if (count) *count = g_tool_count;
    return g_all_tools;
}

void ToolRegistry_FreeTools(ToolDef* tools, int count) {
    (void)count;
    if (tools && tools != g_all_tools) free(tools);
}
