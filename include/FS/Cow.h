/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 写时复制接口
 */

#ifndef RTF_COW_H
#define RTF_COW_H
#include "Common.h"

/* 写时复制条目结构体：管理文件的暂存副本 */
struct CowEntry {
    char* staging_path;       /* 暂存文件路径 */
    char* original_path;      /* 原始文件路径 */
    bool is_new_file;         /* 是否为新文件（不存在原始文件） */
};

/* 为文件准备写时复制条目，在暂存目录创建副本 */
CowEntry* Cow_Prepare(const char* project_root, const char* file_path);
/* 将内容写入暂存文件 */
int Cow_StageContent(CowEntry* entry, const char* content, size_t len);
/* 释放写时复制条目资源 */
void Cow_Free(CowEntry* entry);
#endif