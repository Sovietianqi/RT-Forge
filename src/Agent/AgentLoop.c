/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * epoll事件循环、工具执行调度
 * 实现 Agent 的主事件循环，协调 API 通信、工具执行、用户审查和
 * 子进程管理。使用 epoll 统一管理所有 I/O 事件源。
 *
 * 工具执行闭环（写操作安全模型）：
 *   ToolCallRequest → 风险分级
 *     ├─ LOW + trust≥1 → ExecuteTool（只读/命令工具）
 *     ├─ MEDIUM → 审查门 → Y → ExecuteTool
 *     └─ HIGH（写）→ 审查门 → Y → 二次确认 YES → ExecuteTool（写 staging）
 *   ExecuteTool（写）→ CoW staging → 显示 diff → 等待确认
 *   AgentLoop_CommitPendingWrite → AtomicApply_Commit + DB 审计 → 回传 AI
 */

#include "Agent/AgentLoop.h"
#include "Agent/ModelRouter.h"
#include "UI/CliRender.h"
#include "UI/InputHandler.h"
#include "Executor/Sandbox.h"
#include "FS/Cow.h"
#include "FS/AtomicApply.h"
#include "ToolRegistry.h"
#include <cjson/cJSON.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <signal.h>
#include <errno.h>
#include <limits.h>

/* 全局中断标志（SIGINT 处理器设置） */
static volatile sig_atomic_t g_sigint_received = 0;

static void sigint_handler(int sig) {
    (void)sig;
    g_sigint_received = 1;
}

/**
 * AgentLoop_New — 创建 Agent 事件循环
 */
AgentLoop* AgentLoop_New(const char* project_root, const char* model) {
    AgentLoop* loop = calloc(1, sizeof(AgentLoop));
    if (!loop) return NULL;

    loop->project_root = strdup(project_root);
    if (!loop->project_root) { free(loop); return NULL; }

    loop->config = Config_Load(project_root);
    if (!loop->config) { free(loop->project_root); free(loop); return NULL; }

    /* 如果指定了 model 参数，覆盖配置文件中的模型设置 */
    if (model && model[0]) {
        free(loop->config->model);
        loop->config->model = strdup(model);
    }

    loop->api_client = ApiClient_New(
        loop->config->api_key,
        loop->config->endpoint,
        loop->config->model);
    if (!loop->api_client) { AgentLoop_Free(loop); return NULL; }

    loop->session = Session_New(project_root);
    if (!loop->session) { AgentLoop_Free(loop); return NULL; }

    loop->prompt_builder = PromptBuilder_New(project_root, loop->config);
    if (!loop->prompt_builder) { AgentLoop_Free(loop); return NULL; }

    loop->epoll_fd = epoll_create1(0);
    if (loop->epoll_fd < 0) { AgentLoop_Free(loop); return NULL; }

    loop->state = AgentState_Idle;

    /* 安装 SIGINT 处理器：允许用户在任意时刻中断 */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigaction(SIGINT, &sa, NULL);

    return loop;
}

/**
 * AgentLoop_Free — 释放 Agent 事件循环及所有关联资源
 */
void AgentLoop_Free(AgentLoop* loop) {
    if (!loop) return;
    if (loop->epoll_fd >= 0) close(loop->epoll_fd);
    if (loop->active_process) Subprocess_Free(loop->active_process);
    if (loop->prompt_builder) PromptBuilder_Free(loop->prompt_builder);
    if (loop->session) Session_Free(loop->session);
    if (loop->api_client) ApiClient_Free(loop->api_client);
    if (loop->config) Config_Free(loop->config);
    if (loop->pending_cow) Cow_Free(loop->pending_cow);
    free(loop->project_root);
    free(loop->pending_tool_name);
    free(loop->pending_tool_args);
    free(loop->pending_tool_call_id);
    free(loop->tool_result);
    free(loop->pending_diff);
    free(loop->pending_send_json);
    free(loop);
}

/**
 * AgentLoop_ScheduleSend — 构建请求并缓存（延迟发送）
 *
 * 关键：不能在 libcurl 回调栈内直接调用 curl_multi_add_handle。
 * 事件回调（如 HandleToolCompletion）只负责构建请求并缓存，
 * 真正的发送由主循环空闲时的 AgentLoop_FlushSend 完成。
 *
 * @return 0 成功，-1 失败（进入 Error 状态）
 */
