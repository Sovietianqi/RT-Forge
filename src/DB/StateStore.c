/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * SQLite完整封装，WAL模式，参数化查询
 * 提供会话和消息的持久化存储，支持备份记录管理。
 * 使用 WAL 模式提升并发性能，启用外键约束保证数据完整性。
 * 所有 SQL 查询均使用参数化绑定，防止 SQL 注入。
 */

#include "DB/StateStore.h"
#include "DB/Schema.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/**
 * StateStore_Open — 打开（或创建）SQLite 数据库并初始化表结构
 * @param db_path  数据库文件路径
 * @return  成功返回 StateStore* 指针，失败返回 NULL
 *
 * 以读写模式打开数据库，若文件不存在则自动创建。
 * 启用 WAL 日志模式和外键约束后，执行预定义的 DDL 建表语句。
 * 建表语句定义在 Schema.h 中，包括 schema_version、sessions、
 * messages、backups 及其索引。
 */
StateStore* StateStore_Open(const char* db_path) {
    StateStore* store = calloc(1, sizeof(StateStore));
    if (!store) return NULL;

    store->db_path = strdup(db_path);
    if (!store->db_path) { free(store); return NULL; }

    /* 打开数据库，READWRITE | CREATE 确保文件不存在时自动创建 */
    int rc = sqlite3_open_v2(db_path, &store->db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "StateStore: cannot open %s: %s\n", db_path, sqlite3_errmsg(store->db));
        free(store->db_path);
        free(store);
        return NULL;
    }

    /* 启用 WAL 模式提升并发读写性能，启用外键约束保证引用完整性 */
    sqlite3_exec(store->db, "PRAGMA journal_mode=WAL", NULL, NULL, NULL);
    sqlite3_exec(store->db, "PRAGMA foreign_keys=ON", NULL, NULL, NULL);
    sqlite3_exec(store->db, "PRAGMA busy_timeout=5000", NULL, NULL, NULL);

    /* 按顺序执行建表语句，单个建表失败不影响后续语句执行 */
    char* err = NULL;
    const char* schema_sql[] = {
        SQL_CREATE_SCHEMA_VERSION,
        SQL_CREATE_SESSIONS,
        SQL_CREATE_MESSAGES,
        SQL_CREATE_BACKUPS,
        SQL_CREATE_PENDING_OPS,
        SQL_CREATE_INDEXES,
        NULL
    };
    for (int i = 0; schema_sql[i]; i++) {
        rc = sqlite3_exec(store->db, schema_sql[i], NULL, NULL, &err);
        if (rc != SQLITE_OK) {
            fprintf(stderr, "StateStore schema error: %s\n", err);
            sqlite3_free(err);
        }
    }

    /* 迁移：v1 → v2（幂等）。若 messages 表缺少新列，则补充。
     * 通过查询 PRAGMA table_info 判断列是否存在，避免 ALTER 重复执行报错。 */
    sqlite3_stmt* col_stmt = NULL;
    int has_tool_call_id = 0, has_is_tool_call = 0;
    if (sqlite3_prepare_v2(store->db, "PRAGMA table_info(messages)", -1, &col_stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(col_stmt) == SQLITE_ROW) {
            const char* col_name = (const char*)sqlite3_column_text(col_stmt, 1);
            if (col_name && strcmp(col_name, "tool_call_id") == 0) has_tool_call_id = 1;
            if (col_name && strcmp(col_name, "is_tool_call") == 0) has_is_tool_call = 1;
        }
        sqlite3_finalize(col_stmt);
    }
    if (!has_tool_call_id) {
        sqlite3_exec(store->db, SQL_MIGRATE_MESSAGES_TOOL_CALL_ID, NULL, NULL, NULL);
    }
    if (!has_is_tool_call) {
        sqlite3_exec(store->db, SQL_MIGRATE_MESSAGES_IS_TOOL_CALL, NULL, NULL, NULL);
    }

    /* 记录当前 schema 版本 */
    sqlite3_stmt* ver_stmt = NULL;
    if (sqlite3_prepare_v2(store->db, "INSERT OR REPLACE INTO schema_version (version) VALUES (?)",
                           -1, &ver_stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(ver_stmt, 1, SCHEMA_VERSION);
        sqlite3_step(ver_stmt);
        sqlite3_finalize(ver_stmt);
    }

    return store;
}

/**
 * StateStore_Close — 关闭数据库连接并释放所有资源
 * @param store  StateStore 对象
 */
void StateStore_Close(StateStore* store) {
    if (!store) return;
    if (store->db) sqlite3_close(store->db);
    free(store->db_path);
    free(store);
}

