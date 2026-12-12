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

echo "[6m2] module + aggregate returns + ffi (native+c)"
"$BIN" build examples/modules/main_agg.rl -o build/modagg_n
set +e; ./build/modagg_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/modules/main_agg.rl -o build/modagg_c --target c
set +e; ./build/modagg_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6n] stress mix (struct+ptr+enum payload+ffi, native+c)"
"$BIN" build examples/stress_mix.rl -o build/smix_n
set +e; ./build/smix_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/stress_mix.rl -o build/smix_c --target c
set +e; ./build/smix_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6o] aggregate return (native+c)"
"$BIN" build examples/ret_struct.rl -o build/ret_struct_n
set +e; ./build/ret_struct_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ret_struct.rl -o build/ret_struct_c --target c
set +e; ./build/ret_struct_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ret_enum.rl -o build/ret_enum_n
set +e; ./build/ret_enum_n; rc=$?; set -e
[ "$rc" -eq 7 ]
"$BIN" build examples/ret_enum.rl -o build/ret_enum_c --target c
set +e; ./build/ret_enum_c; rc=$?; set -e
[ "$rc" -eq 7 ]

echo "[6p] aggregate return in call chains/args (native+c)"
"$BIN" build examples/agg_return_chain.rl -o build/aggchain_n
set +e; ./build/aggchain_n; rc=$?; set -e
[ "$rc" -eq 39 ]
"$BIN" build examples/agg_return_chain.rl -o build/aggchain_c --target c
set +e; ./build/aggchain_c; rc=$?; set -e
[ "$rc" -eq 39 ]

echo "[6q] struct-payload enum return + match/calls (native+c)"
"$BIN" build examples/ret_struct_payload_enum.rl -o build/rspe_n
set +e; ./build/rspe_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/ret_struct_payload_enum.rl -o build/rspe_c --target c
set +e; ./build/rspe_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6r] nested aggregate return/call chains (native+c)"
"$BIN" build examples/agg_return_nested.rl -o build/aggret_n
set +e; ./build/aggret_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/agg_return_nested.rl -o build/aggret_c --target c
set +e; ./build/aggret_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6s] match on aggregate-returning call (native+c)"
"$BIN" build examples/match_call_scrutinee.rl -o build/mcs_n
set +e; ./build/mcs_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/match_call_scrutinee.rl -o build/mcs_c --target c
set +e; ./build/mcs_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6t] aggregate assignment (struct+payload enum, native+c)"
"$BIN" build examples/agg_assign.rl -o build/aggassign_n
set +e; ./build/aggassign_n; rc=$?; set -e
[ "$rc" -eq 195 ]
"$BIN" build examples/agg_assign.rl -o build/aggassign_c --target c
set +e; ./build/aggassign_c; rc=$?; set -e
[ "$rc" -eq 195 ]

echo "[6u] aggregate in conditionals/loops/calls (native+c)"
"$BIN" build examples/agg_conditional.rl -o build/aggcond_n
set +e; ./build/aggcond_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/agg_conditional.rl -o build/aggcond_c --target c
set +e; ./build/aggcond_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6v] aggregate stress (struct copy/match-return/loop, native+c)"
"$BIN" build examples/agg_stress2.rl -o build/aggstress2_n
set +e; ./build/aggstress2_n; rc=$?; set -e
[ "$rc" -eq 35 ]
"$BIN" build examples/agg_stress2.rl -o build/aggstress2_c --target c
set +e; ./build/aggstress2_c; rc=$?; set -e
[ "$rc" -eq 35 ]

echo "[6w] nested aggregate struct fields (native+c)"
"$BIN" build examples/nested_struct_c.rl -o build/nested_struct_n
set +e; ./build/nested_struct_n; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" build examples/nested_struct_c.rl -o build/nested_struct_c --target c
set +e; ./build/nested_struct_c; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6x] nested aggregate stress (loop/assign/call, native+c)"
"$BIN" build examples/agg_nested_stress.rl -o build/agg_nested_stress_n
set +e; ./build/agg_nested_stress_n; rc=$?; set -e
[ "$rc" -eq 23 ]
"$BIN" build examples/agg_nested_stress.rl -o build/agg_nested_stress_c --target c
set +e; ./build/agg_nested_stress_c; rc=$?; set -e
[ "$rc" -eq 23 ]

echo "[6y] multi-aggregate args / 4th-param reg save (native+c)"
"$BIN" build examples/agg_multiarg.rl -o build/agg_multiarg_n
set +e; ./build/agg_multiarg_n; rc=$?; set -e
[ "$rc" -eq 21 ]
"$BIN" build examples/agg_multiarg.rl -o build/agg_multiarg_c --target c
set +e; ./build/agg_multiarg_c; rc=$?; set -e
[ "$rc" -eq 21 ]