int AgentLoop_ScheduleSend(AgentLoop* loop) {
    char* request_json = PromptBuilder_BuildRequest(loop->prompt_builder, loop->session);
    if (!request_json) {
        loop->state = AgentState_Error;
        return -1;
    }
    free(loop->pending_send_json);
    loop->pending_send_json = request_json;
    loop->state = AgentState_WaitingForAi;
    return 0;
}

/**
 * AgentLoop_FlushSend — 主循环空闲时发送缓存的请求
 * @return 0 成功/无待发，-1 失败
 */
int AgentLoop_FlushSend(AgentLoop* loop) {
    if (!loop->pending_send_json) return 0;
    int req_id = ApiClient_SendRequest(loop->api_client, loop->pending_send_json,
                                       AgentLoop_OnApiEvent, loop);
    free(loop->pending_send_json);
    loop->pending_send_json = NULL;
    if (req_id < 0) {
        loop->state = AgentState_Error;
        return -1;
    }
    return 0;
}

/**
 * display_review_gate — 展示审查门（写操作先显示 diff）
 * @param loop AgentLoop
 * @param risk 风险等级
 */
static void display_review_gate(AgentLoop* loop, RiskTier risk) {
    if (loop->pending_diff && loop->pending_diff[0]) {
        CliRender_ShowStatus("Pending change (diff):");
        CliRender_ShowDiffText(loop->pending_diff);
    }
    CliRender_ShowReviewPrompt(loop->pending_tool_name, loop->pending_tool_args, risk);
}

/**
 * ExecuteTool — 执行工具调用
 *
 * 三种路径：
 * 1. 只读/命令工具：同步或异步执行，完成后走 HandleToolCompletion
 * 2. 写工具（write_file/replace_content/delete_file）：
 *    a. 只读工具：直接执行
 *    b. 写工具：Cow_Prepare → 工具写 staging → 显示 diff → 进入审查状态，
 *       用户确认后由 AgentLoop_CommitPendingWrite 原子提交
 */
void ExecuteTool(AgentLoop* loop, const char* tool_name, const char* args_json) {
    if (!loop || !tool_name || !args_json) return;

    const ToolDef* tool = ToolRegistry_FindTool(tool_name);
    if (!tool) {
        fprintf(stderr, "Unknown tool: %s\n", tool_name);
        loop->state = AgentState_Idle;
        return;
    }

    loop->is_write_tool = tool->is_write;

    /* 写工具：先准备 CoW staging（沙箱路径检查由工具函数内部完成） */
    CowEntry* cow_entry = NULL;
    if (tool->is_write) {
        /* 解析目标文件路径（write_file/replace_content 用 file_path；
         * delete_file 用 file_paths 数组）。
         * 注意：cJSON 对象销毁后 valuestring 会失效，必须先复制。 */
        cJSON* args = cJSON_Parse(args_json);
        char* file_path_copy = NULL;
        if (args) {
            cJSON* path_item = cJSON_GetObjectItem(args, "file_path");
            if (path_item && cJSON_IsString(path_item) && path_item->valuestring) {
                file_path_copy = strdup(path_item->valuestring);
            }
            cJSON_Delete(args);
        }

        if (file_path_copy && strcmp(tool_name, "delete_file") != 0) {
            /* 仅 write_file / replace_content 需要 CoW staging */
            cow_entry = Cow_Prepare(loop->project_root, file_path_copy);
            free(file_path_copy);
            if (!cow_entry) {
                CliRender_Error("Failed to prepare CoW staging (check sandbox path rules)");
                loop->state = AgentState_Idle;
                return;
            }
            loop->pending_cow = cow_entry;
        } else {
            free(file_path_copy);
        }
    }

    loop->state = AgentState_Executing;

    /* 执行工具逻辑 */
    int exec_rc = 0;
    if (tool->execute) {
        exec_rc = tool->execute(loop, args_json);
    }

    /* 写工具：内容已写入 staging，进入审查状态等待确认 */
    if (tool->is_write) {
        if (exec_rc != 0) {
            /* 工具执行失败（如路径被拒/模式不匹配）：把错误反馈给 AI */
            const char* err_msg = loop->tool_result ? loop->tool_result
                                                    : "Tool execution failed";
            CliRender_Error(err_msg);
            if (loop->pending_cow) { Cow_Free(loop->pending_cow); loop->pending_cow = NULL; }
            if (loop->pending_tool_call_id && loop->pending_tool_call_id[0]) {
                Session_AddToolResult(loop->session, loop->pending_tool_call_id, err_msg);
            } else {
                char msg[8192];
                snprintf(msg, sizeof(msg), "Tool result for %s: %s",
                         loop->pending_tool_name ? loop->pending_tool_name : "unknown", err_msg);
                Session_AddMessage(loop->session, "tool", msg);
            }
            free(loop->tool_result); loop->tool_result = NULL;
            free(loop->pending_diff); loop->pending_diff = NULL;
            free(loop->pending_tool_name); loop->pending_tool_name = NULL;
            free(loop->pending_tool_args); loop->pending_tool_args = NULL;
            free(loop->pending_tool_call_id); loop->pending_tool_call_id = NULL;
            loop->is_write_tool = false;
            AgentLoop_ScheduleSend(loop);
            return;
        }

        /* 展示 diff 与审查门 */
        display_review_gate(loop, loop->pending_risk);

        if (loop->pending_risk == RiskTier_High) {
            loop->state = AgentState_WaitingForDoubleConfirm;
            CliRender_ShowDoubleConfirmPrompt();
        } else {
            loop->state = AgentState_WaitingForReview;
        }
        return;
    }

    /* 只读/命令工具：若有子进程则异步收集，否则直接完成 */
    if (loop->active_process) {
        struct epoll_event ev;
        ev.events = EPOLLIN;
        ev.data.fd = Subprocess_GetReadFd(loop->active_process);
        if (ev.data.fd >= 0) {
            epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, ev.data.fd, &ev);
        }
    } else {
        HandleToolCompletion(loop);
    }
}

