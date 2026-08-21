/*
 * RT-Forge — 工具执行测试
 * 覆盖：8 个工具的端到端执行（read/write/delete/list/search/run/file_info/replace）
 * 以及 CoW 暂存 → 审查 → 原子提交的完整写路径
 */

#include "../test_util.h"
#include "Agent/AgentLoop.h"
#include "Agent/Session.h"
#include "ToolRegistry.h"
#include "Executor/Sandbox.h"
#include "FS/FileOps.h"
#include "FS/Cow.h"
#include "Config/Config.h"

static char* g_root = NULL;
static AgentLoop* g_loop = NULL;

static int setup(void) {
    if (g_loop) return 0;
    g_root = test_mkdtemp("rtf_tools_test");
    if (!g_root) return 1;

    /* 初始化项目元数据目录 */
    char meta[1024];
    snprintf(meta, sizeof(meta), "%s/.rt-forge", g_root);
    mkdir(meta, 0700);
    snprintf(meta, sizeof(meta), "%s/.rt-forge/staging", g_root);
    mkdir(meta, 0700);
    snprintf(meta, sizeof(meta), "%s/.rt-forge/backups", g_root);
    mkdir(meta, 0700);

    g_loop = calloc(1, sizeof(AgentLoop));
    if (!g_loop) return 1;
    g_loop->project_root = strdup(g_root);
    g_loop->config = Config_New();
    g_loop->config->trust_level = 1;
    g_loop->session = Session_New(g_root);
    if (!g_loop->session) return 1;
    return 0;
}

static void teardown(void) {
    if (!g_loop) return;
    if (g_loop->pending_cow) Cow_Free(g_loop->pending_cow);
    free(g_loop->tool_result);
    free(g_loop->pending_diff);
    if (g_loop->session) Session_Free(g_loop->session);
    if (g_loop->config) Config_Free(g_loop->config);
    free(g_loop->project_root);
    free(g_loop);
    g_loop = NULL;
    if (g_root) { test_rmrf(g_root); free(g_root); g_root = NULL; }
}

/* 辅助：在项目根目录写文件 */
static void write_proj_file(const char* name, const char* content) {
    char full[1024];
    snprintf(full, sizeof(full), "%s/%s", g_root, name);
    FILE* fp = fopen(full, "w");
    if (!fp) { fprintf(stderr, "cannot write %s\n", full); exit(1); }
    fputs(content, fp);
    fclose(fp);
}

/* 辅助：执行工具并返回结果副本 */
static char* run_tool(const char* tool_name, const char* args_json) {
    const ToolDef* tool = ToolRegistry_FindTool(tool_name);
    if (!tool || !tool->execute) return NULL;
    free(g_loop->tool_result);
    g_loop->tool_result = NULL;
    tool->execute(g_loop, args_json);
    return g_loop->tool_result ? strdup(g_loop->tool_result) : NULL;
}

