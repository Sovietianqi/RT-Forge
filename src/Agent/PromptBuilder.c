/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 提示构建、工具声明JSON生成
 * 负责构建发送给 AI 模型的完整请求 JSON，包括系统提示、
 * 工具声明、对话历史（含早期消息摘要）和流式输出配置。
 */

#include "Agent/PromptBuilder.h"
#include "ToolRegistry.h"
#include <cjson/cJSON.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/** 系统提示模板，%s 依次替换为项目根目录和工具声明（宏定义以保证 printf 格式检查） */
#define SYSTEM_PROMPT_TEMPLATE \
    "You are RT-Forge, an AI coding assistant running in a secure sandbox.\n" \
    "Project root: %s\n" \
    "You have access to the following tools:\n" \
    "%s\n" \
    "Always use the tools to interact with the project files. Be precise and helpful."

/**
 * generate_tool_declarations — 生成工具声明的 JSON 字符串
 * @param tools      工具定义数组
 * @param tool_count 工具数量
 * @return  JSON 字符串（调用方负责释放），失败返回 NULL
 *
 * 将 ToolDef 数组转换为 OpenAI 兼容的工具声明 JSON 数组格式。
 * 每个工具包含 type、function.name、function.description 和
 * function.parameters（如果提供了 parameters_json）。
 */
static char* generate_tool_declarations(ToolDef* tools, int tool_count) {
    cJSON* arr = cJSON_CreateArray();
    for (int i = 0; i < tool_count; i++) {
        cJSON* tool = cJSON_CreateObject();
        cJSON_AddStringToObject(tool, "type", "function");
        cJSON* func = cJSON_CreateObject();
        cJSON_AddStringToObject(func, "name", tools[i].name);
        cJSON_AddStringToObject(func, "description", tools[i].description);
        /* 如果工具提供了参数 JSON Schema，则解析并添加到 function 对象中 */
        if (tools[i].parameters_json) {
            cJSON* params = cJSON_Parse(tools[i].parameters_json);
            if (params) {
                cJSON_AddItemToObject(func, "parameters", params);
            }
        }
        cJSON_AddItemToObject(tool, "function", func);
        cJSON_AddItemToArray(arr, tool);
    }
    char* result = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return result;
}

/**
 * generate_summary — 生成早期对话的摘要文本
 * @param msgs   消息数组
 * @param start  摘要起始索引（含）
 * @param end    摘要结束索引（不含）
 * @return  摘要字符串（调用方负责释放），失败返回 NULL
 *
 * 对早期消息（超过最近 3 轮对话的部分）生成一个简短的文字摘要，
 * 用于替代完整历史，节省 token 消耗。
 */
static char* generate_summary(Message* msgs, int start, int end) {
    size_t total_chars = 0;
    for (int i = start; i < end; i++) {
        total_chars += strlen(msgs[i].content);
    }
    char* summary = malloc(512);
    if (!summary) return NULL;
    snprintf(summary, 512,
        "[Earlier conversation summary: %d messages, approximately %zu characters. "
        "The user and assistant have been working on the project.]",
        end - start, total_chars);
    return summary;
}

/**
 * PromptBuilder_New — 创建提示构建器
 * @param project_root  项目根目录路径
 * @param config        配置对象
 * @return  成功返回 PromptBuilder* 指针，失败返回 NULL
 *
 * 初始化时获取启用的工具列表和系统提示模板。
 */
PromptBuilder* PromptBuilder_New(const char* project_root, Config* config) {
    PromptBuilder* pb = calloc(1, sizeof(PromptBuilder));
    if (!pb) return NULL;

    pb->project_root = strdup(project_root);
    if (!pb->project_root) { free(pb); return NULL; }

    pb->config = config;
    pb->tools = ToolRegistry_GetEnabledTools(config, &pb->tool_count);
    pb->system_prompt_template = strdup(SYSTEM_PROMPT_TEMPLATE);
    return pb;
}

/**
 * PromptBuilder_Free — 释放提示构建器
 * @param pb  PromptBuilder 对象
 */
void PromptBuilder_Free(PromptBuilder* pb) {
    if (!pb) return;
    free(pb->project_root);
    free(pb->system_prompt_template);
    if (pb->tools) ToolRegistry_FreeTools(pb->tools, pb->tool_count);
    free(pb);
}

/**
 * PromptBuilder_BuildRequest — 构建完整的 API 请求 JSON
 * @param pb       PromptBuilder 对象
 * @param session  当前会话对象
 * @return  JSON 请求字符串（调用方负责释放），失败返回 NULL
 *
 * 构建流程：
 * 1. 生成工具声明 JSON
 * 2. 构建系统提示消息（替换模板中的占位符）
 * 3. 构建消息数组：系统消息 + 对话历史（最近 3 轮 + 早期摘要）
 * 4. 构建工具定义数组
 * 5. 组装最终请求 JSON（model、messages、tools、stream）
 */
