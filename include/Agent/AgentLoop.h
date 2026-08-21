/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * Agent主循环接口
 */

#ifndef RTF_AGENTLOOP_H
#define RTF_AGENTLOOP_H

#include "Common.h"
#include "Config/Config.h"
#include "Agent/ApiClient.h"
#include "Agent/Session.h"
#include "Agent/PromptBuilder.h"
#include "Executor/Subprocess.h"
#include "FS/Cow.h"

/* 最大输出字节数 */
#define MAX_OUTPUT_BYTES 65536

/* Agent主循环结构体：协调AI交互、工具执行和用户审查的完整流程 */
struct AgentLoop {
    char*          project_root;        /* 项目根目录 */
    Config*        config;              /* 项目配置 */
    AgentState     state;               /* 当前运行状态 */
    ApiClient*     api_client;          /* API客户端 */
    Session*       session;             /* 会话管理 */
    PromptBuilder* prompt_builder;      /* 提示构建器 */
    Subprocess*    active_process;      /* 当前活跃的子进程 */
    char*          pending_tool_name;   /* 待审查的工具名称 */
    char*          pending_tool_args;   /* 待审查的工具参数（原始 JSON） */
    char*          pending_tool_call_id;/* 当前工具调用的 ID（OpenAI tool_call id） */
    RiskTier       pending_risk;        /* 待审查操作的风险等级 */
    bool           interrupted;         /* 是否被中断 */
    int            epoll_fd;            /* epoll文件描述符，用于事件循环 */

    /* —— 工具执行状态 —— */
    CowEntry*      pending_cow;         /* 写操作的 CoW 暂存条目（提交后置空） */
    char*          tool_result;         /* 工具同步执行的结果文本（回传给 AI） */
    char*          pending_diff;        /* 写操作生成的 diff 文本（审查时展示） */
    bool           is_write_tool;       /* 当前待提交的写工具是否已产生暂存内容 */

    /* —— 延迟发送队列 ——
     * 工具结果请求不能在 libcurl 回调栈内直接发出（curl_multi_add_handle
     * 禁止在传输回调中调用）。由事件回调构建并缓存，主循环空闲时统一发送。 */
    char*          pending_send_json;   /* 待发送的请求 JSON */
};

/* 创建Agent主循环 */
AgentLoop* AgentLoop_New(const char* project_root, const char* model);
/* 释放Agent主循环资源 */
void       AgentLoop_Free(AgentLoop* loop);
/* 运行主循环，处理用户输入并返回结果 */
int        AgentLoop_Run(AgentLoop* loop, const char* user_input);
/* API事件回调处理函数 */
void       AgentLoop_OnApiEvent(const ApiEvent* event, void* user_data);
/* 执行工具调用 */
void       ExecuteTool(AgentLoop* loop, const char* tool_name, const char* args_json);
/* 提交挂起的写操作（CoW staging → 原子替换目标文件） */
int        AgentLoop_CommitPendingWrite(AgentLoop* loop);
/* 沙箱路径解析：校验 + 拼接为项目内绝对路径（供工具/提交阶段使用） */
int        resolve_sandbox_path(AgentLoop* loop, const char* path, char out[PATH_MAX]);
/* 处理用户的审查输入 */
void       HandleReviewInput(AgentLoop* loop, const char* input);
/* 处理工具执行完成后的逻辑 */
void       HandleToolCompletion(AgentLoop* loop);
/* 缓存待发送的请求（在事件回调栈内调用，安全） */
int        AgentLoop_ScheduleSend(AgentLoop* loop);
/* 主循环空闲时刷新待发送请求 */
int        AgentLoop_FlushSend(AgentLoop* loop);

#endif /* RTF_AGENTLOOP_H */
