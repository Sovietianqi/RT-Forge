/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 非阻塞HTTP/SSE客户端
 * 基于 libcurl multi 接口的异步 HTTP 客户端，支持 SSE (Server-Sent Events)
 * 流式解析。使用 socket 回调函数与 epoll 事件循环集成，实现完全非阻塞的
 * API 请求处理。
 */

#include "Agent/ApiClient.h"
#include <cjson/cJSON.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ── 内部辅助函数 ────────────────────────────────────────────────────────── */

/**
 * ensure_buf_cap — 确保缓冲区容量足够容纳 needed 字节
 * @param buf    指向缓冲区指针的指针
 * @param cap    指向当前容量的指针
 * @param needed 需要的最小容量
 *
 * 当容量不足时，采用翻倍扩容策略（初始 256 字节）。
 */
static void ensure_buf_cap(char** buf, size_t* cap, size_t needed) {
    if (*cap >= needed) return;
    size_t new_cap = *cap ? *cap * 2 : 256;  /* 翻倍扩容，初始 256 字节 */
    while (new_cap < needed) new_cap *= 2;
    char* tmp = realloc(*buf, new_cap);
    if (tmp) { *buf = tmp; *cap = new_cap; }
}

/* ── SSE 行解析器 ────────────────────────────────────────────────────────── */

/**
 * process_sse_line — 处理单行 SSE 数据
 * @param req  ActiveRequest 对象
 * @param line SSE 行数据
 * @param len  行长度
 *
 * 解析 SSE 事件流中的单行数据，识别以下事件类型：
 * - [DONE]：流结束标记
 * - content delta：文本增量，追加到 content_buf 并触发 TextDelta 回调
 * - tool_calls delta：工具调用信息（含 id、function name、arguments）
 * - finish_reason: tool_calls：工具调用请求完成，触发 ToolCallRequest 回调
 */
