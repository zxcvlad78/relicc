#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
BIN="$ROOT/relicc"
mkdir -p build

echo "[1] build"
make -s

echo "[2] baseline examples (native)"
"$BIN" build examples/hello.rl -o build/hello
./build/hello
"$BIN" build examples/fib.rl -o build/fib
set +e; ./build/fib; rc=$?; set -e; [ "$rc" -eq 55 ]
"$BIN" build examples/generic_id.rl -o build/generic_id
set +e; ./build/generic_id; rc=$?; set -e; [ "$rc" -eq 42 ]

echo "[3] C backend"
"$BIN" build examples/hello.rl -o build/hello_c --target c
./build/hello_c
"$BIN" build examples/struct_point.rl -o build/struct_point --target c
set +e; ./build/struct_point; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[4] modules"
"$BIN" build examples/modules/main.rl -o build/mod_main --target c
set +e; ./build/mod_main; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[5] FFI"
"$BIN" build examples/ffi_puts.rl -o build/ffi_puts --target c
./build/ffi_puts | grep -q "Hello from Relic FFI"

echo "[6] emit-c"
"$BIN" emit-c examples/struct_point.rl >/dev/null

echo "[6b] enum/match (c backend)"
"$BIN" build examples/enum_match.rl -o build/enum_match --target c
set +e; ./build/enum_match; rc=$?; set -e
[ "$rc" -eq 30 ]

echo "[6c] enum/match (native)"
"$BIN" build examples/enum_match.rl -o build/enum_match_n
set +e; ./build/enum_match_n; rc=$?; set -e
[ "$rc" -eq 30 ]

echo "[6d] struct (native + c)"
"$BIN" build examples/struct_point.rl -o build/struct_n
set +e; ./build/struct_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/struct_point.rl -o build/struct_c --target c
set +e; ./build/struct_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6e] pointers (native + c)"
"$BIN" build examples/ptr_basic.rl -o build/ptr_n
set +e; ./build/ptr_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ptr_basic.rl -o build/ptr_c --target c
set +e; ./build/ptr_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6f] payload enum/match (native + c)"
"$BIN" build examples/enum_payload.rl -o build/ep_n
set +e; ./build/ep_n; rc=$?; set -e
[ "$rc" -eq 47 ]
"$BIN" build examples/enum_payload.rl -o build/ep_c --target c
set +e; ./build/ep_c; rc=$?; set -e
[ "$rc" -eq 47 ]

echo "[6g] enum exhaustiveness (negative)"
set +e
"$BIN" check examples/enum_payload_bad.rl >build/enum_bad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "non-exhaustive match" build/enum_bad.out

echo "[6h] combined (struct+enum+pointer, native+c)"
"$BIN" build examples/combined.rl -o build/comb_n
set +e; ./build/comb_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/combined.rl -o build/comb_c --target c
set +e; ./build/comb_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6i] struct-payload enum (native + c)"
"$BIN" build examples/enum_struct_payload.rl -o build/esp_n
set +e; ./build/esp_n; rc=$?; set -e
[ "$rc" -eq 7 ]
"$BIN" build examples/enum_struct_payload.rl -o build/esp_c --target c
set +e; ./build/esp_c; rc=$?; set -e
[ "$rc" -eq 7 ]

echo "[6j] workflow (struct+enum+ptr+loop, native+c)"
"$BIN" build examples/workflow.rl -o build/wf_n
set +e; ./build/wf_n; rc=$?; set -e
[ "$rc" -eq 31 ]
"$BIN" build examples/workflow.rl -o build/wf_c --target c
set +e; ./build/wf_c; rc=$?; set -e
[ "$rc" -eq 31 ]

echo "[6k] ffi numeric (native+c)"
"$BIN" build examples/ffi_abs.rl -o build/ffi_abs_n
set +e; ./build/ffi_abs_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ffi_abs.rl -o build/ffi_abs_c --target c
set +e; ./build/ffi_abs_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6l] ffi + enum payload (native+c)"
"$BIN" build examples/ffi_enum.rl -o build/ffi_enum_n
set +e; ./build/ffi_enum_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ffi_enum.rl -o build/ffi_enum_c --target c
set +e; ./build/ffi_enum_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6m] module + ffi + struct + enum (native+c)"
"$BIN" build examples/modules/main_ffi.rl -o build/modffi_n
set +e; ./build/modffi_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/modules/main_ffi.rl -o build/modffi_c --target c
set +e; ./build/modffi_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6n] stress mix (struct+ptr+enum payload+ffi, native+c)"
"$BIN" build examples/stress_mix.rl -o build/smix_n
set +e; ./build/smix_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/stress_mix.rl -o build/smix_c --target c
set +e; ./build/smix_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6o] aggregate return (C works, native diagnostic)"
"$BIN" build examples/ret_struct.rl -o build/ret_struct_c --target c
set +e; ./build/ret_struct_c; rc=$?; set -e
[ "$rc" -eq 42 ]
set +e
"$BIN" build examples/ret_struct.rl -o build/ret_struct_n >build/ret_struct_n.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "struct return values not supported yet" build/ret_struct_n.out
"$BIN" build examples/ret_enum.rl -o build/ret_enum_c --target c
set +e; ./build/ret_enum_c; rc=$?; set -e
[ "$rc" -eq 7 ]
set +e
"$BIN" build examples/ret_enum.rl -o build/ret_enum_n >build/ret_enum_n.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "enum return values not supported yet" build/ret_enum_n.out

