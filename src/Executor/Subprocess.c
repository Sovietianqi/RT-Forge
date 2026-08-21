/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 子进程创建/rlimit资源限制/管道通信模块
 * 通过fork+exec安全地创建子进程，设置CPU、内存、文件大小等资源限制，
 * 使用管道捕获子进程的stdout和stderr输出，仅传递白名单环境变量。
 */

#include "Executor/Subprocess.h"
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

/* =========================================================================
 * 环境变量白名单 —— 只有这些环境变量会被传递给子进程
 * 防止敏感信息（如 API Key、Token）通过环境变量泄露给子进程
 * ========================================================================= */
static const char* g_env_whitelist[] = {
    "PATH",
    "HOME",
    "USER",
    "LANG",
    "LC_ALL",
    "TZ",
    "TERM",
    "TMPDIR",
    "PWD",
    "SHELL",
    NULL
};

/*
 * env_is_whitelisted: 检查环境变量名是否在白名单中
 * 参数: name - 环境变量名
 * 返回值: true表示在白名单中，false表示不在
 */
static bool env_is_whitelisted(const char* name) {
    if (!name) return false;
    for (int i = 0; g_env_whitelist[i] != NULL; i++) {
        if (strcmp(name, g_env_whitelist[i]) == 0)
            return true;
    }
    return false;
}

/*
 * find_in_path — 在 PATH 中查找可执行文件的绝对路径
 * 参数: cmd - 命令名（可含 '/'）
 * 返回值: 动态分配的绝对路径（调用者负责释放）
 *
 * 若 cmd 已包含 '/' 则直接返回；否则遍历 PATH 查找第一个可执行文件。
 * 找不到时返回 cmd 副本（由 execve 失败兜底，避免额外的错误语义）。
 */
static char* find_in_path(const char* cmd) {
    if (!cmd) return NULL;
    if (strchr(cmd, '/')) return strdup(cmd);

    const char* path_env = getenv("PATH");
    if (!path_env) return strdup(cmd);

    char* copy = strdup(path_env);
    if (!copy) return strdup(cmd);

    char* save = NULL;
    char* res = NULL;
    char* tok = strtok_r(copy, ":", &save);
    while (tok) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", tok, cmd);
        if (access(full, X_OK) == 0) {
            res = strdup(full);
            break;
        }
        tok = strtok_r(NULL, ":", &save);
    }
    free(copy);
    return res ? res : strdup(cmd);
}

/*
 * build_filtered_env: 从当前环境构建过滤后的环境变量数组
 * 只保留白名单中的环境变量，防止敏感信息泄露
 * 返回值: 动态分配的环境变量数组（以NULL结尾），调用者负责释放
 */
static char** build_filtered_env(void) {
    extern char** environ;
    if (!environ) return NULL;

    /* 统计白名单中的环境变量数量 */
    int count = 0;
    for (char** e = environ; *e != NULL; e++) {
        char* eq = strchr(*e, '=');
        if (eq) {
            size_t name_len = (size_t)(eq - *e);
            char name_buf[256];
            size_t copy_len = name_len < 255 ? name_len : 255;
            memcpy(name_buf, *e, copy_len);
            name_buf[copy_len] = '\0';
            if (env_is_whitelisted(name_buf)) count++;
        }
    }

    /* 分配环境变量指针数组 */
    char** envp = calloc((size_t)(count + 1), sizeof(char*));
    if (!envp) return NULL;

    /* 复制白名单环境变量 */
    int idx = 0;
    for (char** e = environ; *e != NULL; e++) {
        char* eq = strchr(*e, '=');
        if (eq) {
            size_t name_len = (size_t)(eq - *e);
            char name_buf[256];
            size_t copy_len = name_len < 255 ? name_len : 255;
            memcpy(name_buf, *e, copy_len);
            name_buf[copy_len] = '\0';
            if (env_is_whitelisted(name_buf)) {
                envp[idx] = strdup(*e);
                if (!envp[idx]) {
                    /* 分配失败，清理已分配的内存 */
                    for (int j = 0; j < idx; j++) free(envp[j]);
                    free(envp);
                    return NULL;
                }
                idx++;
            }
        }
    }
    envp[idx] = NULL;
    return envp;
}

/*
 * free_envp: 释放过滤后的环境变量数组
 * 参数: envp - 环境变量数组（由 build_filtered_env 创建）
 */
static void free_envp(char** envp) {
    if (!envp) return;
    for (int i = 0; envp[i] != NULL; i++) {
        free(envp[i]);
    }
    free(envp);
}

/* =========================================================================
 * close_all_fds_except: 关闭所有文件描述符，仅保留指定列表中的描述符
 * 参数: keep - 需要保留的文件描述符数组
 *       keep_count - 保留描述符的数量
 * 说明: 在子进程中调用，防止fd泄露到子进程
 * ========================================================================= */
