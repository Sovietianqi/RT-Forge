/*
 * RT-Forge — AI Coding Agent
 * Copyright (C) 2026 RT Studio.  Design by sovietianqi.
 * Licensed under the GNU General Public License v3.0 (GPLv3)
 *
 * 终端渲染接口
 */

#ifndef RTF_CLIRENDER_H
#define RTF_CLIRENDER_H
#include "Common.h"

/* 初始化终端渲染器 */
void CliRender_Init(void);
/* 增量追加文本到终端 */
void CliRender_AppendText(const char* text);
/* 显示原始内容与修改内容的差异对比 */
void CliRender_ShowDiff(const char* original, const char* modified);
/* 按行着色渲染 diff 文本（+ 绿、- 红、@ 青） */
void CliRender_ShowDiffText(const char* diff_text);
/* 显示错误消息 */
void CliRender_Error(const char* message);
/* 显示工具操作审查提示 */
void CliRender_ShowReviewPrompt(const char* tool_name, const char* tool_args, RiskTier risk);
/* 显示高风险操作二次确认提示 */
void CliRender_ShowDoubleConfirmPrompt(void);
/* 显示状态消息 */
void CliRender_ShowStatus(const char* message);
/* 清除当前行 */
void CliRender_ClearLine(void);
/* 输出换行符 */
void CliRender_NewLine(void);
#endif