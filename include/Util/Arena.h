/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 区域分配器（bump allocator）
 */

#ifndef RTF_ARENA_H
#define RTF_ARENA_H

#include <stddef.h>

/* 区域分配器结构体：一次性分配大块内存，内部通过指针移动分配 */
typedef struct {
    char*  buf;      /* 内存缓冲区 */
    size_t pos;      /* 当前分配位置 */
    size_t cap;      /* 缓冲区总容量 */
} Arena;

/* 创建指定大小的区域分配器 */
Arena* Arena_New(size_t size);
/* 从区域分配器中分配指定大小的内存 */
void*  Arena_Alloc(Arena* arena, size_t size);
/* 重置分配器（将位置指针归零，不释放内存） */
void   Arena_Reset(Arena* arena);
/* 释放区域分配器及所有内存 */
void   Arena_Free(Arena* arena);

#endif /* RTF_ARENA_H */