/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 环形缓冲区事件队列模板（仅头文件）
 */

#ifndef RTF_EVENTQUEUE_H
#define RTF_EVENTQUEUE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/*
 * 仅头文件的环形缓冲区事件队列模板。
 * 用法：EVENTQUEUE_DECLARE(MyQueue, my_event_t);
 * 然后：MyQueue q; MyQueue_init(&q, 64); MyQueue_push(&q, &ev); MyQueue_pop(&q, &ev);
 */

/* 声明一个带类型参数的环形缓冲区事件队列 */
#define EVENTQUEUE_DECLARE(Name, ElemType)                                    \
    typedef struct {                                                          \
        ElemType* buf;        /* 环形缓冲区数据 */                              \
        size_t    cap;        /* 缓冲区容量 */                                  \
        size_t    head;       /* 队首索引 */                                   \
        size_t    tail;       /* 队尾索引 */                                   \
        size_t    count;      /* 当前元素数量 */                                \
    } Name;                                                                   \
                                                                              \
    /* 初始化队列，分配指定容量的缓冲区 */                                        \
    static inline bool Name##_init(Name* q, size_t cap) {                     \
        q->buf = calloc(cap, sizeof(ElemType));                               \
        if (!q->buf) return false;                                            \
        q->cap = cap; q->head = 0; q->tail = 0; q->count = 0;                \
        return true;                                                          \
    }                                                                         \
                                                                              \
    /* 销毁队列并释放缓冲区 */                                                   \
    static inline void Name##_destroy(Name* q) { free(q->buf); }              \
                                                                              \
    /* 向队列尾部压入一个元素，队列满时返回false */                               \
    static inline bool Name##_push(Name* q, const ElemType* elem) {           \
        if (q->count >= q->cap) return false;                                 \
        memcpy(&q->buf[q->tail], elem, sizeof(ElemType));                     \
        q->tail = (q->tail + 1) % q->cap;                                    \
        q->count++;                                                           \
        return true;                                                          \
    }                                                                         \
                                                                              \
    /* 从队列头部弹出一个元素，队列空时返回false */                               \
    static inline bool Name##_pop(Name* q, ElemType* elem) {                  \
        if (q->count == 0) return false;                                      \
        memcpy(elem, &q->buf[q->head], sizeof(ElemType));                     \
        q->head = (q->head + 1) % q->cap;                                    \
        q->count--;                                                           \
        return true;                                                          \
    }                                                                         \
                                                                              \
    /* 判断队列是否为空 */                                                      \
    static inline bool Name##_empty(Name* q) { return q->count == 0; }        \
    /* 判断队列是否已满 */                                                      \
    static inline bool Name##_full(Name* q)  { return q->count >= q->cap; }   \
    /* 获取队列中当前元素数量 */                                                \
    static inline size_t Name##_size(Name* q) { return q->count; }

#endif /* RTF_EVENTQUEUE_H */