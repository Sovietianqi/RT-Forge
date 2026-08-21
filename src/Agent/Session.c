/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * UUID生成、会话持久化
 * 提供会话的创建、销毁、消息添加和查询功能。
 * UUID v4 生成器优先使用 /dev/urandom，失败时回退到 LCG 伪随机算法。
 */

#include "Agent/Session.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

/**
 * generate_uuid — 生成 UUID v4 字符串
 * @param buf  输出缓冲区，至少 37 字节（36 字符 + '\0'）
 *
 * 生成符合 RFC 4122 标准的 UUID v4 字符串。
 * 优先从 /dev/urandom 读取 16 字节随机数，
 * 如果无法打开（如受限环境），回退到基于 LCG 的伪随机算法。
 * 版本号设为 4（0x40），变体设为 10xx（0x80）。
 */
static void generate_uuid(char buf[37]) {
    unsigned char raw[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        /* 从内核熵池获取真随机数（读取失败时回退到 LCG） */
        if (read(fd, raw, 16) == 16) {
            close(fd);
        } else {
            close(fd);
            fd = -1;
        }
    }
    if (fd < 0) {
        /* 回退方案：使用线性同余生成器（LCG）生成伪随机数 */
        unsigned int seed = (unsigned int)(time(NULL) ^ (getpid() << 16));
        for (int i = 0; i < 16; i++) {
            seed = seed * 1103515245 + 12345;
            raw[i] = (unsigned char)((seed >> 16) & 0xFF);
        }
    }
    raw[6] = (raw[6] & 0x0F) | 0x40;  /* 设置版本号为 4 */
    raw[8] = (raw[8] & 0x3F) | 0x80;  /* 设置变体为 10xx */
    snprintf(buf, 37,
        "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7],
        raw[8], raw[9], raw[10], raw[11], raw[12], raw[13], raw[14], raw[15]);
}

/**
 * Session_New — 创建新的会话对象
 * @param project_root  项目根目录路径
 * @return  成功返回 Session* 指针，失败返回 NULL
 *
 * 生成 UUID 作为会话 ID，打开项目对应的 SQLite 数据库，
 * 并将新会话记录插入数据库。
 */
Session* Session_New(const char* project_root) {
    Session* s = calloc(1, sizeof(Session));
    if (!s) return NULL;

    generate_uuid(s->session_id);  /* 生成 UUID v4 会话 ID */

    /* 拼接数据库路径：{project_root}/.rt-forge/{DB_FILE} */
    char db_path[RTF_MAX_PATH_LEN];
    snprintf(db_path, sizeof(db_path), "%s/%s/%s",
             project_root, RTF_PROJECT_META_DIR, RTF_DB_FILE);

    s->store = StateStore_Open(db_path);
    if (!s->store) { free(s); return NULL; }

    StateStore_InsertSession(s->store, s->session_id, time(NULL));
    return s;
}

/**
 * Session_Free — 释放会话对象及其关联资源
 * @param s  Session 对象
 */
void Session_Free(Session* s) {
    if (!s) return;
    StateStore_Close(s->store);
    free(s);
}

/**
 * Session_AddMessage — 向会话中添加一条消息
 * @param s       Session 对象
 * @param role    消息角色（user / assistant / tool / system）
 * @param content 消息文本内容
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 *
 * 自动估算 token 数量（按字符数除以 4 估算，最少为 1），
 * 然后委托 StateStore 进行持久化存储。
 */
int Session_AddMessage(Session* s, const char* role, const char* content) {
    if (!s || !role || !content) return RTF_ERR_GENERIC;
    int token_est = (int)(strlen(content) / 4);  /* 粗略估算：每 4 字符 ≈ 1 token */
    if (token_est < 1) token_est = 1;
    return StateStore_SaveMessageEx(s->store, s->session_id, role, content, token_est, NULL, false);
}

/**
 * Session_AddAssistantToolCalls — 添加一条 assistant 工具调用消息
 * @param s               Session 对象
 * @param tool_calls_json tool_calls 数组的 JSON 字符串
 *
 * 该消息在 OpenAI 工具调用协议中充当 tool 结果消息的前置引用，
 * 回放历史时 PromptBuilder 会将其渲染为 {"role":"assistant","tool_calls":[...]}。
 */
int Session_AddAssistantToolCalls(Session* s, const char* tool_calls_json) {
    if (!s || !tool_calls_json) return RTF_ERR_GENERIC;
    int token_est = (int)(strlen(tool_calls_json) / 4);
    if (token_est < 1) token_est = 1;
    return StateStore_SaveMessageEx(s->store, s->session_id, "assistant", tool_calls_json,
                                    token_est, NULL, true);
}

/**
 * Session_AddToolResult — 添加一条 tool 结果消息
 * @param s             Session 对象
 * @param tool_call_id  关联的 OpenAI tool_call id
 * @param content       工具执行结果文本
 */
int Session_AddToolResult(Session* s, const char* tool_call_id, const char* content) {
    if (!s || !tool_call_id || !content) return RTF_ERR_GENERIC;
    int token_est = (int)(strlen(content) / 4);
    if (token_est < 1) token_est = 1;
    return StateStore_SaveMessageEx(s->store, s->session_id, "tool", content,
                                    token_est, tool_call_id, false);
}

/**
 * Session_GetMessages — 获取当前会话的所有历史消息
 * @param s          Session 对象
 * @param[out] out_msgs   输出消息数组（调用方负责通过 Session_FreeMessages 释放）
 * @param[out] out_count  输出消息数量
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 表示失败
 */
int Session_GetMessages(Session* s, Message** out_msgs, int* out_count) {
    if (!s || !out_msgs || !out_count) return RTF_ERR_GENERIC;
    return StateStore_GetMessages(s->store, s->session_id, out_msgs, out_count);
}

/**
 * Session_FreeMessages — 释放消息数组
 * @param s     Session 对象（当前仅用于保持接口一致性，未使用）
 * @param msgs  消息数组
 * @param count 消息数量
 */
void Session_FreeMessages(Session* s, Message* msgs, int count) {
    (void)s;  /* 保留以备未来扩展（如会话级别的资源跟踪） */
    StateStore_FreeMessages(msgs, count);
}