/**
 * AgentLoop_CommitPendingWrite — 提交挂起的写操作
 *
 * write_file / replace_content：AtomicApply_Commit(staging → target)
 * delete_file：文件已在工具阶段备份，此处直接 unlink
 *
 * 提交成功后记录审计（pending_operations + backups），随后
 * 调用 HandleToolCompletion 将结果回传给 AI。
 *
 * @return RTF_OK 成功，非 0 失败
 */
int AgentLoop_CommitPendingWrite(AgentLoop* loop) {
    if (!loop || !loop->pending_tool_name) return RTF_ERR_GENERIC;

    const char* tool_name = loop->pending_tool_name;

    if (strcmp(tool_name, "delete_file") == 0) {
        /* 删除提交：解析路径数组并 unlink（备份已创建并入库） */
        cJSON* args = cJSON_Parse(loop->pending_tool_args);
        if (!args) return RTF_ERR_GENERIC;
        cJSON* paths = cJSON_GetObjectItem(args, "file_paths");
        int deleted = 0, failed = 0;
        if (paths && cJSON_IsArray(paths)) {
            int n = cJSON_GetArraySize(paths);
            for (int i = 0; i < n; i++) {
                cJSON* item = cJSON_GetArrayItem(paths, i);
                if (!cJSON_IsString(item) || !item->valuestring) continue;

                char resolved[PATH_MAX];
                if (resolve_sandbox_path(loop, item->valuestring, resolved) != 0) {
                    failed++;
                    continue;
                }
                if (unlink(resolved) == 0) {
                    deleted++;
                } else {
                    failed++;
                }
            }
        }
        cJSON_Delete(args);

        char summary[256];
        snprintf(summary, sizeof(summary),
                 "Deleted %d file(s), %d failed (backups retained for undo).", deleted, failed);
        free(loop->tool_result);
        loop->tool_result = strdup(summary);

        /* 审计记录 */
        StateStore_InsertPendingOp(loop->session->store, loop->session->session_id,
                                   tool_name, loop->pending_tool_args,
                                   NULL, NULL, (int)loop->pending_risk);
    } else {
        /* write_file / replace_content：原子提交 */
        if (!loop->pending_cow || !loop->pending_cow->staging_path ||
            !loop->pending_cow->original_path) {
            CliRender_Error("No staged content to commit");
            return RTF_ERR_GENERIC;
        }

        char backup_dir[PATH_MAX];
        snprintf(backup_dir, sizeof(backup_dir), "%s/%s/%s",
                 loop->project_root, RTF_PROJECT_META_DIR, RTF_BACKUP_DIR_NAME);

        BackupRecord record = {0};
        int rc = AtomicApply_Commit(loop->pending_cow->staging_path,
                                    loop->pending_cow->original_path,
                                    backup_dir, &record);
        if (rc != RTF_OK) {
            CliRender_Error("Atomic commit failed; original file untouched");
            return rc;
        }

        /* 审计记录 */
        StateStore_SaveBackup(loop->session->store, record.original_path,
                              record.backup_path, record.timestamp);
        StateStore_InsertPendingOp(loop->session->store, loop->session->session_id,
                                   tool_name, loop->pending_tool_args,
                                   record.backup_path, record.original_path,
                                   (int)loop->pending_risk);

        char summary[512];
        snprintf(summary, sizeof(summary),
                 "Committed %s -> %s (backup: %s)",
                 tool_name, record.original_path, record.backup_path);
        free(loop->tool_result);
        loop->tool_result = strdup(summary);

        free(record.backup_path);
        free(record.original_path);

        /* 释放 CoW 条目（staging 已 rename 走） */
        Cow_Free(loop->pending_cow);
        loop->pending_cow = NULL;
    }

    return RTF_OK;
}

