/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 原子提交/备份/崩溃恢复模块
 * 实现文件修改的原子提交机制：先创建备份（硬链接），再通过 rename
 * 原子地将 staging 文件替换到目标位置。支持崩溃恢复（扫描备份目录
 * 并恢复未提交的备份）和回滚操作（从备份恢复文件）。
 */

#include "FS/AtomicApply.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <limits.h>

/*
 * AtomicApply_Commit: 原子地将 staging 文件提交到目标路径
 *
 * 参数: staging_path - staging 文件路径
 *       target_path - 目标文件路径
 *       backup_dir - 备份目录路径
 *       out_record - 输出参数，记录备份信息
 * 返回值: RTF_OK 表示成功，RTF_ERR_IO 表示I/O错误，RTF_ERR_GENERIC 表示参数错误
 *
 * 提交流程:
 *   1. 确保备份目录存在
 *   2. 生成带时间戳的备份文件名
 *   3. 如果目标文件存在，创建硬链接备份
 *   4. fsync 备份目录
 *   5. 确保目标目录存在
 *   6. 原子 rename staging -> target
 *   7. fsync 目标目录
 *   8. 填充备份记录
 */
int AtomicApply_Commit(const char* staging_path, const char* target_path,
                        const char* backup_dir, BackupRecord* out_record) {
    if (!staging_path || !target_path || !backup_dir) return RTF_ERR_GENERIC;

    /* 确保备份目录存在（如果不存在则创建） */
    if (mkdir(backup_dir, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "AtomicApply_Commit: cannot create backup dir %s: %s\n",
                backup_dir, strerror(errno));
        return RTF_ERR_IO;
    }

    /* 生成带时间戳的备份文件名 */
    char backup_path[PATH_MAX];
    time_t now = time(NULL);

    /* 提取目标文件的基本名称 */
    const char* target_basename = strrchr(target_path, '/');
    if (target_basename) {
        target_basename++; /* 跳过 '/' */
    } else {
        target_basename = target_path;
    }

    snprintf(backup_path, sizeof(backup_path), "%s/%s.bak.%lld",
             backup_dir, target_basename, (long long)now);

    /* 检查目标文件是否存在 */
    struct stat st;
    bool target_exists = (stat(target_path, &st) == 0 && S_ISREG(st.st_mode));

    if (target_exists) {
        /* 创建当前目标文件的硬链接备份（零拷贝） */
        if (link(target_path, backup_path) != 0) {
            fprintf(stderr, "AtomicApply_Commit: cannot link %s to %s: %s\n",
                    target_path, backup_path, strerror(errno));
            return RTF_ERR_IO;
        }
    }

    /* fsync 备份目录，确保元数据持久化到磁盘 */
    int backup_dir_fd = open(backup_dir, O_RDONLY | O_DIRECTORY);
    if (backup_dir_fd >= 0) {
        fsync(backup_dir_fd);
        close(backup_dir_fd);
    }

    /* 确保目标文件的父目录存在 */
    char target_dir[PATH_MAX];
    strncpy(target_dir, target_path, sizeof(target_dir) - 1);
    target_dir[sizeof(target_dir) - 1] = '\0';
    char* last_slash = strrchr(target_dir, '/');
    if (last_slash && last_slash != target_dir) {
        *last_slash = '\0';           /* 截断到父目录 */
        mkdir(target_dir, 0755);      /* 创建父目录（如果不存在） */
    }

    /* 原子 rename：将 staging 文件移动到目标位置
     * rename 在同一文件系统上是原子操作 */
    if (rename(staging_path, target_path) != 0) {
        fprintf(stderr, "AtomicApply_Commit: rename %s -> %s failed: %s\n",
                staging_path, target_path, strerror(errno));
        return RTF_ERR_IO;
    }

    /* fsync 目标目录，确保 rename 操作持久化 */
    int target_dir_fd = open(target_dir, O_RDONLY | O_DIRECTORY);
    if (target_dir_fd >= 0) {
        fsync(target_dir_fd);
        close(target_dir_fd);
    }

    /* 填充备份记录，供后续回滚和恢复使用 */
    if (out_record) {
        out_record->backup_path = strdup(backup_path);
        out_record->original_path = strdup(target_path);
        out_record->timestamp = now;
    }

    return RTF_OK;
}

