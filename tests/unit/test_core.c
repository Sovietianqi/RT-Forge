/*
 * RT-Forge — 工具库测试：StrBuf / Arena / EventQueue / JsonHelper / Config
 */

#include "../test_util.h"
#include "Util/StrBuf.h"
#include "Util/Arena.h"
#include "Util/EventQueue.h"
#include "Util/JsonHelper.h"
#include "Config/Config.h"
#include <cjson/cJSON.h>

/* —— StrBuf —— */
static int test_strbuf_basic(void) {
    StrBuf* sb = StrBuf_New(16);
    ASSERT_NOT_NULL(sb);
    ASSERT_EQ_INT(sb->len, 0);

    ASSERT_EQ_INT(StrBuf_Append(sb, "hello"), 0);
    ASSERT_EQ_INT(StrBuf_Append(sb, " world"), 0);
    ASSERT_STR_EQ(StrBuf_CStr(sb), "hello world");
    ASSERT_EQ_INT(sb->len, 11);

    StrBuf_Clear(sb);
    ASSERT_EQ_INT(sb->len, 0);
    ASSERT_STR_EQ(StrBuf_CStr(sb), "");

    StrBuf_Free(sb);
    return 0;
}

static int test_strbuf_appendn(void) {
    StrBuf* sb = StrBuf_New(16);
    ASSERT_EQ_INT(StrBuf_AppendN(sb, "abc\0def", 7), 0);
    ASSERT_EQ_INT(sb->len, 7);
    StrBuf_Free(sb);
    return 0;
}

static int test_strbuf_detach(void) {
    StrBuf* sb = StrBuf_New(16);
    StrBuf_Append(sb, "detached");
    char* data = StrBuf_Detach(sb);
    ASSERT_STR_EQ(data, "detached");
    ASSERT_NULL(sb->data);
    ASSERT_EQ_INT(sb->len, 0);
    free(data);
    StrBuf_Free(sb);
    return 0;
}

static int test_strbuf_growth(void) {
    /* 大量追加触发多次扩容 */
    StrBuf* sb = StrBuf_New(16);
    for (int i = 0; i < 1000; i++) {
        ASSERT_EQ_INT(StrBuf_Append(sb, "0123456789"), 0);
    }
    ASSERT_EQ_INT(sb->len, 10000);
    ASSERT_TRUE(sb->cap >= sb->len + 1);
    ASSERT_EQ_INT(sb->data[10000], '\0'); /* 结尾有终止符 */
    StrBuf_Free(sb);
    return 0;
}

/* —— Arena —— */
static int test_arena_alloc_and_reset(void) {
    Arena* arena = Arena_New(4096);
    ASSERT_NOT_NULL(arena);

    void* p1 = Arena_Alloc(arena, 100);
    ASSERT_NOT_NULL(p1);
    memset(p1, 0xAB, 100);

    void* p2 = Arena_Alloc(arena, 200);
    ASSERT_NOT_NULL(p2);

    /* 对齐：第二个分配应从对齐边界开始 */
    ASSERT_TRUE(((size_t)p2 % 8) == 0);

    Arena_Reset(arena);
    void* p3 = Arena_Alloc(arena, 100);
    ASSERT_NOT_NULL(p3);
    /* Reset 后内存被清零 */
    unsigned char* bytes = (unsigned char*)p3;
    for (int i = 0; i < 100; i++) ASSERT_EQ_INT(bytes[i], 0);

    Arena_Free(arena);
    return 0;
}

static int test_arena_oom_returns_null(void) {
    Arena* arena = Arena_New(512);
    ASSERT_NOT_NULL(arena);
    void* p = Arena_Alloc(arena, 1024 * 1024);
    ASSERT_NULL(p);
    Arena_Free(arena);
    return 0;
}

/* —— EventQueue —— */
EVENTQUEUE_DECLARE(IntQueue, int)

