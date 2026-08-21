/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 会话管理接口
 */

#ifndef RTF_SESSION_H
#define RTF_SESSION_H

#include "Common.h"
#include "DB/StateStore.h"

/* 会话结构体：管理一次Agent交互会话 */
struct Session {
    char        session_id[37];  /* UUID格式的会话ID（36字符+终止符） */
    StateStore* store;           /* 状态持久化存储实例 */
};

/* 创建新会话，关联到指定项目根目录 */
Session* Session_New(const char* project_root);
/* 释放会话资源 */
void     Session_Free(Session* s);
/* 向会话中添加一条消息 */
int      Session_AddMessage(Session* s, const char* role, const char* content);
/* 添加一条 assistant 工具调用消息（content 为 tool_calls JSON 数组） */
int      Session_AddAssistantToolCalls(Session* s, const char* tool_calls_json);
/* 添加一条 tool 结果消息（关联指定的 tool_call_id） */
int      Session_AddToolResult(Session* s, const char* tool_call_id, const char* content);
/* 获取会话中所有消息 */
int      Session_GetMessages(Session* s, Message** out_msgs, int* out_count);
/* 释放消息列表内存 */
void     Session_FreeMessages(Session* s, Message* msgs, int count);

#endif /* RTF_SESSION_H */