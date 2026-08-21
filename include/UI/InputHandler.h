/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 非阻塞输入处理接口
 */

#ifndef RTF_INPUTHANDLER_H
#define RTF_INPUTHANDLER_H
#include "Common.h"

/* 初始化输入处理器 */
void InputHandler_Init(void);
/* 关闭输入处理器 */
void InputHandler_Shutdown(void);
/* 阻塞式读取一行用户输入，显示提示符 */
char* InputHandler_ReadLine(const char* prompt);
/* 非阻塞式读取一行输入，若无输入则返回NULL */
char* InputHandler_ReadLineNonBlocking(void);
/* 检查是否有待处理的输入 */
bool InputHandler_HasInput(void);
/* 设置非阻塞输入模式 */
void InputHandler_SetNonBlocking(bool enable);
#endif