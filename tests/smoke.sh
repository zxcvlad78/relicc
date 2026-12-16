#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

BIN="$ROOT/relicc"
TARGET="${RELIC_SMOKE_TARGET:-native}"
TARGET_FLAG=()
if [ "$TARGET" = "c" ]; then
  TARGET_FLAG=(--target c)
fi

echo "[1] build compiler"
make -s

echo "[2] help"
"$BIN" --help >/dev/null

echo "[3] check valid examples"
"$BIN" check examples/hello.rl >/dev/null
"$BIN" check examples/fib.rl >/dev/null
"$BIN" check examples/generic_id.rl >/dev/null

echo "[4] emit-ir / emit-asm"
"$BIN" emit-ir examples/generic_id.rl >/dev/null
"$BIN" emit-asm examples/fib.rl >/dev/null

echo "[5] build and run examples"
mkdir -p build

"$BIN" build examples/hello.rl ${TARGET_FLAG[@]+"${TARGET_FLAG[@]}"} -o build/hello
set +e
if [ -x ./build/hello.exe ]; then ./build/hello.exe; else ./build/hello; fi
rc=$?
set -e
if [ "$rc" -ne 0 ]; then echo "hello expected exit 0, got $rc"; exit 1; fi

"$BIN" build examples/fib.rl ${TARGET_FLAG[@]+"${TARGET_FLAG[@]}"} -o build/fib
set +e
if [ -x ./build/fib.exe ]; then ./build/fib.exe; else ./build/fib; fi
rc=$?
set -e
if [ "$rc" -ne 55 ]; then echo "fib(10) expected exit 55, got $rc"; exit 1; fi

"$BIN" build examples/generic_id.rl ${TARGET_FLAG[@]+"${TARGET_FLAG[@]}"} -o build/generic_id
set +e
if [ -x ./build/generic_id.exe ]; then ./build/generic_id.exe; else ./build/generic_id; fi
rc=$?
set -e
if [ "$rc" -ne 42 ]; then echo "generic_id expected exit 42, got $rc"; exit 1; fi

echo "[6] negative test (mutability)"
set +e
"$BIN" check examples/mutability_error.rl >build/mut_err.out 2>&1
rc=$?
set -e
if [ "$rc" -eq 0 ]; then echo "mutability_error should fail"; cat build/mut_err.out; exit 1; fi
grep -q "immutable" build/mut_err.out

echo "[7] run command"
set +e
"$BIN" run examples/hello.rl ${TARGET_FLAG[@]+"${TARGET_FLAG[@]}"} >/dev/null
rc=$?
set -e
if [ "$rc" -ne 0 ]; then echo "run hello expected 0, got $rc"; exit 1; fi

echo "ALL TESTS PASSED"