/**
 * resolve_sandbox_path — 供提交阶段使用的路径解析（沙箱校验 + 拼接）
 * 相对路径基于项目根目录解析，不依赖进程 cwd。
 */
int resolve_sandbox_path(AgentLoop* loop, const char* path, char out[PATH_MAX]) {
    if (!loop || !path || !path[0]) return -1;

    char full[PATH_MAX];
    if (path[0] == '/') {
        snprintf(full, sizeof(full), "%s", path);
    } else {
        snprintf(full, sizeof(full), "%s/%s", loop->project_root, path);
    }

    PathCheckResult pres = Sandbox_CheckPath(full, loop->project_root);
    if (!pres.allowed) return -1;

    snprintf(out, PATH_MAX, "%s", full);
    return 0;
}

/**
 * HandleToolCompletion — 处理工具执行完成后的逻辑
 *
 * 1. 收集工具输出（子进程输出 或 同步工具结果）
 * 2. 保存 assistant tool_calls 消息 + tool 结果消息（带 tool_call_id）
 * 3. 构建后续请求继续对话
 */
void HandleToolCompletion(AgentLoop* loop) {
    if (!loop) return;

    char* tool_output = NULL;

    if (loop->active_process) {
        if (Subprocess_HasExited(loop->active_process)) {
            /* 收集子进程输出。
             * 注意：后续会 realloc，失败回退必须用 malloc（不能用静态字符串） */
            tool_output = strdup(loop->active_process->output_buf);
            if (!tool_output) {
                tool_output = malloc(1);
                if (tool_output) tool_output[0] = '\0';
            }
            if (!tool_output) {
                tool_output = strdup("Tool output unavailable (OOM).");
            }
            /* 如果输出被截断，追加截断标记 */
            if (loop->active_process->truncated) {
                size_t new_len = strlen(tool_output) + 128;
                char* tmp = realloc(tool_output, new_len);
                if (tmp) {
                    tool_output = tmp;
                    snprintf(tool_output + strlen(tool_output), 128,
                             RTF_OUTPUT_TRUNCATED_MARKER,
                             (size_t)(MAX_SUBPROCESS_OUTPUT - loop->active_process->output_len));
                }
            }
            /* 附加退出码信息 */
            char exit_info[128];
            snprintf(exit_info, sizeof(exit_info), "\n[exit code: %d]",
                     loop->active_process->exit_status);
            size_t old_len = strlen(tool_output);
            size_t need = old_len + strlen(exit_info) + 1;
            char* tmp = realloc(tool_output, need);
            if (tmp) {
                tool_output = tmp;
                memcpy(tool_output + old_len, exit_info, strlen(exit_info) + 1);
            }

            /* 从 epoll 中移除子进程的文件描述符 */
            int fd = Subprocess_GetReadFd(loop->active_process);
            if (fd >= 0) epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL, fd, NULL);
            Subprocess_Free(loop->active_process);
            loop->active_process = NULL;
        }
    }

    if (!tool_output) {
        /* 同步工具：使用工具函数写入的结果 */
        tool_output = strdup(loop->tool_result && loop->tool_result[0]
                             ? loop->tool_result : "Tool executed successfully.");
    }

    /* 保存消息协议对：assistant tool_calls + tool 结果 */
    const char* tool_call_id = loop->pending_tool_call_id;
    const char* tool_name = loop->pending_tool_name ? loop->pending_tool_name : "unknown";
    const char* tool_args = loop->pending_tool_args ? loop->pending_tool_args : "{}";

    if (tool_call_id && tool_call_id[0]) {
        /* 构造 assistant 的 tool_calls 消息（OpenAI 协议要求前置引用） */
        cJSON* tc_arr = cJSON_CreateArray();
        cJSON* tc = cJSON_CreateObject();
        cJSON_AddStringToObject(tc, "id", tool_call_id);
        cJSON_AddStringToObject(tc, "type", "function");
        cJSON* fn = cJSON_CreateObject();
        cJSON_AddStringToObject(fn, "name", tool_name);
        cJSON_AddStringToObject(fn, "arguments", tool_args);
        cJSON_AddItemToObject(tc, "function", fn);
        cJSON_AddItemToArray(tc_arr, tc);
        char* tc_json = cJSON_PrintUnformatted(tc_arr);
        if (tc_json) {
            Session_AddAssistantToolCalls(loop->session, tc_json);
            free(tc_json);
        }
        cJSON_Delete(tc_arr);

        /* tool 结果消息（带 tool_call_id） */
        Session_AddToolResult(loop->session, tool_call_id, tool_output);
    } else {
        /* 无 tool_call_id（旧模型/文本回复），降级为普通消息 */
        char tool_msg[8192];
        snprintf(tool_msg, sizeof(tool_msg), "Tool result for %s: %s", tool_name, tool_output);
        Session_AddMessage(loop->session, "tool", tool_msg);
    }

    free(tool_output);

    /* 清理单次工具状态 */
    free(loop->pending_tool_name); loop->pending_tool_name = NULL;
    free(loop->pending_tool_args); loop->pending_tool_args = NULL;
    free(loop->pending_tool_call_id); loop->pending_tool_call_id = NULL;
    free(loop->pending_diff); loop->pending_diff = NULL;
    free(loop->tool_result); loop->tool_result = NULL;
    loop->is_write_tool = false;

    /* 构建后续请求并发送 */
    AgentLoop_ScheduleSend(loop);
}