static void process_sse_line(ActiveRequest* req, const char* line, size_t len) {
    if (len == 0) return;
    if (strncmp(line, "data: ", 6) != 0) return;  /* 非 data 行，忽略 */
    const char* data = line + 6;


    /* 处理流结束标记 [DONE]
     * 注意：若流中已包含工具调用（in_tool_call=true），则 [DONE] 仅标记
     * 请求完成，不触发 ApiEvent_Done——工具调用流程将由 AgentLoop 继续，
     * 完成事件由传输结束（CURLMSG_DONE）统一处理，避免中断工具闭环。 */
    if (strcmp(data, "[DONE]") == 0) {
        req->completed = true;
        if (!req->in_tool_call) {
            ApiEvent ev = { .type = ApiEvent_Done };
            req->callback(&ev, req->user_data);
        }
        return;
    }

    /* 解析 JSON 数据 */
    cJSON* root = cJSON_Parse(data);
    if (!root) return;

    cJSON* choices = cJSON_GetObjectItem(root, "choices");
    if (!choices || !cJSON_IsArray(choices)) { cJSON_Delete(root); return; }

    cJSON* choice = cJSON_GetArrayItem(choices, 0);
    if (!choice) { cJSON_Delete(root); return; }

    cJSON* delta = cJSON_GetObjectItem(choice, "delta");
    if (!delta) { cJSON_Delete(root); return; }

    /* 处理文本增量（content delta） */
    cJSON* content = cJSON_GetObjectItem(delta, "content");
    if (content && cJSON_IsString(content) && content->valuestring) {
        ensure_buf_cap(&req->content_buf, &req->content_cap, req->content_len + strlen(content->valuestring) + 1);
        strcpy(req->content_buf + req->content_len, content->valuestring);
        req->content_len += strlen(content->valuestring);

        ApiEvent ev = { .type = ApiEvent_TextDelta, .text = content->valuestring };
        req->callback(&ev, req->user_data);
    }

    /* 处理工具调用增量（tool_calls delta） */
    cJSON* tool_calls = cJSON_GetObjectItem(delta, "tool_calls");
    if (tool_calls && cJSON_IsArray(tool_calls)) {
        cJSON* tc = cJSON_GetArrayItem(tool_calls, 0);
        if (tc) {
            req->in_tool_call = true;  /* 标记当前处于工具调用模式 */

            /* 提取工具调用 ID */
            cJSON* tc_id = cJSON_GetObjectItem(tc, "id");
            if (tc_id && cJSON_IsString(tc_id)) {
                free(req->tool_call_id);
                req->tool_call_id = strdup(tc_id->valuestring);
            }

            cJSON* tc_fn = cJSON_GetObjectItem(tc, "function");
            if (tc_fn) {
                /* 提取函数名 */
                cJSON* fn_name = cJSON_GetObjectItem(tc_fn, "name");
                if (fn_name && cJSON_IsString(fn_name) && fn_name->valuestring) {
                    ensure_buf_cap(&req->tool_name_buf, &req->tool_name_cap, strlen(fn_name->valuestring) + 1);
                    strcpy(req->tool_name_buf, fn_name->valuestring);
                    req->tool_name_len = strlen(fn_name->valuestring);
                }

                /* 累加函数参数（片段式传输） */
                cJSON* fn_args = cJSON_GetObjectItem(tc_fn, "arguments");
                if (fn_args && cJSON_IsString(fn_args) && fn_args->valuestring) {
                    ensure_buf_cap(&req->tool_args_buf, &req->tool_args_cap, req->tool_args_len + strlen(fn_args->valuestring) + 1);
                    strcpy(req->tool_args_buf + req->tool_args_len, fn_args->valuestring);
                    req->tool_args_len += strlen(fn_args->valuestring);
                }
            }
        }
    }

    /* 检查完成原因：finish_reason 为 "tool_calls" 时触发工具调用回调 */
    cJSON* finish = cJSON_GetObjectItem(choice, "finish_reason");
    if (finish && cJSON_IsString(finish)) {
        if (strcmp(finish->valuestring, "tool_calls") == 0 && req->in_tool_call) {
            ApiEvent ev = {
                .type = ApiEvent_ToolCallRequest,
                .tool_name = req->tool_name_buf,
                .tool_args = req->tool_args_buf,
                .tool_call_id = req->tool_call_id
            };
            req->callback(&ev, req->user_data);
        }
    }

    cJSON_Delete(root);
}

/**
 * process_buffer — 处理接收缓冲区中的 SSE 数据
 * @param req  ActiveRequest 对象
 *
 * 将缓冲区按行分割，逐行调用 process_sse_line 处理。
 * 保留未完成的半行数据（如数据被截断）。
 */
static void process_buffer(ActiveRequest* req) {
    char* buf = req->buffer;
    size_t len = req->buffer_len;
    size_t start = 0;

    for (size_t i = 0; i <= len; i++) {
        if (i == len || buf[i] == '\n') {
            if (i > start && buf[i - 1] == '\r') {
                /* 行以 \r\n 结尾，去除 \r */
                buf[i - 1] = '\0';
            } else {
                buf[i] = '\0';
            }
            if (i - start > 0) {
                process_sse_line(req, buf + start, i - start);
            }
            start = i + 1;
        }
    }
    /* 保留未完成的半行数据到缓冲区开头 */
    if (start < len) {
        memmove(buf, buf + start, len - start);
        req->buffer_len = len - start;
    } else {
        req->buffer_len = 0;
    }
}

/* ── libcurl 回调函数 ────────────────────────────────────────────────────── */

/**
 * write_callback — libcurl 数据接收回调
 *
 * 将接收到的数据追加到缓冲区，然后调用 process_buffer 处理。
 * 这是 libcurl 的 CURLOPT_WRITEFUNCTION 回调。
 */