/*
 * AtomicApply_Recover: 扫描备份目录并恢复未提交的备份
 *
 * 参数: backup_dir - 备份目录路径
 *       staging_root - staging 根目录（预留参数）
 *       store - 状态存储对象，用于查询备份记录
 * 返回值: RTF_OK 表示成功（可能没有需要恢复的备份）
 *
 * 恢复流程:
 *   1. 打开备份目录
 *   2. 从数据库获取所有备份记录
 *   3. 遍历备份目录中的文件
 *   4. 匹配备份记录，将备份文件 rename 回原始位置
 *   5. 释放资源
 */
int AtomicApply_Recover(const char* backup_dir, const char* staging_root,
                         StateStore* store) {
    if (!backup_dir || !staging_root || !store) return RTF_ERR_GENERIC;

    DIR* dir = opendir(backup_dir);
    if (!dir) {
        /* 备份目录不存在 —— 没有需要恢复的内容 */
        return RTF_OK;
    }

    /* 从数据库获取所有备份记录 */
    BackupRecord* records = NULL;
    int record_count = 0;
    StateStore_GetBackups(store, &records, &record_count);

    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        /* 跳过 . 和 .. 目录 */
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        /* 检查文件名是否包含 .bak. 后缀 */
        const char* ext = strstr(entry->d_name, ".bak.");
        if (!ext) continue;

        char backup_path[PATH_MAX];
        snprintf(backup_path, sizeof(backup_path), "%s/%s", backup_dir, entry->d_name);

        /* 检查该备份是否有对应的数据库记录 */
        for (int i = 0; i < record_count; i++) {
            if (records[i].backup_path &&
                strcmp(records[i].backup_path, backup_path) == 0) {
                /* 恢复：将备份文件 rename 回原始位置 */
                if (rename(backup_path, records[i].original_path) == 0) {
                    printf("Recovered: %s -> %s\n",
                           backup_path, records[i].original_path);
                }
                break;
            }
        }
    }

    closedir(dir);

    if (records) StateStore_FreeBackups(records, record_count);

    return RTF_OK;
}

/*
 * AtomicApply_Rollback: 从备份恢复文件
 *
 * 参数: backup_path - 备份文件路径
 *       target_path - 目标文件路径（恢复到的位置）
 * 返回值: RTF_OK 表示成功，RTF_ERR_NOT_FOUND 表示备份不存在
 *
 * 回滚流程:
 *   1. 验证备份文件存在且为普通文件
 *   2. 原子 rename 备份文件到目标位置
 *   3. fsync 目标目录确保持久化
 */
int AtomicApply_Rollback(const char* backup_path, const char* target_path) {
    if (!backup_path || !target_path) return RTF_ERR_GENERIC;

    /* 验证备份文件存在 */
    struct stat st;
    if (stat(backup_path, &st) != 0) {
        fprintf(stderr, "AtomicApply_Rollback: backup not found: %s\n", backup_path);
        return RTF_ERR_NOT_FOUND;
    }

    /* 确保备份是普通文件 */
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "AtomicApply_Rollback: backup is not a regular file: %s\n", backup_path);
        return RTF_ERR_IO;
    }

    /* 原子 rename：将备份文件恢复到目标位置 */
    if (rename(backup_path, target_path) != 0) {
        fprintf(stderr, "AtomicApply_Rollback: rename %s -> %s failed: %s\n",
                backup_path, target_path, strerror(errno));
        return RTF_ERR_IO;
    }

    /* fsync 目标目录，确保回滚操作持久化 */
    char target_dir[PATH_MAX];
    strncpy(target_dir, target_path, sizeof(target_dir) - 1);
    target_dir[sizeof(target_dir) - 1] = '\0';
    char* last_slash = strrchr(target_dir, '/');
    if (last_slash && last_slash != target_dir) {
        *last_slash = '\0'; /* 截断到父目录 */
        int fd = open(target_dir, O_RDONLY | O_DIRECTORY);
        if (fd >= 0) {
            fsync(fd);
            close(fd);
        }
    }

    return RTF_OK;
}