/**
 * HandleReviewInput — 处理用户审查输入
 *
 * WaitingForReview:
 *   Y → 确认执行（High 风险进入二次确认；否则直接执行/提交）
 *   N → 拒绝，通知 AI
 *   D → 显示 diff
 *   A → 中止当前操作
 * WaitingForDoubleConfirm:
 *   YES → 提交写操作 / 执行工具
 *   其他 → 取消
 */
void HandleReviewInput(AgentLoop* loop, const char* input) {
    if (!loop || !input) return;

    if (loop->state == AgentState_WaitingForReview) {
        if (input[0] == 'Y' && input[1] == '\0') {
            if (loop->pending_risk == RiskTier_High) {
                loop->state = AgentState_WaitingForDoubleConfirm;
                CliRender_ShowDoubleConfirmPrompt();
            } else if (loop->is_write_tool) {
                /* 写工具（MEDIUM）：提交挂起的写操作 */
                if (AgentLoop_CommitPendingWrite(loop) == RTF_OK) {
                    HandleToolCompletion(loop);
                } else {
                    loop->state = AgentState_Idle;
                }
            } else {
                /* 只读/命令工具：确认后执行 */
                ExecuteTool(loop, loop->pending_tool_name, loop->pending_tool_args);
            }
        } else if (input[0] == 'N' || input[0] == 'n') {
            CliRender_ShowStatus("Action rejected by user.");
            /* 清理 staging */
            if (loop->pending_cow) { Cow_Free(loop->pending_cow); loop->pending_cow = NULL; }
            char reject_msg[512];
            snprintf(reject_msg, sizeof(reject_msg), "User rejected tool execution: %s",
                     loop->pending_tool_name ? loop->pending_tool_name : "unknown");
            Session_AddMessage(loop->session, "tool", reject_msg);
            free(loop->pending_tool_name); loop->pending_tool_name = NULL;
            free(loop->pending_tool_args); loop->pending_tool_args = NULL;
            free(loop->pending_tool_call_id); loop->pending_tool_call_id = NULL;
            free(loop->pending_diff); loop->pending_diff = NULL;
            free(loop->tool_result); loop->tool_result = NULL;
            loop->is_write_tool = false;
            AgentLoop_ScheduleSend(loop);
        } else if (input[0] == 'D' && input[1] == '\0') {
            /* 显示 diff */
            if (loop->pending_diff && loop->pending_diff[0]) {
                CliRender_ShowDiffText(loop->pending_diff);
            } else {
                CliRender_ShowStatus("No diff available for this operation.");
            }
        } else if (input[0] == 'A' || input[0] == 'a') {
            CliRender_ShowStatus("Operation aborted.");
            if (loop->pending_cow) { Cow_Free(loop->pending_cow); loop->pending_cow = NULL; }
            loop->state = AgentState_Idle;
        }
    } else if (loop->state == AgentState_WaitingForDoubleConfirm) {
        if (strcmp(input, "YES") == 0) {
            if (loop->is_write_tool) {
                if (AgentLoop_CommitPendingWrite(loop) == RTF_OK) {
                    HandleToolCompletion(loop);
                } else {
                    loop->state = AgentState_Idle;
                }
            } else {
                ExecuteTool(loop, loop->pending_tool_name, loop->pending_tool_args);
            }
        } else {
            CliRender_ShowStatus("High-risk action cancelled.");
            if (loop->pending_cow) { Cow_Free(loop->pending_cow); loop->pending_cow = NULL; }
            loop->state = AgentState_Idle;
        }
    }
}

