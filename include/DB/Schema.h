/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 数据库表结构SQL定义
 */

#ifndef RTF_SCHEMA_H
#define RTF_SCHEMA_H

/* 数据库模式版本号 */
#define SCHEMA_VERSION 2

/* 创建模式版本表：用于跟踪数据库迁移版本 */
#define SQL_CREATE_SCHEMA_VERSION \
    "CREATE TABLE IF NOT EXISTS schema_version (" \
    "  version INTEGER NOT NULL" \
    ");"

/* 创建会话表：记录Agent会话信息 */
#define SQL_CREATE_SESSIONS \
    "CREATE TABLE IF NOT EXISTS sessions (" \
    "  session_id TEXT PRIMARY KEY," \
    "  created_at INTEGER NOT NULL," \
    "  updated_at INTEGER NOT NULL" \
    ");"

/* 创建消息表：记录会话中的所有消息
 * v2: 新增 tool_call_id 列（tool 结果消息关联的 OpenAI tool_call id）与
 *     is_tool_call 列（assistant 消息携带 tool_calls 数组时置 1） */
#define SQL_CREATE_MESSAGES \
    "CREATE TABLE IF NOT EXISTS messages (" \
    "  id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "  session_id TEXT NOT NULL," \
    "  role TEXT NOT NULL," \
    "  content TEXT NOT NULL," \
    "  token_est INTEGER DEFAULT 0," \
    "  created_at INTEGER NOT NULL," \
    "  tool_call_id TEXT," \
    "  is_tool_call INTEGER DEFAULT 0," \
    "  FOREIGN KEY (session_id) REFERENCES sessions(session_id)" \
    ");"

/* 创建备份表：记录文件备份信息 */
#define SQL_CREATE_BACKUPS \
    "CREATE TABLE IF NOT EXISTS backups (" \
    "  id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "  original_path TEXT NOT NULL," \
    "  backup_path TEXT NOT NULL," \
    "  timestamp INTEGER NOT NULL" \
    ");"

/* 创建待审查操作表：持久化等待用户批准/拒绝的工具调用
 * 用于 review/approve/reject 命令的离线审查流程 */
#define SQL_CREATE_PENDING_OPS \
    "CREATE TABLE IF NOT EXISTS pending_operations (" \
    "  id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "  session_id TEXT," \
    "  tool_name TEXT NOT NULL," \
    "  args_json TEXT NOT NULL," \
    "  staging_path TEXT," \
    "  target_path TEXT," \
    "  risk INTEGER NOT NULL," \
    "  status TEXT NOT NULL DEFAULT 'pending'," \
    "  created_at INTEGER NOT NULL" \
    ");"

/* 创建索引：加速消息和备份查询 */
#define SQL_CREATE_INDEXES \
    "CREATE INDEX IF NOT EXISTS idx_messages_session ON messages(session_id);" \
    "CREATE INDEX IF NOT EXISTS idx_backups_path ON backups(original_path);" \
    "CREATE INDEX IF NOT EXISTS idx_pending_status ON pending_operations(status);"

/* v1 → v2 迁移：为已存在的 messages 表补充新列（幂等，可安全重复执行） */
#define SQL_MIGRATE_MESSAGES_TOOL_CALL_ID \
    "ALTER TABLE messages ADD COLUMN tool_call_id TEXT;"

#define SQL_MIGRATE_MESSAGES_IS_TOOL_CALL \
    "ALTER TABLE messages ADD COLUMN is_tool_call INTEGER DEFAULT 0;"

#endif /* RTF_SCHEMA_H */
