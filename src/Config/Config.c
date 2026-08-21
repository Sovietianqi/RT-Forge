/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * JSON配置加载/保存完整实现
 * 提供项目配置的创建、从JSON文件加载、保存到JSON文件以及释放功能。
 * 支持从环境变量读取默认值，配置文件路径为 .rt-forge/config.json。
 */

#include "Config/Config.h"
#include "Config/Defaults.h"
#include "Util/JsonHelper.h"
#include <cjson/cJSON.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/**
 * Config_New — 创建配置对象，从环境变量读取默认值
 * @return  成功返回 Config* 指针，失败返回 NULL
 *
 * 分配并初始化一个 Config 结构体。优先从环境变量 OPENAI_API_KEY、
 * OPENAI_API_BASE、OPENAI_MODEL 读取配置，未设置时使用 DEFAULT_* 宏定义的默认值。
 * 其余字段（超时时间、最大输出字节数、信任级别等）均使用默认值。
 */
Config* Config_New(void) {
    Config* c = calloc(1, sizeof(Config));
    if (!c) return NULL;

    /* 从环境变量读取 API Key，未设置时为空字符串 */
    const char* env_key = getenv("OPENAI_API_KEY");
    c->api_key = env_key ? strdup(env_key) : strdup("");

    /* 从环境变量读取 API 端点，未设置时使用默认端点 */
    const char* env_base = getenv("OPENAI_API_BASE");
    c->endpoint = env_base ? strdup(env_base) : strdup(DEFAULT_API_ENDPOINT);

    /* 从环境变量读取模型名称，未设置时使用默认模型 */
    const char* env_model = getenv("OPENAI_MODEL");
    c->model = env_model ? strdup(env_model) : strdup(DEFAULT_MODEL);

    c->timeout_sec      = DEFAULT_TIMEOUT_SEC;
    c->max_output_bytes = DEFAULT_MAX_OUTPUT_BYTES;
    c->trust_level      = DEFAULT_TRUST_LEVEL;
    c->no_stream        = false;
    c->build_enabled    = false;
    c->enabled_tools    = NULL;
    c->disabled_tools   = NULL;
    c->enabled_tools_count  = 0;
    c->disabled_tools_count = 0;

    return c;
}

/**
 * Config_Load — 从项目根目录下的 .rt-forge/config.json 加载配置
 * @param project_root  项目根目录路径
 * @return  成功返回 Config* 指针，失败或无配置文件时返回默认配置
 *
 * 先调用 Config_New() 创建默认配置，再尝试读取 JSON 配置文件。
 * 文件不存在或解析失败时，返回默认配置（不会报错）。
 * 文件大小限制为 1MB，超出则忽略。
 * 支持读取的字段：api_key、endpoint、model、timeout_sec、
 * max_output_bytes、trust_level、no_stream、build_enabled、
 * enabled_tools 数组、disabled_tools 数组。
 */
Config* Config_Load(const char* project_root) {
    Config* c = Config_New();
    if (!c) return NULL;

    /* 拼接配置文件路径：{project_root}/.rt-forge/config.json */
    char path[RTF_MAX_PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s/%s", project_root, RTF_PROJECT_META_DIR, RTF_CONFIG_FILE);

    FILE* f = fopen(path, "r");
    if (!f) return c; /* 配置文件不存在，使用默认配置 */

    /* 获取文件大小 */
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 1048576) { fclose(f); return c; } /* 文件为空或超过 1MB，忽略 */

    /* 读取文件内容到缓冲区 */
    char* buf = malloc((size_t)len + 1);
    if (!buf) { fclose(f); return c; }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return c; /* 读取不完整，使用默认配置 */
    }
    buf[len] = '\0';
    fclose(f);

    /* 解析 JSON */
    cJSON* root = cJSON_Parse(buf);
    free(buf);
    if (!root) return c; /* JSON 解析失败，使用默认配置 */

    /* 读取字符串字段：仅当配置值非空时才覆盖默认值 */
    const char* s = json_get_string(root, "api_key", NULL);
    if (s && s[0]) { free(c->api_key); c->api_key = strdup(s); }

    s = json_get_string(root, "endpoint", NULL);
    if (s && s[0]) { free(c->endpoint); c->endpoint = strdup(s); }

    s = json_get_string(root, "model", NULL);
    if (s && s[0]) { free(c->model); c->model = strdup(s); }

    /* 读取数值和布尔字段 */
    c->timeout_sec      = json_get_int(root, "timeout_sec", c->timeout_sec);
    c->max_output_bytes = json_get_int(root, "max_output_bytes", c->max_output_bytes);
    c->trust_level      = json_get_int(root, "trust_level", c->trust_level);
    c->no_stream        = json_get_bool(root, "no_stream", c->no_stream);
    c->build_enabled    = json_get_bool(root, "build_enabled", c->build_enabled);

    /* 解析 enabled_tools 数组：遍历 JSON 数组，依次复制每个字符串 */
    cJSON* arr = json_get_array(root, "enabled_tools");
    if (arr) {
        int n = cJSON_GetArraySize(arr);
        c->enabled_tools = calloc((size_t)n, sizeof(char*));
        if (c->enabled_tools) {
            for (int i = 0; i < n; i++) {
                cJSON* item = cJSON_GetArrayItem(arr, i);
                if (cJSON_IsString(item)) {
                    c->enabled_tools[i] = strdup(item->valuestring);
                }
            }
            c->enabled_tools_count = n;
        }
    }

    /* 解析 disabled_tools 数组：逻辑与 enabled_tools 相同 */
    arr = json_get_array(root, "disabled_tools");
    if (arr) {
        int n = cJSON_GetArraySize(arr);
        c->disabled_tools = calloc((size_t)n, sizeof(char*));
        if (c->disabled_tools) {
            for (int i = 0; i < n; i++) {
                cJSON* item = cJSON_GetArrayItem(arr, i);
                if (cJSON_IsString(item)) {
                    c->disabled_tools[i] = strdup(item->valuestring);
                }
            }
            c->disabled_tools_count = n;
        }
    }

    cJSON_Delete(root);
    return c;
}