/**
 * AgentLoop_OnApiEvent — API 事件回调函数
 */
void AgentLoop_OnApiEvent(const ApiEvent* event, void* user_data) {
    AgentLoop* loop = (AgentLoop*)user_data;
    if (!loop || !event) return;


    switch (event->type) {
    case ApiEvent_TextDelta:
        CliRender_AppendText(event->text);
        break;

    case ApiEvent_ToolCallRequest: {
        /* 保存工具调用信息 */
        free(loop->pending_tool_name);
        free(loop->pending_tool_args);
        free(loop->pending_tool_call_id);
        loop->pending_tool_name = strdup(event->tool_name ? event->tool_name : "");
        loop->pending_tool_args = strdup(event->tool_args ? event->tool_args : "");
        loop->pending_tool_call_id = strdup(event->tool_call_id ? event->tool_call_id : "");

        /* 评估工具调用的风险等级 */
        loop->pending_risk = Sandbox_GetToolRisk(event->tool_name, event->tool_args,
                                                 loop->project_root);

        /* 判断是否为写工具 */
        const ToolDef* tool = ToolRegistry_FindTool(event->tool_name);
        bool is_write = tool && tool->is_write;

        /* 自动执行路径：
         * 1) 低风险且信任级别足够 → 直接执行（只读工具）
         * 2) 写工具 → 执行 staging 阶段（CoW 暂存 + diff），进入审查确认 */
        if ((loop->pending_risk == RiskTier_Low && loop->config->trust_level >= 1) || is_write) {
            ExecuteTool(loop, loop->pending_tool_name, loop->pending_tool_args);
        } else {
            /* 非写工具（如 run_command）：先展示审查门，确认后才真正执行 */
            CliRender_ShowReviewPrompt(event->tool_name, event->tool_args, loop->pending_risk);
            loop->state = (loop->pending_risk == RiskTier_High)
                ? AgentState_WaitingForDoubleConfirm
                : AgentState_WaitingForReview;
            if (loop->pending_risk == RiskTier_High) {
                CliRender_ShowDoubleConfirmPrompt();
            }
        }
        break;
    }

    case ApiEvent_Done:
        if (event->text) {
            Session_AddMessage(loop->session, "assistant", event->text);
        }
        CliRender_NewLine();
        loop->state = AgentState_Idle;
        break;

    case ApiEvent_Error:
        CliRender_Error(event->error_message ? event->error_message : "Unknown error");
        loop->state = AgentState_Error;
        break;
    }
}

/**
 * AgentLoop_Run — 运行 Agent 主事件循环
 */