echo "[6aa] extern aggregate-by-value ABI guard (native diagnostic, C ok)"
cat > build/aggabi.rl << 'RL'
struct P { i64 a; i64 b; }
extern "C" P make_p(i64 a, i64 b);
extern "C" i64 sum_p(P p);
i32 main() {
    mut P p = make_p(20 as i64, 22 as i64);
    mut i64 s = sum_p(p);
    s as i32
}
RL
cat > build/aggabi_impl.c << 'C'
struct P { long a; long b; };
struct P make_p(long a, long b){ struct P p; p.a=a; p.b=b; return p; }
long sum_p(struct P p){ return p.a + p.b; }
C
"$BIN" emit-c build/aggabi.rl -o build/aggabi.c
cc -Wall -Werror -O2 -o build/aggabi_c build/aggabi.c build/aggabi_impl.c
set +e; ./build/aggabi_c; rc=$?; set -e
[ "$rc" -eq 42 ]
set +e
"$BIN" build build/aggabi.rl -o build/aggabi_n >build/aggabi_n.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/aggabi_n.out

echo "[6z] >6 args/params (native + c)"
cat > build/manyargs.rl << 'RL'
i32 add7(i32 a, i32 b, i32 c, i32 d, i32 e, i32 f, i32 g) { a+b+c+d+e+f+g }
i32 main() { add7(1,2,3,4,5,6,7) }
RL
"$BIN" build build/manyargs.rl -o build/manyargs_c --target c
set +e; ./build/manyargs_c; rc=$?; set -e
[ "$rc" -eq 28 ]
"$BIN" build build/manyargs.rl -o build/manyargs_n
set +e; ./build/manyargs_n; rc=$?; set -e
[ "$rc" -eq 28 ]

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
grep -F -q 'extern "C" i32 printf(*char a0, ...);' build/bind_api.rl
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
grep -F -q 'extern "C" i32 printf(*char a0, ...);' build/broad.rl
grep -F -q 'extern "C" i32 takes_cb__cb(*mut u8 a0);' build/broad.rl
[ -f build/broad.rl.shim.c ]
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

echo "[7e] bind real libc-like header subset (abs/atoi/strlen/memcpy/memset/printf variadic extern, -Werror + native)"
cat > build/libc2.h << 'H'
int abs(int x);
int atoi(const char *nptr);
unsigned long strlen(const char *s);
void *memset(void *s, int c, unsigned long n);
void *memcpy(void *dst, const void *src, unsigned long n);
int printf(const char *fmt, ...);
H
"$BIN" bind build/libc2.h -o build/libc2.rl
grep -F -q 'extern "C" i32 atoi(*char a0);' build/libc2.rl
grep -q 'memset' build/libc2.rl
grep -F -q 'printf' build/libc2.rl
grep -F -q '...' build/libc2.rl
cat > build/use_libc2.rl << 'RL'
import "libc2.rl";
i32 main() {
    mut i32 a = abs(0 - 10);
    mut i32 b = atoi("7");
    mut usize n = strlen("hello");
    a + b + (n as i32)
}
RL
"$BIN" emit-c build/use_libc2.rl -o build/use_libc2.c
cc -Wall -Werror -O2 -o build/use_libc2_c build/use_libc2.c
set +e; ./build/use_libc2_c; rc=$?; set -e
[ "$rc" -eq 22 ]
"$BIN" build build/use_libc2.rl -o build/use_libc2_n
set +e; ./build/use_libc2_n; rc=$?; set -e
[ "$rc" -eq 22 ]

echo "[7f] bind real libc API header (real symbols, variadic skip, fnptr combo auto-lowered, -Werror + native)"
cat > build/real_api.h << 'H'
int abs(int x);
int atoi(const char *nptr);
unsigned long strlen(const char *s);
int getpid(void);
int memcmp(const void *s1, const void *s2, unsigned long n);
int printf(const char *fmt, ...);
void (*signal(int sig, void (*func)(int)))(int);
H
"$BIN" bind build/real_api.h -o build/real_api.rl
grep -F -q 'extern "C" i32 getpid();' build/real_api.rl
grep -F -q 'extern "C" i32 printf(*char a0, ...);' build/real_api.rl
grep -F -q 'extern "C" *mut u8 signal__cb(i32 a0, *mut u8 a1);' build/real_api.rl
cat > build/use_real_api.rl << 'RL'
import "real_api.rl";
i32 main() {
    mut i32 p = getpid();
    abs(p - p) + atoi("7") + (strlen("abc") as i32)
}
RL
"$BIN" emit-c build/use_real_api.rl -o build/use_real_api.c
cc -Wall -Werror -O2 -o build/use_real_api_c build/use_real_api.c
set +e; ./build/use_real_api_c; rc=$?; set -e
[ "$rc" -eq 10 ]
"$BIN" build build/use_real_api.rl -o build/use_real_api_n
set +e; ./build/use_real_api_n; rc=$?; set -e
[ "$rc" -eq 10 ]

