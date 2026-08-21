/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 非阻塞HTTP/SSE客户端接口
 */

#ifndef RTF_APICLIENT_H
#define RTF_APICLIENT_H

#include "Common.h"
#include <curl/curl.h>
#include <poll.h>

/* 最大并发请求数 */
#define MAX_CONCURRENT_REQUESTS 4
/* 最大可监控socket数 */
#define MAX_SOCKETS 32

/* Socket信息结构体：用于poll多路复用 */
typedef struct {
    int  fd;       /* 文件描述符 */
    int  events;   /* 监听的事件类型 */
} SocketInfo;

/* 活跃请求结构体：封装单个HTTP请求的完整状态 */
typedef struct {
    CURL*            easy;              /* cURL easy句柄 */
    char*            buffer;            /* 响应数据缓冲区 */
    size_t           buffer_len;        /* 缓冲区已用长度 */
    size_t           buffer_cap;        /* 缓冲区容量 */
    ApiEventCallback callback;          /* 事件回调函数 */
    void*            user_data;         /* 用户自定义数据 */
    int              id;                /* 请求唯一ID */
    char             error_buffer[CURL_ERROR_SIZE]; /* cURL错误消息缓冲区 */
    bool             completed;         /* 请求是否已完成 */
    bool             in_tool_call;      /* 当前是否正在解析工具调用 */
    char*            tool_call_id;      /* 工具调用ID */
    char*            tool_name_buf;     /* 工具名称缓冲区 */
    size_t           tool_name_len;     /* 工具名称长度 */
    size_t           tool_name_cap;     /* 工具名称缓冲区容量 */
    char*            tool_args_buf;     /* 工具参数缓冲区 */
    size_t           tool_args_len;     /* 工具参数长度 */
    size_t           tool_args_cap;     /* 工具参数缓冲区容量 */
    char*            content_buf;       /* 内容缓冲区 */
    size_t           content_len;       /* 内容长度 */
    size_t           content_cap;       /* 内容缓冲区容量 */
} ActiveRequest;

/* API客户端结构体：管理多个并发HTTP请求 */
struct ApiClient {
    CURLM*          multi;                              /* cURL multi句柄 */
    struct curl_slist* headers;                         /* 通用HTTP请求头 */
    char*           api_key;                            /* API密钥 */
    char*           endpoint;                           /* API端点地址 */
    char*           model;                              /* 模型名称 */
    ActiveRequest   requests[MAX_CONCURRENT_REQUESTS];  /* 活跃请求数组 */
    int             request_count;                      /* 当前活跃请求数 */
    int             next_req_id;                        /* 下一个请求ID */
    SocketInfo      sockets[MAX_SOCKETS];               /* 可监控socket列表 */
    int             socket_count;                       /* 当前socket数量 */
    int             running_handles;                    /* 运行中的curl句柄数 */
    int             timer_timeout_ms;                   /* 定时器超时时间（毫秒） */
};

/* 创建API客户端 */
ApiClient* ApiClient_New(const char* api_key, const char* endpoint, const char* model);
/* 释放API客户端资源 */
void       ApiClient_Free(ApiClient* client);
/* 发送异步请求，通过回调函数返回事件 */
int        ApiClient_SendRequest(ApiClient* client, const char* request_json, ApiEventCallback callback, void* user_data);
/* 获取poll所需的数据，用于事件循环集成 */
int        ApiClient_GetPollData(ApiClient* client, struct pollfd* fds, int max_fds, int* timeout_ms);
/* 处理socket上的活动事件 */
int        ApiClient_HandleActivity(ApiClient* client, int fd, int revents);
/* 检查并处理超时请求 */
void       ApiClient_CheckTimeouts(ApiClient* client);

#endif /* RTF_APICLIENT_H */