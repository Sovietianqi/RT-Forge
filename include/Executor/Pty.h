/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 伪终端接口
 */

#ifndef RTF_PTY_H
#define RTF_PTY_H
#include "Common.h"
#include <sys/types.h>

/* 伪终端结构体：提供PTY主从端通信 */
typedef struct {
    int master_fd;              /* 主端文件描述符 */
    int slave_fd;               /* 从端文件描述符 */
    pid_t child_pid;            /* 子进程PID */
    char output_buf[65536];     /* 输出缓冲区 */
    size_t output_len;          /* 输出缓冲区已用长度 */
    bool exited;                /* 子进程是否已退出 */
    int exit_status;            /* 退出状态码 */
} Pty;

/* 创建伪终端并启动子进程 */
Pty* Pty_Spawn(const char* cmd, char** argv, char** envp);
/* 从主端读取输出 */
int Pty_Read(Pty* pty);
/* 获取可用于poll/select的主端文件描述符 */
int Pty_GetReadFd(Pty* pty);
/* 检查子进程是否已退出 */
bool Pty_HasExited(Pty* pty);
/* 释放伪终端资源 */
void Pty_Free(Pty* pty);
#endif