echo "[7g] bind edge constructs (variadic extern + fnptr-param/return-combo auto-lowered) (-Werror + cross-target)"
cat > build/edge_api.h << 'H'
/* normal */
int add2(int a, int b);
/* unsupported edge constructs */
int printf_like(const char *fmt, ...);
/* fnptr-return + fnptr-param combo (auto-lowered by bind shim) */
void (*signal_like(int sig, void (*func)(int)))(int);
/* fnptr-param (auto-lowered by bind shim) */
int apply_cb(int (*cb)(int), int v);
/* workaround wrappers (plain C ABI) */
int wrap_apply_abs(int v);
int wrap_format_answer(void);
H
"$BIN" bind build/edge_api.h -o build/edge_api.rl
grep -F -q 'printf_like' build/edge_api.rl
grep -F -q '...' build/edge_api.rl
grep -F -q 'extern "C" *mut u8 signal_like__cb(i32 a0, *mut u8 a1);' build/edge_api.rl
grep -F -q 'extern "C" i32 apply_cb__cb(*mut u8 a0, i32 a1);' build/edge_api.rl
grep -F -q 'extern "C" i32 wrap_apply_abs(i32 a0);' build/edge_api.rl
[ -f build/edge_api.rl.shim.c ]
cat > build/edge_impl.c << 'C'
#include <stdlib.h>
#include <stdio.h>
int add2(int a, int b) { return a + b; }
int apply_cb(int (*cb)(int), int v) { return cb(v); }
int printf_like(const char *fmt, ...) { (void)fmt; return 0; }
int wrap_apply_abs(int v) { return apply_cb(abs, v); }
int wrap_format_answer(void) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%d", 42);
    return n > 0 ? 42 : 0;
}
C
cat > build/use_edge.rl << 'RL'
import "edge_api.rl";
i32 main() {
    add2(wrap_apply_abs(0 - 20), 22) + (wrap_format_answer() - 42)
}
RL
"$BIN" emit-c build/use_edge.rl -o build/use_edge.c
cc -Wall -Werror -O2 -o build/use_edge_c build/use_edge.c build/edge_impl.c
set +e; ./build/use_edge_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_edge.rl -o build/use_edge.s
cc -no-pie -O2 -o build/use_edge_n build/use_edge.s build/edge_impl.c
set +e; ./build/use_edge_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7h] bind fnptr-callback auto-lowering (shim, -Werror + cross-target)"
cat > build/cb_api.h << 'H'
int apply_cb(int (*cb)(int), int v);
int add2(int a, int b);
void *get_abs_cb(void);
H
"$BIN" bind build/cb_api.h -o build/cb_api.rl
grep -F -q 'extern "C" i32 apply_cb__cb(*mut u8 a0, i32 a1);' build/cb_api.rl
[ -f build/cb_api.rl.shim.c ]
grep -F -q 'apply_cb(((int (*)(int))a0), a1)' build/cb_api.rl.shim.c
cat > build/cb_impl.c << 'C'
#include <stdlib.h>
int apply_cb(int (*cb)(int), int v) { return cb(v); }
int add2(int a, int b) { return a + b; }
void *get_abs_cb(void) { return (void*)abs; }
C
cat > build/use_cb.rl << 'RL'
import "cb_api.rl";
i32 main() {
    mut *mut u8 cb = get_abs_cb();
    add2(apply_cb__cb(cb, 0 - 20), 22)
}
RL
"$BIN" emit-c build/use_cb.rl -o build/use_cb.c
cc -Wall -Werror -O2 -o build/use_cb_c build/use_cb.c build/cb_impl.c build/cb_api.rl.shim.c
set +e; ./build/use_cb_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_cb.rl -o build/use_cb.s
cc -no-pie -O2 -o build/use_cb_n build/use_cb.s build/cb_impl.c build/cb_api.rl.shim.c
set +e; ./build/use_cb_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7i] bind fnptr-return (void-arg) auto-lowering (shim, -Werror + cross-target)"
cat > build/fret_api.h << 'H'
int (*get_cb(void))(int);
int apply_cb(int (*cb)(int), int v);
H
"$BIN" bind build/fret_api.h -o build/fret_api.rl
grep -F -q 'extern "C" *mut u8 get_cb__cb();' build/fret_api.rl
grep -F -q 'extern "C" i32 apply_cb__cb(*mut u8 a0, i32 a1);' build/fret_api.rl
[ -f build/fret_api.rl.shim.c ]
grep -F -q 'void* get_cb__cb(void) { return (void*)get_cb(); }' build/fret_api.rl.shim.c
cat > build/fret_impl.c << 'C'
static int add1(int x) { return x + 1; }
int (*get_cb(void))(int) { return add1; }
int apply_cb(int (*cb)(int), int v) { return cb(v); }
C
cat > build/use_fret.rl << 'RL'
import "fret_api.rl";
i32 main() {
    mut *mut u8 cb = get_cb__cb();
    apply_cb__cb(cb, 41)
}
RL
"$BIN" emit-c build/use_fret.rl -o build/use_fret.c
cc -Wall -Werror -O2 -o build/use_fret_c build/use_fret.c build/fret_impl.c build/fret_api.rl.shim.c
set +e; ./build/use_fret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_fret.rl -o build/use_fret.s
cc -no-pie -O2 -o build/use_fret_n build/use_fret.s build/fret_impl.c build/fret_api.rl.shim.c
set +e; ./build/use_fret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7j] bind fnptr-return (non-void-arg) auto-lowering (shim, -Werror + cross-target)"
cat > build/fret2.h << 'H'
int (*get_cb2(int))(int);
int apply_cb(int (*cb)(int), int v);
H
"$BIN" bind build/fret2.h -o build/fret2.rl
grep -F -q 'extern "C" *mut u8 get_cb2__cb(i32 a0);' build/fret2.rl
grep -F -q 'extern "C" i32 apply_cb__cb(*mut u8 a0, i32 a1);' build/fret2.rl
[ -f build/fret2.rl.shim.c ]
grep -F -q 'void* get_cb2__cb(int a0) { return (void*)get_cb2(a0); }' build/fret2.rl.shim.c
cat > build/fret2_impl.c << 'C'
static int add1(int x){ return x+1; }
static int add2fn(int x){ return x+2; }
int (*get_cb2(int which))(int) { return which == 1 ? add1 : add2fn; }
int apply_cb(int (*cb)(int), int v) { return cb(v); }
C
cat > build/use_fret2.rl << 'RL'
import "fret2.rl";
i32 main() {
    mut *mut u8 cb = get_cb2__cb(1);
    apply_cb__cb(cb, 40)
}
RL
"$BIN" emit-c build/use_fret2.rl -o build/use_fret2.c
cc -Wall -Werror -O2 -o build/use_fret2_c build/use_fret2.c build/fret2_impl.c build/fret2.rl.shim.c
set +e; ./build/use_fret2_c; rc=$?; set -e
[ "$rc" -eq 41 ]
"$BIN" emit-asm build/use_fret2.rl -o build/use_fret2.s
cc -no-pie -O2 -o build/use_fret2_n build/use_fret2.s build/fret2_impl.c build/fret2.rl.shim.c
set +e; ./build/use_fret2_n; rc=$?; set -e
[ "$rc" -eq 41 ]

