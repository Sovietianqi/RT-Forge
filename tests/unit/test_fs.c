/*
 * RT-Forge — 文件系统测试：FileOps / Cow / AtomicApply
 * 覆盖：安全读写、deny 模式、CoW 暂存、原子提交、备份、回滚
 */

#include "../test_util.h"
#include "FS/FileOps.h"
#include "FS/Cow.h"
#include "FS/AtomicApply.h"
#include "DB/StateStore.h"
#include "Common.h"

static char* g_root = NULL;

static int setup(void) {
    if (g_root) return 0;
    g_root = test_mkdtemp("rtf_fs_test");
    if (!g_root) return 1;
    /* 初始化 .rt-forge 元数据目录 */
    char meta[1024];
    snprintf(meta, sizeof(meta), "%s/.rt-forge", g_root);
    mkdir(meta, 0700);
    snprintf(meta, sizeof(meta), "%s/.rt-forge/staging", g_root);
    mkdir(meta, 0700);
    snprintf(meta, sizeof(meta), "%s/.rt-forge/backups", g_root);
    mkdir(meta, 0700);
    return 0;
}

static void teardown(void) {
    if (g_root) { test_rmrf(g_root); free(g_root); g_root = NULL; }
}

/* —— FileOps —— */
static int test_write_and_read_roundtrip(void) {
    setup();
    char f[1024];
    snprintf(f, sizeof(f), "%s/data.txt", g_root);
    const char* content = "line1\nline2\nline3\n";
    ASSERT_EQ_INT(FileOps_WriteFile(f, content, strlen(content)), 0);

    size_t len = 0;
    char* read_back = FileOps_ReadFile(f, &len);
    ASSERT_NOT_NULL(read_back);
    ASSERT_EQ_INT(len, strlen(content));
    ASSERT_STR_EQ(read_back, content);
    free(read_back);
    return 0;
}

static int test_read_missing_file_returns_null(void) {
    char* data = FileOps_ReadFile("/nonexistent/rtf_test_file", NULL);
    ASSERT_NULL(data);
    return 0;
}

static int test_deny_patterns_check(void) {
    ASSERT_FALSE(FileOps_CheckDenyPatterns("/proj/.env"));
    ASSERT_FALSE(FileOps_CheckDenyPatterns("/proj/secret.key"));
    ASSERT_FALSE(FileOps_CheckDenyPatterns("/proj/.git/config"));
    ASSERT_FALSE(FileOps_CheckDenyPatterns("/proj/.rt-forge/state.db"));
    ASSERT_TRUE(FileOps_CheckDenyPatterns("/proj/src/main.c"));
    return 0;
}

static int test_is_sensitive_path(void) {
    setup();
    char f[1024];
    snprintf(f, sizeof(f), "%s/.env", g_root);
    ASSERT_TRUE(FileOps_IsSensitivePath(f, g_root));

    snprintf(f, sizeof(f), "%s/src.c", g_root);
    ASSERT_FALSE(FileOps_IsSensitivePath(f, g_root));

    ASSERT_TRUE(FileOps_IsSensitivePath("/etc/passwd", g_root));
    return 0;
}

static int test_load_deny_patterns(void) {
    setup();
    char dp[1024];
    snprintf(dp, sizeof(dp), "%s/.rt-forge/deny_patterns", g_root);
    FILE* fp = fopen(dp, "w");
    fputs("# comment\n\n*.secret\nfoo.bar\n", fp);
    fclose(fp);

    char** patterns = NULL;
    int count = 0;
    ASSERT_EQ_INT(FileOps_LoadDenyPatterns(g_root, &patterns, &count), 0);
    ASSERT_EQ_INT(count, 2);
    ASSERT_STR_EQ(patterns[0], "*.secret");
    ASSERT_STR_EQ(patterns[1], "foo.bar");
    for (int i = 0; i < count; i++) free(patterns[i]);
    free(patterns);
    return 0;
}

/* —— Cow —— */
static int test_cow_new_file(void) {
    setup();
    CowEntry* entry = Cow_Prepare(g_root, "newfile.txt");
    ASSERT_NOT_NULL(entry);
    ASSERT_TRUE(entry->is_new_file);
    ASSERT_STR_CONTAINS(entry->staging_path, ".rt-forge/staging/");

    ASSERT_EQ_INT(Cow_StageContent(entry, "hello world", 11), 0);

    /* 原始文件不应存在 */
    char orig[1024];
    snprintf(orig, sizeof(orig), "%s/newfile.txt", g_root);
    ASSERT_TRUE(access(orig, F_OK) != 0);

    Cow_Free(entry);
    return 0;
}

