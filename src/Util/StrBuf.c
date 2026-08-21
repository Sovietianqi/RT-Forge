/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 动态缓冲区实现
 * 提供自动扩容的字符串缓冲区，支持追加、清空、分离等操作。
 * 最小容量为 16 字节，扩容策略为翻倍增长。
 */

#include "Util/StrBuf.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define STRBUF_MIN_CAP 16  /* 缓冲区最小容量（字节） */

/**
 * StrBuf_New — 创建新的动态字符串缓冲区
 * @param initial_cap  初始容量（字节），若小于 STRBUF_MIN_CAP 则使用最小值
 * @return  成功返回 StrBuf* 指针，失败返回 NULL
 *
 * 分配并初始化缓冲区，内部数据以 '\0' 结尾，len 初始为 0。
 */
StrBuf* StrBuf_New(size_t initial_cap) {
    StrBuf* sb = calloc(1, sizeof(StrBuf));
    if (!sb) return NULL;
    if (initial_cap < STRBUF_MIN_CAP) initial_cap = STRBUF_MIN_CAP;
    sb->data = calloc(initial_cap, 1);
    if (!sb->data) { free(sb); return NULL; }
    sb->cap = initial_cap;
    sb->len = 0;
    return sb;
}

/**
 * StrBuf_Free — 释放缓冲区及其所有内存
 * @param sb  StrBuf 对象
 */
void StrBuf_Free(StrBuf* sb) {
    if (!sb) return;
    free(sb->data);
    free(sb);
}

/**
 * ensure_cap — 内部函数：确保缓冲区容量足够容纳 needed 字节
 * @param sb     StrBuf 对象
 * @param needed 需要的总容量
 * @return  0 表示成功，-1 表示内存分配失败
 *
 * 当容量不足时，翻倍扩容直到满足需求。
 */
static int ensure_cap(StrBuf* sb, size_t needed) {
    if (sb->cap >= needed) return 0;
    size_t new_cap = sb->cap;
    while (new_cap < needed) new_cap *= 2;  /* 翻倍扩容策略 */
    char* tmp = realloc(sb->data, new_cap);
    if (!tmp) return -1;
    sb->data = tmp;
    sb->cap = new_cap;
    return 0;
}

/**
 * StrBuf_Append — 向缓冲区追加 C 字符串
 * @param sb  StrBuf 对象
 * @param str 要追加的字符串（以 '\0' 结尾）
 * @return  0 表示成功，-1 表示失败
 *
 * 内部调用 StrBuf_AppendN，自动计算字符串长度。
 */
int StrBuf_Append(StrBuf* sb, const char* str) {
    if (!sb || !str) return -1;
    return StrBuf_AppendN(sb, str, strlen(str));
}

/**
 * StrBuf_AppendN — 向缓冲区追加指定长度的数据
 * @param sb  StrBuf 对象
 * @param str 要追加的数据指针
 * @param n   要追加的字节数
 * @return  0 表示成功，-1 表示内存不足
 *
 * 先确保容量足够（含结尾 '\0'），再拷贝数据并更新长度。
 * 始终在末尾保持 '\0' 终止符。
 */
int StrBuf_AppendN(StrBuf* sb, const char* str, size_t n) {
    if (!sb || !str || n == 0) return 0;
    if (ensure_cap(sb, sb->len + n + 1) != 0) return -1;  /* +1 为 '\0' */
    memcpy(sb->data + sb->len, str, n);
    sb->len += n;
    sb->data[sb->len] = '\0';  /* 确保字符串以 '\0' 结尾 */
    return 0;
}

/**
 * StrBuf_Detach — 分离缓冲区内部数据，转移所有权给调用方
 * @param sb  StrBuf 对象
 * @return  内部数据指针，调用方负责释放
 *
 * 调用后 StrBuf 变为空状态（len=0, cap=0, data=NULL），
 * 可以继续使用但需要重新分配。
 */
char* StrBuf_Detach(StrBuf* sb) {
    if (!sb) return NULL;
    char* ret = sb->data;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return ret;
}

/**
 * StrBuf_CStr — 获取当前缓冲区的 C 字符串视图
 * @param sb  StrBuf 对象
 * @return  指向内部数据的只读指针，sb 为 NULL 时返回空字符串 ""
 *
 * 返回的指针在下次修改 StrBuf 前有效。
 */
const char* StrBuf_CStr(StrBuf* sb) {
    if (!sb) return "";
    return sb->data ? sb->data : "";
}

/**
 * StrBuf_Clear — 清空缓冲区内容，重置长度
 * @param sb  StrBuf 对象
 *
 * 仅将首字节置为 '\0' 并将 len 归零，不释放内部内存。
 */
void StrBuf_Clear(StrBuf* sb) {
    if (!sb) return;
    if (sb->data) sb->data[0] = '\0';  /* 仅在首字节写入终止符即可 */
    sb->len = 0;
}