/*
 * RT-Forge — 数据库测试：StateStore
 * 覆盖：session/message 持久化、工具调用消息协议、备份记录、
 *      待审查操作、v1→v2 迁移
 */

#include "../test_util.h"
#include "DB/StateStore.h"
#include "DB/Schema.h"

static char* g_db_path = NULL;
static StateStore* g_store = NULL;

static int setup(void) {
    if (g_store) return 0;
    char* dir = test_mkdtemp("rtf_db_test");
    if (!dir) return 1;
    g_db_path = malloc(1024);
    snprintf(g_db_path, 1024, "%s/test.db", dir);
    free(dir);
    g_store = StateStore_Open(g_db_path);
    return g_store ? 0 : 1;
}

static void teardown(void) {
    if (g_store) StateStore_Close(g_store);
    g_store = NULL;
    if (g_db_path) {
        /* 删除 db 及其 WAL/SHM 文件 */
        char wal[1200], shm[1200];
        snprintf(wal, sizeof(wal), "%s-wal", g_db_path);
        snprintf(shm, sizeof(shm), "%s-shm", g_db_path);
        unlink(g_db_path); unlink(wal); unlink(shm);
        free(g_db_path);
        g_db_path = NULL;
    }
}

/* —— Session 与消息 —— */
static int test_insert_session_and_messages(void) {
    setup();
    const char* sid = "11111111-2222-4333-8444-555555555555";
    ASSERT_EQ_INT(StateStore_InsertSession(g_store, sid, 1000), RTF_OK);

    ASSERT_EQ_INT(StateStore_SaveMessage(g_store, sid, "user", "hello", 5), RTF_OK);
    ASSERT_EQ_INT(StateStore_SaveMessage(g_store, sid, "assistant", "hi there", 5), RTF_OK);

    Message* msgs = NULL;
    int count = 0;
    ASSERT_EQ_INT(StateStore_GetMessages(g_store, sid, &msgs, &count), RTF_OK);
    ASSERT_EQ_INT(count, 2);
    ASSERT_STR_EQ(msgs[0].role, "user");
    ASSERT_STR_EQ(msgs[0].content, "hello");
    ASSERT_STR_EQ(msgs[1].role, "assistant");
    ASSERT_STR_EQ(msgs[1].content, "hi there");
    StateStore_FreeMessages(msgs, count);
    return 0;
}

static int test_tool_call_message_protocol(void) {
    setup();
    const char* sid = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
    StateStore_InsertSession(g_store, sid, 1000);

    /* assistant tool_calls 消息 */
    ASSERT_EQ_INT(StateStore_SaveMessageEx(g_store, sid, "assistant",
                    "[{\"id\":\"call_1\",\"type\":\"function\"}]", 5, NULL, true), RTF_OK);
    /* tool 结果消息 */
    ASSERT_EQ_INT(StateStore_SaveMessageEx(g_store, sid, "tool",
                    "result content", 5, "call_1", false), RTF_OK);

    Message* msgs = NULL;
    int count = 0;
    StateStore_GetMessages(g_store, sid, &msgs, &count);
    ASSERT_EQ_INT(count, 2);
    ASSERT_TRUE(msgs[0].is_tool_call);
    ASSERT_STR_EQ(msgs[1].tool_call_id, "call_1");
    ASSERT_FALSE(msgs[1].is_tool_call);
    StateStore_FreeMessages(msgs, count);
    return 0;
}

/* —— 备份记录 —— */
static int test_backup_crud(void) {
    setup();
    ASSERT_EQ_INT(StateStore_SaveBackup(g_store, "/proj/a.c", "/proj/.rt-forge/backups/a.c.123", 123), RTF_OK);

    BackupRecord* recs = NULL;
    int count = 0;
    ASSERT_EQ_INT(StateStore_GetBackups(g_store, &recs, &count), RTF_OK);
    ASSERT_EQ_INT(count, 1);
    ASSERT_STR_EQ(recs[0].original_path, "/proj/a.c");
    ASSERT_STR_EQ(recs[0].backup_path, "/proj/.rt-forge/backups/a.c.123");
    StateStore_FreeBackups(recs, count);

    /* 删除记录 */
    ASSERT_EQ_INT(StateStore_DeleteBackup(g_store, "/proj/.rt-forge/backups/a.c.123"), RTF_OK);
    StateStore_GetBackups(g_store, &recs, &count);
    ASSERT_EQ_INT(count, 0);
    StateStore_FreeBackups(recs, count);
    return 0;
}

