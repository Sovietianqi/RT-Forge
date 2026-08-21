/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * cJSON辅助函数实现
 * 提供对 cJSON 库的类型安全封装，支持从 JSON 对象中读取字符串、
 * 整数、布尔值、数组和子对象，并在键不存在或类型不匹配时返回默认值。
 */

#include "Util/JsonHelper.h"

/**
 * json_get_string — 从 JSON 对象中安全获取字符串值
 * @param obj         cJSON 对象指针
 * @param key         要查找的键名
 * @param default_val 键不存在或类型不匹配时返回的默认值
 * @return  对应的字符串值，或 default_val
 *
 * 当 obj 或 key 为 NULL、键不存在、或值不是字符串类型时返回 default_val。
 */
const char* json_get_string(cJSON* obj, const char* key, const char* default_val) {
    if (!obj || !key) return default_val;
    cJSON* item = cJSON_GetObjectItem(obj, key);
    if (!item || !cJSON_IsString(item)) return default_val;
    return item->valuestring;
}

/**
 * json_get_int — 从 JSON 对象中安全获取整数值
 * @param obj         cJSON 对象指针
 * @param key         要查找的键名
 * @param default_val 键不存在或类型不匹配时返回的默认值
 * @return  对应的整数值，或 default_val
 *
 * 当 obj 或 key 为 NULL、键不存在、或值不是数字类型时返回 default_val。
 */
int json_get_int(cJSON* obj, const char* key, int default_val) {
    if (!obj || !key) return default_val;
    cJSON* item = cJSON_GetObjectItem(obj, key);
    if (!item || !cJSON_IsNumber(item)) return default_val;
    return item->valueint;
}

/**
 * json_get_bool — 从 JSON 对象中安全获取布尔值
 * @param obj         cJSON 对象指针
 * @param key         要查找的键名
 * @param default_val 键不存在或类型不匹配时返回的默认值
 * @return  对应的布尔值，或 default_val
 *
 * 同时兼容 JSON 布尔类型和数字类型（非零即为 true）。
 * 当 obj 或 key 为 NULL、键不存在时返回 default_val。
 */
bool json_get_bool(cJSON* obj, const char* key, bool default_val) {
    if (!obj || !key) return default_val;
    cJSON* item = cJSON_GetObjectItem(obj, key);
    if (!item) return default_val;
    if (cJSON_IsBool(item)) return cJSON_IsTrue(item);  /* 标准布尔类型 */
    if (cJSON_IsNumber(item)) return item->valueint != 0;  /* 数字类型兼容：非零为 true */
    return default_val;
}

/**
 * json_get_array — 从 JSON 对象中安全获取数组
 * @param obj  cJSON 对象指针
 * @param key  要查找的键名
 * @return  对应的 cJSON 数组指针，或 NULL
 *
 * 当 obj 或 key 为 NULL、键不存在、或值不是数组类型时返回 NULL。
 * 返回的指针归 cJSON 内部管理，调用方不应释放。
 */
cJSON* json_get_array(cJSON* obj, const char* key) {
    if (!obj || !key) return NULL;
    cJSON* item = cJSON_GetObjectItem(obj, key);
    return (item && cJSON_IsArray(item)) ? item : NULL;
}

/**
 * json_get_object — 从 JSON 对象中安全获取子对象
 * @param obj  cJSON 对象指针
 * @param key  要查找的键名
 * @return  对应的 cJSON 子对象指针，或 NULL
 *
 * 当 obj 或 key 为 NULL、键不存在、或值不是对象类型时返回 NULL。
 * 返回的指针归 cJSON 内部管理，调用方不应释放。
 */
cJSON* json_get_object(cJSON* obj, const char* key) {
    if (!obj || !key) return NULL;
    cJSON* item = cJSON_GetObjectItem(obj, key);
    return (item && cJSON_IsObject(item)) ? item : NULL;
}