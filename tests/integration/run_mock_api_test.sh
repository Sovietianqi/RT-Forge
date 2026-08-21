#!/usr/bin/env bash
# RT-Forge 端到端 Agent 流程测试（mock OpenAI SSE 服务器）
# 覆盖：SSE 流式解析、工具调用闭环、CoW 暂存、双重确认、拒绝路径、消息协议
set -u

RT="$(realpath "${RT_FORGE_BIN:-$(pwd)/rt-forge}")"
PORT="${RT_FORGE_MOCK_PORT:-8899}"
WORKDIR="$(mktemp -d)"
PASS=0
FAIL=0

SERVER_PID=""
cleanup() {
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null
    rm -rf "$WORKDIR"
}
trap cleanup EXIT

check() {
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then
        PASS=$((PASS+1)); echo "  PASS: $desc"
    else
        FAIL=$((FAIL+1)); echo "  FAIL: $desc"
    fi
}

check_file_contains() {
    local desc="$1" file="$2" needle="$3"
    if grep -q "$needle" "$file" 2>/dev/null; then
        PASS=$((PASS+1)); echo "  PASS: $desc"
    else
        FAIL=$((FAIL+1)); echo "  FAIL: $desc (expected '$needle' in $file)"
    fi
}

echo "=== RT-Forge Agent 端到端测试 (workdir=$WORKDIR) ==="

# 启动 mock 服务器
python3 "$(dirname "$0")/mock_server.py" "$PORT" &
SERVER_PID=$!
sleep 1

export OPENAI_API_KEY="sk-test-mock-key"
export OPENAI_API_BASE="http://127.0.0.1:${PORT}/v1"

cd "$WORKDIR"
$RT init >/dev/null 2>&1
echo "hello mock" > hello.txt
echo "delete me" > todelete.txt
echo "line with OLD text" > editme.txt

# ============================================================
# 场景 1：read_file（LOW 风险，trust=1 自动执行）
# ============================================================
echo "--- 场景 1: read_file 自动执行 ---"
OUT=$($RT run "please __READ__ the file" 2>&1)
RC=$?
check "场景1: 退出码 0" bash -c "test $RC -eq 0"
echo "$OUT" | grep -q "OK_TOOL_RESULT_RECEIVED" && {
    PASS=$((PASS+1)); echo "  PASS: 场景1: 工具结果回传给 AI"
} || {
    FAIL=$((FAIL+1)); echo "  FAIL: 场景1: 工具结果未回传 (output: $(echo "$OUT" | tail -3))"
}

# ============================================================
# 场景 2：write_file（HIGH 风险，需 YES 双重确认）
# ============================================================
echo "--- 场景 2: write_file 双重确认提交 ---"
OUT=$(echo "YES" | $RT run "please __WRITE__ a file" 2>&1)
RC=$?
check "场景2: 退出码 0" bash -c "test $RC -eq 0"
check_file_contains "场景2: 新文件已创建" "$WORKDIR/newfile.txt" "written by mock agent"
check_file_contains "场景2: 文件内容正确" "$WORKDIR/newfile.txt" "line2"
echo "$OUT" | grep -q "OK_TOOL_RESULT_RECEIVED" && {
    PASS=$((PASS+1)); echo "  PASS: 场景2: 提交结果回传给 AI"
} || {
    FAIL=$((FAIL+1)); echo "  FAIL: 场景2: 提交结果未回传"
}
check "场景2: 新文件写入不产生备份（CoW 语义）" bash -c "! ls $WORKDIR/.rt-forge/backups/ | grep -q newfile"

# ============================================================
# 场景 3：write_file 取消（输入非 YES）
# ============================================================
echo "--- 场景 3: write_file 取消 ---"
rm -f "$WORKDIR/newfile.txt"
OUT=$(echo "no" | $RT run "please __WRITE__ a file" 2>&1)
RC=$?
check "场景3: 退出码 0" bash -c "test $RC -eq 0"
check "场景3: 文件未创建" bash -c "! test -f $WORKDIR/newfile.txt"

# ============================================================
# 场景 4：delete_file（HIGH 风险，YES 确认后删除）
# ============================================================
echo "--- 场景 4: delete_file 确认删除 ---"
OUT=$(echo "YES" | $RT run "please __DELETE__ the file" 2>&1)
RC=$?
check "场景4: 退出码 0" bash -c "test $RC -eq 0"
check "场景4: 文件已删除" bash -c "! test -f $WORKDIR/todelete.txt"
check "场景4: 删除前备份存在" bash -c "ls $WORKDIR/.rt-forge/backups/ | grep -q todelete"

# ============================================================
# 场景 5：replace_content（HIGH，YES 确认后替换）
# ============================================================
echo "--- 场景 5: replace_content 确认替换 ---"
OUT=$(echo "YES" | $RT run "please __REPLACE__ content" 2>&1)
RC=$?
check "场景5: 退出码 0" bash -c "test $RC -eq 0"
check_file_contains "场景5: 替换生效" "$WORKDIR/editme.txt" "line with NEW text"
check "场景5: 原内容已替换" bash -c "! grep -q OLD $WORKDIR/editme.txt"

# ============================================================
# 场景 6：会话与状态持久化
# ============================================================
echo "--- 场景 6: 会话持久化 ---"
check_str=$($RT session list 2>&1 | grep -c "created=")
check "场景6: 会话记录存在" bash -c "test $check_str -ge 1"
check_str=$($RT review 2>&1 | grep -c "write_file")
check "场景6: 审计记录 write_file" bash -c "test $check_str -ge 1"
check_str=$($RT review 2>&1 | grep -c "delete_file")
check "场景6: 审计记录 delete_file" bash -c "test $check_str -ge 1"

# ============================================================
# 场景 7：undo 回滚
# ============================================================
echo "--- 场景 7: undo 回滚 ---"
# editme.txt 在场景5 被替换为 NEW，备份中是 OLD 版本
# 找出最近的 editme 备份
BK=$($RT review 2>&1 | grep editme | tail -1 | awk '{print $NF}')
if [ -n "$BK" ] && [ -f "$BK" ]; then
    # undo 用备份索引（DB 中按 id DESC）
    IDX=0
    $RT undo "$IDX" >/dev/null 2>&1
    check_file_contains "场景7: 回滚后 OLD 恢复" "$WORKDIR/editme.txt" "OLD"
else
    echo "  SKIP: 场景7 未找到 editme 备份"
fi

echo ""
echo "=== 结果: $PASS 通过, $FAIL 失败 ==="
[ "$FAIL" -eq 0 ]
