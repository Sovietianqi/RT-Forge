/*
 * RT-Forge — cJSON 辅助封装 fuzz 目标（libFuzzer）
 * 对 JsonHelper 的封装函数进行模糊测试。
 */

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <cjson/cJSON.h>
#include "Util/JsonHelper.h"

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) return 0;
    if (size > 8192) size = 8192;

    char* json = malloc(size + 1);
    memcpy(json, data, size);
    json[size] = '\0';

    cJSON* root = cJSON_Parse(json);
    if (root) {
        const char* s = json_get_string(root, "key", "default");
        int i = json_get_int(root, "num", -1);
        bool b = json_get_bool(root, "flag", false);
        cJSON* arr = json_get_array(root, "list");
        cJSON* obj = json_get_object(root, "sub");
        (void)s; (void)i; (void)b; (void)arr; (void)obj;
        cJSON_Delete(root);
    }

    free(json);
    return 0;
}
