/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 工具注册表接口（顶层）
 */

#ifndef RTF_TOOLREGISTRY_H
#define RTF_TOOLREGISTRY_H
#include "Common.h"
#include "Config/Config.h"

/* 工具定义结构体：描述一个工具及其执行入口 */
struct ToolDef {
    const char* name;               /* 工具名称 */
    const char* description;        /* 工具描述 */
    const char* parameters_json;    /* 参数的JSON Schema字符串 */
    bool is_write;                  /* 是否为写操作工具 */
    RiskTier risk_if_write;         /* 若为写操作，对应的风险等级 */
    int (*execute)(AgentLoop* loop, const char* args_json); /* 工具执行函数指针 */
};

/* 获取根据配置过滤后的启用工具列表 */
ToolDef* ToolRegistry_GetEnabledTools(Config* config, int* count);
/* 根据名称查找工具定义 */
const ToolDef* ToolRegistry_FindTool(const char* name);
/* 获取注册的工具总数 */
int ToolRegistry_GetToolCount(void);
/* 获取所有已注册的工具列表 */
const ToolDef* ToolRegistry_GetAllTools(int* count);
/* 释放工具列表内存 */
void ToolRegistry_FreeTools(ToolDef* tools, int count);
#endif