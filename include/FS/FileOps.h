/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 安全文件操作接口
 */

#ifndef RTF_FILEOPS_H
#define RTF_FILEOPS_H
#include "Common.h"

/* 安全读取文件内容，返回malloc分配的字符串 */
char* FileOps_ReadFile(const char* path, size_t* out_len);
/* 安全写入文件内容 */
int FileOps_WriteFile(const char* path, const char* content, size_t len);
/* 检查路径是否为敏感路径（如.git目录、系统目录等） */
bool FileOps_IsSensitivePath(const char* path, const char* project_root);
/* 检查路径是否匹配拒绝模式 */
bool FileOps_CheckDenyPatterns(const char* path);
/* 加载项目中的拒绝模式列表 */
int FileOps_LoadDenyPatterns(const char* project_root, char*** out_patterns, int* out_count);
#endif