echo "[7k] bind variadic fixed-arity wrapper spec (shim, -Werror + cross-target)"
cat > build/var_api.h << 'H'
int sumv(int count, ...);
int add2(int a, int b);
H
cat > build/var_api.h.varargs << 'S'
# c_name|relic_name|relic_ret|relic_args|c_params|c_call_args
sumv|sumv2_i32|i32|i32 a0, i32 a1, i32 a2|int a0, int a1, int a2|a0, a1, a2
S
"$BIN" bind build/var_api.h -o build/var_api.rl
grep -F -q 'extern "C" i32 sumv2_i32(i32 a0, i32 a1, i32 a2);' build/var_api.rl
grep -F -q 'extern "C" i32 sumv(i32 a0, ...);' build/var_api.rl
[ -f build/var_api.rl.shim.c ]
grep -q 'sumv2_i32' build/var_api.rl.shim.c
cat > build/var_impl.c << 'C'
#include <stdarg.h>
int sumv(int count, ...) {
    va_list ap;
    va_start(ap, count);
    int s = 0;
    for (int i = 0; i < count; i++) s += va_arg(ap, int);
    va_end(ap);
    return s;
}
int add2(int a, int b) { return a + b; }
C
cat > build/use_var.rl << 'RL'
import "var_api.rl";
i32 main() {
    sumv2_i32(2, 20, 22) + add2(0, 0)
}
RL
"$BIN" emit-c build/use_var.rl -o build/use_var.c
cc -Wall -Werror -O2 -o build/use_var_c build/use_var.c build/var_impl.c build/var_api.rl.shim.c
set +e; ./build/use_var_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_var.rl -o build/use_var.s
cc -no-pie -O2 -o build/use_var_n build/use_var.s build/var_impl.c build/var_api.rl.shim.c
set +e; ./build/use_var_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7m] native variadic extern call (integer/pointer args, SysV, cross-target)"
cat > build/use_var_direct.rl << 'RL'
extern "C" i32 sumv(i32 count, ...);
i32 main() {
    sumv(3, 10, 20, 12)
}
RL
"$BIN" emit-c build/use_var_direct.rl -o build/use_var_direct.c
cc -Wall -Werror -O2 -o build/use_var_direct_c build/use_var_direct.c build/var_impl.c
set +e; ./build/use_var_direct_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_var_direct.rl -o build/use_var_direct.s
cc -no-pie -O2 -o build/use_var_direct_n build/use_var_direct.s build/var_impl.c
set +e; ./build/use_var_direct_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# mixed pointer+integer varargs
cat > build/var_mix_impl.c << 'C'
#include <stdarg.h>
#include <string.h>
int sum_mix(int count, ...) {
    va_list ap; va_start(ap, count);
    int s = 0;
    for (int i=0;i<count;i++) {
        if (i == 0) { const char *p = va_arg(ap, const char*); s += (int)strlen(p); }
        else { s += va_arg(ap, int); }
    }
    va_end(ap); return s;
}
C
cat > build/use_var_mix.rl << 'RL'
extern "C" i32 sum_mix(i32 count, ...);
i32 main() {
    sum_mix(3, "hello", 20, 17)
}
RL
"$BIN" emit-c build/use_var_mix.rl -o build/use_var_mix.c
cc -Wall -Werror -O2 -o build/use_var_mix_c build/use_var_mix.c build/var_mix_impl.c
set +e; ./build/use_var_mix_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_var_mix.rl -o build/use_var_mix.s
cc -no-pie -O2 -o build/use_var_mix_n build/use_var_mix.s build/var_mix_impl.c
set +e; ./build/use_var_mix_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7n] bind typedef-fnptr param/return auto-lowering (desugared/TypedefDecl, shim, -Werror + cross-target)"
cat > build/tdef_api.h << 'H'
typedef int (*cb_t)(int);
int apply(cb_t cb, int v);
cb_t maker(void);
H
"$BIN" bind build/tdef_api.h -o build/tdef_api.rl
grep -F -q 'extern "C" i32 apply__cb(*mut u8 a0, i32 a1);' build/tdef_api.rl
grep -F -q 'extern "C" *mut u8 maker__cb();' build/tdef_api.rl
[ -f build/tdef_api.rl.shim.c ]
cat > build/tdef_impl.c << 'C'
#include "tdef_api.h"
int apply(cb_t cb, int v) { return cb(v); }
static int add1(int x){ return x+1; }
void* get_add1(void){ return (void*)add1; }
cb_t maker(void){ return add1; }
C
cat > build/use_tdef.rl << 'RL'
import "tdef_api.rl";
extern "C" *mut u8 get_add1();
i32 main() {
    mut *mut u8 cb = get_add1();
    mut i32 a = apply__cb(cb, 20);
    mut *mut u8 cb2 = maker__cb();
    mut i32 b = apply__cb(cb2, 20);
    a + b
}
RL
"$BIN" emit-c build/use_tdef.rl -o build/use_tdef.c
cc -Wall -Werror -O2 -Ibuild -o build/use_tdef_c build/use_tdef.c build/tdef_impl.c build/tdef_api.rl.shim.c
set +e; ./build/use_tdef_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_tdef.rl -o build/use_tdef.s
cc -no-pie -O2 -Ibuild -o build/use_tdef_n build/use_tdef.s build/tdef_impl.c build/tdef_api.rl.shim.c
set +e; ./build/use_tdef_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7o] bind macro/typedef-heavy params (desugared AST fallback, -Werror + cross-target)"
cat > build/td_api.h << 'H'
#define API
typedef unsigned int UINT;
typedef struct Widget Widget;
Widget* widget_new(void);
int widget_do(Widget *w, UINT x);
H
"$BIN" bind build/td_api.h -o build/td_api.rl
grep -F -q 'extern "C" i32 widget_do(*mut i64 a0, u32 a1);' build/td_api.rl
grep -q 'widget_new' build/td_api.rl
cat > build/td_impl.c << 'C'
#include "td_api.h"
struct Widget { int x; };
static struct Widget W = {0};
Widget* widget_new(void){ W.x = 0; return &W; }
int widget_do(Widget *w, UINT x){ w->x += (int)x; return w->x; }
C
cat > build/use_td.rl << 'RL'
import "td_api.rl";
i32 main() {
    mut *mut i64 w = widget_new();
    widget_do(w, 42 as u32)
}
RL
"$BIN" emit-c build/use_td.rl -o build/use_td.c
cc -Wall -Werror -O2 -Ibuild -o build/use_td_c build/use_td.c build/td_impl.c
set +e; ./build/use_td_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_td.rl -o build/use_td.s
cc -no-pie -O2 -Ibuild -o build/use_td_n build/use_td.s build/td_impl.c
set +e; ./build/use_td_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7p] bind typedef return+params resolved via TypedefDecl (cross-target)"
cat > build/tdret_api.h << 'H'
typedef unsigned int UINT;
UINT add_u(UINT a, UINT b);
H
"$BIN" bind build/tdret_api.h -o build/tdret_api.rl
grep -F -q 'extern "C" u32 add_u(u32 a0, u32 a1);' build/tdret_api.rl
cat > build/tdret_impl.c << 'C'
typedef unsigned int UINT;
UINT add_u(UINT a, UINT b){ return a + b; }
C
cat > build/use_tdret.rl << 'RL'
import "tdret_api.rl";
i32 main() {
    mut u32 r = add_u(20 as u32, 22 as u32);
    r as i32
}
RL
"$BIN" emit-c build/use_tdret.rl -o build/use_tdret.c
cc -Wall -Werror -O2 -o build/use_tdret_c build/use_tdret.c build/tdret_impl.c
set +e; ./build/use_tdret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_tdret.rl -o build/use_tdret.s
cc -no-pie -O2 -o build/use_tdret_n build/use_tdret.s build/tdret_impl.c
set +e; ./build/use_tdret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7q] bind chained typedef resolution (cross-target)"
cat > build/tdchain.h << 'H'
typedef unsigned int UINT;
typedef UINT DWORD;
typedef DWORD DWORD2;
DWORD2 add_dw(DWORD2 a, DWORD b);
H
"$BIN" bind build/tdchain.h -o build/tdchain.rl
grep -F -q 'extern "C" u32 add_dw(u32 a0, u32 a1);' build/tdchain.rl
cat > build/tdchain_impl.c << 'C'
typedef unsigned int UINT;
typedef UINT DWORD;
typedef DWORD DWORD2;
DWORD2 add_dw(DWORD2 a, DWORD b){ return a + b; }
C
cat > build/use_tdchain.rl << 'RL'
import "tdchain.rl";
i32 main() {
    mut u32 r = add_dw(20 as u32, 22 as u32);
    r as i32
}
RL
"$BIN" emit-c build/use_tdchain.rl -o build/use_tdchain.c
cc -Wall -Werror -O2 -o build/use_tdchain_c build/use_tdchain.c build/tdchain_impl.c
set +e; ./build/use_tdchain_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_tdchain.rl -o build/use_tdchain.s
cc -no-pie -O2 -o build/use_tdchain_n build/use_tdchain.s build/tdchain_impl.c
set +e; ./build/use_tdchain_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7r] bind struct-by-value param flat shim (C-compatible, cross-target)"
cat > build/sbv.h << 'H'
typedef struct Pair { int a; int b; } Pair;
int sum_pair(Pair p);
int ok42(void);
H
"$BIN" bind build/sbv.h -o build/sbv.rl
grep -F -q 'extern "C" i32 sum_pair__flat(i32 a0, i32 a1);' build/sbv.rl
grep -F -q 'extern "C" i32 ok42();' build/sbv.rl
[ -f build/sbv.rl.shim.c ]
cat > build/sbv_impl.c << 'C'
#include "sbv.h"
int sum_pair(Pair p){ return p.a + p.b; }
int ok42(void){ return 42; }
C
cat > build/use_sbv.rl << 'RL'
import "sbv.rl";
i32 main() {
    mut i32 a = sum_pair__flat(20, 22);
    mut i32 b = ok42();
    if (a == 42) { return b; }
    0
}
RL
"$BIN" emit-c build/use_sbv.rl -o build/use_sbv.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbv_c build/use_sbv.c build/sbv_impl.c build/sbv.rl.shim.c
set +e; ./build/use_sbv_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbv.rl -o build/use_sbv.s
cc -no-pie -O2 -Ibuild -o build/use_sbv_n build/use_sbv.s build/sbv_impl.c build/sbv.rl.shim.c
set +e; ./build/use_sbv_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7s] bind enum typedef param/return (cross-target)"
cat > build/enum_api.h << 'H'
typedef enum { RED=1, GREEN=2 } Color;
int paint(Color c);
H
"$BIN" bind build/enum_api.h -o build/enum_api.rl
grep -F -q 'extern "C" i32 paint(i32 a0);' build/enum_api.rl
cat > build/enum_impl.c << 'C'
typedef enum { RED=1, GREEN=2 } Color;
int paint(Color c){ return (int)c + 40; }
C
cat > build/use_enum.rl << 'RL'
import "enum_api.rl";
i32 main() { paint(2 as i32) }
RL
"$BIN" emit-c build/use_enum.rl -o build/use_enum.c
cc -Wall -Werror -O2 -o build/use_enum_c build/use_enum.c build/enum_impl.c
set +e; ./build/use_enum_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_enum.rl -o build/use_enum.s
cc -no-pie -O2 -o build/use_enum_n build/use_enum.s build/enum_impl.c
set +e; ./build/use_enum_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7l] bind fnptr-return+fnptr-param combo auto-lowering (shim, -Werror + cross-target)"
cat > build/combo_api.h << 'H'
void (*signal_like(int sig, void (*func)(int)))(int);
int apply_cb(int (*cb)(int), int v);
void *get_handler42(void);
void *get_add1(void);
H
"$BIN" bind build/combo_api.h -o build/combo_api.rl
grep -F -q 'extern "C" *mut u8 signal_like__cb(i32 a0, *mut u8 a1);' build/combo_api.rl
grep -F -q 'extern "C" i32 apply_cb__cb(*mut u8 a0, i32 a1);' build/combo_api.rl
[ -f build/combo_api.rl.shim.c ]
grep -q 'signal_like__cb' build/combo_api.rl.shim.c
cat > build/combo_impl.c << 'C'
static void (*stored)(int) = 0;
static void handler42(int x) { (void)x; }
void (*signal_like(int sig, void (*func)(int)))(int) {
    (void)sig;
    void (*prev)(int) = stored;
    stored = func;
    return prev;
}
int apply_cb(int (*cb)(int), int v) { return cb(v); }
static int add1(int x) { return x + 1; }
void *get_add1(void) { return (void*)add1; }
void *get_handler42(void) { return (void*)handler42; }
C
cat > build/use_combo.rl << 'RL'
import "combo_api.rl";
i32 main() {
    mut *mut u8 h = get_handler42();
    mut *mut u8 prev = signal_like__cb(1, h);
    mut *mut u8 cb = get_add1();
    mut i32 r = apply_cb__cb(cb, 41);
    if ((prev as i64) == (0 as i64)) { return r; }
    r
}
RL
"$BIN" emit-c build/use_combo.rl -o build/use_combo.c
cc -Wall -Werror -O2 -o build/use_combo_c build/use_combo.c build/combo_impl.c build/combo_api.rl.shim.c
set +e; ./build/use_combo_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_combo.rl -o build/use_combo.s
cc -no-pie -O2 -o build/use_combo_n build/use_combo.s build/combo_impl.c build/combo_api.rl.shim.c
set +e; ./build/use_combo_n; rc=$?; set -e
[ "$rc" -eq 42 ]


