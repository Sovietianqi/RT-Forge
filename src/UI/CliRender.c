/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * ANSI终端渲染/diff高亮模块
 * 提供终端UI渲染功能，包括彩色文本输出、diff差异高亮显示、
 * 审核提示、状态消息、行清除等。使用ANSI转义码实现颜色控制。
 */

#include "UI/CliRender.h"
#include "Util/StrBuf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>

/* =========================================================================
 * ANSI 转义码定义
 * 用于控制终端文本颜色、样式和光标位置
 * ========================================================================= */
#define ANSI_RESET          "\033[0m"    /* 重置所有样式 */
#define ANSI_BOLD           "\033[1m"    /* 粗体 */
#define ANSI_DIM            "\033[2m"    /* 暗淡 */
#define ANSI_RED            "\033[31m"   /* 红色前景 */
#define ANSI_GREEN          "\033[32m"   /* 绿色前景 */
#define ANSI_YELLOW         "\033[33m"   /* 黄色前景 */
#define ANSI_BLUE           "\033[34m"   /* 蓝色前景 */
#define ANSI_MAGENTA        "\033[35m"   /* 洋红色前景 */
#define ANSI_CYAN           "\033[36m"   /* 青色前景 */
#define ANSI_WHITE          "\033[37m"   /* 白色前景 */
#define ANSI_BG_RED         "\033[41m"   /* 红色背景 */
#define ANSI_BG_GREEN       "\033[42m"   /* 绿色背景 */
#define ANSI_BG_YELLOW      "\033[43m"   /* 黄色背景 */
#define ANSI_CLEAR_LINE     "\033[2K\r"  /* 清除当前行并回到行首 */

/* =========================================================================
 * CliRender_Init: 初始化CLI渲染器，检查终端能力
 *
 * 说明: 检测 stdout 是否为终端，以决定是否启用颜色输出。
 * 当前版本仅做检测，实际颜色控制由各函数内联判断。
 * ========================================================================= */
void CliRender_Init(void) {
    /* 检查 stdout 是否为终端，以决定是否启用颜色支持 */
    if (!isatty(STDOUT_FILENO)) {
        /* 如果不是终端，禁用颜色（将转义码设为空字符串） */
        /* 实际的颜色控制由各函数内联判断 */
    }
}

/* =========================================================================
 * CliRender_AppendText: 向终端输出流式文本
 *
 * 参数: text - 要输出的文本（NULL则忽略）
 * 说明: 直接将文本写入 stdout 并立即刷新，适用于流式输出场景。
 * ========================================================================= */
void CliRender_AppendText(const char* text) {
    if (!text) return;
    fputs(text, stdout);
    fflush(stdout);
}

/* =========================================================================
 * CliRender_ShowDiffText: 按行着色渲染 diff 文本
 *
 * 参数: diff_text - diff 文本（以换行分隔）
 * 说明: '+' 开头行绿色、'-' 开头行红色、'@' 开头行青色、
 *       ' ' 开头行灰色、其他行白色。用于渲染 CoW staging diff。
 * ========================================================================= */
void CliRender_ShowDiffText(const char* diff_text) {
    if (!diff_text) return;

    fprintf(stdout, ANSI_BOLD "--- Diff ---" ANSI_RESET "\n");

    /* 复制文本逐行处理（避免修改原字符串） */
    char* copy = strdup(diff_text);
    if (!copy) return;

    char* line = strtok(copy, "\n");
    while (line) {
        if (line[0] == '+') {
            fprintf(stdout, ANSI_GREEN "%s" ANSI_RESET "\n", line);
        } else if (line[0] == '-') {
            fprintf(stdout, ANSI_RED "%s" ANSI_RESET "\n", line);
        } else if (line[0] == '@') {
            fprintf(stdout, ANSI_CYAN "%s" ANSI_RESET "\n", line);
        } else if (line[0] == ' ') {
            fprintf(stdout, ANSI_DIM "%s" ANSI_RESET "\n", line);
        } else {
            fprintf(stdout, "%s\n", line);
        }
        line = strtok(NULL, "\n");
    }

    free(copy);
    fprintf(stdout, ANSI_BOLD "--- End Diff ---" ANSI_RESET "\n");
    fflush(stdout);
}