static void close_all_fds_except(const int* keep, int keep_count) {
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
        /* 获取文件描述符上限失败，回退到关闭最多1024个 */
        for (int fd = 3; fd < 1024; fd++) {
            bool keep_it = false;
            for (int i = 0; i < keep_count; i++) {
                if (fd == keep[i]) { keep_it = true; break; }
            }
            if (!keep_it) close(fd);
        }
        return;
    }
    /* 遍历所有可能的文件描述符并关闭不在保留列表中的 */
    for (int fd = 3; fd < (int)rl.rlim_cur; fd++) {
        bool keep_it = false;
        for (int i = 0; i < keep_count; i++) {
            if (fd == keep[i]) { keep_it = true; break; }
        }
        if (!keep_it) close(fd);
    }
}

/* =========================================================================
 * 公共API
 * ========================================================================= */

/*
 * Subprocess_Spawn: 创建子进程并设置资源限制
 * 参数: cmd - 要执行的命令路径
 *       argv - 命令参数数组（以NULL结尾）
 *       envp - 环境变量数组（为NULL时自动构建过滤后的环境）
 * 返回值: Subprocess 结构体指针，失败返回NULL
 *
 * 资源限制:
 *   - CPU时间: 30秒
 *   - 地址空间: 256 MB
 *   - 文件大小: 10 MB
 *   - 打开文件数: 64
 */
Subprocess* Subprocess_Spawn(const char* cmd, char** argv, char** envp, const char* cwd) {
    Subprocess* proc = calloc(1, sizeof(Subprocess));
    if (!proc) return NULL;

    /* 创建管道用于捕获子进程的stdout和stderr */
    if (pipe(proc->stdout_pipe) != 0) {
        free(proc);
        return NULL;
    }
    if (pipe(proc->stderr_pipe) != 0) {
        close(proc->stdout_pipe[0]);
        close(proc->stdout_pipe[1]);
        free(proc);
        return NULL;
    }

    pid_t pid = fork();
    if (pid < 0) {
        /* fork失败，清理资源 */
        close(proc->stdout_pipe[0]); close(proc->stdout_pipe[1]);
        close(proc->stderr_pipe[0]); close(proc->stderr_pipe[1]);
        free(proc);
        return NULL;
    }

    if (pid == 0) {
        /* ============================================
         * 子进程
         * ============================================ */

        /* 切换到指定工作目录（若提供） */
        if (cwd && chdir(cwd) != 0) {
            _exit(126);
        }

        /* 设置资源限制，防止子进程消耗过多系统资源 */
        struct rlimit rlim;

        /* CPU时间限制: 30秒 */
        rlim.rlim_cur = 30;
        rlim.rlim_max = 30;
        setrlimit(RLIMIT_CPU, &rlim);

        /* 地址空间限制: 256 MB */
        rlim.rlim_cur = 256UL * 1024UL * 1024UL;
        rlim.rlim_max = 256UL * 1024UL * 1024UL;
        setrlimit(RLIMIT_AS, &rlim);

        /* 文件大小限制: 10 MB */
        rlim.rlim_cur = 10UL * 1024UL * 1024UL;
        rlim.rlim_max = 10UL * 1024UL * 1024UL;
        setrlimit(RLIMIT_FSIZE, &rlim);

        /* 打开文件数量限制: 64 */
        rlim.rlim_cur = 64;
        rlim.rlim_max = 64;
        setrlimit(RLIMIT_NOFILE, &rlim);

        /* 重定向 stdout 到管道写端 */
        close(proc->stdout_pipe[0]);
        if (dup2(proc->stdout_pipe[1], STDOUT_FILENO) < 0) {
            _exit(1);
        }
        close(proc->stdout_pipe[1]);

        /* 重定向 stderr 到管道写端 */
        close(proc->stderr_pipe[0]);
        if (dup2(proc->stderr_pipe[1], STDERR_FILENO) < 0) {
            _exit(1);
        }
        close(proc->stderr_pipe[1]);

        /* 关闭所有其他文件描述符，防止fd泄露 */
        int keep_fds[4] = {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO, -1};
        /* 将 stdin 重定向到 /dev/null，防止子进程读取用户输入 */
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        close_all_fds_except(keep_fds, 3);

        /* 如果没有提供环境变量，使用过滤后的环境 */
        char** child_envp = envp;
        char** filtered_envp = NULL;
        if (!child_envp) {
            filtered_envp = build_filtered_env();
            child_envp = filtered_envp;
        }

        /* 执行目标程序：先解析 PATH 中的绝对路径，再 execve（保持环境白名单生效） */
        char* resolved_cmd = find_in_path(cmd);
        if (resolved_cmd) {
            execve(resolved_cmd, argv, child_envp);
            free(resolved_cmd);
        }

        /* execve 失败时才走到这里 */
        free_envp(filtered_envp);
        _exit(127);
    }

    /* ============================================
     * 父进程
     * ============================================ */

    proc->pid = pid;
    /* 关闭管道写端，父进程只读取 */
    close(proc->stdout_pipe[1]);
    close(proc->stderr_pipe[1]);

    /* 将 stdout 管道设置为非阻塞模式 */
    int flags = fcntl(proc->stdout_pipe[0], F_GETFL, 0);
    if (flags >= 0) {
        fcntl(proc->stdout_pipe[0], F_SETFL, flags | O_NONBLOCK);
    }
    /* 将 stderr 管道也设置为非阻塞模式 */
    flags = fcntl(proc->stderr_pipe[0], F_GETFL, 0);
    if (flags >= 0) {
        fcntl(proc->stderr_pipe[0], F_SETFL, flags | O_NONBLOCK);
    }

    /* 初始化子进程状态 */
    proc->output_len = 0;
    proc->truncated = false;
    proc->exited = false;
    proc->exit_status = -1;

    return proc;
}