/* —— read_file —— */
static int test_read_file_basic(void) {
    setup();
    write_proj_file("src.c", "line1\nline2\nline3\n");
    char* result = run_tool("read_file", "{\"file_path\":\"src.c\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "line1");
    ASSERT_STR_CONTAINS(result, "line2");
    free(result);

    /* 越界路径被拒 */
    result = run_tool("read_file", "{\"file_path\":\"/etc/passwd\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "rejected");
    free(result);

    /* 敏感文件被拒 */
    write_proj_file(".env", "SECRET=x");
    result = run_tool("read_file", "{\"file_path\":\".env\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "rejected");
    free(result);
    return 0;
}

/* —— list_directory —— */
static int test_list_directory(void) {
    setup();
    write_proj_file("a.c", "x");
    write_proj_file("b.h", "y");
    mkdir(g_root, 0755);
    char sub[1024];
    snprintf(sub, sizeof(sub), "%s/subdir", g_root);
    mkdir(sub, 0755);

    char* result = run_tool("list_directory", "{\"path\":\".\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "a.c");
    ASSERT_STR_CONTAINS(result, "b.h");
    ASSERT_STR_CONTAINS(result, "subdir/");
    free(result);
    return 0;
}

/* —— search_files —— */
static int test_search_files(void) {
    setup();
    write_proj_file("main.c", "int main() { return 0; }\n");
    write_proj_file("util.c", "void helper() {}\n");
    write_proj_file("notes.txt", "nothing here\n");

    char* result = run_tool("search_files", "{\"pattern\":\"main\\\\(\" ,\"path\":\".\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "main.c");
    ASSERT_STR_CONTAINS(result, "int main()");
    free(result);

    /* 无匹配 */
    result = run_tool("search_files", "{\"pattern\":\"zzzz_nomatch\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "No matches");
    free(result);

    /* 非法正则 */
    result = run_tool("search_files", "{\"pattern\":\"[\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "invalid regex");
    free(result);
    return 0;
}

/* —— file_info —— */
static int test_file_info(void) {
    setup();
    write_proj_file("info.c", "hello\n");
    char* result = run_tool("file_info", "{\"file_path\":\"info.c\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "Type: file");
    ASSERT_STR_CONTAINS(result, "Size: 6");
    ASSERT_STR_CONTAINS(result, "Path:");
    free(result);
    return 0;
}

/* —— write_file 完整写路径 —— */
static int test_write_file_full_flow(void) {
    setup();
    write_proj_file("old.c", "old content\n");

    /* 1. Cow 准备 */
    g_loop->pending_cow = Cow_Prepare(g_root, "old.c");
    ASSERT_NOT_NULL(g_loop->pending_cow);

    /* 2. 执行写工具（写 staging） */
    g_loop->pending_risk = RiskTier_High;
    char* result = run_tool("write_file", "{\"file_path\":\"old.c\",\"content\":\"new content v2\\n\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "Staged");
    free(result);

    /* 原文件未动 */
    size_t len = 0;
    char* content = FileOps_ReadFile(g_loop->pending_cow->original_path, &len);
    ASSERT_STR_EQ(content, "old content\n");
    free(content);

    /* staging 有新内容 + diff 已生成 */
    content = FileOps_ReadFile(g_loop->pending_cow->staging_path, &len);
    ASSERT_STR_EQ(content, "new content v2\n");
    free(content);
    ASSERT_NOT_NULL(g_loop->pending_diff);

    /* 3. 提交（模拟用户确认后） */
    g_loop->pending_tool_name = strdup("write_file");
    g_loop->pending_tool_args = strdup("{\"file_path\":\"old.c\",\"content\":\"new content v2\\n\"}");
    ASSERT_EQ_INT(AgentLoop_CommitPendingWrite(g_loop), RTF_OK);
    ASSERT_NULL(g_loop->pending_cow); /* 提交后释放 */

    /* 4. 目标文件已更新 */
    content = FileOps_ReadFile(g_loop->project_root, &len);
    free(content);
    char target[1024];
    snprintf(target, sizeof(target), "%s/old.c", g_root);
    content = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(content, "new content v2\n");
    free(content);
    free(g_loop->pending_tool_name); g_loop->pending_tool_name = NULL;
    free(g_loop->pending_tool_args); g_loop->pending_tool_args = NULL;
    return 0;
}

/* —— write_file 新文件 —— */
static int test_write_file_new_file(void) {
    setup();
    g_loop->pending_cow = Cow_Prepare(g_root, "fresh.c");
    ASSERT_NOT_NULL(g_loop->pending_cow);
    ASSERT_TRUE(g_loop->pending_cow->is_new_file);

    g_loop->pending_risk = RiskTier_High;
    char* result = run_tool("write_file", "{\"file_path\":\"fresh.c\",\"content\":\"#include <stdio.h>\\n\"}");
    ASSERT_NOT_NULL(result);
    free(result);

    g_loop->pending_tool_name = strdup("write_file");
    g_loop->pending_tool_args = strdup("{\"file_path\":\"fresh.c\",\"content\":\"#include <stdio.h>\\n\"}");
    ASSERT_EQ_INT(AgentLoop_CommitPendingWrite(g_loop), RTF_OK);
    ASSERT_NULL(g_loop->pending_cow);

    char target[1024];
    snprintf(target, sizeof(target), "%s/fresh.c", g_root);
    size_t len = 0;
    char* content = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(content, "#include <stdio.h>\n");
    free(content);
    free(g_loop->pending_tool_name); g_loop->pending_tool_name = NULL;
    free(g_loop->pending_tool_args); g_loop->pending_tool_args = NULL;
    return 0;
}

/* —— replace_content —— */
static int test_replace_content(void) {
    setup();
    write_proj_file("edit.c", "foo bar baz\n");

    g_loop->pending_cow = Cow_Prepare(g_root, "edit.c");
    ASSERT_NOT_NULL(g_loop->pending_cow);
    g_loop->pending_risk = RiskTier_High;

    char* result = run_tool("replace_content",
        "{\"file_path\":\"edit.c\",\"old_str\":\"bar\",\"new_str\":\"QUX\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "Staged");
    free(result);

    g_loop->pending_tool_name = strdup("replace_content");
    g_loop->pending_tool_args = strdup("{\"file_path\":\"edit.c\",\"old_str\":\"bar\",\"new_str\":\"QUX\"}");
    ASSERT_EQ_INT(AgentLoop_CommitPendingWrite(g_loop), RTF_OK);
    ASSERT_NULL(g_loop->pending_cow);

    char target[1024];
    snprintf(target, sizeof(target), "%s/edit.c", g_root);
    size_t len = 0;
    char* content = FileOps_ReadFile(target, &len);
    ASSERT_STR_EQ(content, "foo QUX baz\n");
    free(content);
    free(g_loop->pending_tool_name); g_loop->pending_tool_name = NULL;
    free(g_loop->pending_tool_args); g_loop->pending_tool_args = NULL;
    return 0;
}

static int test_replace_content_not_found(void) {
    setup();
    write_proj_file("edit2.c", "abc\n");

    g_loop->pending_cow = Cow_Prepare(g_root, "edit2.c");
    g_loop->pending_risk = RiskTier_High;

    char* result = run_tool("replace_content",
        "{\"file_path\":\"edit2.c\",\"old_str\":\"xyz\",\"new_str\":\"q\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "not found");

    /* 失败后 CoW 应被调用方清理；此处手动清理保持状态一致 */
    Cow_Free(g_loop->pending_cow);
    g_loop->pending_cow = NULL;
    free(result);
    return 0;
}

static int test_replace_content_ambiguous(void) {
    setup();
    write_proj_file("edit3.c", "aa aa\n");

    g_loop->pending_cow = Cow_Prepare(g_root, "edit3.c");
    g_loop->pending_risk = RiskTier_High;

    char* result = run_tool("replace_content",
        "{\"file_path\":\"edit3.c\",\"old_str\":\"aa\",\"new_str\":\"bb\"}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "times");

    Cow_Free(g_loop->pending_cow);
    g_loop->pending_cow = NULL;
    free(result);
    return 0;
}

/* —— delete_file —— */
static int test_delete_file_with_backup(void) {
    setup();
    write_proj_file("victim.c", "doomed\n");
    char target[1024];
    snprintf(target, sizeof(target), "%s/victim.c", g_root);
    ASSERT_TRUE(access(target, F_OK) == 0);

    g_loop->pending_risk = RiskTier_High;
    char* result = run_tool("delete_file", "{\"file_paths\":[\"victim.c\"]}");
    ASSERT_NOT_NULL(result);
    ASSERT_STR_CONTAINS(result, "staged for deletion");
    free(result);

    /* 提交阶段执行删除 */
    g_loop->pending_tool_name = strdup("delete_file");
    g_loop->pending_tool_args = strdup("{\"file_paths\":[\"victim.c\"]}");
    ASSERT_EQ_INT(AgentLoop_CommitPendingWrite(g_loop), RTF_OK);
    ASSERT_TRUE(access(target, F_OK) != 0);

    /* 备份存在（可回滚） */
    char backup_dir[1024];
    snprintf(backup_dir, sizeof(backup_dir), "%s/.rt-forge/backups", g_root);
    DIR* dir = opendir(backup_dir);
    ASSERT_NOT_NULL(dir);
    int backups = 0;
    struct dirent* e;
    while ((e = readdir(dir)) != NULL) {
        if (strncmp(e->d_name, "victim.c.", 9) == 0) backups++;
    }
    closedir(dir);
    ASSERT_EQ_INT(backups, 1);

    free(g_loop->pending_tool_name); g_loop->pending_tool_name = NULL;
    free(g_loop->pending_tool_args); g_loop->pending_tool_args = NULL;
    return 0;
}

/* —— run_command —— */
static int test_run_command_whitelisted(void) {
    setup();
    write_proj_file("listme.txt", "content\n");
    g_loop->config->build_enabled = true;

    const ToolDef* tool = ToolRegistry_FindTool("run_command");
    ASSERT_NOT_NULL(tool);
    free(g_loop->tool_result);
    g_loop->tool_result = NULL;

    /* ls 在白名单内（不需要 build） */
    ASSERT_EQ_INT(tool->execute(g_loop, "{\"command\":\"ls -l\"}"), 0);
    ASSERT_NOT_NULL(g_loop->active_process);
    Subprocess_Wait(g_loop->active_process);
    ASSERT_STR_CONTAINS(g_loop->active_process->output_buf, "listme.txt");

    Subprocess_Free(g_loop->active_process);
    g_loop->active_process = NULL;
    return 0;
}

static int test_run_command_sandbox_rejected(void) {
    setup();
    const ToolDef* tool = ToolRegistry_FindTool("run_command");
    free(g_loop->tool_result);
    g_loop->tool_result = NULL;

    /* 非白名单命令被拒 */
    tool->execute(g_loop, "{\"command\":\"dd if=/dev/zero of=/dev/null\"}");
    ASSERT_NULL(g_loop->active_process);
    ASSERT_NOT_NULL(g_loop->tool_result);
    ASSERT_STR_CONTAINS(g_loop->tool_result, "rejected");

    /* 含 shell 注入的命令被拒 */
    free(g_loop->tool_result);
    g_loop->tool_result = NULL;
    tool->execute(g_loop, "{\"command\":\"ls; rm -rf /\"}");
    ASSERT_NULL(g_loop->active_process);
    ASSERT_NOT_NULL(g_loop->tool_result);
    ASSERT_STR_CONTAINS(g_loop->tool_result, "rejected");
    return 0;
}

int main(void) {
    TestCase cases[] = {
        TEST_CASE(test_read_file_basic),
        TEST_CASE(test_list_directory),
        TEST_CASE(test_search_files),
        TEST_CASE(test_file_info),
        TEST_CASE(test_write_file_full_flow),
        TEST_CASE(test_write_file_new_file),
        TEST_CASE(test_replace_content),
        TEST_CASE(test_replace_content_not_found),
        TEST_CASE(test_replace_content_ambiguous),
        TEST_CASE(test_delete_file_with_backup),
        TEST_CASE(test_run_command_whitelisted),
        TEST_CASE(test_run_command_sandbox_rejected),
    };
    int rc = RUN_TESTS("tools", cases);
    teardown();
    return rc;
}
