/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 非阻塞行编辑/终端原始模式模块
 * 实现终端输入处理，支持终端原始模式和非阻塞行编辑。
 * 提供阻塞和非阻塞两种读取模式，支持基本的行编辑功能
 * （退格、回车、Ctrl+C）以及终端属性保存和恢复。
 */

#include "UI/InputHandler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/select.h>
#include <errno.h>
#include <signal.h>

/* =========================================================================
 * 内部状态
 *
 * 维护输入缓冲区、行编辑状态、终端原始属性等内部状态。
 * ========================================================================= */
#define INPUT_BUF_SIZE 4096  /* 输入缓冲区大小 */

static struct {
    char line_buf[INPUT_BUF_SIZE];  /* 行缓冲区 */
    size_t line_len;                /* 当前行长度 */
    bool line_ready;                /* 是否有一行完整的输入就绪 */
    struct termios orig_termios;    /* 原始终端属性（用于恢复） */
    bool termios_saved;             /* 是否已保存终端属性 */
    bool non_blocking;              /* 是否处于非阻塞模式 */
    bool initialized;               /* 是否已初始化 */
} g_input = {0};

/* =========================================================================
 * InputHandler_Init: 保存终端设置并准备输入处理
 *
 * 说明: 如果 stdin 是终端，保存当前的 termios 设置以便后续恢复。
 * 该函数是幂等的（多次调用只生效一次）。
 * ========================================================================= */
void InputHandler_Init(void) {
    if (g_input.initialized) return;

    memset(&g_input, 0, sizeof(g_input));

    /* 如果 stdin 是终端，保存其 termios 属性 */
    if (isatty(STDIN_FILENO)) {
        if (tcgetattr(STDIN_FILENO, &g_input.orig_termios) == 0) {
            g_input.termios_saved = true;
        }
    }

    g_input.initialized = true;
}

/* =========================================================================
 * InputHandler_Shutdown: 恢复终端设置
 *
 * 说明: 将终端属性恢复到初始化前的状态，清理内部状态。
 * 应在程序退出前调用。
 * ========================================================================= */
void InputHandler_Shutdown(void) {
    if (!g_input.initialized) return;

    /* 恢复原始终端属性 */
    if (g_input.termios_saved) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_input.orig_termios);
    }

    memset(&g_input, 0, sizeof(g_input));
}

/* =========================================================================
 * read_one_char: 读取单个字符，支持可选的超时
 *
 * 参数: timeout_ms - 超时毫秒数（-1表示无限等待，0表示立即返回）
 * 返回值: 读取的字符（0-255），超时或错误返回-1
 *
 * 说明: 使用 select 实现超时控制，然后调用 read 读取一个字节。
 * ========================================================================= */
static int read_one_char(int timeout_ms) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);

    struct timeval tv;
    struct timeval* ptv = NULL;

    /* 设置超时时间 */
    if (timeout_ms >= 0) {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        ptv = &tv;
    }

    /* 等待 stdin 可读 */
    int ret = select(STDIN_FILENO + 1, &fds, NULL, NULL, ptv);
    if (ret <= 0) return -1; /* 超时或错误 */

    unsigned char c;
    ssize_t n = read(STDIN_FILENO, &c, 1);
    if (n <= 0) return -1;

    return (int)c;
}

/* =========================================================================
 * InputHandler_ReadLine: 阻塞读取一行完整输入
 *
 * 参数: prompt - 提示字符串（可为NULL）
 * 返回值: 动态分配的行字符串（调用者负责释放），Ctrl+C返回NULL
 *
 * 支持的基本行编辑:
 *   - 退格/Backspace (127或'\b'): 删除前一个字符
 *   - 回车/Enter ('\n'或'\r'): 完成输入
 *   - Ctrl+C (3): 取消输入，返回NULL
 *   - 可打印字符 (32-126): 追加到缓冲区
 *
 * 说明: 在读取期间将终端设置为原始模式，读取完成后恢复。
 * ========================================================================= */
