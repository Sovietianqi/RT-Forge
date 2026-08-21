/*
 * RT-Forge — Sandbox 安全测试
 * 覆盖：命令白名单、参数过滤、路径边界、目录穿越、Shell 注入、敏感文件
 */

#include "../test_util.h"
#include "Executor/Sandbox.h"
#include "FS/FileOps.h"

static char* g_root = NULL;

/* 测试前准备：创建临时项目根目录 */
static int setup(void) {
    if (g_root) return 0;
    g_root = test_mkdtemp("rtf_sandbox_test");
    return g_root ? 0 : 1;
}

static void teardown(void) {
    if (g_root) { test_rmrf(g_root); free(g_root); g_root = NULL; }
}

/* —— 命令白名单 —— */
static int test_whitelisted_command_ok(void) {
    setup();
    /* 使用项目根目录内的绝对路径作为参数（不依赖测试进程 cwd） */
    char* args[] = {"-l", g_root, NULL};
    CmdCheckResult res = Sandbox_CheckCommand("ls", args, g_root, false);
    ASSERT_TRUE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_unknown_command_rejected(void) {
    setup();
    char* args[] = {NULL};
    CmdCheckResult res = Sandbox_CheckCommand("evil_tool", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    ASSERT_STR_EQ(res.reason, "Command not in whitelist");
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_build_command_requires_flag(void) {
    setup();
    char* args[] = {NULL};
    CmdCheckResult res = Sandbox_CheckCommand("make", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    ASSERT_STR_CONTAINS(res.reason, "--build");
    Sandbox_FreeCheckResult(&res);

    res = Sandbox_CheckCommand("make", args, g_root, true);
    ASSERT_TRUE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_disallowed_flag_rejected(void) {
    setup();
    /* ls 不允许 -f 标志 */
    char* args[] = {"-f", NULL};
    CmdCheckResult res = Sandbox_CheckCommand("ls", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_blocked_flag_rejected(void) {
    setup();
    /* rm 禁止 --no-preserve-root */
    char* args[] = {"--no-preserve-root", "x", NULL};
    CmdCheckResult res = Sandbox_CheckCommand("rm", args, g_root, true);
    ASSERT_FALSE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

/* —— Shell 注入 —— */
static int test_shell_injection_in_command_rejected(void) {
    setup();
    char* args[] = {NULL};
    CmdCheckResult res = Sandbox_CheckCommand("ls; rm -rf /", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_shell_injection_in_args_rejected(void) {
    setup();
    char* args[] = {"-l", "$(whoami)", NULL};
    CmdCheckResult res = Sandbox_CheckCommand("ls", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

static int test_pipe_char_rejected(void) {
    setup();
    char* args[] = {"-l", "a|b", NULL};
    CmdCheckResult res = Sandbox_CheckCommand("ls", args, g_root, false);
    ASSERT_FALSE(res.allowed);
    Sandbox_FreeCheckResult(&res);
    return 0;
}

/* —— 路径边界 —— */
static int test_path_outside_root_rejected(void) {
    setup();
    PathCheckResult res = Sandbox_CheckPath("/etc/passwd", g_root);
    ASSERT_FALSE(res.allowed);
    ASSERT_STR_CONTAINS(res.reason, "outside");
    return 0;
}

static int test_traversal_rejected(void) {
    setup();
    PathCheckResult res = Sandbox_CheckPath("../../etc/passwd", g_root);
    ASSERT_FALSE(res.allowed);
    ASSERT_STR_CONTAINS(res.reason, "traversal");
    return 0;
}

static int test_path_inside_root_ok(void) {
    setup();
    /* 创建项目内文件 */
    char f[1024];
    snprintf(f, sizeof(f), "%s/hello.txt", g_root);
    FILE* fp = fopen(f, "w");
    fputs("hi", fp);
    fclose(fp);

    PathCheckResult res = Sandbox_CheckPath(f, g_root);
    ASSERT_TRUE(res.allowed);
    return 0;
}

static int test_boundary_prefix_bypass_rejected(void) {
    setup();
    /* 创建伪装前缀目录 root2，验证不会误匹配 root */
    char sibling[1024];
    snprintf(sibling, sizeof(sibling), "%s2", g_root);
    mkdir(sibling, 0755);

    char f[1024];
    snprintf(f, sizeof(f), "%s/evil.txt", sibling);
    FILE* fp = fopen(f, "w");
    fputs("x", fp);
    fclose(fp);

    PathCheckResult res = Sandbox_CheckPath(f, g_root);
    ASSERT_FALSE(res.allowed);
    test_rmrf(sibling);
    return 0;
}

/* —— 敏感文件 —— */
static int test_sensitive_file_rejected(void) {
    setup();
    /* 项目内的 .env 应被拒绝 */
    char f[1024];
    snprintf(f, sizeof(f), "%s/.env", g_root);
    FILE* fp = fopen(f, "w");
    fputs("SECRET=1", fp);
    fclose(fp);

    PathCheckResult res = Sandbox_CheckPath(f, g_root);
    ASSERT_FALSE(res.allowed);
    return 0;
}

static int test_git_dir_rejected(void) {
    setup();
    char f[1024];
    snprintf(f, sizeof(f), "%s/.git/config", g_root);
    mkdir(g_root, 0755);
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/.git", g_root);
    mkdir(dir, 0755);
    FILE* fp = fopen(f, "w");
    fputs("[core]", fp);
    fclose(fp);

    PathCheckResult res = Sandbox_CheckPath(f, g_root);
    ASSERT_FALSE(res.allowed);
    return 0;
}

static int test_project_deny_patterns_loaded(void) {
    setup();
    /* 写入项目级 deny pattern */
    char dp[1024];
    snprintf(dp, sizeof(dp), "%s/.rt-forge", g_root);
    mkdir(dp, 0755);
    snprintf(dp, sizeof(dp), "%s/.rt-forge/deny_patterns", g_root);
    FILE* fp = fopen(dp, "w");
    fputs("*.secret\n", fp);
    fclose(fp);

    /* 项目内文件 secret.data 应被项目级规则拒绝 */
    char f[1024];
    snprintf(f, sizeof(f), "%s/data.secret", g_root);
    fp = fopen(f, "w");
    fputs("x", fp);
    fclose(fp);

    PathCheckResult res = Sandbox_CheckPath(f, g_root);
    ASSERT_FALSE(res.allowed);
    return 0;
}

/* —— 工具风险分级 —— */
static int test_tool_risk_tiers(void) {
    setup();
    ASSERT_EQ_INT(Sandbox_GetToolRisk("read_file", "{}", g_root), RiskTier_Low);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("list_directory", "{}", g_root), RiskTier_Low);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("search_files", "{}", g_root), RiskTier_Low);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("file_info", "{}", g_root), RiskTier_Low);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("run_command", "{}", g_root), RiskTier_Medium);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("write_file", "{}", g_root), RiskTier_High);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("delete_file", "{}", g_root), RiskTier_High);
    ASSERT_EQ_INT(Sandbox_GetToolRisk("replace_content", "{}", g_root), RiskTier_High);
    return 0;
}

int main(void) {
    TestCase cases[] = {
        TEST_CASE(test_whitelisted_command_ok),
        TEST_CASE(test_unknown_command_rejected),
        TEST_CASE(test_build_command_requires_flag),
        TEST_CASE(test_disallowed_flag_rejected),
        TEST_CASE(test_blocked_flag_rejected),
        TEST_CASE(test_shell_injection_in_command_rejected),
        TEST_CASE(test_shell_injection_in_args_rejected),
        TEST_CASE(test_pipe_char_rejected),
        TEST_CASE(test_path_outside_root_rejected),
        TEST_CASE(test_traversal_rejected),
        TEST_CASE(test_path_inside_root_ok),
        TEST_CASE(test_boundary_prefix_bypass_rejected),
        TEST_CASE(test_sensitive_file_rejected),
        TEST_CASE(test_git_dir_rejected),
        TEST_CASE(test_project_deny_patterns_loaded),
        TEST_CASE(test_tool_risk_tiers),
    };
    int rc = RUN_TESTS("sandbox", cases);
    teardown();
    return rc;
}