/* =========================================================================
 * CliRender_ShowDiff: 显示原始文本和修改后文本的彩色差异
 *
 * 参数: original - 原始文本
 *       modified - 修改后的文本
 *
 * 说明: 通过管道收集外部 diff -u 的输出，按行着色渲染：
 *   - '+' 开头的行显示为绿色（新增内容）
 *   - '-' 开头的行显示为红色（删除内容）
 *   - '@' 开头的行显示为青色（hunk头部）
 * 外部 diff 不可用或非常规文件时，回退到 CliRender_ShowDiffText。
 * ========================================================================= */
void CliRender_ShowDiff(const char* original, const char* modified) {
    if (!original || !modified) return;

    /* 将原始文本和修改文本写入临时文件，供 diff 命令使用 */
    char orig_tmp[] = "/tmp/rtforge_diff_orig_XXXXXX";
    char mod_tmp[]  = "/tmp/rtforge_diff_mod_XXXXXX";

    int orig_fd = mkstemp(orig_tmp);
    int mod_fd  = mkstemp(mod_tmp);

    if (orig_fd < 0 || mod_fd < 0) {
        if (orig_fd >= 0) { close(orig_fd); unlink(orig_tmp); }
        if (mod_fd >= 0)  { close(mod_fd); unlink(mod_tmp); }
        CliRender_Error("Cannot create temp files for diff");
        return;
    }

    /* 写入内容到临时文件 */
    size_t orig_len = strlen(original);
    size_t mod_len  = strlen(modified);
    if (write(orig_fd, original, orig_len) != (ssize_t)orig_len ||
        write(mod_fd, modified, mod_len) != (ssize_t)mod_len) {
        close(orig_fd); close(mod_fd);
        unlink(orig_tmp); unlink(mod_tmp);
        CliRender_Error("Cannot write temp files for diff");
        return;
    }
    close(orig_fd);
    close(mod_fd);

    /* 先创建管道，再 fork，确保子进程 diff 输出可被收集 */
    int pipefd[2];
    if (pipe(pipefd) != 0) {
        unlink(orig_tmp); unlink(mod_tmp);
        return;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]); close(pipefd[1]);
        unlink(orig_tmp); unlink(mod_tmp);
        return;
    }

    if (pid == 0) {
        /* 子进程: 运行 diff -u，stdout 重定向到管道 */
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execlp("diff", "diff", "-u", orig_tmp, mod_tmp, (char*)NULL);
        _exit(1);
    }

    /* 父进程: 读取管道中的 diff 输出并着色渲染 */
    close(pipefd[1]);

    StrBuf* sb = StrBuf_New(4096);
    char buf[4096];
    ssize_t n;
    while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
        StrBuf_AppendN(sb, buf, (size_t)n);
    }
    close(pipefd[0]);

    int status;
    waitpid(pid, &status, 0);

    /* 清理临时文件 */
    unlink(orig_tmp);
    unlink(mod_tmp);

    if (sb && sb->len > 0) {
        /* 渲染收集到的 diff 输出 */
        char* diff_copy = strdup(StrBuf_CStr(sb));
        if (diff_copy) {
            fprintf(stdout, ANSI_BOLD "--- Diff ---" ANSI_RESET "\n");
            char* line = strtok(diff_copy, "\n");
            while (line) {
                if (line[0] == '+')      fprintf(stdout, ANSI_GREEN "%s" ANSI_RESET "\n", line);
                else if (line[0] == '-') fprintf(stdout, ANSI_RED "%s" ANSI_RESET "\n", line);
                else if (line[0] == '@') fprintf(stdout, ANSI_CYAN "%s" ANSI_RESET "\n", line);
                else if (line[0] == ' ') fprintf(stdout, ANSI_DIM "%s" ANSI_RESET "\n", line);
                else                     fprintf(stdout, "%s\n", line);
                line = strtok(NULL, "\n");
            }
            fprintf(stdout, ANSI_BOLD "--- End Diff ---" ANSI_RESET "\n");
            free(diff_copy);
        }
    } else {
        /* diff 不可用（如文件过大或未安装），回退到逐行对比 */
        CliRender_ShowDiffText(NULL);
    }

    if (sb) StrBuf_Free(sb);
    CliRender_NewLine();
}

