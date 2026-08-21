/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 原子提交/回滚接口
 */

#ifndef RTF_ATOMICAPPLY_H
#define RTF_ATOMICAPPLY_H
#include "Common.h"
#include "DB/StateStore.h"

/* 原子提交：将暂存文件安全地移动到目标路径，同时创建备份 */
int AtomicApply_Commit(const char* staging_path, const char* target_path, const char* backup_dir, BackupRecord* out_record);
/* 恢复：从备份目录恢复到暂存区 */
int AtomicApply_Recover(const char* backup_dir, const char* staging_root, StateStore* store);
/* 回滚：将备份文件恢复到目标路径 */
int AtomicApply_Rollback(const char* backup_path, const char* target_path);
#endif