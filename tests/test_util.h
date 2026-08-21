/* 测试公共工具：minunit 风格断言与测试注册 */
#ifndef RTF_TEST_UTIL_H
#define RTF_TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

/* 断言宏 */
#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))
#define ASSERT_EQ_INT(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "FAIL %s:%d: %s == %s (%lld != %lld)\n", \
                __FILE__, __LINE__, #a, #b, _a, _b); \
        return 1; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    const char* _a = (a); const char* _b = (b); \
    if (!_a || !_b || strcmp(_a, _b) != 0) { \
        fprintf(stderr, "FAIL %s:%d: %s == %s ('%s' != '%s')\n", \
                __FILE__, __LINE__, #a, #b, _a ? _a : "(null)", _b ? _b : "(null)"); \
        return 1; \
    } \
} while (0)

#define ASSERT_STR_CONTAINS(haystack, needle) do { \
    const char* _h = (haystack); const char* _n = (needle); \
    if (!_h || !_n || !strstr(_h, _n)) { \
        fprintf(stderr, "FAIL %s:%d: '%s' does not contain '%s'\n", \
                __FILE__, __LINE__, _h ? _h : "(null)", _n); \
        return 1; \
    } \
} while (0)

#define ASSERT_NOT_NULL(p) ASSERT_TRUE((p) != NULL)
#define ASSERT_NULL(p) ASSERT_TRUE((p) == NULL)

/* 测试函数注册 */
typedef int (*TestFn)(void);

typedef struct {
    const char* name;
    TestFn fn;
} TestCase;

#define TEST_CASE(name) { #name, name }

/* 测试运行器：逐个执行测试并输出结果 */
static inline int run_tests_impl(const char* suite_name, const TestCase* cases, int n) {
    int passed = 0;
    fprintf(stderr, "[%s] running %d test(s)...\n", suite_name, n);
    for (int i = 0; i < n; i++) {
        fprintf(stderr, "  - %s ... ", cases[i].name);
        fflush(stderr);
        if (cases[i].fn() == 0) {
            fprintf(stderr, "ok\n");
            passed++;
        } else {
            fprintf(stderr, "FAILED\n");
        }
    }
    fprintf(stderr, "[%s] %d/%d passed\n", suite_name, passed, n);
    return (passed == n) ? 0 : 1;
}

#define RUN_TESTS(suite_name, cases) \
    run_tests_impl(suite_name, cases, (int)(sizeof(cases) / sizeof(cases[0])))

/* 临时目录工具：创建唯一临时目录并清理 */
static inline char* test_mkdtemp(const char* prefix) {
    char tmpl[512];
    snprintf(tmpl, sizeof(tmpl), "/tmp/%s_XXXXXX", prefix);
    char* dir = mkdtemp(tmpl);
    return dir ? strdup(dir) : NULL;
}

/* 递归删除目录（测试清理用） */
static void test_rmrf(const char* path) {
    if (!path) return;
    DIR* dir = opendir(path);
    if (!dir) {
        unlink(path);
        return;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        struct stat st;
        if (lstat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            test_rmrf(full);
        } else {
            unlink(full);
        }
    }
    closedir(dir);
    rmdir(path);
}

#endif /* RTF_TEST_UTIL_H */
