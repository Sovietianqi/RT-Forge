#!/usr/bin/env bash
# RT-Forge 集成测试：CLI 端到端流程
# 覆盖：init / status / config / tool / review / approve / reject / undo / recover
set -u

RT="$(realpath "${RT_FORGE_BIN:-$(pwd)/rt-forge}")"
WORKDIR="$(mktemp -d)"
PASS=0
FAIL=0

cleanup() { rm -rf "$WORKDIR"; }
trap cleanup EXIT

check() {
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then
        PASS=$((PASS+1))
        echo "  PASS: $desc"
    else
        FAIL=$((FAIL+1))
        echo "  FAIL: $desc"
    fi
}

check_str() {
    local desc="$1" expected="$2"; shift 2
    local out
    out="$("$@" 2>&1)"
    if echo "$out" | grep -q "$expected"; then
        PASS=$((PASS+1))
        echo "  PASS: $desc"
    else
        FAIL=$((FAIL+1))
        echo "  FAIL: $desc (expected '$expected' in: $out)"
    fi
}

echo "=== RT-Forge 集成测试 (workdir=$WORKDIR) ==="
cd "$WORKDIR"

# --- init ---
$RT init >/dev/null 2>&1
check "init creates .rt-forge" bash -c "test -d .rt-forge"
check "init creates staging dir" bash -c "test -d .rt-forge/staging"
check "init creates backups dir" bash -c "test -d .rt-forge/backups"
check "init creates config.json" bash -c "test -f .rt-forge/config.json"
check "init creates deny_patterns" bash -c "test -f .rt-forge/deny_patterns"
check "init creates state.db" bash -c "test -f .rt-forge/state.db"

# 重复 init 应报错
check "double init fails" bash -c "! $RT init"

# --- status ---
check_str "status shows initialized" "Status: Initialized" $RT status
check_str "status shows model" "gpt-4o-mini" $RT status

# --- config ---
check "config get works" bash -c "$RT config >/dev/null"
check_str "config set trust_level" "Config updated" $RT config trust_level 1
check_str "config shows trust_level" "trust_level: 1" $RT config
check "config set invalid value rejected" bash -c "! $RT config trust_level 99"
check "config set invalid key rejected" bash -c "! $RT config nonexistent_key 1"

# --- tool ---
check_str "tool lists 8 tools" "Available tools (8)" $RT tool
check_str "tool lists write_file" "write_file" $RT tool
check_str "tool marks write_file WRITE" "WRITE" $RT tool

# --- 无 API key 时 ask 应报错 ---
env -u OPENAI_API_KEY $RT ask "hello" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    PASS=$((PASS+1)); echo "  PASS: ask without API key fails gracefully"
else
    FAIL=$((FAIL+1)); echo "  FAIL: ask without API key should fail"
fi

# --- session ---
check_str "session list works" "Sessions:" $RT session list
check "session invalid subcommand fails" bash -c "! $RT session bogus"

# --- review / approve / reject 空库行为 ---
check_str "review empty" "No operations recorded" $RT review

# --- 手动构造 pending 操作并验证 approve/reject ---
SQLITE="$(command -v sqlite3 || command -v python3 || echo '')"
if [ -n "$SQLITE" ]; then
    SQLITE_SQL() { python3 -c "
import sqlite3, sys
conn = sqlite3.connect('.rt-forge/state.db')
cur = conn.cursor()
for r in cur.execute(sys.argv[1]).fetchall():
    print('|'.join(str(x) for x in r))
conn.close()
" "$1"; }
    SQLITE_SQL_INSERT() { python3 -c "
import sqlite3, sys
conn = sqlite3.connect('.rt-forge/state.db')
conn.execute(sys.argv[1])
conn.commit()
conn.close()
" "$1"; }
    # 构造一个已提交的写操作场景：文件 + 备份 + pending 记录
    echo "version1" > target.txt
    mkdir -p .rt-forge/staging
    echo "version2" > .rt-forge/staging/staged_target.txt
    # 通过 sqlite 直接插入 pending 记录（模拟待审查操作）
    SQLITE_SQL_INSERT "INSERT INTO pending_operations (session_id, tool_name, args_json, staging_path, target_path, risk, status, created_at) VALUES ('s1','write_file','{}','.rt-forge/staging/staged_target.txt','$(pwd)/target.txt',2,'pending',1);"
    check_str "review shows pending op" "write_file" $RT review

    # approve：提交 staging → target
    OP_ID=$(SQLITE_SQL "SELECT id FROM pending_operations LIMIT 1;")
    check "approve commits pending op" bash -c "$RT approve $OP_ID"
    check_str "target file updated after approve" "version2" cat target.txt
    check_str "approve marks committed" "committed" $RT review

    # reject 一个 pending 操作
    SQLITE_SQL_INSERT "INSERT INTO pending_operations (session_id, tool_name, args_json, staging_path, target_path, risk, status, created_at) VALUES ('s1','delete_file','{}',NULL,'$(pwd)/target.txt',2,'pending',2);"
    OP_ID2=$(SQLITE_SQL "SELECT MAX(id) FROM pending_operations;")
    check "reject pending op" bash -c "$RT reject $OP_ID2"
    check_str "reject marks rejected" "rejected" $RT review

    # undo 不存在 id 报错
    check "undo invalid id fails" bash -c "! $RT undo 9999"
else
    echo "  SKIP: sqlite3 CLI not available, approve/reject DB checks skipped"
fi

# --- recover 空目录 ---
check "recover works on clean state" bash -c "$RT recover"

# --- 未知命令 ---
check "unknown command fails" bash -c "! $RT frobnicate"

echo ""
echo "=== 结果: $PASS 通过, $FAIL 失败 ==="
[ "$FAIL" -eq 0 ]
