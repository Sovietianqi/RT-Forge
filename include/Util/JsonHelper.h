/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * cJSON安全访问封装
 */

#ifndef RTF_JSONHELPER_H
#define RTF_JSONHELPER_H

#include <cjson/cJSON.h>
#include <stdbool.h>

/* 安全获取JSON字符串字段，若不存在则返回默认值 */
const char* json_get_string(cJSON* obj, const char* key, const char* default_val);
/* 安全获取JSON整数字段，若不存在则返回默认值 */
int         json_get_int(cJSON* obj, const char* key, int default_val);
/* 安全获取JSON布尔字段，若不存在则返回默认值 */
bool        json_get_bool(cJSON* obj, const char* key, bool default_val);
/* 安全获取JSON数组字段 */
cJSON*      json_get_array(cJSON* obj, const char* key);
/* 安全获取JSON对象字段 */
cJSON*      json_get_object(cJSON* obj, const char* key);

#endif /* RTF_JSONHELPER_H */