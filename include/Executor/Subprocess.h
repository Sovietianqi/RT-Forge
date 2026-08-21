/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 子进程管理接口
 */

#ifndef RTF_SUBPROCESS_H
#define RTF_SUBPROCESS_H
#include "Common.h"
#include <sys/types.h>

/* 子进程最大输出缓冲区大小 */
#define MAX_SUBPROCESS_OUTPUT 65536

/* 子进程结构体：管理fork出的子进程生命周期 */
struct Subprocess {
    pid_t pid;                          /* 子进程PID */
    int stdout_pipe[2];                 /* 标准输出管道（0=读端, 1=写端） */
    int stderr_pipe[2];                 /* 标准错误管道（0=读端, 1=写端） */
    char output_buf[MAX_SUBPROCESS_OUTPUT]; /* 输出缓冲区 */
    size_t output_len;                  /* 输出缓冲区已用长度 */
    bool truncated;                     /* 输出是否被截断 */
    int exit_status;                    /* 退出状态码 */
    bool exited;                        /* 子进程是否已退出 */
};

/* 创建子进程并执行指定命令（cwd 为 NULL 时继承父进程工作目录） */
Subprocess* Subprocess_Spawn(const char* cmd, char** argv, char** envp, const char* cwd);
/* 从子进程管道读取输出 */
int Subprocess_Read(Subprocess* proc);
/* 获取可用于poll/select的子进程读取文件描述符 */
int Subprocess_GetReadFd(Subprocess* proc);
/* 检查子进程是否已退出 */
bool Subprocess_HasExited(Subprocess* proc);
/* 等待子进程退出并回收资源 */
int Subprocess_Wait(Subprocess* proc);
/* 释放子进程资源 */
void Subprocess_Free(Subprocess* proc);
#endif