static int test_cow_existing_file_preserves_original(void) {
    setup();
    char orig[1024];
    snprintf(orig, sizeof(orig), "%s/exist.txt", g_root);
    const char* content = "original content";
    FileOps_WriteFile(orig, content, strlen(content));

    CowEntry* entry = Cow_Prepare(g_root, "exist.txt");
    ASSERT_NOT_NULL(entry);
    ASSERT_FALSE(entry->is_new_file);

    /* 修改 staging，原文件不受影响 */
    Cow_StageContent(entry, "modified content", 16);

    size_t len = 0;
    char* read_back = FileOps_ReadFile(orig, &len);
    ASSERT_STR_EQ(read_back, content);
    free(read_back);

    /* staging 内容是修改后的 */
    read_back = FileOps_ReadFile(entry->staging_path, &len);
    ASSERT_STR_EQ(read_back, "modified content");
    free(read_back);

    Cow_Free(entry);
    return 0;
}

/* —— AtomicApply —— */
static int test_atomic_commit_and_backup(void) {
    setup();
    /* 准备目标文件 */
    char target[1024];
    snprintf(target, sizeof(target), "%s/app.c", g_root);
    FileOps_WriteFile(target, "v1\n", 3);

    /* 准备 staging 文件 */
    char staging[1024];
    snprintf(staging, sizeof(staging), "%s/.rt-forge/staging/app_new.c", g_root);
    FileOps_WriteFile(staging, "v2\n", 3);

    char backup_dir[1024];
    snprintf(backup_dir, sizeof(backup_dir), "%s/.rt-forge/backups", g_root);

    BackupRecord rec = {0};
    ASSERT_EQ_INT(AtomicApply_Commit(staging, target, backup_dir, &rec), RTF_OK);
    ASSERT_NOT_NULL(rec.backup_path);
    ASSERT_STR_EQ(rec.original_path, target);

    /* 目标文件被替换为 v2 */
    size_t len = 0;
    char* read_back = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(read_back, "v2\n");
    free(read_back);

    /* 备份存在且内容为 v1 */
    read_back = FileOps_ReadFile(rec.backup_path, &len);
    ASSERT_STR_EQ(read_back, "v1\n");
    free(read_back);

    free(rec.backup_path);
    free(rec.original_path);
    return 0;
}

static int test_atomic_commit_new_file(void) {
    setup();
    char target[1024];
    snprintf(target, sizeof(target), "%s/new.c", g_root);
    char staging[1024];
    snprintf(staging, sizeof(staging), "%s/.rt-forge/staging/new_staged.c", g_root);
    FileOps_WriteFile(staging, "new content\n", 12);

    char backup_dir[1024];
    snprintf(backup_dir, sizeof(backup_dir), "%s/.rt-forge/backups", g_root);

    BackupRecord rec = {0};
    ASSERT_EQ_INT(AtomicApply_Commit(staging, target, backup_dir, &rec), RTF_OK);

    size_t len = 0;
    char* read_back = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(read_back, "new content\n");
    free(read_back);
    /* 新文件无备份 */
    ASSERT_TRUE(access(rec.backup_path, F_OK) != 0);

    free(rec.backup_path);
    free(rec.original_path);
    return 0;
}

static int test_rollback_restores_original(void) {
    setup();
    char target[1024];
    snprintf(target, sizeof(target), "%s/roll.c", g_root);
    FileOps_WriteFile(target, "before\n", 7);

    char staging[1024];
    snprintf(staging, sizeof(staging), "%s/.rt-forge/staging/roll_staged.c", g_root);
    FileOps_WriteFile(staging, "after\n", 6);

    char backup_dir[1024];
    snprintf(backup_dir, sizeof(backup_dir), "%s/.rt-forge/backups", g_root);

    BackupRecord rec = {0};
    ASSERT_EQ_INT(AtomicApply_Commit(staging, target, backup_dir, &rec), RTF_OK);

    /* 回滚 */
    ASSERT_EQ_INT(AtomicApply_Rollback(rec.backup_path, rec.original_path), RTF_OK);
    size_t len = 0;
    char* read_back = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(read_back, "before\n");
    free(read_back);

    free(rec.backup_path);
    free(rec.original_path);
    return 0;
}

static int test_rollback_missing_backup(void) {
    ASSERT_EQ_INT(AtomicApply_Rollback("/nonexistent/backup.bak", "/tmp/x"), RTF_ERR_NOT_FOUND);
    return 0;
}

int main(void) {
    TestCase cases[] = {
        TEST_CASE(test_write_and_read_roundtrip),
        TEST_CASE(test_read_missing_file_returns_null),
        TEST_CASE(test_deny_patterns_check),
        TEST_CASE(test_is_sensitive_path),
        TEST_CASE(test_load_deny_patterns),
        TEST_CASE(test_cow_new_file),
        TEST_CASE(test_cow_existing_file_preserves_original),
        TEST_CASE(test_atomic_commit_and_backup),
        TEST_CASE(test_atomic_commit_new_file),
        TEST_CASE(test_rollback_restores_original),
        TEST_CASE(test_rollback_missing_backup),
    };
    int rc = RUN_TESTS("fs", cases);
    teardown();
    return rc;
}