/*
 * Subprocess_Read: 从子进程管道读取输出
 * 参数: proc - 子进程结构体指针
 * 返回值: 已读取的输出字节数，错误返回-1，输出被截断返回0
 */
int Subprocess_Read(Subprocess* proc) {
    if (!proc) return -1;

    if (proc->truncated) return 0;

    char buf[4096];
    ssize_t n;

    /* 从 stdout 管道读取数据 */
    while ((n = read(proc->stdout_pipe[0], buf, sizeof(buf))) > 0) {
        if (proc->output_len + (size_t)n >= MAX_SUBPROCESS_OUTPUT) {
            /* 输出超过缓冲区上限，截断：仅复制剩余空间能容纳的部分 */
            size_t remaining = MAX_SUBPROCESS_OUTPUT - proc->output_len;
            if (remaining > 0) {
                memcpy(proc->output_buf + proc->output_len, buf, remaining);
                proc->output_len += remaining;
            }
            proc->truncated = true;
            return 0;
        }
        memcpy(proc->output_buf + proc->output_len, buf, (size_t)n);
        proc->output_len += (size_t)n;
    }

    /* 同时排空 stderr 管道（当前版本丢弃stderr内容） */
    char discard[256];
    while (read(proc->stderr_pipe[0], discard, sizeof(discard)) > 0) {
        /* 丢弃stderr数据 */
    }

    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        return -1;
    }

    return (int)proc->output_len;
}

/*
 * Subprocess_GetReadFd: 获取子进程stdout读端的文件描述符
 * 参数: proc - 子进程结构体指针
 * 返回值: stdout管道读端文件描述符，失败返回-1
 * 用途: 可用于 select/poll/epoll 等I/O多路复用
 */
int Subprocess_GetReadFd(Subprocess* proc) {
    if (!proc) return -1;
    return proc->stdout_pipe[0];
}

/*
 * Subprocess_HasExited: 非阻塞检查子进程是否已退出
 * 参数: proc - 子进程结构体指针
 * 返回值: true表示子进程已退出，false表示仍在运行
 */
bool Subprocess_HasExited(Subprocess* proc) {
    if (!proc) return true;
    if (proc->exited) return true;

    int status;
    /* 使用 WNOHANG 进行非阻塞等待 */
    pid_t result = waitpid(proc->pid, &status, WNOHANG);
    if (result == 0) return false;
    if (result < 0) {
        proc->exited = true;
        proc->exit_status = -1;
        return true;
    }

    proc->exited = true;
    /* 解析退出状态 */
    if (WIFEXITED(status)) {
        proc->exit_status = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        /* 被信号终止，返回负的信号值 */
        proc->exit_status = -WTERMSIG(status);
    } else {
        proc->exit_status = -1;
    }

    /* 排空剩余输出 */
    Subprocess_Read(proc);
    return true;
}

/*
 * Subprocess_Wait: 阻塞等待子进程退出
 * 参数: proc - 子进程结构体指针
 * 返回值: 子进程退出码，错误返回-1
 */
int Subprocess_Wait(Subprocess* proc) {
    if (!proc) return -1;
    if (proc->exited) return proc->exit_status;

    /* 先排空输出 */
    Subprocess_Read(proc);

    int status;
    /* 阻塞等待子进程退出 */
    pid_t result = waitpid(proc->pid, &status, 0);
    if (result < 0) {
        proc->exited = true;
        proc->exit_status = -1;
        return -1;
    }

    proc->exited = true;
    /* 解析退出状态 */
    if (WIFEXITED(status)) {
        proc->exit_status = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        proc->exit_status = -WTERMSIG(status);
    } else {
        proc->exit_status = -1;
    }

    /* 最终排空输出 */
    Subprocess_Read(proc);
    return proc->exit_status;
}

/*
 * Subprocess_Free: 释放子进程资源
 * 参数: proc - 子进程结构体指针
 * 说明: 如果子进程仍在运行，先发送SIGKILL信号强制终止
 */
void Subprocess_Free(Subprocess* proc) {
    if (!proc) return;
    if (!proc->exited) {
        /* 如果子进程仍在运行，强制终止 */
        kill(proc->pid, SIGKILL);
        waitpid(proc->pid, NULL, 0);
    }
    /* 关闭所有管道 */
    close(proc->stdout_pipe[0]);
    close(proc->stdout_pipe[1]);
    close(proc->stderr_pipe[0]);
    close(proc->stderr_pipe[1]);
    free(proc);
}