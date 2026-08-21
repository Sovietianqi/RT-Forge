/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 伪终端创建/setsid/termios设置模块
 * 通过 openpty 分配伪终端对，在子进程中创建新会话并设置控制终端，
 * 配置 termios 原始模式以支持完整的终端交互，包括输出处理和窗口大小设置。
 */

#include "Executor/Pty.h"
#include <pty.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* =========================================================================
 * Pty_Spawn: 分配伪终端并fork子进程
 *
 * 伪终端创建流程:
 *   1. openpty 分配主从PTY对
 *   2. fork 子进程
 *   3. 子进程中 setsid 创建新会话
 *   4. ioctl TIOCSCTTY 设置控制终端
 *   5. 配置 termios 为原始模式
 *   6. 设置终端窗口大小
 *   7. 重定向标准I/O到从端
 *   8. 父进程设置主端为非阻塞模式
 *
 * 参数: cmd - 要执行的命令路径
 *       argv - 命令参数数组（以NULL结尾）
 *       envp - 环境变量数组（预留，完整实现中可用）
 * 返回值: Pty 结构体指针，失败返回NULL
 * ========================================================================= */
Pty* Pty_Spawn(const char* cmd, char** argv, char** envp) {
    (void)envp; /* 完整实现中可使用 envp */

    Pty* pty = calloc(1, sizeof(Pty));
    if (!pty) return NULL;

    int master_fd, slave_fd;
    pid_t pid;

    /* 打开伪终端对：master_fd 为主端，slave_fd 为从端 */
    if (openpty(&master_fd, &slave_fd, NULL, NULL, NULL) != 0) {
        free(pty);
        return NULL;
    }

    pid = fork();
    if (pid < 0) {
        close(master_fd);
        close(slave_fd);
        free(pty);
        return NULL;
    }

    if (pid == 0) {
        /* ============================================
         * 子进程
         * ============================================ */

        close(master_fd); /* 子进程不需要主端 */

        /* 创建新会话并设置控制终端 */
        if (setsid() < 0) {
            _exit(1);
        }

        /* 将从端设置为该会话的控制终端 */
        if (ioctl(slave_fd, TIOCSCTTY, 0) < 0) {
            /* 在某些系统上这不是致命错误 */
        }

        /* 设置终端属性为原始模式 */
        struct termios term_attr;
        if (tcgetattr(slave_fd, &term_attr) == 0) {
            cfmakeraw(&term_attr);            /* 设置原始模式（禁用行缓冲、回显等） */
            term_attr.c_oflag |= OPOST;       /* 启用输出处理（保留换行转换等） */
            tcsetattr(slave_fd, TCSANOW, &term_attr);
        }

        /* 设置终端窗口大小（默认 80x24） */
        struct winsize ws;
        ws.ws_row = 24;
        ws.ws_col = 80;
        ws.ws_xpixel = 0;
        ws.ws_ypixel = 0;
        ioctl(slave_fd, TIOCSWINSZ, &ws);

        /* 将 stdin/stdout/stderr 重定向到从端 */
        if (dup2(slave_fd, STDIN_FILENO) < 0 ||
            dup2(slave_fd, STDOUT_FILENO) < 0 ||
            dup2(slave_fd, STDERR_FILENO) < 0) {
            _exit(1);
        }

        if (slave_fd > 2) close(slave_fd);

        /* 设置资源限制（与 Subprocess 相同的限制策略） */
        struct rlimit rlim;
        rlim.rlim_cur = 30; rlim.rlim_max = 30;
        setrlimit(RLIMIT_CPU, &rlim);           /* CPU时间限制: 30秒 */
        rlim.rlim_cur = 256UL * 1024UL * 1024UL;
        rlim.rlim_max = 256UL * 1024UL * 1024UL;
        setrlimit(RLIMIT_AS, &rlim);            /* 地址空间限制: 256 MB */

        /* 执行目标程序 */
        execvp(cmd, argv);
        _exit(127);
    }

    /* ============================================
     * 父进程
     * ============================================ */

    close(slave_fd); /* 父进程不需要从端 */

    /* 将主端设置为非阻塞模式，以便异步读取子进程输出 */
    int flags = fcntl(master_fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(master_fd, F_SETFL, flags | O_NONBLOCK);
    }

    pty->master_fd = master_fd;
    pty->slave_fd = -1;  /* 父进程中已关闭从端 */
    pty->child_pid = pid;
    pty->output_len = 0;
    pty->exited = false;
    pty->exit_status = -1;

    return pty;
}