static int test_eventqueue_ring(void) {
    IntQueue q;
    ASSERT_TRUE(IntQueue_init(&q, 4));
    ASSERT_TRUE(IntQueue_empty(&q));

    int v;
    ASSERT_FALSE(IntQueue_pop(&q, &v));

    for (int i = 0; i < 4; i++) ASSERT_TRUE(IntQueue_push(&q, &i));
    ASSERT_TRUE(IntQueue_full(&q));
    ASSERT_FALSE(IntQueue_push(&q, &v)); /* 满队列拒绝 */

    /* 弹出并验证环形回绕 */
    ASSERT_TRUE(IntQueue_pop(&q, &v));
    ASSERT_EQ_INT(v, 0);
    int push_val = 99;
    ASSERT_TRUE(IntQueue_push(&q, &push_val));

    ASSERT_TRUE(IntQueue_pop(&q, &v));
    ASSERT_EQ_INT(v, 1);
    ASSERT_TRUE(IntQueue_pop(&q, &v));
    ASSERT_EQ_INT(v, 2);
    ASSERT_TRUE(IntQueue_pop(&q, &v));
    ASSERT_EQ_INT(v, 3);
    ASSERT_TRUE(IntQueue_pop(&q, &v));
    ASSERT_EQ_INT(v, 99);
    ASSERT_TRUE(IntQueue_empty(&q));

    IntQueue_destroy(&q);
    return 0;
}

/* —— JsonHelper —— */
static int test_json_helper(void) {
    cJSON* root = cJSON_Parse("{\"name\":\"rtf\",\"count\":42,\"flag\":true,\"list\":[1,2]}");
    ASSERT_NOT_NULL(root);

    ASSERT_STR_EQ(json_get_string(root, "name", "default"), "rtf");
    ASSERT_STR_EQ(json_get_string(root, "missing", "default"), "default");
    ASSERT_EQ_INT(json_get_int(root, "count", -1), 42);
    ASSERT_EQ_INT(json_get_int(root, "missing", -1), -1);
    ASSERT_TRUE(json_get_bool(root, "flag", false));
    ASSERT_FALSE(json_get_bool(root, "missing", false));

    cJSON* arr = json_get_array(root, "list");
    ASSERT_NOT_NULL(arr);
    ASSERT_EQ_INT(cJSON_GetArraySize(arr), 2);
    ASSERT_NULL(json_get_array(root, "missing"));
    /* 类型不匹配：数组字段用 get_object 获取应返回 NULL */
    ASSERT_NULL(json_get_object(root, "list"));
    ASSERT_NULL(json_get_object(root, "missing"));

    cJSON_Delete(root);
    return 0;
}

/* —— Config —— */
static int test_config_defaults(void) {
    Config* c = Config_New();
    ASSERT_NOT_NULL(c);
    ASSERT_STR_EQ(c->model, "gpt-4o-mini");
    ASSERT_EQ_INT(c->trust_level, 0);
    ASSERT_EQ_INT(c->timeout_sec, 120);
    ASSERT_FALSE(c->no_stream);
    Config_Free(c);
    return 0;
}

static int test_config_save_load_roundtrip(void) {
    char* dir = test_mkdtemp("rtf_cfg_test");
    if (!dir) return 1;

    Config* c = Config_New();
    free(c->model); c->model = strdup("gpt-4o");
    c->trust_level = 2;
    c->build_enabled = true;
    c->no_stream = true;
    c->timeout_sec = 60;
    ASSERT_EQ_INT(Config_Save(c, dir), RTF_OK);
    Config_Free(c);

    Config* loaded = Config_Load(dir);
    ASSERT_NOT_NULL(loaded);
    ASSERT_STR_EQ(loaded->model, "gpt-4o");
    ASSERT_EQ_INT(loaded->trust_level, 2);
    ASSERT_TRUE(loaded->build_enabled);
    ASSERT_TRUE(loaded->no_stream);
    ASSERT_EQ_INT(loaded->timeout_sec, 60);
    Config_Free(loaded);

    test_rmrf(dir);
    free(dir);
    return 0;
}

static int test_config_load_missing_dir_uses_defaults(void) {
    Config* c = Config_Load("/nonexistent/project");
    ASSERT_NOT_NULL(c);
    ASSERT_STR_EQ(c->model, "gpt-4o-mini");
    Config_Free(c);
    return 0;
}

int main(void) {
    TestCase cases[] = {
        TEST_CASE(test_strbuf_basic),
        TEST_CASE(test_strbuf_appendn),
        TEST_CASE(test_strbuf_detach),
        TEST_CASE(test_strbuf_growth),
        TEST_CASE(test_arena_alloc_and_reset),
        TEST_CASE(test_arena_oom_returns_null),
        TEST_CASE(test_eventqueue_ring),
        TEST_CASE(test_json_helper),
        TEST_CASE(test_config_defaults),
        TEST_CASE(test_config_save_load_roundtrip),
        TEST_CASE(test_config_load_missing_dir_uses_defaults),
    };
    return RUN_TESTS("core", cases);
}