echo "[7t] bind struct-by-value return out-pointer shim (cross-target)"
cat > build/sbvret.h << 'H'
struct P { long a; long b; };
struct P make_p(long a, long b);
long sum_p(long a, long b);
H
"$BIN" bind build/sbvret.h -o build/sbvret.rl
grep -F -q 'extern "C" void make_p__out(*mut u8 out, i64 a0, i64 a1);' build/sbvret.rl
grep -F -q 'extern "C" i64 sum_p(i64 a0, i64 a1);' build/sbvret.rl
[ -f build/sbvret.rl.shim.c ]
cat > build/sbvret_impl.c << 'C'
#include "sbvret.h"
struct P make_p(long a, long b){ struct P p; p.a=a; p.b=b; return p; }
long sum_p(long a, long b){ return a+b; }
C
cat > build/use_sbvret.rl << 'RL'
import "sbvret.rl";
struct P { i64 a; i64 b; }
i32 main() {
    mut P p = P { a: 0 as i64, b: 0 as i64 };
    mut *mut P pp = &p;
    make_p__out(pp as *mut u8, 20 as i64, 22 as i64);
    mut i64 s = p.a + p.b;
    s as i32
}
RL
"$BIN" emit-c build/use_sbvret.rl -o build/use_sbvret.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbvret_c build/use_sbvret.c build/sbvret_impl.c build/sbvret.rl.shim.c
set +e; ./build/use_sbvret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbvret.rl -o build/use_sbvret.s
cc -no-pie -O2 -Ibuild -o build/use_sbvret_n build/use_sbvret.s build/sbvret_impl.c build/sbvret.rl.shim.c
set +e; ./build/use_sbvret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7u] bind nested struct-by-value param flat shim (cross-target)"
cat > build/sbvn.h << 'H'
struct Inner { int x; int y; };
struct Outer { struct Inner in; int z; };
int sum_outer(struct Outer o);
H
"$BIN" bind build/sbvn.h -o build/sbvn.rl
grep -F -q 'extern "C" i32 sum_outer__flat(i32 a0, i32 a1, i32 a2);' build/sbvn.rl
[ -f build/sbvn.rl.shim.c ]
cat > build/sbvn_impl.c << 'C'
#include "sbvn.h"
int sum_outer(struct Outer o){ return o.in.x + o.in.y + o.z; }
C
cat > build/use_sbvn.rl << 'RL'
import "sbvn.rl";
i32 main() { sum_outer__flat(10, 12, 20) }
RL
"$BIN" emit-c build/use_sbvn.rl -o build/use_sbvn.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbvn_c build/use_sbvn.c build/sbvn_impl.c build/sbvn.rl.shim.c
set +e; ./build/use_sbvn_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbvn.rl -o build/use_sbvn.s
cc -no-pie -O2 -Ibuild -o build/use_sbvn_n build/use_sbvn.s build/sbvn_impl.c build/sbvn.rl.shim.c
set +e; ./build/use_sbvn_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[8] stdlib import (c + native)"
"$BIN" build examples/std_math.rl -o build/stdtest --target c
set +e; ./build/stdtest; rc=$?; set -e
[ "$rc" -eq 20 ]
"$BIN" build examples/std_math.rl -o build/stdtest_n
set +e; ./build/stdtest_n; rc=$?; set -e
[ "$rc" -eq 20 ]
"$BIN" build examples/std_core.rl -o build/stdcore_c --target c
set +e; ./build/stdcore_c; rc=$?; set -e
[ "$rc" -eq 19 ]
"$BIN" build examples/std_core.rl -o build/stdcore_n
set +e; ./build/stdcore_n; rc=$?; set -e
[ "$rc" -eq 19 ]
"$BIN" build examples/std_str.rl -o build/stdstr_c --target c
set +e; ./build/stdstr_c; rc=$?; set -e
[ "$rc" -eq 5 ]
"$BIN" build examples/std_str.rl -o build/stdstr_n
set +e; ./build/stdstr_n; rc=$?; set -e
[ "$rc" -eq 5 ]

