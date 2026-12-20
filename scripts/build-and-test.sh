#!/usr/bin/env bash
# Build binaries, run CTest, then smoke-test the real fsp_server + fsp_client_cli.
#   Usage: scripts/build_and_test.sh [release|asan|tsan|all]   (default: release)
#   JOBS=n limits build parallelism (default: nproc).
# The smoke test runs in a temp directory; the repo's storage/ is never touched.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JOBS="${JOBS:-$(nproc)}"
# Some suites assert on elapsed time, so do not oversubscribe the CPU.
TEST_JOBS=$((JOBS < 4 ? JOBS : 4))
WORK=""
SERVER_PID=""

cleanup() {
    if [[ -n "$SERVER_PID" ]]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    if [[ -n "$WORK" ]]; then rm -rf -- "$WORK"; fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

fail() {
    echo "SMOKE FAIL: $*" >&2
    if [[ -f "$WORK/server.log" ]]; then
        echo "--- server log ---" >&2
        cat "$WORK/server.log" >&2
    fi
    exit 1
}

# The CLI exits 0 even when a command fails, so callers must check its output.
cli() { (cd "$WORK" && timeout 60 "$BIN/fsp_client_cli" --port "$PORT" --lang en 2>&1) || fail "CLI exited with an error"; }

expect() { # expect <label> <fixed string> <output>
    grep -qF -- "$2" <<<"$3" || fail "$1: expected '$2', got:"$'\n'"$3"
    echo "  ok: $1"
}

smoke() {
    BIN="$1"
    WORK="$(mktemp -d)"
    PORT="$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')"
    echo "== Smoke test: $BIN (port $PORT)"

    (cd "$WORK" && exec "$BIN/fsp_server" "$PORT") >"$WORK/server.log" 2>&1 &
    SERVER_PID=$!
    local ready=0 out
    for _ in {1..100}; do
        kill -0 "$SERVER_PID" 2>/dev/null || fail "server exited during startup"
        if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then ready=1; break; fi
        sleep 0.1
    done
    ((ready)) || fail "server did not listen within 10 s"

    # Spans several 64 KB chunks and ends on a partial one.
    head -c 200001 /dev/urandom >"$WORK/src.bin"

    out="$(cli <<<$'ping\nls /')"
    expect "ping" "PONG" "$out"
    expect "no session is rejected" "[Error 401]" "$out"

    out="$(cli <<'EOF'
register alice secret123
login alice secret123
put src.bin /home/alice/data.bin
get /home/alice/data.bin back.bin
chmod /home/alice/data.bin 0666 PRIVATE
get ../../../../etc/passwd stolen_passwd
logout
EOF
)"
    expect "register" "Registered successfully (alice)" "$out"
    expect "login" "Signed in successfully (alice)" "$out"
    expect "upload" "Uploaded successfully: /home/alice/data.bin" "$out"
    expect "download" "Downloaded successfully: back.bin" "$out"
    expect "logout" "Signed out" "$out"
    cmp "$WORK/src.bin" "$WORK/back.bin" || fail "downloaded bytes differ from the upload"
    cmp "$WORK/src.bin" "$WORK/storage/server_root/home/alice/data.bin" || fail "stored bytes differ"
    echo "  ok: round trip is byte-identical"
    [[ ! -e "$WORK/stolen_passwd" ]] || fail "path traversal produced a file"
    echo "  ok: path traversal blocked"

    out="$(cli <<'EOF'
register bob secret456
login bob secret456
get /home/alice/data.bin stolen.bin
EOF
)"
    expect "second user login" "Signed in successfully (bob)" "$out"
    expect "PRIVATE file denied to another user" "[Error 403]" "$out"
    [[ ! -e "$WORK/stolen.bin" ]] || fail "denied download produced a file"

    local rc=0
    kill -TERM "$SERVER_PID"
    wait "$SERVER_PID" || rc=$?
    SERVER_PID=""
    ((rc == 0)) || fail "server exited with $rc on SIGTERM"
    [[ -z "$(find "$WORK" -name '*.part*')" ]] || fail "leftover .part files"
    echo "  ok: clean shutdown, no .part files"
    rm -rf -- "$WORK"
    WORK=""
}

run() { # run <build dir> <build type> <C flags>
    local dir="$ROOT/$1"
    echo "== Build: $1 ($2)"
    cmake -B "$dir" -S "$ROOT" -DCMAKE_BUILD_TYPE="$2" -DCMAKE_C_FLAGS="$3"
    cmake --build "$dir" --parallel "$JOBS"
    [[ -x "$dir/fsp_client_gui" ]] || echo "note: fsp_client_gui not built (GTK 3 not found)"
    echo "== CTest: $1"
    ctest --test-dir "$dir" --output-on-failure --no-tests=error -j "$TEST_JOBS"
    smoke "$dir"
    echo "== PASS: $1"
}

# Flags match .github/workflows/ci.yml.
release() { run build Release ""; }
asan() { run build-asan Debug "-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"; }
tsan() { run build-tsan Debug "-fsanitize=thread -fno-omit-frame-pointer -g -O1"; }

case "${1:-release}" in
    release) release ;;
    asan) asan ;;
    tsan) tsan ;;
    all) release; asan; tsan ;;
    *) echo "Usage: $0 [release|asan|tsan|all]" >&2; exit 2 ;;
esac
