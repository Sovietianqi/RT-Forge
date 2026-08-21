/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 提示构建器接口
 */

#ifndef RTF_PROMPTBUILDER_H
#define RTF_PROMPTBUILDER_H

#include "Common.h"
#include "Config/Config.h"
#include "Agent/Session.h"

/* 提示构建器结构体：用于构建发送给AI模型的请求提示 */
struct PromptBuilder {
    char*    project_root;            /* 项目根目录路径 */
    Config*  config;                  /* 项目配置 */
    char*    system_prompt_template;  /* 系统提示模板 */
    ToolDef* tools;                   /* 可用工具列表 */
    int      tool_count;              /* 工具数量 */
};

/* 创建提示构建器 */
PromptBuilder* PromptBuilder_New(const char* project_root, Config* config);
/* 释放提示构建器资源 */
void           PromptBuilder_Free(PromptBuilder* pb);
/* 构建完整的请求提示字符串，包含系统提示、会话历史和工具定义 */
char*          PromptBuilder_BuildRequest(PromptBuilder* pb, Session* session);

#endif /* RTF_PROMPTBUILDER_H */