static size_t write_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    ActiveRequest* req = (ActiveRequest*)userdata;
    size_t total = size * nmemb;

    ensure_buf_cap(&req->buffer, &req->buffer_cap, req->buffer_len + total + 1);
    memcpy(req->buffer + req->buffer_len, ptr, total);
    req->buffer_len += total;
    req->buffer[req->buffer_len] = '\0';
    process_buffer(req);  /* 立即处理新数据 */
    return total;
}

/**
 * socket_callback — libcurl socket 状态变化回调
 *
 * 当 curl 需要添加、修改或移除 socket 监听时调用。
 * 将 socket 信息更新到 ApiClient 的 sockets 数组中，供 epoll 使用。
 */
static int socket_callback(CURL* easy, curl_socket_t s, int what, void* userp, void* socketp) {
    ApiClient* client = (ApiClient*)userp;
    (void)easy;


    if (what == CURL_POLL_REMOVE) {
        /* 移除 socket：从跟踪数组中删除对应条目 */
        for (int i = 0; i < client->socket_count; i++) {
            if (client->sockets[i].fd == s) {
                memmove(&client->sockets[i], &client->sockets[i + 1],
                        (size_t)(client->socket_count - i - 1) * sizeof(SocketInfo));
                client->socket_count--;
                break;
            }
        }
        (void)socketp;
    } else {
        /* 添加或更新 socket：根据 what 标志设置 poll 事件 */
        int events = 0;
        if (what == CURL_POLL_IN || what == CURL_POLL_INOUT) events |= POLLIN;
        if (what == CURL_POLL_OUT || what == CURL_POLL_INOUT) events |= POLLOUT;

        bool found = false;
        for (int i = 0; i < client->socket_count; i++) {
            if (client->sockets[i].fd == s) {
                client->sockets[i].events = events;  /* 更新已有 socket */
                found = true;
                break;
            }
        }
        if (!found && client->socket_count < MAX_SOCKETS) {
            /* 新增 socket */
            client->sockets[client->socket_count].fd = s;
            client->sockets[client->socket_count].events = events;
            client->socket_count++;
        }
    }
    return 0;
}

/**
 * timer_callback — libcurl 定时器回调
 *
 * 更新超时时间，供 epoll_wait 使用。
 */
static int timer_callback(CURLM* multi, long timeout_ms, void* userp) {
    ApiClient* client = (ApiClient*)userp;
    (void)multi;
    client->timer_timeout_ms = (timeout_ms < 0) ? -1 : (int)timeout_ms;
    return 0;
}

/* ── 公开 API ────────────────────────────────────────────────────────────── */

/**
 * ApiClient_New — 创建新的 API 客户端
 * @param api_key   OpenAI API 密钥
 * @param endpoint  API 端点 URL（如 https://api.openai.com/v1）
 * @param model     默认模型名称
 * @return  成功返回 ApiClient* 指针，失败返回 NULL
 *
 * 初始化 curl multi 句柄，注册 socket 和 timer 回调，
 * 设置 HTTP 请求头（Content-Type 和 Authorization）。
 */
ApiClient* ApiClient_New(const char* api_key, const char* endpoint, const char* model) {
    ApiClient* client = calloc(1, sizeof(ApiClient));
    if (!client) return NULL;

    client->multi = curl_multi_init();
    if (!client->multi) { free(client); return NULL; }

    /* 注册事件驱动回调，使 curl 与 epoll 集成 */
    curl_multi_setopt(client->multi, CURLMOPT_SOCKETFUNCTION, socket_callback);
    curl_multi_setopt(client->multi, CURLMOPT_SOCKETDATA, client);
    curl_multi_setopt(client->multi, CURLMOPT_TIMERFUNCTION, timer_callback);
    curl_multi_setopt(client->multi, CURLMOPT_TIMERDATA, client);

    client->api_key  = strdup(api_key ? api_key : "");
    client->endpoint = strdup(endpoint ? endpoint : "https://api.openai.com/v1");
    client->model    = strdup(model ? model : "gpt-4o-mini");

    /* 构建 HTTP 请求头 */
    client->headers = curl_slist_append(NULL, "Content-Type: application/json");
    char auth[512];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", client->api_key);
    client->headers = curl_slist_append(client->headers, auth);

    client->timer_timeout_ms = -1;  /* 初始无超时 */
    return client;
}