/* =========================================================================
 * Pty_Read: 从PTY主端读取可用的输出数据
 *
 * 参数: pty - PTY结构体指针
 * 返回值: 已读取的输出字节数，错误返回-1
 *
 * 说明: 以非阻塞方式从主端FD读取数据，超出缓冲区上限时截断。
 * 读取完成后确保输出缓冲区以'\0'结尾。
 * ========================================================================= */
int Pty_Read(Pty* pty) {
    if (!pty || pty->master_fd < 0) return -1;

    char buf[4096];
    ssize_t n;

    while ((n = read(pty->master_fd, buf, sizeof(buf))) > 0) {
        size_t remaining = sizeof(pty->output_buf) - pty->output_len - 1;
        if ((size_t)n > remaining) {
            /* 输出超过缓冲区上限，截断处理 */
            if (remaining > 0) {
                memcpy(pty->output_buf + pty->output_len, buf, remaining);
                pty->output_len += remaining;
            }
            break;
        }
        memcpy(pty->output_buf + pty->output_len, buf, (size_t)n);
        pty->output_len += (size_t)n;
    }

    /* 确保输出缓冲区以空字符结尾 */
    if (pty->output_len < sizeof(pty->output_buf)) {
        pty->output_buf[pty->output_len] = '\0';
    }

    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        return -1;
    }

    return (int)pty->output_len;
}

/* =========================================================================
 * Pty_GetReadFd: 返回PTY主端的文件描述符，用于 select/poll 等多路复用
 *
 * 参数: pty - PTY结构体指针
 * 返回值: PTY主端文件描述符，失败返回-1
 * ========================================================================= */
int Pty_GetReadFd(Pty* pty) {
    if (!pty) return -1;
    return pty->master_fd;
}

/* =========================================================================
 * Pty_HasExited: 非阻塞检查子进程是否已退出
 *
 * 参数: pty - PTY结构体指针
 * 返回值: true表示子进程已退出，false表示仍在运行
 *
 * 说明: 使用 WNOHANG 标志进行非阻塞等待，解析退出状态
 * 并排空剩余输出。
 * ========================================================================= */
bool Pty_HasExited(Pty* pty) {
    if (!pty) return true;
    if (pty->exited) return true;

    int status;
    /* 使用 WNOHANG 进行非阻塞等待 */
    pid_t result = waitpid(pty->child_pid, &status, WNOHANG);
    if (result == 0) return false;
    if (result < 0) {
        pty->exited = true;
        pty->exit_status = -1;
        return true;
    }

    pty->exited = true;
    /* 解析退出状态 */
    if (WIFEXITED(status)) {
        pty->exit_status = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        /* 被信号终止，返回负的信号值 */
        pty->exit_status = -WTERMSIG(status);
    } else {
        pty->exit_status = -1;
    }

    /* 排空剩余输出 */
    Pty_Read(pty);
    return true;
}

/* =========================================================================
 * Pty_Free: 清理PTY资源
 *
 * 参数: pty - PTY结构体指针
 * 说明: 如果子进程仍在运行，发送SIGKILL强制终止；关闭主端FD并释放内存。
 * ========================================================================= */
void Pty_Free(Pty* pty) {
    if (!pty) return;
    if (!pty->exited && pty->child_pid > 0) {
        /* 如果子进程仍在运行，强制终止 */
        kill(pty->child_pid, SIGKILL);
        waitpid(pty->child_pid, NULL, 0);
    }
    if (pty->master_fd >= 0) {
        close(pty->master_fd);
    }
    free(pty);
}