/**
 * StateStore_InsertSession — 插入或替换会话记录
 * @param store      StateStore 对象
 * @param session_id 会话唯一标识符（UUID）
 * @param created_at 会话创建时间戳
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 *
 * 使用 INSERT OR REPLACE 语义，如果 session_id 已存在则更新记录。
 * 同时设置 created_at 和 updated_at 为传入的时间戳。
 */
int StateStore_InsertSession(StateStore* store, const char* session_id, time_t created_at) {
    const char* sql = "INSERT OR REPLACE INTO sessions (session_id, created_at, updated_at) VALUES (?, ?, ?)";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)created_at);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)created_at);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_SaveMessage — 保存一条聊天消息到数据库
 * @param store      StateStore 对象
 * @param session_id 所属会话 ID
 * @param role       消息角色（user / assistant / tool / system）
 * @param content    消息文本内容
 * @param token_est  估算的 token 数量
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 *
 * 插入消息的同时更新对应会话的 updated_at 时间戳。
 * 使用参数化查询防止 SQL 注入。
 */
int StateStore_SaveMessage(StateStore* store, const char* session_id, const char* role, const char* content, int token_est) {
    return StateStore_SaveMessageEx(store, session_id, role, content, token_est, NULL, false);
}

/**
 * StateStore_SaveMessageEx — 保存一条带协议信息的消息
 *
 * 在 StateStore_SaveMessage 基础上支持 tool_call_id 与 is_tool_call，
 * 用于持久化 OpenAI 工具调用协议所需的 assistant tool_calls 消息
 * 与 tool 结果消息。
 */
int StateStore_SaveMessageEx(StateStore* store, const char* session_id, const char* role,
                             const char* content, int token_est,
                             const char* tool_call_id, bool is_tool_call) {
    if (!store || !session_id || !role || !content) return RTF_ERR_GENERIC;

    const char* sql = "INSERT INTO messages (session_id, role, content, token_est, created_at, tool_call_id, is_tool_call) "
                      "VALUES (?, ?, ?, ?, ?, ?, ?)";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, role, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, content, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 4, token_est);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64)time(NULL));
    if (tool_call_id) {
        sqlite3_bind_text(stmt, 6, tool_call_id, -1, SQLITE_STATIC);
    } else {
        sqlite3_bind_null(stmt, 6);
    }
    sqlite3_bind_int(stmt, 7, is_tool_call ? 1 : 0);

    /* 同步更新会话的更新时间戳（参数化，避免拼接注入） */
    sqlite3_stmt* upd_stmt = NULL;
    if (sqlite3_prepare_v2(store->db, "UPDATE sessions SET updated_at = strftime('%s','now') WHERE session_id = ?",
                           -1, &upd_stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(upd_stmt, 1, session_id, -1, SQLITE_STATIC);
        sqlite3_step(upd_stmt);
        sqlite3_finalize(upd_stmt);
    }

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_GetMessages — 查询指定会话的所有消息
 * @param store      StateStore 对象
 * @param session_id 会话 ID
 * @param[out] out_msgs   输出消息数组指针（调用方负责通过 StateStore_FreeMessages 释放）
 * @param[out] out_count  输出消息数量
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 或 RTF_ERR_MEMORY 表示失败
 *
 * 按 id 升序返回所有消息，使用动态扩容策略（初始容量 16，翻倍增长）。
 * 每条消息的内容通过 strdup 独立分配，不会受数据库连接关闭影响。
 */
int StateStore_GetMessages(StateStore* store, const char* session_id, Message** out_msgs, int* out_count) {
    *out_msgs = NULL;
    *out_count = 0;

    const char* sql = "SELECT id, session_id, role, content, token_est, created_at, tool_call_id, is_tool_call "
                      "FROM messages WHERE session_id = ? ORDER BY id ASC";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);

    /* 动态数组：初始容量 0，首次分配 16 条，之后翻倍 */
    int cap = 0;
    int cnt = 0;
    Message* msgs = NULL;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (cnt >= cap) {
            cap = cap ? cap * 2 : 16;
            Message* tmp = realloc(msgs, (size_t)cap * sizeof(Message));
            if (!tmp) { free(msgs); sqlite3_finalize(stmt); return RTF_ERR_MEMORY; }
            msgs = tmp;
        }
        Message* m = &msgs[cnt];
        memset(m, 0, sizeof(Message));
        m->id         = sqlite3_column_int(stmt, 0);
        m->session_id = strdup((const char*)sqlite3_column_text(stmt, 1));
        m->role       = strdup((const char*)sqlite3_column_text(stmt, 2));
        m->content    = strdup((const char*)sqlite3_column_text(stmt, 3));
        m->token_est  = sqlite3_column_int(stmt, 4);
        m->created_at = (time_t)sqlite3_column_int64(stmt, 5);
        /* tool_call_id 列可能为 NULL（旧库迁移后的行） */
        const unsigned char* tcid = sqlite3_column_text(stmt, 6);
        m->tool_call_id = tcid ? strdup((const char*)tcid) : NULL;
        m->is_tool_call = (sqlite3_column_int(stmt, 7) != 0);
        cnt++;
    }
    sqlite3_finalize(stmt);

    *out_msgs = msgs;
    *out_count = cnt;
    return RTF_OK;
}

