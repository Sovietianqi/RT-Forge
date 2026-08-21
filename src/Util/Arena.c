/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 区域分配器实现
 * 提供基于预分配大块内存的快速分配器，适合生命周期一致的大量小对象分配。
 * 不支持单独释放，通过 Reset 一次性回收所有内存。
 * 对齐粒度为 8 字节，最小区域大小为 4096 字节。
 */

#include "Util/Arena.h"
#include <stdlib.h>
#include <string.h>

#define ARENA_MIN_SIZE 4096  /* 区域最小大小（字节） */
#define ARENA_ALIGN    8     /* 内存对齐粒度（字节） */

/**
 * align_up — 内部函数：将 n 向上对齐到 align 的倍数
 * @param n     需要对齐的值
 * @param align 对齐粒度（必须是 2 的幂）
 * @return  对齐后的值
 */
static inline size_t align_up(size_t n, size_t align) {
    return (n + align - 1) & ~(align - 1);
}

/**
 * Arena_New — 创建新的区域分配器
 * @param size  预分配的内存大小（字节），若小于 ARENA_MIN_SIZE 则使用最小值
 * @return  成功返回 Arena* 指针，失败返回 NULL
 *
 * 一次性分配一块连续内存作为区域，后续所有分配都在此区域内进行。
 * 分配的内存会被清零（calloc 行为）。
 */
Arena* Arena_New(size_t size) {
    if (size < ARENA_MIN_SIZE) size = ARENA_MIN_SIZE;
    Arena* a = calloc(1, sizeof(Arena));
    if (!a) return NULL;
    a->buf = calloc(size, 1);
    if (!a->buf) { free(a); return NULL; }
    a->cap = size;
    a->pos = 0;
    return a;
}

/**
 * Arena_Alloc — 从区域中分配内存
 * @param arena  Arena 对象
 * @param size   需要分配的字节数
 * @return  成功返回内存指针（已清零），空间不足时返回 NULL
 *
 * 分配前自动对齐到 ARENA_ALIGN 边界。分配的内存被清零。
 * 区域空间不足时返回 NULL，不会自动扩容。
 */
void* Arena_Alloc(Arena* arena, size_t size) {
    if (!arena || size == 0) return NULL;
    size = align_up(size, ARENA_ALIGN);  /* 对齐到 8 字节边界 */
    if (arena->pos + size > arena->cap) return NULL;  /* 空间不足 */
    void* ptr = arena->buf + arena->pos;
    arena->pos += size;
    memset(ptr, 0, size);  /* 清零已分配的内存 */
    return ptr;
}

/**
 * Arena_Reset — 重置区域分配器，回收所有已分配内存
 * @param arena  Arena 对象
 *
 * 将分配位置指针归零，并清零整个缓冲区。
 * 之前通过 Arena_Alloc 返回的所有指针将变为无效。
 */
void Arena_Reset(Arena* arena) {
    if (!arena) return;
    arena->pos = 0;
    if (arena->buf) memset(arena->buf, 0, arena->cap);
}

/**
 * Arena_Free — 释放区域分配器及其所有内存
 * @param arena  Arena 对象
 */
void Arena_Free(Arena* arena) {
    if (!arena) return;
    free(arena->buf);
    free(arena);
}