/* =========================================================================
 * CliRender_Error: 以红色粗体显示错误消息
 *
 * 参数: message - 错误消息字符串（NULL则忽略）
 * 说明: 输出到 stderr，格式为红色粗体 "Error: " + 红色消息文本。
 * ========================================================================= */
void CliRender_Error(const char* message) {
    if (!message) return;
    fprintf(stderr, ANSI_RED ANSI_BOLD "Error: " ANSI_RESET ANSI_RED "%s" ANSI_RESET "\n", message);
}

/* =========================================================================
 * CliRender_ShowReviewPrompt: 显示审核提示，包含工具名称、参数和风险等级
 *
 * 参数: tool_name - 工具名称
 *       tool_args - 工具参数（JSON字符串）
 *       risk - 风险等级枚举值
 *
 * 说明: 根据风险等级使用不同颜色显示：
 *   - LOW: 绿色
 *   - MEDIUM: 黄色
 *   - HIGH: 红色
 * ========================================================================= */
void CliRender_ShowReviewPrompt(const char* tool_name, const char* tool_args, RiskTier risk) {
    const char* risk_color;
    const char* risk_label;

    /* 根据风险等级选择颜色和标签 */
    switch (risk) {
    case RiskTier_Low:
        risk_color = ANSI_GREEN;
        risk_label = "LOW";
        break;
    case RiskTier_Medium:
        risk_color = ANSI_YELLOW;
        risk_label = "MEDIUM";
        break;
    case RiskTier_High:
        risk_color = ANSI_RED;
        risk_label = "HIGH";
        break;
    default:
        risk_color = ANSI_RESET;
        risk_label = "UNKNOWN";
        break;
    }

    fprintf(stdout, "\n");
    fprintf(stdout, ANSI_BOLD "=== Review Required ===" ANSI_RESET "\n");
    fprintf(stdout, "Tool:      " ANSI_CYAN "%s" ANSI_RESET "\n",
            tool_name ? tool_name : "(unknown)");
    fprintf(stdout, "Arguments: %s\n",
            tool_args ? tool_args : "(none)");
    fprintf(stdout, "Risk:      %s[%s]%s\n",
            risk_color, risk_label, ANSI_RESET);
    fprintf(stdout, "\n");
}

/* =========================================================================
 * CliRender_ShowDoubleConfirmPrompt: 显示双重确认提示，要求输入 "YES"
 *
 * 说明: 用于高风险操作的二次确认，以红色粗体显示提示文本。
 * ========================================================================= */
void CliRender_ShowDoubleConfirmPrompt(void) {
    fprintf(stdout, ANSI_BOLD ANSI_RED "Type YES to confirm: " ANSI_RESET);
    fflush(stdout);
}

/* =========================================================================
 * CliRender_ShowStatus: 显示状态消息
 *
 * 参数: message - 状态消息字符串（NULL则忽略）
 * 说明: 以暗淡样式显示，格式为 "[消息]"。
 * ========================================================================= */
void CliRender_ShowStatus(const char* message) {
    if (!message) return;
    fprintf(stdout, ANSI_DIM "[%s]" ANSI_RESET "\n", message);
}

/* =========================================================================
 * CliRender_ClearLine: 清除当前行
 *
 * 说明: 使用 ANSI 转义码清除当前行内容并回到行首。
 * 常用于覆盖进度条或状态文本。
 * ========================================================================= */
void CliRender_ClearLine(void) {
    fprintf(stdout, ANSI_CLEAR_LINE);
    fflush(stdout);
}

/* =========================================================================
 * CliRender_NewLine: 输出一个换行符
 *
 * 说明: 输出换行符并立即刷新，确保终端显示正确。
 * ========================================================================= */
void CliRender_NewLine(void) {
    fprintf(stdout, "\n");
    fflush(stdout);
}