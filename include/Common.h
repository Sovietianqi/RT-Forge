/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 全局类型定义、错误码、状态枚举、前向声明
 */

#ifndef RTF_COMMON_H
#define RTF_COMMON_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

/* 版本号宏定义 */
#define RTF_VERSION_MAJOR 3       /* 主版本号 */
#define RTF_VERSION_MINOR 1       /* 次版本号 */
#define RTF_VERSION_PATCH 0       /* 补丁版本号 */

/* 项目元数据目录名 */
#define RTF_PROJECT_META_DIR ".rt-forge"
/* 配置文件名 */
#define RTF_CONFIG_FILE     "config.json"
/* 拒绝模式文件名 */
#define RTF_DENY_PATTERNS_FILE "deny_patterns"
/* 暂存目录名 */
#define RTF_STAGING_DIR_NAME "staging"
/* 备份目录名 */
#define RTF_BACKUP_DIR_NAME  "backups"
/* 数据库文件名 */
#define RTF_DB_FILE          "state.db"
/* 最大命令行参数个数 */
#define RTF_MAX_CMD_ARGS     64
/* 最大路径长度 */
#define RTF_MAX_PATH_LEN      4096
/* 输出截断标记格式字符串 */
#define RTF_OUTPUT_TRUNCATED_MARKER "[TRUNCATED: %zu bytes omitted]"

/* 错误码枚举 */
typedef enum {
    RTF_OK = 0,                /* 成功 */
    RTF_ERR_GENERIC = 1,       /* 通用错误 */
    RTF_ERR_CONFIG = 2,        /* 配置错误 */
    RTF_ERR_NETWORK = 3,       /* 网络错误 */
    RTF_ERR_USER_REJECT = 4,   /* 用户拒绝 */
    RTF_ERR_SECURITY = 5,      /* 安全违规 */
    RTF_ERR_TIMEOUT = 6,       /* 超时 */
    RTF_ERR_MEMORY = 7,        /* 内存不足 */
    RTF_ERR_IO = 8,            /* I/O错误 */
    RTF_ERR_SANDBOX = 9,       /* 沙箱违规 */
    RTF_ERR_NOT_FOUND = 10     /* 未找到 */
} RtfErrorCode;

/* 风险等级枚举 */
typedef enum {
    RiskTier_Low = 0,          /* 低风险 */
    RiskTier_Medium = 1,       /* 中风险 */
    RiskTier_High = 2          /* 高风险 */
} RiskTier;

/* Agent运行状态枚举 */
typedef enum {
    AgentState_Idle = 0,                    /* 空闲 */
    AgentState_WaitingForAi = 1,            /* 等待AI响应 */
    AgentState_WaitingForReview = 2,        /* 等待用户审查 */
    AgentState_WaitingForDoubleConfirm = 3, /* 等待二次确认 */
    AgentState_Executing = 4,               /* 正在执行 */
    AgentState_Error = 5                    /* 错误状态 */
} AgentState;

/* API事件类型枚举 */
typedef enum {
    ApiEvent_TextDelta = 0,       /* 文本增量事件 */
    ApiEvent_ToolCallRequest = 1, /* 工具调用请求事件 */
    ApiEvent_Done = 2,            /* 完成事件 */
    ApiEvent_Error = 3            /* 错误事件 */
} ApiEventType;

/* API事件结构体 */
typedef struct {
    ApiEventType type;          /* 事件类型 */
    char* text;                 /* 文本内容 */
    char* tool_name;            /* 工具名称 */
    char* tool_args;            /* 工具参数（JSON字符串） */
    char* tool_call_id;         /* 工具调用ID（OpenAI tool_call id） */
    char* error_message;        /* 错误消息 */
} ApiEvent;

/* API事件回调函数指针类型 */
typedef void (*ApiEventCallback)(const ApiEvent* event, void* user_data);

/* 前向声明 */
typedef struct AgentLoop      AgentLoop;      /* Agent主循环 */
typedef struct ApiClient      ApiClient;      /* API客户端 */
typedef struct Session        Session;        /* 会话管理 */
typedef struct PromptBuilder  PromptBuilder;  /* 提示构建器 */
typedef struct Config         Config;         /* 配置管理 */
typedef struct StateStore     StateStore;     /* 状态持久化存储 */
typedef struct Subprocess     Subprocess;     /* 子进程管理 */
typedef struct CowEntry       CowEntry;       /* 写时复制条目 */
typedef struct ToolDef        ToolDef;        /* 工具定义 */
typedef struct BackupRecord   BackupRecord;   /* 备份记录 */

#endif /* RTF_COMMON_H */