echo "[7] bind command (best-effort)"
"$BIN" bind /usr/include/stdio.h -o build/stdio_bind.rl >/dev/null || true
[ -f build/stdio_bind.rl ]
grep -q 'extern "C"' build/stdio_bind.rl

echo "[7b] bind e2e (generate + link + run)"
cat > build/bind_api.h << 'H'
int add(int a, int b);
const char *greet(const char *name);
int printf(const char *fmt, ...);
H
"$BIN" bind build/bind_api.h -o build/bind_api.rl
grep -q 'extern "C" i32 add(i32 a0, i32 a1);' build/bind_api.rl
grep -q 'greet' build/bind_api.rl
grep -q 'skipped variadic: printf' build/bind_api.rl
cat > build/use_bind.rl << 'RL'
import "bind_api.rl";

i32 main() {
    add(20, 22)
}
RL
cat > build/add_impl.c << 'C'
int add(int a,int b){return a+b;}
const char *greet(const char *name){ (void)name; return "ok"; }
C
"$BIN" emit-c build/use_bind.rl -o build/use_bind.c
cc -O2 -o build/use_bind build/use_bind.c build/add_impl.c
set +e; ./build/use_bind; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7c] bind representative C API subset (libc-like, native+c)"
cat > build/libc_like.h << 'H'
int abs(int x);
unsigned long strlen(const char *s);
int puts(const char *s);
void *memcpy(void *dst, const void *src, unsigned long n);
H
"$BIN" bind build/libc_like.h -o build/libc_like.rl
grep -q 'extern "C" i32 abs(i32 a0);' build/libc_like.rl
grep -q 'strlen' build/libc_like.rl
grep -q 'memcpy' build/libc_like.rl
cat > build/use_libc_like.rl << 'RL'
import "libc_like.rl";
i32 main() {
    mut i32 a = abs(0 - 20);
    mut usize n = strlen("hello");
    a + (n as i32)
}
RL
"$BIN" build build/use_libc_like.rl -o build/use_libc_like_c --target c
set +e; ./build/use_libc_like_c; rc=$?; set -e
[ "$rc" -eq 25 ]
"$BIN" emit-c build/use_libc_like.rl -o build/use_libc_like.c
cc -Wall -Werror -O2 -o build/use_libc_like_werror build/use_libc_like.c
set +e; ./build/use_libc_like_werror; rc=$?; set -e
[ "$rc" -eq 25 ]
"$BIN" build build/use_libc_like.rl -o build/use_libc_like_n
set +e; ./build/use_libc_like_n; rc=$?; set -e
[ "$rc" -eq 25 ]

echo "[7d] bind broader C header subset (map/skip + -Werror + native link)"
cat > build/broad.h << 'H'
int add_i32(int a, int b);
unsigned long id_u64(unsigned long x);
unsigned long cstrlen(const char *s);
void *cmemcpy(void *dst, const void *src, unsigned long n);
const unsigned char *cname(const unsigned char *p);
int printf(const char *fmt, ...);
int takes_cb(int (*cb)(int));
H
"$BIN" bind build/broad.h -o build/broad.rl
grep -q 'extern "C" i32 add_i32(i32 a0, i32 a1);' build/broad.rl
grep -q 'extern "C" u64 id_u64(u64 a0);' build/broad.rl
grep -q 'cstrlen' build/broad.rl
grep -q 'cmemcpy' build/broad.rl
grep -q 'skipped variadic: printf' build/broad.rl
grep -q 'skipped function-pointer signature: takes_cb' build/broad.rl
cat > build/use_broad.rl << 'RL'
import "broad.rl";

i32 main() {
    mut i32 a = add_i32(20, 1);
    mut u64 b = id_u64(21 as u64);
    mut u64 n = cstrlen("hi");
    a + (b as i32) + (n as i32)
}
RL
cat > build/broad_impl.c << 'C'
unsigned long cstrlen(const char *s){ unsigned long n=0; while(s && s[n]) n++; return n; }
int add_i32(int a,int b){ return a+b; }
unsigned long id_u64(unsigned long x){ return x; }
void *cmemcpy(void *dst, const void *src, unsigned long n){ (void)src; (void)n; return dst; }
const unsigned char *cname(const unsigned char *p){ return p; }
C
"$BIN" emit-c build/use_broad.rl -o build/use_broad.c
cc -Wall -Werror -O2 -o build/use_broad_c build/use_broad.c build/broad_impl.c
set +e; ./build/use_broad_c; rc=$?; set -e
[ "$rc" -eq 44 ]
"$BIN" emit-asm build/use_broad.rl -o build/use_broad.s
cc -no-pie -O2 -o build/use_broad_n build/use_broad.s build/broad_impl.c
set +e; ./build/use_broad_n; rc=$?; set -e
[ "$rc" -eq 44 ]

echo "[8] stdlib import (c + native)"
"$BIN" build examples/std_math.rl -o build/stdtest --target c
set +e; ./build/stdtest; rc=$?; set -e
[ "$rc" -eq 20 ]
"$BIN" build examples/std_math.rl -o build/stdtest_n
set +e; ./build/stdtest_n; rc=$?; set -e
[ "$rc" -eq 20 ]

echo "ALL FULL TESTS PASSED"
