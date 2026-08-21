/*
 * RT-Forge — Sandbox fuzz 目标（libFuzzer）
 * 对 Sandbox_CheckPath 与 Sandbox_CheckCommand 进行模糊测试，
 * 确保任意输入不会导致崩溃或未定义行为。
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include "Executor/Sandbox.h"

/* 固定的测试项目根目录 */
static const char* FAKE_ROOT = "/tmp/rtforge_fuzz_root";

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) return 0;
    if (size > 4096) size = 4096;

    /* 构造路径输入 */
    char* path = malloc(size + 1);
    memcpy(path, data, size);
    path[size] = '\0';

    PathCheckResult pres = Sandbox_CheckPath(path, FAKE_ROOT);

    /* 构造命令检查输入：把输入当命令名，并附加少量参数 */
    char* cmd = malloc(size + 1);
    memcpy(cmd, data, size);
    cmd[size] = '\0';
    /* 截断到 64 字节以内，避免过度膨胀 */
    if (size > 64) cmd[64] = '\0';

    char* argv[3] = { NULL, NULL, NULL };
    argv[0] = path; /* 复用路径作为参数（可能被当作 flag/路径检查） */
    CmdCheckResult cres = Sandbox_CheckCommand(cmd, argv, FAKE_ROOT, true);
    Sandbox_FreeCheckResult(&cres);

    free(path);
    free(cmd);
    return 0;
}
