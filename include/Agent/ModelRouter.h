/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 模型路由接口
 */

#ifndef RTF_MODELROUTER_H
#define RTF_MODELROUTER_H

#include "Common.h"

/* 根据用户输入和上下文长度选择合适的模型，返回模型名称 */
char* ModelRouter_Route(const char* user_input, int context_length);

#endif /* RTF_MODELROUTER_H */