/**
 * Config_Save — 将配置保存到 .rt-forge/config.json
 * @param config       要保存的配置对象
 * @param project_root 项目根目录路径
 * @return  RTF_OK 表示成功，RTF_ERR_GENERIC 或 RTF_ERR_IO 表示失败
 *
 * 将 Config 结构体的所有字段序列化为 JSON 并写入文件。
 * 如果 .rt-forge 目录不存在则自动创建（权限 0700）。
 */
int Config_Save(const Config* config, const char* project_root) {
    if (!config || !project_root) return RTF_ERR_GENERIC;

    /* 创建元数据目录（如 .rt-forge），权限 0700 */
    char meta_path[RTF_MAX_PATH_LEN];
    snprintf(meta_path, sizeof(meta_path), "%s/%s", project_root, RTF_PROJECT_META_DIR);
    mkdir(meta_path, 0700);

    /* 构建 JSON 对象 */
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "api_key", config->api_key ? config->api_key : "");
    cJSON_AddStringToObject(root, "endpoint", config->endpoint ? config->endpoint : "");
    cJSON_AddStringToObject(root, "model", config->model ? config->model : "");
    cJSON_AddNumberToObject(root, "timeout_sec", config->timeout_sec);
    cJSON_AddNumberToObject(root, "max_output_bytes", config->max_output_bytes);
    cJSON_AddNumberToObject(root, "trust_level", config->trust_level);
    cJSON_AddBoolToObject(root, "no_stream", config->no_stream);
    cJSON_AddBoolToObject(root, "build_enabled", config->build_enabled);

    /* 序列化 enabled_tools 数组 */
    cJSON* arr = cJSON_AddArrayToObject(root, "enabled_tools");
    for (int i = 0; i < config->enabled_tools_count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(config->enabled_tools[i]));
    }

    /* 序列化 disabled_tools 数组 */
    arr = cJSON_AddArrayToObject(root, "disabled_tools");
    for (int i = 0; i < config->disabled_tools_count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(config->disabled_tools[i]));
    }

    /* 将 JSON 对象格式化为字符串 */
    char* json_str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_str) return RTF_ERR_MEMORY;

    /* 拼接输出文件路径并写入 */
    char path[RTF_MAX_PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s/%s", project_root, RTF_PROJECT_META_DIR, RTF_CONFIG_FILE);

    FILE* f = fopen(path, "w");
    if (!f) { free(json_str); return RTF_ERR_IO; }
    fputs(json_str, f);
    fclose(f);
    free(json_str);
    return RTF_OK;
}

/**
 * Config_Free — 释放 Config 对象及其所有动态分配的内存
 * @param config  要释放的 Config 对象
 *
 * 包括 API Key、端点、模型名称、enabled_tools 和 disabled_tools 数组中的字符串。
 */
void Config_Free(Config* config) {
    if (!config) return;
    free(config->api_key);
    free(config->endpoint);
    free(config->model);
    for (int i = 0; i < config->enabled_tools_count; i++) free(config->enabled_tools[i]);
    free(config->enabled_tools);
    for (int i = 0; i < config->disabled_tools_count; i++) free(config->disabled_tools[i]);
    free(config->disabled_tools);
    free(config);
}

/* ── 便捷访问器 ──────────────────────────────────────────────────────────── */

/**
 * Config_GetString — 根据键名获取字符串配置值
 * @param config      配置对象
 * @param key         键名（"api_key"、"endpoint"、"model"）
 * @param default_val 键名不存在时返回的默认值
 * @return  对应的字符串值，或 default_val
 */
const char* Config_GetString(const Config* config, const char* key, const char* default_val) {
    if (!config || !key) return default_val;
    if (strcmp(key, "api_key") == 0)  return config->api_key;
    if (strcmp(key, "endpoint") == 0) return config->endpoint;
    if (strcmp(key, "model") == 0)    return config->model;
    return default_val;
}

/**
 * Config_GetInt — 根据键名获取整数配置值
 * @param config      配置对象
 * @param key         键名（"timeout_sec"、"max_output_bytes"、"trust_level"）
 * @param default_val 键名不存在时返回的默认值
 * @return  对应的整数值，或 default_val
 */
int Config_GetInt(const Config* config, const char* key, int default_val) {
    if (!config || !key) return default_val;
    if (strcmp(key, "timeout_sec") == 0)      return config->timeout_sec;
    if (strcmp(key, "max_output_bytes") == 0) return config->max_output_bytes;
    if (strcmp(key, "trust_level") == 0)      return config->trust_level;
    return default_val;
}

/**
 * Config_GetBool — 根据键名获取布尔配置值
 * @param config      配置对象
 * @param key         键名（"no_stream"、"build_enabled"）
 * @param default_val 键名不存在时返回的默认值
 * @return  对应的布尔值，或 default_val
 */
bool Config_GetBool(const Config* config, const char* key, bool default_val) {
    if (!config || !key) return default_val;
    if (strcmp(key, "no_stream") == 0)     return config->no_stream;
    if (strcmp(key, "build_enabled") == 0) return config->build_enabled;
    return default_val;
}