/**
 * StateStore_FreeMessages — 释放由 StateStore_GetMessages 返回的消息数组
 * @param msgs   消息数组
 * @param count  消息数量
 *
 * 依次释放每条消息中的 session_id、role、content 字符串，最后释放数组本身。
 */
void StateStore_FreeMessages(Message* msgs, int count) {
    for (int i = 0; i < count; i++) {
        free(msgs[i].session_id);
        free(msgs[i].role);
        free(msgs[i].content);
        free(msgs[i].tool_call_id);
    }
    free(msgs);
}

/**
 * StateStore_SaveBackup — 保存文件备份记录
 * @param store          StateStore 对象
 * @param original_path  原始文件路径
 * @param backup_path    备份文件路径
 * @param timestamp      备份时间戳
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 */
int StateStore_SaveBackup(StateStore* store, const char* original_path, const char* backup_path, time_t timestamp) {
    const char* sql = "INSERT INTO backups (original_path, backup_path, timestamp) VALUES (?, ?, ?)";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, original_path, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, backup_path, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)timestamp);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_GetBackups — 查询所有备份记录
 * @param store          StateStore 对象
 * @param[out] out_records  输出备份记录数组（调用方负责通过 StateStore_FreeBackups 释放）
 * @param[out] out_count    输出记录数量
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 或 RTF_ERR_MEMORY 表示失败
 *
 * 按 id 降序返回所有备份记录（最新的在前）。
 * 动态扩容策略与 StateStore_GetMessages 相同。
 */
int StateStore_GetBackups(StateStore* store, BackupRecord** out_records, int* out_count) {
    *out_records = NULL;
    *out_count = 0;

    const char* sql = "SELECT id, original_path, backup_path, timestamp FROM backups ORDER BY id DESC";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;

    /* 动态数组扩容 */
    int cap = 0;
    int cnt = 0;
    BackupRecord* recs = NULL;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (cnt >= cap) {
            cap = cap ? cap * 2 : 16;
            BackupRecord* tmp = realloc(recs, (size_t)cap * sizeof(BackupRecord));
            if (!tmp) { free(recs); sqlite3_finalize(stmt); return RTF_ERR_MEMORY; }
            recs = tmp;
        }
        recs[cnt].backup_path   = strdup((const char*)sqlite3_column_text(stmt, 2));
        recs[cnt].original_path = strdup((const char*)sqlite3_column_text(stmt, 1));
        recs[cnt].timestamp     = (time_t)sqlite3_column_int64(stmt, 3);
        cnt++;
    }
    sqlite3_finalize(stmt);

    *out_records = recs;
    *out_count = cnt;
    return RTF_OK;
}

/**
 * StateStore_FreeBackups — 释放由 StateStore_GetBackups 返回的备份记录数组
 * @param records  备份记录数组
 * @param count    记录数量
 */
void StateStore_FreeBackups(BackupRecord* records, int count) {
    for (int i = 0; i < count; i++) {
        free(records[i].backup_path);
        free(records[i].original_path);
    }
    free(records);
}

