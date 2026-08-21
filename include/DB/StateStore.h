/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * SQLite状态持久化接口
 */

#ifndef RTF_STATESTORE_H
#define RTF_STATESTORE_H

#include "Common.h"
#include <sqlite3.h>

/* 状态存储结构体：封装SQLite数据库连接 */
struct StateStore {
    sqlite3* db;        /* SQLite数据库句柄 */
    char*    db_path;   /* 数据库文件路径 */
};

/* 消息结构体：表示会话中的一条消息 */
typedef struct {
    int     id;             /* 消息ID */
    char*   session_id;     /* 所属会话ID */
    char*   role;           /* 角色（user/assistant/system/tool） */
    char*   content;        /* 消息内容 */
    int     token_est;      /* 估计token数 */
    time_t  created_at;     /* 创建时间戳 */
    char*   tool_call_id;   /* tool 结果消息关联的 tool_call id（普通消息为 NULL） */
    bool    is_tool_call;   /* assistant 消息携带 tool_calls 数组时置 true */
} Message;

/* 备份记录结构体：记录一次文件备份的信息 */
struct BackupRecord {
    char*   backup_path;    /* 备份文件路径 */
    char*   original_path;  /* 原始文件路径 */
    time_t  timestamp;      /* 备份时间戳 */
};

/* 待审查操作结构体：等待用户批准/拒绝的持久化工具调用 */
typedef struct {
    int      id;             /* 操作ID */
    char*    session_id;     /* 所属会话ID（可为NULL） */
    char*    tool_name;      /* 工具名称 */
    char*    args_json;      /* 工具参数 JSON */
    char*    staging_path;   /* CoW 暂存文件路径（可为NULL） */
    char*    target_path;    /* 目标文件路径（可为NULL） */
    int      risk;           /* 风险等级（RiskTier） */
    char*    status;         /* pending/approved/rejected/committed */
    time_t   created_at;     /* 创建时间戳 */
} PendingOperation;

/* 打开或创建数据库连接 */
StateStore* StateStore_Open(const char* db_path);
/* 关闭数据库连接并释放资源 */
void        StateStore_Close(StateStore* store);
/* 插入一条会话记录 */
int         StateStore_InsertSession(StateStore* store, const char* session_id, time_t created_at);

/* 保存一条普通消息（无 tool_call_id） */
int         StateStore_SaveMessage(StateStore* store, const char* session_id, const char* role, const char* content, int token_est);
/* 保存一条带协议信息的消息（tool 结果 / assistant tool_calls） */
int         StateStore_SaveMessageEx(StateStore* store, const char* session_id, const char* role,
                                     const char* content, int token_est,
                                     const char* tool_call_id, bool is_tool_call);
/* 获取指定会话的所有消息 */
int         StateStore_GetMessages(StateStore* store, const char* session_id, Message** out_msgs, int* out_count);
/* 释放消息列表内存 */
void        StateStore_FreeMessages(Message* msgs, int count);

/* 保存一条备份记录 */
int         StateStore_SaveBackup(StateStore* store, const char* original_path, const char* backup_path, time_t timestamp);
/* 获取所有备份记录 */
int         StateStore_GetBackups(StateStore* store, BackupRecord** out_records, int* out_count);
/* 删除指定备份记录（回滚后清理） */
int         StateStore_DeleteBackup(StateStore* store, const char* backup_path);
/* 释放备份记录列表内存 */
void        StateStore_FreeBackups(BackupRecord* records, int count);

/* 插入一条待审查操作 */
int         StateStore_InsertPendingOp(StateStore* store, const char* session_id, const char* tool_name,
                                       const char* args_json, const char* staging_path,
                                       const char* target_path, int risk);
/* 获取待审查操作 */
int         StateStore_GetPendingOps(StateStore* store, PendingOperation** out_ops, int* out_count);
/* 更新待审查操作状态 */
int         StateStore_UpdatePendingStatus(StateStore* store, int id, const char* status);
/* 删除待审查操作 */
int         StateStore_DeletePendingOp(StateStore* store, int id);
/* 释放待审查操作列表内存 */
void        StateStore_FreePendingOps(PendingOperation* ops, int count);

#endif /* RTF_STATESTORE_H */
