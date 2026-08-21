/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 写时复制/staging目录/硬链接模块
 * 实现文件修改的写时复制（Copy-on-Write）机制：在 staging 目录中创建
 * 硬链接副本，修改操作只影响 staging 副本，原始文件保持不变。
 * 支持零拷贝基础（硬链接）和回退到普通文件复制。
 */

#include "FS/Cow.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>

/* =========================================================================
 * Cow_Prepare: 为写时复制创建 staging 副本
 *
 * 算法流程（来自白皮书）:
 *   1. 生成 staging 路径: .rt-forge/staging/staging_<pid>_<timestamp>
 *   2. 如果 staging 目录不存在，创建它
 *   3. 如果原始文件存在，通过硬链接建立零拷贝基础
 *   4. 返回 CowEntry 结构体，包含 staging 路径和原始路径
 *
 * 参数: project_root - 项目根目录路径
 *       file_path - 要修改的文件相对路径
 * 返回值: CowEntry 结构体指针，失败返回NULL
 *
 * 说明: 硬链接使得 staging 和原始文件共享同一 inode，
 * 后续写入 staging 时文件系统会自动触发写时复制。
 * 如果硬链接失败（例如跨文件系统），回退到普通文件复制。
 * ========================================================================= */
CowEntry* Cow_Prepare(const char* project_root, const char* file_path) {
    if (!project_root || !file_path) return NULL;

    CowEntry* entry = calloc(1, sizeof(CowEntry));
    if (!entry) return NULL;

    /* 构建 staging 目录路径: .rt-forge/staging/ */
    char staging_dir[PATH_MAX];
    int n = snprintf(staging_dir, sizeof(staging_dir), "%s/.rt-forge/staging", project_root);
    if (n < 0 || (size_t)n >= sizeof(staging_dir)) {
        free(entry);
        return NULL;
    }

    /* 如果 staging 目录不存在，创建它（含父目录） */
    char tmp_dir[PATH_MAX];
    snprintf(tmp_dir, sizeof(tmp_dir), "%s/.rt-forge", project_root);
    mkdir(tmp_dir, 0755);        /* 创建 .rt-forge 目录 */
    mkdir(staging_dir, 0755);    /* 创建 staging 子目录 */

    /* 解析原始文件的绝对路径 */
    char original_path[PATH_MAX];
    if (file_path[0] == '/') {
        /* 已经是绝对路径 */
        strncpy(original_path, file_path, sizeof(original_path) - 1);
        original_path[sizeof(original_path) - 1] = '\0';
    } else {
        /* 相对路径，拼接到项目根目录 */
        snprintf(original_path, sizeof(original_path), "%s/%s", project_root, file_path);
    }

    /* 使用进程ID和时间戳生成唯一的 staging 文件名 */
    char staging_name[256];
    snprintf(staging_name, sizeof(staging_name), "staging_%d_%ld",
             (int)getpid(), (long)time(NULL));

    char staging_path[PATH_MAX];
    snprintf(staging_path, sizeof(staging_path), "%s/%s", staging_dir, staging_name);

    /* 检查原始文件是否存在 */
    struct stat st;
    bool file_exists = (stat(original_path, &st) == 0 && S_ISREG(st.st_mode));

    entry->staging_path = strdup(staging_path);
    entry->original_path = strdup(original_path);
    entry->is_new_file = !file_exists;

    if (!entry->staging_path || !entry->original_path) {
        Cow_Free(entry);
        return NULL;
    }

    /* 如果原始文件存在，创建硬链接到 staging 路径
     * 硬链接使得 staging 和原始文件共享 inode，实现零拷贝基础。
     * 后续写入 staging 时，文件系统自动触发写时复制。 */
    if (file_exists) {
        if (link(original_path, staging_path) != 0) {
            /* 硬链接失败（例如跨文件系统）—— 回退到普通文件复制 */
            FILE* src = fopen(original_path, "rb");
            if (src) {
                FILE* dst = fopen(staging_path, "wb");
                if (dst) {
                    char buf[8192];
                    size_t nread;
                    while ((nread = fread(buf, 1, sizeof(buf), src)) > 0) {
                        if (fwrite(buf, 1, nread, dst) != nread) {
                            break; /* 写入失败，停止复制 */
                        }
                    }
                    fclose(dst);
                }
                fclose(src);
            }
        }
    }

    return entry;
}

/* =========================================================================
 * Cow_StageContent: 将内容写入 staging 路径
 *
 * 参数: entry - CowEntry 结构体指针
 *       content - 要写入的内容缓冲区
 *       len - 内容长度（字节）
 * 返回值: 0表示成功，-1表示失败
 *
 * 说明: 此操作覆盖 staging 文件的内容。原始文件不会被修改，
 * 所有更改都暂存在写时复制位置。写入完成后执行 fflush 和 fsync
 * 以确保数据持久化到磁盘。
 * ========================================================================= */
int Cow_StageContent(CowEntry* entry, const char* content, size_t len) {
    if (!entry || !entry->staging_path) return -1;

    /* 关键：解除硬链接共享。
     * Cow_Prepare 通过 link() 让 staging 与原文件共享同一 inode。
     * 若直接 fopen(staging, "wb")，截断写入会同时修改原文件，
     * 破坏 CoW 隔离语义。必须先 unlink staging，让 fopen 创建全新 inode。 */
    unlink(entry->staging_path);

    /* 以二进制写入模式打开 staging 文件（创建新 inode） */
    FILE* fp = fopen(entry->staging_path, "wb");
    if (!fp) {
        fprintf(stderr, "Cow_StageContent: cannot open %s: %s\n",
                entry->staging_path, strerror(errno));
        return -1;
    }

    /* 分块写入内容，避免一次性大块写入失败 */
    size_t written = 0;
    while (written < len) {
        size_t chunk = len - written;
        if (chunk > 8192) chunk = 8192; /* 每次最多写入8KB */
        size_t n = fwrite(content + written, 1, chunk, fp);
        if (n == 0) {
            fclose(fp);
            return -1;
        }
        written += n;
    }

    /* 刷新并同步到磁盘，确保数据持久化 */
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
 * Cow_Free: 释放 CowEntry 相关的所有资源
 *
 * 参数: entry - CowEntry 结构体指针
 * 说明: 释放 staging_path 和 original_path 字符串以及结构体本身。
 * 注意：不会删除 staging 文件，仅释放内存。
 * ========================================================================= */
void Cow_Free(CowEntry* entry) {
    if (!entry) return;
    free(entry->staging_path);
    free(entry->original_path);
    free(entry);
}