/**
 * StateStore_DeleteBackup — 删除指定备份记录（回滚完成后清理数据库条目）
 * @param store        StateStore 对象
 * @param backup_path  备份文件路径
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 */
int StateStore_DeleteBackup(StateStore* store, const char* backup_path) {
    if (!store || !backup_path) return RTF_ERR_GENERIC;
    const char* sql = "DELETE FROM backups WHERE backup_path = ?";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, backup_path, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/* =========================================================================
 * 待审查操作（pending_operations）
 * ========================================================================= */

/**
 * StateStore_InsertPendingOp — 插入一条待审查操作
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 */
int StateStore_InsertPendingOp(StateStore* store, const char* session_id, const char* tool_name,
                               const char* args_json, const char* staging_path,
                               const char* target_path, int risk) {
    if (!store || !tool_name || !args_json) return RTF_ERR_GENERIC;

    const char* sql = "INSERT INTO pending_operations (session_id, tool_name, args_json, staging_path, target_path, risk, status, created_at) "
                      "VALUES (?, ?, ?, ?, ?, ?, 'pending', ?)";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    if (session_id) sqlite3_bind_text(stmt, 1, session_id, -1, SQLITE_STATIC);
    else            sqlite3_bind_null(stmt, 1);
    sqlite3_bind_text(stmt, 2, tool_name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, args_json, -1, SQLITE_STATIC);
    if (staging_path) sqlite3_bind_text(stmt, 4, staging_path, -1, SQLITE_STATIC);
    else              sqlite3_bind_null(stmt, 4);
    if (target_path)  sqlite3_bind_text(stmt, 5, target_path, -1, SQLITE_STATIC);
    else              sqlite3_bind_null(stmt, 5);
    sqlite3_bind_int(stmt, 6, risk);
    sqlite3_bind_int64(stmt, 7, (sqlite3_int64)time(NULL));
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_GetPendingOps — 获取全部待审查操作（按 id 升序）
 */
int StateStore_GetPendingOps(StateStore* store, PendingOperation** out_ops, int* out_count) {
    *out_ops = NULL;
    *out_count = 0;
    if (!store) return RTF_ERR_GENERIC;

    const char* sql = "SELECT id, session_id, tool_name, args_json, staging_path, target_path, risk, status, created_at "
                      "FROM pending_operations ORDER BY id ASC";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;

    int cap = 0, cnt = 0;
    PendingOperation* ops = NULL;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (cnt >= cap) {
            cap = cap ? cap * 2 : 16;
            PendingOperation* tmp = realloc(ops, (size_t)cap * sizeof(PendingOperation));
            if (!tmp) { StateStore_FreePendingOps(ops, cnt); sqlite3_finalize(stmt); return RTF_ERR_MEMORY; }
            ops = tmp;
        }
        PendingOperation* op = &ops[cnt];
        memset(op, 0, sizeof(PendingOperation));
        op->id        = sqlite3_column_int(stmt, 0);
        /* 可空列需要空指针保护，避免 strdup(NULL) 崩溃 */
        const unsigned char* s1 = sqlite3_column_text(stmt, 1);
        op->session_id = s1 ? strdup((const char*)s1) : NULL;
        const unsigned char* s2 = sqlite3_column_text(stmt, 2);
        op->tool_name  = s2 ? strdup((const char*)s2) : NULL;
        const unsigned char* s3 = sqlite3_column_text(stmt, 3);
        op->args_json  = s3 ? strdup((const char*)s3) : NULL;
        const unsigned char* s4 = sqlite3_column_text(stmt, 4);
        op->staging_path = s4 ? strdup((const char*)s4) : NULL;
        const unsigned char* s5 = sqlite3_column_text(stmt, 5);
        op->target_path  = s5 ? strdup((const char*)s5) : NULL;
        op->risk       = sqlite3_column_int(stmt, 6);
        const unsigned char* s6 = sqlite3_column_text(stmt, 7);
        op->status     = s6 ? strdup((const char*)s6) : NULL;
        op->created_at = (time_t)sqlite3_column_int64(stmt, 8);
        cnt++;
    }
    sqlite3_finalize(stmt);

    *out_ops = ops;
    *out_count = cnt;
    return RTF_OK;
}

/**
 * StateStore_UpdatePendingStatus — 更新待审查操作状态
 */
int StateStore_UpdatePendingStatus(StateStore* store, int id, const char* status) {
    if (!store || !status) return RTF_ERR_GENERIC;
    const char* sql = "UPDATE pending_operations SET status = ? WHERE id = ?";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_text(stmt, 1, status, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 2, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_DeletePendingOp — 删除待审查操作
 */
int StateStore_DeletePendingOp(StateStore* store, int id) {
    if (!store) return RTF_ERR_GENERIC;
    const char* sql = "DELETE FROM pending_operations WHERE id = ?";
    sqlite3_stmt* stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) return RTF_ERR_GENERIC;
    sqlite3_bind_int(stmt, 1, id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? RTF_OK : RTF_ERR_GENERIC;
}

/**
 * StateStore_FreePendingOps — 释放待审查操作列表内存
 */
void StateStore_FreePendingOps(PendingOperation* ops, int count) {
    for (int i = 0; i < count; i++) {
        free(ops[i].session_id);
        free(ops[i].tool_name);
        free(ops[i].args_json);
        free(ops[i].staging_path);
        free(ops[i].target_path);
        free(ops[i].status);
    }
    free(ops);
}