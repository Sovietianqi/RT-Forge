/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 简单规则模型路由
 * 根据上下文长度自动选择合适的模型：
 * 上下文少于 4000 字符时使用 gpt-4o-mini（速度快、成本低），
 * 否则使用 gpt-4o（更大的上下文窗口、更强的推理能力）。
 */

#include "Agent/ModelRouter.h"
#include <string.h>
#include <stdlib.h>

/**
 * ModelRouter_Route — 根据用户输入和上下文长度选择合适的模型
 * @param user_input     用户输入文本（当前版本未使用，预留扩展）
 * @param context_length 当前会话的上下文长度（字符数）
 * @return  模型名称字符串（调用方负责释放），如 "gpt-4o-mini" 或 "gpt-4o"
 *
 * 路由规则：
 * - context_length < 4000：返回 "gpt-4o-mini"（轻量模型，适合短对话）
 * - context_length >= 4000：返回 "gpt-4o"（大模型，处理长上下文）
 */
char* ModelRouter_Route(const char* user_input, int context_length) {
    (void)user_input;  /* 当前版本未使用，保留以备未来扩展（如基于意图的路由） */
    if (context_length < 4000)
        return strdup("gpt-4o-mini");
    else
        return strdup("gpt-4o");
}