char* InputHandler_ReadLine(const char* prompt) {
    if (!g_input.initialized) InputHandler_Init();

    if (prompt) {
        fputs(prompt, stdout);
        fflush(stdout);
    }

    /* 将终端设置为原始模式，支持逐字符输入 */
    struct termios raw;
    if (g_input.termios_saved) {
        raw = g_input.orig_termios;
        /* 禁用回显、规范模式（行缓冲）和信号处理 */
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG);
        raw.c_cc[VMIN] = 1;   /* 每次读取至少1个字符 */
        raw.c_cc[VTIME] = 0;  /* 不等待，立即返回 */
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }

    char buf[INPUT_BUF_SIZE];
    size_t pos = 0;

    while (pos < INPUT_BUF_SIZE - 1) {
        int c = read_one_char(-1); /* 阻塞读取 */
        if (c < 0) continue;

        if (c == '\n' || c == '\r') {
            /* 回车: 完成当前行 */
            buf[pos] = '\0';
            putchar('\n');
            break;
        } else if (c == 127 || c == '\b') {
            /* 退格: 删除前一个字符 */
            if (pos > 0) {
                pos--;
                fputs("\b \b", stdout); /* 擦除屏幕上的字符 */
            }
        } else if (c == 3) {
            /* Ctrl+C: 取消输入 */
            buf[0] = '\0';
            pos = 0;
            putchar('\n');
            break;
        } else if (c >= 32 && c < 127) {
            /* 可打印字符: 追加到缓冲区并回显 */
            buf[pos++] = (char)c;
            putchar(c);
        }
        fflush(stdout);
    }

    /* 恢复终端设置 */
    if (g_input.termios_saved) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_input.orig_termios);
    }

    if (pos == 0 && buf[0] == '\0') return NULL;

    char* result = strdup(buf);
    return result;
}

/* =========================================================================
 * InputHandler_ReadLineNonBlocking: 非阻塞读取一行完整输入
 *
 * 返回值: 完整行字符串（调用者负责释放），未完成返回NULL
 *
 * 说明: 使用内部状态累积输入字符，直到检测到换行符。
 * 每次调用以0超时读取可用字符，不阻塞等待。
 * 适用于事件循环中定期轮询输入。
 * ========================================================================= */
char* InputHandler_ReadLineNonBlocking(void) {
    if (!g_input.initialized) InputHandler_Init();

    /* 逐字符读取，0超时立即返回 */
    while (g_input.line_len < INPUT_BUF_SIZE - 1) {
        int c = read_one_char(0);
        if (c < 0) break; /* 没有更多数据可用 */

        if (c == '\n' || c == '\r') {
            /* 换行: 完成当前行 */
            g_input.line_buf[g_input.line_len] = '\0';
            g_input.line_ready = true;
            break;
        } else if (c == 127 || c == '\b') {
            /* 退格: 删除前一个字符 */
            if (g_input.line_len > 0) {
                g_input.line_len--;
            }
        } else if (c == 3) {
            /* Ctrl+C: 取消输入 */
            g_input.line_buf[0] = '\0';
            g_input.line_len = 0;
            g_input.line_ready = true;
            break;
        } else if (c >= 32 && c < 127) {
            /* 可打印字符: 追加到缓冲区 */
            g_input.line_buf[g_input.line_len++] = (char)c;
        }
    }

    if (g_input.line_ready) {
        /* 返回完整行并重置状态 */
        char* result = strdup(g_input.line_buf);
        g_input.line_len = 0;
        g_input.line_ready = false;
        return result;
    }

    return NULL;
}

/* =========================================================================
 * InputHandler_HasInput: 检查是否有输入可供读取
 *
 * 返回值: true表示有输入待读取，false表示没有
 *
 * 说明: 使用 select 以0超时检查 stdin 是否可读。
 * 适用于事件循环中判断是否需要处理输入。
 * ========================================================================= */
bool InputHandler_HasInput(void) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);

    struct timeval tv = {0, 0};  /* 零超时，立即返回 */
    int ret = select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv);
    return ret > 0;
}

/* =========================================================================
 * InputHandler_SetNonBlocking: 设置 stdin 为非阻塞模式
 *
 * 参数: enable - true启用非阻塞模式，false恢复阻塞模式
 *
 * 说明: 使用 fcntl 设置 O_NONBLOCK 标志。
 * 非阻塞模式下，read 在没有数据时立即返回-1并设置 errno 为 EAGAIN。
 * ========================================================================= */
void InputHandler_SetNonBlocking(bool enable) {
    g_input.non_blocking = enable;

    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags < 0) return;

    if (enable) {
        flags |= O_NONBLOCK;   /* 添加非阻塞标志 */
    } else {
        flags &= ~O_NONBLOCK;  /* 移除非阻塞标志 */
    }

    fcntl(STDIN_FILENO, F_SETFL, flags);
}