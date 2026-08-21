/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 配置结构体与API
 */

#ifndef RTF_CONFIG_H
#define RTF_CONFIG_H

#include "Common.h"

/* 配置结构体：保存项目运行时所需的全部配置项 */
struct Config {
    char* api_key;                  /* API密钥 */
    char* endpoint;                 /* API端点地址 */
    char* model;                    /* 使用的模型名称 */
    int   timeout_sec;              /* 请求超时时间（秒） */
    int   max_output_bytes;         /* 最大输出字节数 */
    int   trust_level;              /* 信任级别 */
    bool  no_stream;                /* 是否禁用流式输出 */
    bool  build_enabled;            /* 是否启用构建功能 */
    char** enabled_tools;           /* 启用的工具列表 */
    int    enabled_tools_count;     /* 启用工具数量 */
    char** disabled_tools;          /* 禁用的工具列表 */
    int    disabled_tools_count;    /* 禁用工具数量 */
};

/* 从项目根目录加载配置 */
Config* Config_Load(const char* project_root);
/* 创建新的默认配置 */
Config* Config_New(void);
/* 释放配置资源 */
void    Config_Free(Config* config);
/* 保存配置到项目根目录 */
int     Config_Save(const Config* config, const char* project_root);
/* 获取字符串类型配置项 */
const char* Config_GetString(const Config* config, const char* key, const char* default_val);
/* 获取整数类型配置项 */
int     Config_GetInt(const Config* config, const char* key, int default_val);
/* 获取布尔类型配置项 */
bool    Config_GetBool(const Config* config, const char* key, bool default_val);

#endif /* RTF_CONFIG_H */