/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 安全沙箱接口
 */

#ifndef RTF_SANDBOX_H
#define RTF_SANDBOX_H
#include "Common.h"
#include <stdbool.h>

/* 命令规则结构体：定义某个命令的安全约束 */
typedef struct {
    const char* name;                /* 命令名称 */
    bool is_read_only;               /* 是否为只读命令 */
    bool requires_build_enable;      /* 是否需要启用构建功能 */
    const char** allowed_flags;      /* 允许使用的命令行标志 */
    const char** blocked_flags;      /* 禁止使用的命令行标志 */
    bool allows_file_args;           /* 是否允许文件路径参数 */
    RiskTier default_risk;           /* 默认风险等级 */
} CmdRule;

/* 命令检查结果结构体 */
typedef struct {
    bool allowed;              /* 是否允许执行 */
    const char* reason;        /* 拒绝原因（若不允许） */
    char** sanitized_args;     /* 净化后的参数列表 */
    RiskTier risk;             /* 风险等级 */
} CmdCheckResult;

/* 路径检查结果结构体 */
typedef struct {
    bool allowed;              /* 是否允许访问 */
    const char* reason;        /* 拒绝原因 */
} PathCheckResult;

/* 检查命令是否允许在沙箱中执行 */
CmdCheckResult Sandbox_CheckCommand(const char* cmd, char* const argv[], const char* project_root, bool build_enabled);
/* 获取工具操作的风险等级 */
RiskTier Sandbox_GetToolRisk(const char* tool_name, const char* args_json, const char* project_root);
/* 检查路径是否允许访问 */
PathCheckResult Sandbox_CheckPath(const char* path, const char* project_root);
/* 释放命令检查结果中的动态分配内存 */
void Sandbox_FreeCheckResult(CmdCheckResult* res);
#endif