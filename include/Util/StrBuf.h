/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 动态字符串缓冲区
 */

#ifndef RTF_STRBUF_H
#define RTF_STRBUF_H

#include <stddef.h>

/* 动态字符串缓冲区结构体 */
typedef struct {
    char*  data;    /* 字符数据指针 */
    size_t len;     /* 当前字符串长度 */
    size_t cap;     /* 缓冲区容量 */
} StrBuf;

/* 创建新的字符串缓冲区，指定初始容量 */
StrBuf*     StrBuf_New(size_t initial_cap);
/* 释放字符串缓冲区 */
void        StrBuf_Free(StrBuf* sb);
/* 追加C字符串到缓冲区末尾 */
int         StrBuf_Append(StrBuf* sb, const char* str);
/* 追加指定长度的字符串到缓冲区末尾 */
int         StrBuf_AppendN(StrBuf* sb, const char* str, size_t n);
/* 分离并返回缓冲区数据，调用者负责释放 */
char*       StrBuf_Detach(StrBuf* sb);
/* 获取C字符串只读指针 */
const char* StrBuf_CStr(StrBuf* sb);
/* 清空缓冲区内容 */
void        StrBuf_Clear(StrBuf* sb);

#endif /* RTF_STRBUF_H */