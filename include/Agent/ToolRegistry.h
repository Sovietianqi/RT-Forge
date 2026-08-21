/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 工具注册表接口（Agent子目录）
 */

#ifndef RTF_TOOLREGISTRY_H
#define RTF_TOOLREGISTRY_H

#include "Common.h"

/**
 * ToolDef 描述了一个可供AI代理使用的工具。
 */
struct ToolDef {
    char* name;             /* 工具唯一标识符 */
    char* description;      /* 人类可读的工具描述 */
    char* parameters_json;  /* 参数的JSON Schema字符串 */
    bool  is_read_only;     /* 若为true则该工具不会修改文件系统 */
};

/**
 * 获取当前项目启用的工具列表。
 *
 * 结果会根据项目配置中的 enabled_tools 和 disabled_tools 列表进行过滤。
 * 调用者必须使用 ToolRegistry_FreeTools 释放返回的数组。
 *
 * @param out_tools   输出ToolDef结构体数组。
 * @param out_count   返回的工具数量。
 * @return            RTF_OK 表示成功，否则返回错误码。
 */
int ToolRegistry_GetEnabled(ToolDef** out_tools, int* out_count);

/**
 * 释放由 ToolRegistry_GetEnabled 返回的工具数组。
 *
 * @param tools  ToolDef数组。
 * @param count  数组条目数。
 */
void ToolRegistry_FreeTools(ToolDef* tools, int count);

#endif /* RTF_TOOLREGISTRY_H */