int AgentLoop_Run(AgentLoop* loop, const char* user_input) {
    if (!loop || !user_input) return RTF_ERR_GENERIC;

    /* 步骤 1：保存用户消息 */
    Session_AddMessage(loop->session, "user", user_input);

    /* 步骤 2+3：构建并缓存 API 请求（由主循环空闲时发送） */
    if (AgentLoop_ScheduleSend(loop) != 0) return RTF_ERR_MEMORY;

    /* 步骤 4：进入 epoll 事件循环 */
    g_sigint_received = 0;

    while (loop->state != AgentState_Idle && loop->state != AgentState_Error) {
        /* 空闲时发送缓存的请求（避免在 libcurl 回调栈内修改 multi handle） */
        AgentLoop_FlushSend(loop);

        /* 用户中断（Ctrl+C）：中止当前操作回到 Idle */
        if (g_sigint_received) {
            g_sigint_received = 0;
            CliRender_ShowStatus("Interrupted by user.");
            if (loop->active_process) {
                Subprocess_Free(loop->active_process);
                loop->active_process = NULL;
            }
            if (loop->pending_cow) { Cow_Free(loop->pending_cow); loop->pending_cow = NULL; }
            loop->state = AgentState_Idle;
            break;
        }

        struct epoll_event events[16];
        int timeout_ms = 100;

        /* 获取 API 客户端的 socket 信息 */
        struct pollfd api_fds[MAX_SOCKETS];
        int api_timeout = -1;
        int n_api = ApiClient_GetPollData(loop->api_client, api_fds, MAX_SOCKETS, &api_timeout);

        /* 将 API socket 注册到 epoll（增量注册，先 ADD 失败则 MOD） */
        for (int i = 0; i < n_api; i++) {
            struct epoll_event ev;
            ev.events = api_fds[i].events;
            ev.data.fd = api_fds[i].fd;
            if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, ev.data.fd, &ev) != 0 && errno == EEXIST) {
                epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, ev.data.fd, &ev);
            }
        }

        /* 审查状态：注册 stdin 接收用户输入 */
        bool review_state = (loop->state == AgentState_WaitingForReview ||
                             loop->state == AgentState_WaitingForDoubleConfirm);
        if (review_state) {
            struct epoll_event ev;
            ev.events = EPOLLIN;
            ev.data.fd = STDIN_FILENO;
            if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, STDIN_FILENO, &ev) != 0 && errno == EEXIST) {
                epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, STDIN_FILENO, &ev);
            }
            InputHandler_SetNonBlocking(true);
        }

        /* 使用 API 客户端提供的更精确的超时时间 */
        if (api_timeout >= 0 && api_timeout < timeout_ms) {
            timeout_ms = api_timeout;
        }
        if (timeout_ms < 0) timeout_ms = 100;

        int nfds = epoll_wait(loop->epoll_fd, events, 16, timeout_ms);


        if (nfds < 0) {
            if (errno == EINTR) continue; /* 信号打断，继续循环 */
            break;
        }

        for (int i = 0; i < nfds; i++) {
            int fd = events[i].data.fd;
            bool is_api_fd = false;

            /* 检查是否为 API 客户端 socket */
            for (int j = 0; j < n_api; j++) {
                if (api_fds[j].fd == fd) {

                    ApiClient_HandleActivity(loop->api_client, fd, events[i].events);
                    is_api_fd = true;
                    break;
                }
            }
            if (is_api_fd) continue;

            /* 检查是否为子进程 stdout */
            if (loop->active_process && fd == Subprocess_GetReadFd(loop->active_process)) {
                Subprocess_Read(loop->active_process);
                if (Subprocess_HasExited(loop->active_process)) {
                    HandleToolCompletion(loop);
                }
                continue;
            }

            /* 检查是否为 stdin（审查模式） */
            if (fd == STDIN_FILENO) {
                char* input = InputHandler_ReadLineNonBlocking();
                if (input) {
                    HandleReviewInput(loop, input);
                    free(input);
                    /* 处理完输入后从 epoll 中移除 stdin，恢复阻塞模式 */
                    epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL, STDIN_FILENO, NULL);
                    InputHandler_SetNonBlocking(false);
                }
            }
        }

        /* 清理：从 epoll 中移除 API socket（下次迭代重新注册） */
        for (int i = 0; i < n_api; i++) {
            epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL, api_fds[i].fd, NULL);
        }
        /* 若已离开审查状态，确保 stdin 已从 epoll 移除并恢复阻塞 */
        if (!review_state) {
            InputHandler_SetNonBlocking(false);
        }

        /* 驱动 libcurl 内部超时/重试（epoll 超时触发） */
        ApiClient_CheckTimeouts(loop->api_client);
    }

    return (loop->state == AgentState_Error) ? RTF_ERR_GENERIC : RTF_OK;
}