/* —— 待审查操作 —— */
static int test_pending_ops_crud(void) {
    setup();
    ASSERT_EQ_INT(StateStore_InsertPendingOp(g_store, "s1", "write_file",
                    "{\"file_path\":\"a.c\"}", "/tmp/staged", "/proj/a.c", 2), RTF_OK);
    ASSERT_EQ_INT(StateStore_InsertPendingOp(g_store, "s2", "run_command",
                    "{\"command\":\"ls\"}", NULL, NULL, 1), RTF_OK);

    PendingOperation* ops = NULL;
    int count = 0;
    ASSERT_EQ_INT(StateStore_GetPendingOps(g_store, &ops, &count), RTF_OK);
    ASSERT_EQ_INT(count, 2);
    ASSERT_STR_EQ(ops[0].tool_name, "write_file");
    ASSERT_STR_EQ(ops[0].status, "pending");
    ASSERT_EQ_INT(ops[0].risk, 2);
    ASSERT_STR_EQ(ops[1].tool_name, "run_command");
    int id1 = ops[0].id;
    StateStore_FreePendingOps(ops, count);

    /* 更新状态 */
    ASSERT_EQ_INT(StateStore_UpdatePendingStatus(g_store, id1, "committed"), RTF_OK);
    StateStore_GetPendingOps(g_store, &ops, &count);
    ASSERT_STR_EQ(ops[0].status, "committed");
    StateStore_FreePendingOps(ops, count);

    /* 删除 */
    ASSERT_EQ_INT(StateStore_DeletePendingOp(g_store, id1), RTF_OK);
    StateStore_GetPendingOps(g_store, &ops, &count);
    ASSERT_EQ_INT(count, 1);
    StateStore_FreePendingOps(ops, count);
    return 0;
}

/* —— v1 → v2 迁移 —— */
static int test_migration_from_v1(void) {
    /* 创建无新列的旧版数据库 */
    char* dir = test_mkdtemp("rtf_db_mig");
    if (!dir) return 1;
    char db_path[1024];
    snprintf(db_path, sizeof(db_path), "%s/old.db", dir);
    unlink(db_path);

    sqlite3* db = NULL;
    ASSERT_EQ_INT(sqlite3_open(db_path, &db), SQLITE_OK);
    sqlite3_exec(db,
        "CREATE TABLE sessions (session_id TEXT PRIMARY KEY, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL);"
        "CREATE TABLE messages (id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT NOT NULL,"
        " role TEXT NOT NULL, content TEXT NOT NULL, token_est INTEGER DEFAULT 0,"
        " created_at INTEGER NOT NULL);"
        "CREATE TABLE backups (id INTEGER PRIMARY KEY AUTOINCREMENT, original_path TEXT NOT NULL,"
        " backup_path TEXT NOT NULL, timestamp INTEGER NOT NULL);"
        "CREATE TABLE schema_version (version INTEGER NOT NULL);"
        "INSERT INTO schema_version VALUES (1);", NULL, NULL, NULL);
    sqlite3_close(db);

    /* 用新代码打开 → 自动迁移 */
    StateStore* store = StateStore_Open(db_path);
    ASSERT_NOT_NULL(store);

    /* 旧数据可读 */
    sqlite3_exec(store->db,
        "INSERT INTO sessions VALUES ('old-session', 1, 1);"
        "INSERT INTO messages (session_id, role, content, created_at) VALUES ('old-session', 'user', 'old msg', 1);",
        NULL, NULL, NULL);

    Message* msgs = NULL;
    int count = 0;
    ASSERT_EQ_INT(StateStore_GetMessages(store, "old-session", &msgs, &count), RTF_OK);
    ASSERT_EQ_INT(count, 1);
    ASSERT_STR_EQ(msgs[0].content, "old msg");
    /* 新列默认值正确 */
    ASSERT_NULL(msgs[0].tool_call_id);
    ASSERT_FALSE(msgs[0].is_tool_call);
    StateStore_FreeMessages(msgs, count);

    /* 新功能可用（pending ops 表已建） */
    ASSERT_EQ_INT(StateStore_InsertPendingOp(store, "old-session", "delete_file", "{}", NULL, NULL, 2), RTF_OK);

    StateStore_Close(store);
    /* 清理 */
    char wal[1200], shm[1200];
    snprintf(wal, sizeof(wal), "%s-wal", db_path);
    snprintf(shm, sizeof(shm), "%s-shm", db_path);
    unlink(db_path); unlink(wal); unlink(shm);
    test_rmrf(dir);
    free(dir);
    return 0;
}

int main(void) {
    TestCase cases[] = {
        TEST_CASE(test_insert_session_and_messages),
        TEST_CASE(test_tool_call_message_protocol),
        TEST_CASE(test_backup_crud),
        TEST_CASE(test_pending_ops_crud),
        TEST_CASE(test_migration_from_v1),
    };
    int rc = RUN_TESTS("state_store", cases);
    teardown();
    return rc;
}