/**
 * ApiClient_Free — 释放 API 客户端及所有活跃请求
 * @param client  ApiClient 对象
 */
void ApiClient_Free(ApiClient* client) {
    if (!client) return;
    /* 清理所有活跃请求 */
    for (int i = 0; i < client->request_count; i++) {
        ActiveRequest* req = &client->requests[i];
        if (req->easy) {
            curl_multi_remove_handle(client->multi, req->easy);
            curl_easy_cleanup(req->easy);
        }
        free(req->buffer);
        free(req->tool_call_id);
        free(req->tool_name_buf);
        free(req->tool_args_buf);
        free(req->content_buf);
    }
    curl_slist_free_all(client->headers);
    curl_multi_cleanup(client->multi);
    free(client->api_key);
    free(client->endpoint);
    free(client->model);
    free(client);
}

/**
 * ApiClient_SendRequest — 发送异步 API 请求
 * @param client       ApiClient 对象
 * @param request_json 完整的请求 JSON 字符串
 * @param callback     事件回调函数
 * @param user_data    回调函数的用户数据指针
 * @return  请求 ID（>=0），失败返回 -1
 *
 * 创建一个新的 libcurl easy 句柄，配置 URL、请求头、POST 数据、
 * 回调函数和超时时间（120 秒），然后加入 multi 句柄异步执行。
 */
int ApiClient_SendRequest(ApiClient* client, const char* request_json, ApiEventCallback callback, void* user_data) {
    if (client->request_count >= MAX_CONCURRENT_REQUESTS) return -1;  /* 超出并发限制 */

    int slot = client->request_count;
    ActiveRequest* req = &client->requests[slot];

    memset(req, 0, sizeof(ActiveRequest));
    req->id = client->next_req_id++;
    req->callback = callback;
    req->user_data = user_data;

    CURL* easy = curl_easy_init();
    if (!easy) return -1;

    /* 拼接请求 URL：{endpoint}/chat/completions */
    char url[1024];
    snprintf(url, sizeof(url), "%s/chat/completions", client->endpoint);

    curl_easy_setopt(easy, CURLOPT_URL, url);
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, client->headers);
    /* 注意：必须使用 CURLOPT_COPYPOSTFIELDS（curl 复制一份请求体）。
     * CURLOPT_POSTFIELDS 是惰性引用，若调用方在发送完成前释放 request_json，
     * curl 会读取已释放内存，导致请求体损坏。 */
    curl_easy_setopt(easy, CURLOPT_COPYPOSTFIELDS, request_json);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, req);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, req->error_buffer);
    curl_easy_setopt(easy, CURLOPT_PRIVATE, (void*)(intptr_t)req->id);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 120L);  /* 120 秒超时 */


    req->easy = easy;
    curl_multi_add_handle(client->multi, easy);
    client->request_count++;

    return req->id;
}

/**
 * ApiClient_GetPollData — 获取当前所有活跃 socket 的 poll 信息
 * @param client     ApiClient 对象
 * @param[out] fds       输出 pollfd 数组
 * @param max_fds        fds 数组的最大容量
 * @param[out] timeout_ms 输出超时时间（毫秒）
 * @return  实际填充的 socket 数量
 *
 * 将内部维护的 socket 列表转换为 pollfd 格式，供 epoll 使用。
 */