char* PromptBuilder_BuildRequest(PromptBuilder* pb, Session* session) {
    if (!pb || !session) return NULL;

    /* 步骤 1：生成工具声明 JSON */
    char* tool_declarations = generate_tool_declarations(pb->tools, pb->tool_count);

    /* 步骤 2：构建系统提示（模板为编译期常量，使用字面量以保证格式检查） */
    char system_prompt[16384];
    snprintf(system_prompt, sizeof(system_prompt),
             SYSTEM_PROMPT_TEMPLATE, pb->project_root,
             tool_declarations ? tool_declarations : "");
    free(tool_declarations);

    /* 步骤 3：构建 messages 数组 */
    cJSON* messages = cJSON_CreateArray();

    /* 3a. 添加系统消息 */
    cJSON* sys_msg = cJSON_CreateObject();
    cJSON_AddStringToObject(sys_msg, "role", "system");
    cJSON_AddStringToObject(sys_msg, "content", system_prompt);
    cJSON_AddItemToArray(messages, sys_msg);

    /* 3b. 构建对话历史 */
    Message* msgs = NULL;
    int msg_count = 0;
    Session_GetMessages(session, &msgs, &msg_count);

    bool summarized = false;
    for (int i = 0; i < msg_count; i++) {
        /* 对超过 6 条消息的早期部分，生成摘要（仅插入一次） */
        if (i < msg_count - 6 && !summarized) {
            char* summary = generate_summary(msgs, 0, msg_count - 6);
            if (summary) {
                cJSON* sum_obj = cJSON_CreateObject();
                cJSON_AddStringToObject(sum_obj, "role", "system");
                cJSON_AddStringToObject(sum_obj, "content", summary);
                cJSON_AddItemToArray(messages, sum_obj);
                free(summary);
            }
            summarized = true;  /* 确保摘要只插入一次 */
        }
        /* 保留最近 6 条消息（即最近 3 轮对话） */
        if (i >= msg_count - 6) {
            cJSON* msg_obj = cJSON_CreateObject();

            if (msgs[i].is_tool_call) {
                /* assistant 工具调用消息：content 中存储的是 tool_calls JSON 数组，
                 * 需要还原为结构化字段以符合 OpenAI 工具调用协议 */
                cJSON_AddStringToObject(msg_obj, "role", "assistant");
                cJSON_AddNullToObject(msg_obj, "content");
                cJSON* tc_arr = cJSON_Parse(msgs[i].content);
                if (tc_arr && cJSON_IsArray(tc_arr)) {
                    cJSON_AddItemToObject(msg_obj, "tool_calls", tc_arr);
                } else {
                    if (tc_arr) cJSON_Delete(tc_arr);
                    cJSON_AddStringToObject(msg_obj, "tool_calls", msgs[i].content);
                }
            } else if (strcmp(msgs[i].role, "tool") == 0 && msgs[i].tool_call_id) {
                /* tool 结果消息：带 tool_call_id，符合 OpenAI 协议 */
                cJSON_AddStringToObject(msg_obj, "role", "tool");
                cJSON_AddStringToObject(msg_obj, "tool_call_id", msgs[i].tool_call_id);
                cJSON_AddStringToObject(msg_obj, "content", msgs[i].content);
            } else {
                /* 普通消息 */
                cJSON_AddStringToObject(msg_obj, "role", msgs[i].role);
                cJSON_AddStringToObject(msg_obj, "content", msgs[i].content);
            }
            cJSON_AddItemToArray(messages, msg_obj);
        }
    }

    if (msgs) Session_FreeMessages(session, msgs, msg_count);

    /* 步骤 4：构建 tools 数组（工具定义） */
    cJSON* tools_arr = cJSON_CreateArray();
    for (int i = 0; i < pb->tool_count; i++) {
        cJSON* tool = cJSON_CreateObject();
        cJSON_AddStringToObject(tool, "type", "function");
        cJSON* func = cJSON_CreateObject();
        cJSON_AddStringToObject(func, "name", pb->tools[i].name);
        cJSON_AddStringToObject(func, "description", pb->tools[i].description);
        if (pb->tools[i].parameters_json) {
            cJSON* params = cJSON_Parse(pb->tools[i].parameters_json);
            if (params) {
                cJSON_AddItemToObject(func, "parameters", params);
            }
        }
        cJSON_AddItemToObject(tool, "function", func);
        cJSON_AddItemToArray(tools_arr, tool);
    }

    /* 步骤 5：组装最终请求 JSON */
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", pb->config->model ? pb->config->model : "gpt-4o-mini");
    cJSON_AddItemToObject(root, "messages", messages);
    cJSON_AddItemToObject(root, "tools", tools_arr);
    cJSON_AddBoolToObject(root, "stream", !pb->config->no_stream);  /* 根据配置决定是否启用流式输出 */

    char* request_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return request_str;
}