echo "[9] float types slice (C backend + native ABI pass-through)"
cat > build/fp_api.h << 'H'
double add_d(double a, double b);
float add_f(float a, float b);
int fp_ok(void);
H
"$BIN" bind build/fp_api.h -o build/fp_api.rl
grep -F -q 'extern "C" f64 add_d(f64 a0, f64 a1);' build/fp_api.rl
grep -F -q 'extern "C" f32 add_f(f32 a0, f32 a1);' build/fp_api.rl
cat > build/fp_impl.c << 'C'
double add_d(double a, double b) { return a + b; }
float add_f(float a, float b) { return a + b; }
int fp_ok(void) {
    double d = add_d(20.0, 22.0);
    float f = add_f(1.0f, 2.0f);
    return (d > 41.9 && d < 42.1 && f > 2.9f && f < 3.1f) ? 42 : 0;
}
C
cat > build/use_fp.rl << 'RL'
import "fp_api.rl";
i32 main() { fp_ok() }
RL
"$BIN" emit-c build/use_fp.rl -o build/use_fp.c
cc -Wall -Werror -O2 -o build/use_fp_c build/use_fp.c build/fp_impl.c
set +e; ./build/use_fp_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_fp.rl -o build/use_fp.s
cc -no-pie -O2 -o build/use_fp_n build/use_fp.s build/fp_impl.c
set +e; ./build/use_fp_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[9b] float varargs (SysV XMM/AL, cross-target)"
cat > build/vf_impl.c << 'C'
#include <stdarg.h>
double sumd(int count, ...) {
    va_list ap; va_start(ap, count);
    double s = 0.0;
    for (int i=0;i<count;i++) s += va_arg(ap, double);
    va_end(ap); return s;
}
double d20(void){ return 20.0; }
double d22(void){ return 22.0; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
cat > build/use_vf.rl << 'RL'
extern "C" f64 sumd(i32 count, ...);
extern "C" f64 d20();
extern "C" f64 d22();
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut f64 v = sumd(2, d20(), d22());
    d_ok(v)
}
RL
"$BIN" emit-c build/use_vf.rl -o build/use_vf.c
cc -Wall -Werror -O2 -o build/use_vf_c build/use_vf.c build/vf_impl.c
set +e; ./build/use_vf_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_vf.rl -o build/use_vf.s
cc -no-pie -O2 -o build/use_vf_n build/use_vf.s build/vf_impl.c
set +e; ./build/use_vf_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[9c] float literals/arith/compare + mixed varargs (cross-target)"
cat > build/vf2_impl.c << 'C'
#include <stdarg.h>
double sumd(int count, ...) {
    va_list ap; va_start(ap, count);
    double s = 0.0;
    for (int i=0;i<count;i++) s += va_arg(ap, double);
    va_end(ap); return s;
}
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
cat > build/use_vf2.rl << 'RL'
extern "C" f64 sumd(i32 count, ...);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut f64 a = 10.5;
    mut f64 b = 31.5;
    mut f64 c = a + b;
    mut f64 d = c - 1.0;
    mut f64 e = d * 2.0;
    mut f64 f = e / 2.0;
    mut f64 g = f + 1.0;
    if (g > 41.9) {
        if (g < 42.1) {
            mut f64 v = sumd(2, 20.0, 22.0);
            return d_ok(v);
        }
    }
    0
}
RL
"$BIN" emit-c build/use_vf2.rl -o build/use_vf2.c
cc -Wall -Werror -O2 -o build/use_vf2_c build/use_vf2.c build/vf2_impl.c
set +e; ./build/use_vf2_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_vf2.rl -o build/use_vf2.s
cc -no-pie -O2 -o build/use_vf2_n build/use_vf2.s build/vf2_impl.c
set +e; ./build/use_vf2_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[9d] int<->f64 casts (cross-target)"
cat > build/cast_impl.c << 'C'
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
cat > build/use_cast.rl << 'RL'
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut i32 x = 42;
    mut f64 y = x as f64;
    mut i32 z = y as i32;
    if (z == 42) {
        mut f64 w = (z as f64) + 0.0;
        return d_ok(w);
    }
    0
}
RL
"$BIN" emit-c build/use_cast.rl -o build/use_cast.c
cc -Wall -Werror -O2 -o build/use_cast_c build/use_cast.c build/cast_impl.c
set +e; ./build/use_cast_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_cast.rl -o build/use_cast.s
cc -no-pie -O2 -o build/use_cast_n build/use_cast.s build/cast_impl.c
set +e; ./build/use_cast_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[9e] f32 cast/conversion + ABI (cross-target)"
cat > build/f32_impl.c << 'C'
float add_f(float a, float b) { return a + b; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
cat > build/use_f32.rl << 'RL'
extern "C" f32 add_f(f32 a, f32 b);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut f32 a = 20.0 as f32;
    mut f32 b = 22.0 as f32;
    mut f32 c = add_f(a, b);
    mut f64 d = c as f64;
    mut i32 i = d as i32;
    if (i == 42) { return d_ok(d); }
    0
}
RL
"$BIN" emit-c build/use_f32.rl -o build/use_f32.c
cc -Wall -Werror -O2 -o build/use_f32_c build/use_f32.c build/f32_impl.c
set +e; ./build/use_f32_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_f32.rl -o build/use_f32.s
cc -no-pie -O2 -o build/use_f32_n build/use_f32.s build/f32_impl.c
set +e; ./build/use_f32_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[9f] f32 literal suffix (cross-target)"
cat > build/f32lit_impl.c << 'C'
float add_f(float a, float b) { return a + b; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
cat > build/use_f32lit.rl << 'RL'
extern "C" f32 add_f(f32 a, f32 b);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut f32 a = 20.0f;
    mut f32 b = 22.0f;
    mut f32 c = add_f(a, b);
    return d_ok(c as f64);
}
RL
"$BIN" emit-c build/use_f32lit.rl -o build/use_f32lit.c
cc -Wall -Werror -O2 -o build/use_f32lit_c build/use_f32lit.c build/f32lit_impl.c
set +e; ./build/use_f32lit_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_f32lit.rl -o build/use_f32lit.s
cc -no-pie -O2 -o build/use_f32lit_n build/use_f32lit.s build/f32lit_impl.c
set +e; ./build/use_f32lit_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "ALL FULL TESTS PASSED"