int ApiClient_GetPollData(ApiClient* client, struct pollfd* fds, int max_fds, int* timeout_ms) {
    int n = 0;
    for (int i = 0; i < client->socket_count && n < max_fds; i++) {
        fds[n].fd = client->sockets[i].fd;
        fds[n].events = (short)client->sockets[i].events;
        fds[n].revents = 0;
        n++;
    }
    *timeout_ms = client->timer_timeout_ms;
    return n;
}

/**
 * ApiClient_HandleActivity — 处理 socket 上的 I/O 活动
 * @param client  ApiClient 对象
 * @param fd      socket 文件描述符
 * @param revents epoll 返回的事件标志
 * @return  0 表示成功
 *
 * 将 epoll 事件转换为 curl 的 CURL_CSELECT_* 标志，
 * 调用 curl_multi_socket_action 驱动数据传输。
 * 同时检查传输完成状态，触发相应的回调（Error 或 Done）。
 */
int ApiClient_HandleActivity(ApiClient* client, int fd, int revents) {
    /* 将 epoll 事件转换为 curl socket 动作 */
    int action = 0;
    if (revents & POLLIN)  action |= CURL_CSELECT_IN;
    if (revents & POLLOUT) action |= CURL_CSELECT_OUT;
    if (revents & (POLLERR | POLLHUP)) action |= CURL_CSELECT_ERR;

    curl_multi_socket_action(client->multi, fd, action, &client->running_handles);

    /* 检查已完成的传输 */
    CURLMsg* msg;
    int msgs_left;
    while ((msg = curl_multi_info_read(client->multi, &msgs_left))) {
        if (msg->msg == CURLMSG_DONE) {
            /* 查找对应的请求 */
            for (int i = 0; i < client->request_count; i++) {
                if (client->requests[i].easy == msg->easy_handle) {
                    ActiveRequest* req = &client->requests[i];
                    if (msg->data.result != CURLE_OK) {
                        /* 传输失败：触发 Error 事件 */
                        ApiEvent ev = {
                            .type = ApiEvent_Error,
                            .error_message = req->error_buffer[0] ? req->error_buffer :
                                             (char*)"Unknown network error"
                        };
                        req->callback(&ev, req->user_data);
                    } else if (!req->completed) {
                        /* 传输成功但可能还有未处理的数据 */
                        process_buffer(req);
                        if (!req->completed) {
                            ApiEvent ev = { .type = ApiEvent_Done };
                            req->callback(&ev, req->user_data);
                        }
                    }

                    /* 清理请求槽位：移除 handle、释放缓冲、紧凑化数组 */
                    curl_multi_remove_handle(client->multi, req->easy);
                    curl_easy_cleanup(req->easy);
                    free(req->buffer);
                    free(req->tool_call_id);
                    free(req->tool_name_buf);
                    free(req->tool_args_buf);
                    free(req->content_buf);
                    memset(req, 0, sizeof(ActiveRequest));

                    /* 将后续请求前移，保持数组紧凑 */
                    if (i < client->request_count - 1) {
                        memmove(&client->requests[i], &client->requests[i + 1],
                                (size_t)(client->request_count - i - 1) * sizeof(ActiveRequest));
                    }
                    client->request_count--;
                    break;
                }
            }
        }
    }
    return 0;
}

/**
 * ApiClient_CheckTimeouts — 驱动 libcurl 的超时处理
 * @param client  ApiClient 对象
 *
 * libcurl multi 通过 timer_callback 设置 timer_timeout_ms。
 * 当主循环 epoll_wait 因该超时返回 0 时，必须调用
 * curl_multi_socket_action(CURL_SOCKET_TIMEOUT) 让 curl 执行
 * 内部超时/重试逻辑；否则 SSE 流在无 socket 事件的空闲期会停滞。
 */
void ApiClient_CheckTimeouts(ApiClient* client) {
    if (!client || !client->multi) return;
    if (client->timer_timeout_ms >= 0) {
        curl_multi_socket_action(client->multi, CURL_SOCKET_TIMEOUT, 0,
                                 &client->running_handles);
    }
}