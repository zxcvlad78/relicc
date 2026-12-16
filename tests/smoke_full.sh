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

echo "[6au] extern aggregate-by-value ptr+i64 regpair direct native+c (no shim)"
cat > build/agg_ptrpair.rl << 'RL'
struct P { *mut i32 p; i64 n; }
extern "C" P make_p(*mut i32 p, i64 n);
extern "C" i64 sum_p(P s);
i32 main() {
    mut i32 x = 40;
    mut P p = make_p(&mut x, 2 as i64);
    sum_p(p) as i32
}
RL
cat > build/agg_ptrpair_impl.c << 'C'
struct P { int *p; long n; };
struct P make_p(int *p, long n){ struct P s; s.p=p; s.n=n; return s; }
long sum_p(struct P s){ return (long)(*s.p) + s.n; }
C
"$BIN" emit-c build/agg_ptrpair.rl -o build/agg_ptrpair.c
cc -Wall -Werror -O2 -o build/agg_ptrpair_c build/agg_ptrpair.c build/agg_ptrpair_impl.c
set +e; ./build/agg_ptrpair_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_ptrpair.rl -o build/agg_ptrpair.s
cc -no-pie -O2 -o build/agg_ptrpair_n build/agg_ptrpair.s build/agg_ptrpair_impl.c
set +e; ./build/agg_ptrpair_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6aa] extern aggregate-by-value 2xINTEGER (SysV regpair) direct native+c (no shim)"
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
"$BIN" emit-asm build/aggabi.rl -o build/aggabi.s
cc -no-pie -O2 -o build/aggabi_n build/aggabi.s build/aggabi_impl.c
set +e; ./build/aggabi_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ab] extern large aggregate (MEMORY-class) sret return + by-value param native+c (no shim)"
cat > build/aggabi2.rl << 'RL'
struct Big { i64 a; i64 b; i64 c; }
extern "C" Big make_big(i64 a, i64 b, i64 c);
extern "C" i64 sum_big(Big p);
extern "C" Big add_one(Big p);
i32 main() {
    mut Big p = make_big(10 as i64, 20 as i64, 11 as i64);
    mut i64 s = sum_big(p);
    mut Big r = add_one(p);
    mut i64 s2 = sum_big(r);
    (s + (s2 - s)) as i32
}
RL
cat > build/aggabi2_impl.c << 'C'
struct Big { long a; long b; long c; };
struct Big make_big(long a, long b, long c){ struct Big p; p.a=a; p.b=b; p.c=c; return p; }
long sum_big(struct Big p){ return p.a + p.b + p.c; }
struct Big add_one(struct Big p){ struct Big r; r.a=p.a+1; r.b=p.b; r.c=p.c; return r; }
C
"$BIN" emit-c build/aggabi2.rl -o build/aggabi2.c
cc -Wall -Werror -O2 -o build/aggabi2_c build/aggabi2.c build/aggabi2_impl.c
set +e; ./build/aggabi2_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/aggabi2.rl -o build/aggabi2.s
cc -no-pie -O2 -o build/aggabi2_n build/aggabi2.s build/aggabi2_impl.c
set +e; ./build/aggabi2_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# unsupported aggregate classification still guarded (no silent miscompile)
# 5 fields spanning >2 eightbytes is not covered by the 2-eightbyte regpair path
cat > build/aggabi2_bad.rl << 'RL'
struct Bad { i32 a; i32 b; i64 c; i32 d; }
extern "C" i32 sum_bad(Bad p);
i32 main() { 0 }
RL
set +e
"$BIN" build build/aggabi2_bad.rl -o build/aggabi2_bad_n >build/aggabi2_bad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/aggabi2_bad.out

echo "[6az] MEMORY-class mixed 8B/4B scalar (i64,i64,i32) 20-byte aggregate by-value (param+return) direct native+c (no shim)"
cat > build/agg_mem204.rl << 'RL'
struct M { i64 a; i64 b; i32 c; }
extern "C" M make_m(i64 a, i64 b, i32 c);
extern "C" i64 sum_m(M m);
i32 main() {
    mut M m = make_m(10 as i64, 12 as i64, 20);
    sum_m(m) as i32
}
RL
cat > build/agg_mem204_impl.c << 'C'
struct M { long a; long b; int c; };
struct M make_m(long a,long b,int c){ struct M m; m.a=a;m.b=b;m.c=c; return m; }
long sum_m(struct M m){ return m.a + m.b + (long)m.c; }
C
"$BIN" emit-c build/agg_mem204.rl -o build/agg_mem204.c
cc -Wall -Werror -O2 -o build/agg_mem204_c build/agg_mem204.c build/agg_mem204_impl.c
set +e; ./build/agg_mem204_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mem204.rl -o build/agg_mem204.s
cc -no-pie -O2 -o build/agg_mem204_n build/agg_mem204.s build/agg_mem204_impl.c
set +e; ./build/agg_mem204_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# other eightbyte-aligned mixed layouts (each field own eightbyte)
cat > build/agg_mem244.rl << 'RL'
struct M2 { i32 a; i64 b; i64 c; }
extern "C" M2 make_m2(i32 a, i64 b, i64 c);
extern "C" i64 sum_m2(M2 m);
i32 main() {
    mut M2 m = make_m2(10, 12 as i64, 20 as i64);
    sum_m2(m) as i32
}
RL
cat > build/agg_mem244_impl.c << 'C'
struct M2 { int a; long b; long c; };
struct M2 make_m2(int a,long b,long c){ struct M2 m; m.a=a;m.b=b;m.c=c; return m; }
long sum_m2(struct M2 m){ return (long)m.a + m.b + m.c; }
C
"$BIN" emit-c build/agg_mem244.rl -o build/agg_mem244.c
cc -Wall -Werror -O2 -o build/agg_mem244_c build/agg_mem244.c build/agg_mem244_impl.c
set +e; ./build/agg_mem244_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mem244.rl -o build/agg_mem244.s
cc -no-pie -O2 -o build/agg_mem244_n build/agg_mem244.s build/agg_mem244_impl.c
set +e; ./build/agg_mem244_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6av] MEMORY-class mixed i64/i64/f64 aggregate by-value (param+return) direct native+c (no shim)"
cat > build/agg_memmix.rl << 'RL'
struct M { i64 a; i64 b; f64 c; }
extern "C" M make_m(i64 a, i64 b, f64 c);
extern "C" f64 sum_m(M m);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut M m = make_m(10 as i64, 20 as i64, 12.0);
    mut f64 s = sum_m(m);
    d_ok(s)
}
RL
cat > build/agg_memmix_impl.c << 'C'
struct M { long a; long b; double c; };
struct M make_m(long a,long b,double c){ struct M m; m.a=a;m.b=b;m.c=c; return m; }
double sum_m(struct M m){ return (double)m.a + (double)m.b + m.c; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
"$BIN" emit-c build/agg_memmix.rl -o build/agg_memmix.c
cc -Wall -Werror -O2 -o build/agg_memmix_c build/agg_memmix.c build/agg_memmix_impl.c
set +e; ./build/agg_memmix_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_memmix.rl -o build/agg_memmix.s
cc -no-pie -O2 -o build/agg_memmix_n build/agg_memmix.s build/agg_memmix_impl.c
set +e; ./build/agg_memmix_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6at] MEMORY-class 3x f64 aggregate by-value (param+return) direct native+c (no shim)"
cat > build/agg_mem3f64.rl << 'RL'
struct V3 { f64 a; f64 b; f64 c; }
extern "C" V3 make3(f64 a, f64 b, f64 c);
extern "C" f64 sum3(V3 v);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut V3 v = make3(10.0, 20.0, 12.0);
    mut f64 s = sum3(v);
    d_ok(s)
}
RL
cat > build/agg_mem3f64_impl.c << 'C'
struct V3 { double a; double b; double c; };
struct V3 make3(double a,double b,double c){ struct V3 v; v.a=a; v.b=b; v.c=c; return v; }
double sum3(struct V3 v){ return v.a+v.b+v.c; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
"$BIN" emit-c build/agg_mem3f64.rl -o build/agg_mem3f64.c
cc -Wall -Werror -O2 -o build/agg_mem3f64_c build/agg_mem3f64.c build/agg_mem3f64_impl.c
set +e; ./build/agg_mem3f64_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mem3f64.rl -o build/agg_mem3f64.s
cc -no-pie -O2 -o build/agg_mem3f64_n build/agg_mem3f64.s build/agg_mem3f64_impl.c
set +e; ./build/agg_mem3f64_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ap] MEMORY-class 4x i64 aggregate by-value (param+return) direct native+c (no shim)"
cat > build/agg_mem4.rl << 'RL'
struct B4 { i64 a; i64 b; i64 c; i64 d; }
extern "C" B4 make4(i64 a, i64 b, i64 c, i64 d);
extern "C" i64 sum4(B4 p);
i32 main() {
    mut B4 p = make4(1 as i64, 2 as i64, 3 as i64, 36 as i64);
    sum4(p) as i32
}
RL
cat > build/agg_mem4_impl.c << 'C'
struct B4 { long a; long b; long c; long d; };
struct B4 make4(long a,long b,long c,long d){ struct B4 p; p.a=a;p.b=b;p.c=c;p.d=d; return p; }
long sum4(struct B4 p){ return p.a+p.b+p.c+p.d; }
C
"$BIN" emit-c build/agg_mem4.rl -o build/agg_mem4.c
cc -Wall -Werror -O2 -o build/agg_mem4_c build/agg_mem4.c build/agg_mem4_impl.c
set +e; ./build/agg_mem4_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mem4.rl -o build/agg_mem4.s
cc -no-pie -O2 -o build/agg_mem4_n build/agg_mem4.s build/agg_mem4_impl.c
set +e; ./build/agg_mem4_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ad] extern 1-eightbyte aggregate-by-value (INTEGER/SSE) direct native+c (no shim)"
cat > build/aggabi1.rl << 'RL'
struct S { i64 a; }
struct F { f64 v; }
extern "C" S make_s(i64 a);
extern "C" i64 get_s(S s);
extern "C" F make_f(f64 v);
extern "C" f64 get_f(F f);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut S s = make_s(20 as i64);
    mut i64 a = get_s(s);
    mut F f = make_f(22.0);
    mut f64 v = get_f(f);
    mut f64 sum = (a as f64) + v;
    d_ok(sum)
}
RL
cat > build/aggabi1_impl.c << 'C'
struct S { long a; };
struct F { double v; };
struct S make_s(long a){ struct S s; s.a=a; return s; }
long get_s(struct S s){ return s.a; }
struct F make_f(double v){ struct F f; f.v=v; return f; }
double get_f(struct F f){ return f.v; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
"$BIN" emit-c build/aggabi1.rl -o build/aggabi1.c
cc -Wall -Werror -O2 -o build/aggabi1_c build/aggabi1.c build/aggabi1_impl.c
set +e; ./build/aggabi1_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/aggabi1.rl -o build/aggabi1.s
cc -no-pie -O2 -o build/aggabi1_n build/aggabi1.s build/aggabi1_impl.c
set +e; ./build/aggabi1_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ae] extern mixed INTEGER+SSE aggregate-by-value (regpair) direct native+c (no shim)"
cat > build/aggmix.rl << 'RL'
struct M { i64 a; f64 b; }
extern "C" M make_m(i64 a, f64 b);
extern "C" f64 sum_m(M m);
extern "C" i32 d_ok(f64 v);
i32 main() {
    mut M m = make_m(20 as i64, 22.0);
    mut f64 s = sum_m(m);
    d_ok(s)
}
RL
cat > build/aggmix_impl.c << 'C'
struct M { long a; double b; };
struct M make_m(long a, double b){ struct M m; m.a=a; m.b=b; return m; }
double sum_m(struct M m){ return (double)m.a + m.b; }
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
"$BIN" emit-c build/aggmix.rl -o build/aggmix.c
cc -Wall -Werror -O2 -o build/aggmix_c build/aggmix.c build/aggmix_impl.c
set +e; ./build/aggmix_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/aggmix.rl -o build/aggmix.s
cc -no-pie -O2 -o build/aggmix_n build/aggmix.s build/aggmix_impl.c
set +e; ./build/aggmix_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6af] packed 2xi32/u32 aggregate-by-value (1 eightbyte) direct native+c (no shim)"
cat > build/agg_p2.rl << 'RL'
struct P2 { i32 a; i32 b; }
extern "C" P2 make_p2(i32 a, i32 b);
extern "C" i32 sum_p2(P2 p);
i32 main() {
    mut P2 p = make_p2(-10, 52);
    sum_p2(p)
}
RL
cat > build/agg_p2_impl.c << 'C'
struct P2 { int a; int b; };
struct P2 make_p2(int a, int b){ struct P2 p; p.a=a; p.b=b; return p; }
int sum_p2(struct P2 p){ return p.a + p.b; }
C
"$BIN" emit-c build/agg_p2.rl -o build/agg_p2.c
cc -Wall -Werror -O2 -o build/agg_p2_c build/agg_p2.c build/agg_p2_impl.c
set +e; ./build/agg_p2_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_p2.rl -o build/agg_p2.s
cc -no-pie -O2 -o build/agg_p2_n build/agg_p2.s build/agg_p2_impl.c
set +e; ./build/agg_p2_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_p2u.rl << 'RL'
struct P2u { u32 a; u32 b; }
extern "C" P2u make_p2u(u32 a, u32 b);
extern "C" u32 sum_p2u(P2u p);
i32 main() {
    mut P2u p = make_p2u(20 as u32, 22 as u32);
    sum_p2u(p) as i32
}
RL
cat > build/agg_p2u_impl.c << 'C'
struct P2u { unsigned a; unsigned b; };
struct P2u make_p2u(unsigned a, unsigned b){ struct P2u p; p.a=a; p.b=b; return p; }
unsigned sum_p2u(struct P2u p){ return p.a + p.b; }
C
"$BIN" emit-c build/agg_p2u.rl -o build/agg_p2u.c
cc -Wall -Werror -O2 -o build/agg_p2u_c build/agg_p2u.c build/agg_p2u_impl.c
set +e; ./build/agg_p2u_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_p2u.rl -o build/agg_p2u.s
cc -no-pie -O2 -o build/agg_p2u_n build/agg_p2u.s build/agg_p2u_impl.c
set +e; ./build/agg_p2u_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# unsupported non-8B-scalar aggregate still guarded (no silent miscompile)
# 5xi32 (20 bytes, 3 eightbytes) is not covered by the 3/4xi32 regpair path
cat > build/agg_non8.rl << 'RL'
struct P5 { i32 a; i32 b; i32 c; i32 d; i32 e; }
extern "C" i32 sum_p5(P5 p);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_non8.rl -o build/agg_non8_n >build/agg_non8.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_non8.out
cat > build/agg_non8b.rl << 'RL'
struct Bad3 { i64 a; i32 b; i32 c; i32 d; }
extern "C" i64 sum_bad3(Bad3 s);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_non8b.rl -o build/agg_non8b_n >build/agg_non8b.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_non8b.out

echo "[6ag] packed 4xi16 aggregate-by-value (1 eightbyte) direct native+c (no shim)"
cat > build/agg_p4.rl << 'RL'
struct P4 { i16 a; i16 b; i16 c; i16 d; }
extern "C" P4 make_p4(i16 a, i16 b, i16 c, i16 d);
extern "C" i32 sum_p4(P4 p);
i32 main() {
    mut P4 p = make_p4(-10 as i16, 20 as i16, 30 as i16, 2 as i16);
    sum_p4(p)
}
RL
cat > build/agg_p4_impl.c << 'C'
struct P4 { short a; short b; short c; short d; };
struct P4 make_p4(short a, short b, short c, short d){ struct P4 p; p.a=a; p.b=b; p.c=c; p.d=d; return p; }
int sum_p4(struct P4 p){ return (int)p.a + (int)p.b + (int)p.c + (int)p.d; }
C
"$BIN" emit-c build/agg_p4.rl -o build/agg_p4.c
cc -Wall -Werror -O2 -o build/agg_p4_c build/agg_p4.c build/agg_p4_impl.c
set +e; ./build/agg_p4_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_p4.rl -o build/agg_p4.s
cc -no-pie -O2 -o build/agg_p4_n build/agg_p4.s build/agg_p4_impl.c
set +e; ./build/agg_p4_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ah] packed 8xi8/u8 aggregate-by-value (1 eightbyte) direct native+c (no shim)"
cat > build/agg_p8.rl << 'RL'
struct P8 { u8 a; u8 b; u8 c; u8 d; u8 e; u8 f; u8 g; u8 h; }
extern "C" P8 make_p8(u8 a, u8 b, u8 c, u8 d, u8 e, u8 f, u8 g, u8 h);
extern "C" i32 sum_p8(P8 p);
i32 main() {
    mut P8 p = make_p8(1 as u8, 2 as u8, 3 as u8, 4 as u8, 5 as u8, 6 as u8, 7 as u8, 14 as u8);
    sum_p8(p)
}
RL
cat > build/agg_p8_impl.c << 'C'
struct P8 { unsigned char a,b,c,d,e,f,g,h; };
struct P8 make_p8(unsigned char a,unsigned char b,unsigned char c,unsigned char d,unsigned char e,unsigned char f,unsigned char g,unsigned char h){ struct P8 p; p.a=a;p.b=b;p.c=c;p.d=d;p.e=e;p.f=f;p.g=g;p.h=h; return p; }
int sum_p8(struct P8 p){ return (int)p.a+p.b+p.c+p.d+p.e+p.f+p.g+p.h; }
C
"$BIN" emit-c build/agg_p8.rl -o build/agg_p8.c
cc -Wall -Werror -O2 -o build/agg_p8_c build/agg_p8.c build/agg_p8_impl.c
set +e; ./build/agg_p8_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_p8.rl -o build/agg_p8.s
cc -no-pie -O2 -o build/agg_p8_n build/agg_p8.s build/agg_p8_impl.c
set +e; ./build/agg_p8_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ai] mixed-small-field aggregate-by-value (1 eightbyte) direct native+c (no shim) + padded-layout guard"
cat > build/agg_mixedsmall.rl << 'RL'
struct M { i32 a; i16 b; i16 c; }
extern "C" M make_m(i32 a, i16 b, i16 c);
extern "C" i32 sum_m(M m);
i32 main() {
    mut M m = make_m(20, 10 as i16, 12 as i16);
    sum_m(m)
}
RL
cat > build/agg_mixedsmall_impl.c << 'C'
struct M { int a; short b; short c; };
struct M make_m(int a, short b, short c){ struct M m; m.a=a; m.b=b; m.c=c; return m; }
int sum_m(struct M m){ return m.a + (int)m.b + (int)m.c; }
C
"$BIN" emit-c build/agg_mixedsmall.rl -o build/agg_mixedsmall.c
cc -Wall -Werror -O2 -o build/agg_mixedsmall_c build/agg_mixedsmall.c build/agg_mixedsmall_impl.c
set +e; ./build/agg_mixedsmall_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mixedsmall.rl -o build/agg_mixedsmall.s
cc -no-pie -O2 -o build/agg_mixedsmall_n build/agg_mixedsmall.s build/agg_mixedsmall_impl.c
set +e; ./build/agg_mixedsmall_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# padded C-layout mixed-small case must be guarded (was silent miscompile risk: native!=C)
cat > build/agg_mixedsmall_pad.rl << 'RL'
struct M2 { i16 a; i32 b; i16 c; }
extern "C" M2 make_m2(i16 a, i32 b, i16 c);
extern "C" i32 sum_m2(M2 m);
i32 main() { mut M2 m = make_m2(1 as i16, 2, 3 as i16); sum_m2(m) }
RL
set +e
"$BIN" build build/agg_mixedsmall_pad.rl -o build/agg_mixedsmall_pad_n >build/agg_mixedsmall_pad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_mixedsmall_pad.out

echo "[6an] mixed-small aggregate {i16,i8,i8} (32-bit, no-padding) direct native+c (no shim)"
cat > build/agg_mix3.rl << 'RL'
struct M3 { i16 a; i8 b; i8 c; }
extern "C" M3 make3(i16 a, i8 b, i8 c);
extern "C" i32 sum3(M3 s);
i32 main() {
    mut M3 s = make3(-10 as i16, 20 as i8, 32 as i8);
    sum3(s)
}
RL
cat > build/agg_mix3_impl.c << 'C'
struct M3 { short a; signed char b; signed char c; };
struct M3 make3(short a, signed char b, signed char c){ struct M3 s; s.a=a; s.b=b; s.c=c; return s; }
int sum3(struct M3 s){ return (int)s.a + (int)s.b + (int)s.c; }
C
"$BIN" emit-c build/agg_mix3.rl -o build/agg_mix3.c
cc -Wall -Werror -O2 -o build/agg_mix3_c build/agg_mix3.c build/agg_mix3_impl.c
set +e; ./build/agg_mix3_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mix3.rl -o build/agg_mix3.s
cc -no-pie -O2 -o build/agg_mix3_n build/agg_mix3.s build/agg_mix3_impl.c
set +e; ./build/agg_mix3_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6as] mixed-size 2-eightbyte regpair {i64,i32}/{i32,i64} direct native+c (no shim)"
cat > build/agg_i64i32.rl << 'RL'
struct S { i64 a; i32 b; }
extern "C" S make_s(i64 a, i32 b);
extern "C" i64 sum(S s);
i32 main() {
    mut S s = make_s(40 as i64, 2);
    sum(s) as i32
}
RL
cat > build/agg_i64i32_impl.c << 'C'
struct S { long a; int b; };
struct S make_s(long a, int b){ struct S s; s.a=a; s.b=b; return s; }
long sum(struct S s){ return s.a + (long)s.b; }
C
"$BIN" emit-c build/agg_i64i32.rl -o build/agg_i64i32.c
cc -Wall -Werror -O2 -o build/agg_i64i32_c build/agg_i64i32.c build/agg_i64i32_impl.c
set +e; ./build/agg_i64i32_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_i64i32.rl -o build/agg_i64i32.s
cc -no-pie -O2 -o build/agg_i64i32_n build/agg_i64i32.s build/agg_i64i32_impl.c
set +e; ./build/agg_i64i32_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_i32i64.rl << 'RL'
struct S2 { i32 a; i64 b; }
extern "C" S2 make_s2(i32 a, i64 b);
extern "C" i64 sum2(S2 s);
i32 main() {
    mut S2 s = make_s2(2, 40 as i64);
    sum2(s) as i32
}
RL
cat > build/agg_i32i64_impl.c << 'C'
struct S2 { int a; long b; };
struct S2 make_s2(int a, long b){ struct S2 s; s.a=a; s.b=b; return s; }
long sum2(struct S2 s){ return (long)s.a + s.b; }
C
"$BIN" emit-c build/agg_i32i64.rl -o build/agg_i32i64.c
cc -Wall -Werror -O2 -o build/agg_i32i64_c build/agg_i32i64.c build/agg_i32i64_impl.c
set +e; ./build/agg_i32i64_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_i32i64.rl -o build/agg_i32i64.s
cc -no-pie -O2 -o build/agg_i32i64_n build/agg_i32i64.s build/agg_i32i64_impl.c
set +e; ./build/agg_i32i64_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ar] mixed f32+i32/u32 aggregate-by-value (1 eightbyte, INTEGER class) direct native+c (no shim)"
cat > build/agg_mixfi.rl << 'RL'
struct M { f32 a; i32 b; }
extern "C" M make_m(f32 a, i32 b);
extern "C" f32 sum_a(M m);
extern "C" i32 sum_b(M m);
extern "C" i32 check(f32 a, i32 b);
i32 main() {
    mut M m = make_m(40.0 as f32, 2);
    check(sum_a(m), sum_b(m))
}
RL
cat > build/agg_mixfi_impl.c << 'C'
struct M { float a; int b; };
struct M make_m(float a, int b){ struct M m; m.a=a; m.b=b; return m; }
float sum_a(struct M m){ return m.a; }
int sum_b(struct M m){ return m.b; }
int check(float a, int b){ return (b==2 && a > 39.9f && a < 40.1f) ? 42 : 0; }
C
"$BIN" emit-c build/agg_mixfi.rl -o build/agg_mixfi.c
cc -Wall -Werror -O2 -o build/agg_mixfi_c build/agg_mixfi.c build/agg_mixfi_impl.c
set +e; ./build/agg_mixfi_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mixfi.rl -o build/agg_mixfi.s
cc -no-pie -O2 -o build/agg_mixfi_n build/agg_mixfi.s build/agg_mixfi_impl.c
set +e; ./build/agg_mixfi_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_mixif.rl << 'RL'
struct M2 { i32 a; f32 b; }
extern "C" M2 make_m2(i32 a, f32 b);
extern "C" i32 sum_a2(M2 m);
extern "C" f32 sum_b2(M2 m);
extern "C" i32 check2(i32 a, f32 b);
i32 main() {
    mut M2 m = make_m2(2, 40.0 as f32);
    check2(sum_a2(m), sum_b2(m))
}
RL
cat > build/agg_mixif_impl.c << 'C'
struct M2 { int a; float b; };
struct M2 make_m2(int a, float b){ struct M2 m; m.a=a; m.b=b; return m; }
int sum_a2(struct M2 m){ return m.a; }
float sum_b2(struct M2 m){ return m.b; }
int check2(int a, float b){ return (a==2 && b > 39.9f && b < 40.1f) ? 42 : 0; }
C
"$BIN" emit-c build/agg_mixif.rl -o build/agg_mixif.c
cc -Wall -Werror -O2 -o build/agg_mixif_c build/agg_mixif.c build/agg_mixif_impl.c
set +e; ./build/agg_mixif_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mixif.rl -o build/agg_mixif.s
cc -no-pie -O2 -o build/agg_mixif_n build/agg_mixif.s build/agg_mixif_impl.c
set +e; ./build/agg_mixif_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ax] mixed f32 + small-int (f32,i16,i16) 1-eightbyte aggregate-by-value (INTEGER class) direct native+c (no shim)"
cat > build/agg_fi16.rl << 'RL'
struct M { f32 a; i16 b; i16 c; }
extern "C" M make_m(f32 a, i16 b, i16 c);
extern "C" f32 sum_a(M m);
extern "C" i32 sum_b(M m);
extern "C" i32 sum_c(M m);
extern "C" i32 check(f32 a, i32 b, i32 c);
i32 main() {
    mut M m = make_m(40.0 as f32, 18 as i16, 24 as i16);
    check(sum_a(m), sum_b(m), sum_c(m))
}
RL
cat > build/agg_fi16_impl.c << 'C'
struct M { float a; short b; short c; };
struct M make_m(float a, short b, short c){ struct M m; m.a=a; m.b=b; m.c=c; return m; }
float sum_a(struct M m){ return m.a; }
int sum_b(struct M m){ return (int)m.b; }
int sum_c(struct M m){ return (int)m.c; }
int check(float a, int b, int c){ return (b==18 && c==24 && a > 39.9f && a < 40.1f) ? 42 : 0; }
C
"$BIN" emit-c build/agg_fi16.rl -o build/agg_fi16.c
cc -Wall -Werror -O2 -o build/agg_fi16_c build/agg_fi16.c build/agg_fi16_impl.c
set +e; ./build/agg_fi16_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_fi16.rl -o build/agg_fi16.s
cc -no-pie -O2 -o build/agg_fi16_n build/agg_fi16.s build/agg_fi16_impl.c
set +e; ./build/agg_fi16_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# padded mixed layout (would cross eightbyte / padding) stays guarded: no silent miscompile
cat > build/agg_fi16_pad.rl << 'RL'
struct P { i8 a; f32 b; }
extern "C" i32 sum(P p);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_fi16_pad.rl -o build/agg_fi16_pad_n >build/agg_fi16_pad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_fi16_pad.out

echo "[6ao] mixed-small {i8,i8,i16} supported + padded {i8,i16} guarded (no silent miscompile)"
cat > build/agg_mix4.rl << 'RL'
struct M4 { i8 a; i8 b; i16 c; }
extern "C" M4 make4(i8 a, i8 b, i16 c);
extern "C" i32 sum4(M4 s);
i32 main() {
    mut M4 s = make4(10 as i8, 10 as i8, 22 as i16);
    sum4(s)
}
RL
cat > build/agg_mix4_impl.c << 'C'
struct M4 { signed char a; signed char b; short c; };
struct M4 make4(signed char a, signed char b, short c){ struct M4 s; s.a=a; s.b=b; s.c=c; return s; }
int sum4(struct M4 s){ return (int)s.a + (int)s.b + (int)s.c; }
C
"$BIN" emit-c build/agg_mix4.rl -o build/agg_mix4.c
cc -Wall -Werror -O2 -o build/agg_mix4_c build/agg_mix4.c build/agg_mix4_impl.c
set +e; ./build/agg_mix4_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mix4.rl -o build/agg_mix4.s
cc -no-pie -O2 -o build/agg_mix4_n build/agg_mix4.s build/agg_mix4_impl.c
set +e; ./build/agg_mix4_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_pad2.rl << 'RL'
struct P { i8 a; i16 b; }
extern "C" i32 sum(P p);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_pad2.rl -o build/agg_pad2_n >build/agg_pad2.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_pad2.out

echo "[6am] 1-field small-int aggregate-by-value (i8, 1 INTEGER eightbyte) direct native+c (no shim)"
cat > build/agg_1i8.rl << 'RL'
struct S1 { i8 a; }
extern "C" S1 make1(i8 a);
extern "C" i32 take1(S1 s);
i32 main() {
    mut S1 s = make1(-10 as i8);
    take1(s) + 52
}
RL
cat > build/agg_1i8_impl.c << 'C'
struct S1 { signed char a; };
struct S1 make1(signed char a){ struct S1 s; s.a=a; return s; }
int take1(struct S1 s){ return (int)s.a; }
C
"$BIN" emit-c build/agg_1i8.rl -o build/agg_1i8.c
cc -Wall -Werror -O2 -o build/agg_1i8_c build/agg_1i8.c build/agg_1i8_impl.c
set +e; ./build/agg_1i8_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_1i8.rl -o build/agg_1i8.s
cc -no-pie -O2 -o build/agg_1i8_n build/agg_1i8.s build/agg_1i8_impl.c
set +e; ./build/agg_1i8_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6aq] packed 2xi8 aggregate-by-value (16-bit in 1 INTEGER eightbyte) direct native+c (no shim)"
cat > build/agg_2i8.rl << 'RL'
struct B2 { i8 a; i8 b; }
extern "C" B2 make2(i8 a, i8 b);
extern "C" i32 sum2(B2 s);
i32 main() {
    mut B2 s = make2(20 as i8, 22 as i8);
    sum2(s)
}
RL
cat > build/agg_2i8_impl.c << 'C'
struct B2 { signed char a; signed char b; };
struct B2 make2(signed char a, signed char b){ struct B2 s; s.a=a; s.b=b; return s; }
int sum2(struct B2 s){ return (int)s.a + (int)s.b; }
C
"$BIN" emit-c build/agg_2i8.rl -o build/agg_2i8.c
cc -Wall -Werror -O2 -o build/agg_2i8_c build/agg_2i8.c build/agg_2i8_impl.c
set +e; ./build/agg_2i8_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_2i8.rl -o build/agg_2i8.s
cc -no-pie -O2 -o build/agg_2i8_n build/agg_2i8.s build/agg_2i8_impl.c
set +e; ./build/agg_2i8_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6al] packed 4xi8 aggregate-by-value (32-bit in 1 INTEGER eightbyte) direct native+c (no shim)"
cat > build/agg_4i8.rl << 'RL'
struct B4 { i8 a; i8 b; i8 c; i8 d; }
extern "C" B4 make4(i8 a, i8 b, i8 c, i8 d);
extern "C" i32 sum4(B4 s);
i32 main() {
    mut B4 s = make4(10 as i8, 11 as i8, 9 as i8, 12 as i8);
    sum4(s)
}
RL
cat > build/agg_4i8_impl.c << 'C'
struct B4 { signed char a; signed char b; signed char c; signed char d; };
struct B4 make4(signed char a, signed char b, signed char c, signed char d){ struct B4 s; s.a=a; s.b=b; s.c=c; s.d=d; return s; }
int sum4(struct B4 s){ return (int)s.a + (int)s.b + (int)s.c + (int)s.d; }
C
"$BIN" emit-c build/agg_4i8.rl -o build/agg_4i8.c
cc -Wall -Werror -O2 -o build/agg_4i8_c build/agg_4i8.c build/agg_4i8_impl.c
set +e; ./build/agg_4i8_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_4i8.rl -o build/agg_4i8.s
cc -no-pie -O2 -o build/agg_4i8_n build/agg_4i8.s build/agg_4i8_impl.c
set +e; ./build/agg_4i8_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ak] packed 2xi16 aggregate-by-value (32-bit in 1 INTEGER eightbyte) direct native+c (no shim)"
cat > build/agg_2i16.rl << 'RL'
struct S2 { i16 a; i16 b; }
extern "C" S2 make2(i16 a, i16 b);
extern "C" i32 sum2(S2 s);
i32 main() {
    mut S2 s = make2(-10 as i16, 52 as i16);
    sum2(s)
}
RL
cat > build/agg_2i16_impl.c << 'C'
struct S2 { short a; short b; };
struct S2 make2(short a, short b){ struct S2 s; s.a=a; s.b=b; return s; }
int sum2(struct S2 s){ return (int)s.a + (int)s.b; }
C
"$BIN" emit-c build/agg_2i16.rl -o build/agg_2i16.c
cc -Wall -Werror -O2 -o build/agg_2i16_c build/agg_2i16.c build/agg_2i16_impl.c
set +e; ./build/agg_2i16_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_2i16.rl -o build/agg_2i16.s
cc -no-pie -O2 -o build/agg_2i16_n build/agg_2i16.s build/agg_2i16_impl.c
set +e; ./build/agg_2i16_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6aj] packed 2xf32 aggregate-by-value (1 SSE eightbyte) direct native+c (no shim)"
cat > build/agg_f2.rl << 'RL'
struct F2 { f32 a; f32 b; }
extern "C" F2 make_f2(f32 a, f32 b);
extern "C" f32 sum_f2(F2 p);
i32 main() {
    mut F2 p = make_f2(20.0 as f32, 22.0 as f32);
    mut f32 s = sum_f2(p);
    (s as i32)
}
RL
cat > build/agg_f2_impl.c << 'C'
struct F2 { float a; float b; };
struct F2 make_f2(float a, float b){ struct F2 p; p.a=a; p.b=b; return p; }
float sum_f2(struct F2 p){ return p.a + p.b; }
C
"$BIN" emit-c build/agg_f2.rl -o build/agg_f2.c
cc -Wall -Werror -O2 -o build/agg_f2_c build/agg_f2.c build/agg_f2_impl.c
set +e; ./build/agg_f2_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_f2.rl -o build/agg_f2.s
cc -no-pie -O2 -o build/agg_f2_n build/agg_f2.s build/agg_f2_impl.c
set +e; ./build/agg_f2_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ac] extern HFA aggregate-by-value (2xf64 SysV SSE regpair) direct native+c (no shim)"
cat > build/hfaabi.rl << 'RL'
struct V2 { f64 x; f64 y; }
extern "C" V2 make_v2(f64 x, f64 y);
extern "C" f64 sum_v2(V2 v);
i32 main() {
    mut V2 v = make_v2(20.0, 22.0);
    mut f64 s = sum_v2(v);
    if (s > 41.9) { if (s < 42.1) { return 42; } }
    0
}
RL
cat > build/hfaabi_impl.c << 'C'
struct V2 { double x; double y; };
struct V2 make_v2(double x, double y){ struct V2 v; v.x=x; v.y=y; return v; }
double sum_v2(struct V2 v){ return v.x + v.y; }
C
"$BIN" emit-c build/hfaabi.rl -o build/hfaabi.c
cc -Wall -Werror -O2 -o build/hfaabi_c build/hfaabi.c build/hfaabi_impl.c
set +e; ./build/hfaabi_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/hfaabi.rl -o build/hfaabi.s
cc -no-pie -O2 -o build/hfaabi_n build/hfaabi.s build/hfaabi_impl.c
set +e; ./build/hfaabi_n; rc=$?; set -e
[ "$rc" -eq 42 ]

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

echo "[7c] bind representative C API subset (libc-like, c backend)"
cat > build/libc_like.h << 'H'
int my_abs(int x);
unsigned long my_strlen(const char *s);
int my_puts(const char *s);
void *my_memcpy(void *dst, const void *src, unsigned long n);
H
"$BIN" bind build/libc_like.h -o build/libc_like.rl
grep -q 'extern "C" i32 my_abs(i32 a0);' build/libc_like.rl
grep -q 'extern "C" u64 my_strlen(\*char a0);' build/libc_like.rl
grep -q 'my_memcpy' build/libc_like.rl
cat > build/use_libc_like.rl << 'RL'
import "libc_like.rl";
i32 main() {
    mut i32 a = my_abs(0 - 20);
    mut u64 n = my_strlen("hello");
    a + (n as i32)
}
RL
cat > build/libc_like_impl.c << 'C'
int my_abs(int x){ return x < 0 ? -x : x; }
unsigned long my_strlen(const char *s){ unsigned long n=0; while(s&&s[n]) n++; return n; }
int my_puts(const char *s){ (void)s; return 0; }
void *my_memcpy(void *dst, const void *src, unsigned long n){ char *d=(char*)dst; const char *s=(const char*)src; for(unsigned long i=0;i<n;i++) d[i]=s[i]; return dst; }
C
"$BIN" emit-c build/use_libc_like.rl -o build/use_libc_like.c
cc -Wall -Werror -O2 -o build/use_libc_like_werror build/use_libc_like.c build/libc_like_impl.c
set +e; ./build/use_libc_like_werror; rc=$?; set -e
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
    mut usize n = (strlen("hello") as usize);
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
grep -F -q 'extern "C" i32 widget_do(*mut u8 a0, u32 a1);' build/td_api.rl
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
    mut *mut u8 w = widget_new();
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
    mut *mut P pp = &mut p;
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

echo "[7v] bind array-field sbv param flat shim + opaque still skipped (cross-target)"
cat > build/sbv_bad.h << 'H'
struct Opaque;
struct HasArr { int v[4]; };
int takes_opaque(struct Opaque o);
int sum_arr(struct HasArr a);
int ok42b(void);
H
"$BIN" bind build/sbv_bad.h -o build/sbv_bad.rl
grep -q 'skipped unsupported signature' build/sbv_bad.rl
grep -F -q 'extern "C" i32 sum_arr__flat(i32 a0, i32 a1, i32 a2, i32 a3);' build/sbv_bad.rl
grep -F -q 'extern "C" i32 ok42b();' build/sbv_bad.rl
cat > build/sbv_bad_impl.c << 'C'
struct Opaque { int x; };
struct HasArr { int v[4]; };
int takes_opaque(struct Opaque o){ return o.x; }
int sum_arr(struct HasArr a){ return a.v[0]+a.v[1]+a.v[2]+a.v[3]; }
int ok42b(void){ return 42; }
C
cat > build/use_sbv_bad.rl << 'RL'
import "sbv_bad.rl";
i32 main() {
    mut i32 a = sum_arr__flat(10, 10, 10, 12);
    mut i32 b = ok42b();
    if (a == 42) { return b; }
    0
}
RL
"$BIN" emit-c build/use_sbv_bad.rl -o build/use_sbv_bad.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbv_bad_c build/use_sbv_bad.c build/sbv_bad_impl.c build/sbv_bad.rl.shim.c
set +e; ./build/use_sbv_bad_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbv_bad.rl -o build/use_sbv_bad.s
cc -no-pie -O2 -Ibuild -o build/use_sbv_bad_n build/use_sbv_bad.s build/sbv_bad_impl.c build/sbv_bad.rl.shim.c
set +e; ./build/use_sbv_bad_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7w] bind bitfield sbv param flat shim + union-by-value bits shim (cross-target)"
cat > build/bf.h << 'H'
union U { int i; float f; };
struct BF { unsigned a:3; unsigned b:5; };
int take_u(union U u);
union U make_u(int x);
int take_bf(struct BF b);
int ok42c(void);
H
"$BIN" bind build/bf.h -o build/bf.rl
grep -F -q 'extern "C" i32 take_u__bits(i64 a0);' build/bf.rl
grep -F -q 'extern "C" i64 make_u__bits(i32 a0);' build/bf.rl
grep -F -q 'extern "C" i32 take_bf__flat(u32 a0, u32 a1);' build/bf.rl
grep -F -q 'extern "C" i32 ok42c();' build/bf.rl
[ -f build/bf.rl.shim.c ]
cat > build/bf_impl.c << 'C'
#include "bf.h"
#include <string.h>
int take_u(union U u){ return u.i; }
union U make_u(int x){ union U u; memset(&u,0,sizeof(u)); u.i=x; return u; }
int take_bf(struct BF b){ return (int)(b.a + b.b); }
int ok42c(void){ return 42; }
C
cat > build/use_bf.rl << 'RL'
import "bf.rl";
i32 main() {
    mut i64 bits = make_u__bits(42);
    mut i32 ru = take_u__bits(bits);
    mut i32 rbf = take_bf__flat(7 as u32, 31 as u32);
    if (ru == 42) { if (rbf == 38) { return ok42c(); } }
    0
}
RL
"$BIN" emit-c build/use_bf.rl -o build/use_bf.c
cc -Wall -Werror -O2 -Ibuild -o build/use_bf_c build/use_bf.c build/bf_impl.c build/bf.rl.shim.c
set +e; ./build/use_bf_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_bf.rl -o build/use_bf.s
cc -no-pie -O2 -Ibuild -o build/use_bf_n build/use_bf.s build/bf_impl.c build/bf.rl.shim.c
set +e; ./build/use_bf_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7x] bind HFA-like (double fields) sbv flat shim + union return bits shim (cross-target)"
cat > build/hfa.h << 'H'
union U { int i; float f; };
union U make_u(int x);
struct V2 { double x; double y; };
double sum2(struct V2 v);
int ok42d(void);
H
"$BIN" bind build/hfa.h -o build/hfa.rl
grep -F -q 'extern "C" i64 make_u__bits(i32 a0);' build/hfa.rl
grep -F -q 'extern "C" f64 sum2__flat(f64 a0, f64 a1);' build/hfa.rl
grep -F -q 'extern "C" i32 ok42d();' build/hfa.rl
[ -f build/hfa.rl.shim.c ]
cat > build/hfa_impl.c << 'C'
#include "hfa.h"
#include <string.h>
union U make_u(int x){ union U u; memset(&u,0,sizeof(u)); u.i=x; return u; }
double sum2(struct V2 v){ return v.x + v.y; }
int ok42d(void){ return 42; }
C
cat > build/use_hfa.rl << 'RL'
import "hfa.rl";
extern "C" i32 d_ok(f64 v);
extern "C" i32 take_u_i64(i64 bits);
i32 main() {
    mut f64 s = sum2__flat(20.0, 22.0);
    mut i32 ok = d_ok(s);
    mut i64 ub = make_u__bits(42);
    mut i32 ru = take_u_i64(ub);
    if (ok == 42) { if (ru == 42) { return ok42d(); } }
    0
}
RL
cat > build/hfa_ok.c << 'C'
#include <stdint.h>
#include <string.h>
union U2 { int i; float f; };
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
int take_u_i64(int64_t bits){ union U2 u; memset(&u,0,sizeof(u)); memcpy(&u,&bits,sizeof(u)<sizeof(bits)?sizeof(u):sizeof(bits)); return u.i; }
C
"$BIN" emit-c build/use_hfa.rl -o build/use_hfa.c
cc -Wall -Werror -O2 -Ibuild -o build/use_hfa_c build/use_hfa.c build/hfa_impl.c build/hfa.rl.shim.c build/hfa_ok.c
set +e; ./build/use_hfa_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_hfa.rl -o build/use_hfa.s
cc -no-pie -O2 -Ibuild -o build/use_hfa_n build/use_hfa.s build/hfa_impl.c build/hfa.rl.shim.c build/hfa_ok.c
set +e; ./build/use_hfa_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7y] bind sbv param with pointer+scalar fields flat shim (cross-target)"
cat > build/sbp.h << 'H'
struct SP { const char *s; int n; };
int sp_len(struct SP p);
H
"$BIN" bind build/sbp.h -o build/sbp.rl
grep -F -q 'extern "C" i32 sp_len__flat(*char a0, i32 a1);' build/sbp.rl
[ -f build/sbp.rl.shim.c ]
cat > build/sbp_impl.c << 'C'
#include "sbp.h"
int sp_len(struct SP p){ return (p.s[0] == 'h') ? p.n : 0; }
C
cat > build/use_sbp.rl << 'RL'
import "sbp.rl";
i32 main() {
    mut *char s = "hello";
    sp_len__flat(s, 42)
}
RL
"$BIN" emit-c build/use_sbp.rl -o build/use_sbp.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbp_c build/use_sbp.c build/sbp_impl.c build/sbp.rl.shim.c
set +e; ./build/use_sbp_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbp.rl -o build/use_sbp.s
cc -no-pie -O2 -Ibuild -o build/use_sbp_n build/use_sbp.s build/sbp_impl.c build/sbp.rl.shim.c
set +e; ./build/use_sbp_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7z] bind non-8B struct-return via field-wise out shim (C-layout safe, cross-target)"
cat > build/sbvr_unsafe.h << 'H'
struct P2 { int a; int b; };
struct P2 make_p2(int a, int b);
int ok42e(void);
H
"$BIN" bind build/sbvr_unsafe.h -o build/sbvr_unsafe.rl
grep -F -q 'extern "C" void make_p2__out(i32 a0, i32 a1, *mut i32 __out_a, *mut i32 __out_b);' build/sbvr_unsafe.rl
grep -F -q 'extern "C" i32 ok42e();' build/sbvr_unsafe.rl
[ -f build/sbvr_unsafe.rl.shim.c ]
cat > build/sbvr_unsafe_impl.c << 'C'
#include "sbvr_unsafe.h"
struct P2 make_p2(int a, int b){ struct P2 p; p.a=a; p.b=b; return p; }
int ok42e(void){ return 42; }
C
cat > build/use_sbvr_unsafe.rl << 'RL'
import "sbvr_unsafe.rl";
i32 main() {
    mut i32 a = 0;
    mut i32 b = 0;
    make_p2__out(20, 22, &mut a, &mut b);
    a + b
}
RL
"$BIN" emit-c build/use_sbvr_unsafe.rl -o build/use_sbvr_unsafe.c
cc -Wall -Werror -O2 -Ibuild -o build/use_sbvr_unsafe_c build/use_sbvr_unsafe.c build/sbvr_unsafe_impl.c build/sbvr_unsafe.rl.shim.c
set +e; ./build/use_sbvr_unsafe_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_sbvr_unsafe.rl -o build/use_sbvr_unsafe.s
cc -no-pie -O2 -Ibuild -o build/use_sbvr_unsafe_n build/use_sbvr_unsafe.s build/sbvr_unsafe_impl.c build/sbvr_unsafe.rl.shim.c
set +e; ./build/use_sbvr_unsafe_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7za] bind nested non-8B struct-return via field-wise out shim (cross-target)"
cat > build/nro.h << 'H'
struct Inner { int x; int y; };
struct Outer { struct Inner in; int z; };
struct Outer make_outer(int x, int y, int z);
H
"$BIN" bind build/nro.h -o build/nro.rl
grep -F -q 'extern "C" void make_outer__out(i32 a0, i32 a1, i32 a2, *mut i32 __out_in_x, *mut i32 __out_in_y, *mut i32 __out_z);' build/nro.rl
[ -f build/nro.rl.shim.c ]
cat > build/nro_impl.c << 'C'
#include "nro.h"
struct Outer make_outer(int x, int y, int z){ struct Outer o; o.in.x=x; o.in.y=y; o.z=z; return o; }
C
cat > build/use_nro.rl << 'RL'
import "nro.rl";
i32 main() {
    mut i32 x = 0;
    mut i32 y = 0;
    mut i32 z = 0;
    make_outer__out(10, 12, 20, &mut x, &mut y, &mut z);
    x + y + z
}
RL
"$BIN" emit-c build/use_nro.rl -o build/use_nro.c
cc -Wall -Werror -O2 -Ibuild -o build/use_nro_c build/use_nro.c build/nro_impl.c build/nro.rl.shim.c
set +e; ./build/use_nro_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_nro.rl -o build/use_nro.s
cc -no-pie -O2 -Ibuild -o build/use_nro_n build/use_nro.s build/nro_impl.c build/nro.rl.shim.c
set +e; ./build/use_nro_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zb] bind mixed-field struct return (field-wise out) + union-field sbv param skipped (cross-target)"
cat > build/mixedret.h << 'H'
union U { int i; float f; };
struct HasU { union U u; int tag; };
int use_hasu(struct HasU x);
struct M { int a; double b; };
struct M make_m(int a, double b);
int ok42f(void);
H
"$BIN" bind build/mixedret.h -o build/mixedret.rl
grep -q 'skipped unsupported signature' build/mixedret.rl
grep -F -q 'extern "C" void make_m__out(i32 a0, f64 a1, *mut i32 __out_a, *mut f64 __out_b);' build/mixedret.rl
grep -F -q 'extern "C" i32 ok42f();' build/mixedret.rl
[ -f build/mixedret.rl.shim.c ]
cat > build/mixedret_impl.c << 'C'
#include "mixedret.h"
int use_hasu(struct HasU x){ return x.tag; }
struct M make_m(int a, double b){ struct M m; m.a=a; m.b=b; return m; }
int ok42f(void){ return 42; }
C
cat > build/use_mixedret.rl << 'RL'
import "mixedret.rl";
i32 main() {
    mut i32 a = 0;
    mut f64 b = 0.0;
    make_m__out(20, 22.0, &mut a, &mut b);
    mut f64 s = (a as f64) + b;
    mut i32 ok = 0;
    if (s > 41.9) { if (s < 42.1) { ok = 1; } }
    if (ok == 1) { return ok42f(); }
    0
}
RL
"$BIN" emit-c build/use_mixedret.rl -o build/use_mixedret.c
cc -Wall -Werror -O2 -Ibuild -o build/use_mixedret_c build/use_mixedret.c build/mixedret_impl.c build/mixedret.rl.shim.c
set +e; ./build/use_mixedret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_mixedret.rl -o build/use_mixedret.s
cc -no-pie -O2 -Ibuild -o build/use_mixedret_n build/use_mixedret.s build/mixedret_impl.c build/mixedret.rl.shim.c
set +e; ./build/use_mixedret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zc] bind >8B union-by-value emits bits shim with static_assert diagnostic (no silent miscompile)"
cat > build/bigu.h << 'H'
union BigU { char bytes[16]; long a; };
int take_big(union BigU u);
int ok42g(void);
H
"$BIN" bind build/bigu.h -o build/bigu.rl
grep -F -q 'extern "C" i32 take_big__bits(i64 a0);' build/bigu.rl
grep -F -q 'extern "C" i32 ok42g();' build/bigu.rl
[ -f build/bigu.rl.shim.c ]
grep -q '_Static_assert(sizeof(union BigU) <= 8' build/bigu.rl.shim.c
cat > build/bigu_impl.c << 'C'
union BigU { char bytes[16]; long a; };
int take_big(union BigU u){ return (int)u.bytes[0]; }
int ok42g(void){ return 42; }
C
# shim must fail to compile loudly (explicit diagnostic, no silent miscompile)
set +e
cc -Wall -Werror -O2 -Ibuild -c build/bigu.rl.shim.c -o build/bigu_shim.o >build/bigu_shim.err 2>&1
shim_rc=$?
set -e
[ "$shim_rc" -ne 0 ]
grep -q 'static assertion' build/bigu_shim.err
# non-shim symbols still usable cross-target
cat > build/use_bigu.rl << 'RL'
import "bigu.rl";
i32 main() { ok42g() }
RL
"$BIN" emit-c build/use_bigu.rl -o build/use_bigu.c
cc -Wall -Werror -O2 -o build/use_bigu_c build/use_bigu.c build/bigu_impl.c
set +e; ./build/use_bigu_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_bigu.rl -o build/use_bigu.s
cc -no-pie -O2 -o build/use_bigu_n build/use_bigu.s build/bigu_impl.c
set +e; ./build/use_bigu_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zd] bind array-field struct-return via field-wise out shim (cross-target)"
cat > build/arrret.h << 'H'
struct A4 { int v[4]; };
struct A4 make_a4(int seed);
H
"$BIN" bind build/arrret.h -o build/arrret.rl
grep -F -q 'extern "C" void make_a4__out(i32 a0, *mut i32 __out_v_0, *mut i32 __out_v_1, *mut i32 __out_v_2, *mut i32 __out_v_3);' build/arrret.rl
[ -f build/arrret.rl.shim.c ]
cat > build/arrret_impl.c << 'C'
#include "arrret.h"
struct A4 make_a4(int seed){ struct A4 a; a.v[0]=seed; a.v[1]=seed+1; a.v[2]=seed+2; a.v[3]=seed+3; return a; }
C
cat > build/use_arrret.rl << 'RL'
import "arrret.rl";
i32 main() {
    mut i32 a = 0;
    mut i32 b = 0;
    mut i32 c = 0;
    mut i32 d = 0;
    make_a4__out(9, &mut a, &mut b, &mut c, &mut d);
    a + b + c + d
}
RL
"$BIN" emit-c build/use_arrret.rl -o build/use_arrret.c
cc -Wall -Werror -O2 -Ibuild -o build/use_arrret_c build/use_arrret.c build/arrret_impl.c build/arrret.rl.shim.c
set +e; ./build/use_arrret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_arrret.rl -o build/use_arrret.s
cc -no-pie -O2 -Ibuild -o build/use_arrret_n build/use_arrret.s build/arrret_impl.c build/arrret.rl.shim.c
set +e; ./build/use_arrret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7ze] bind array-of-structs sbv param/return flat+out shim (cross-target)"
cat > build/narr.h << 'H'
struct P { int x; int y; };
struct Wrap { struct P pts[2]; };
int sum_wrap(struct Wrap w);
struct Wrap make_wrap(int a, int b, int c, int d);
H
"$BIN" bind build/narr.h -o build/narr.rl
grep -F -q 'extern "C" i32 sum_wrap__flat(i32 a0, i32 a1, i32 a2, i32 a3);' build/narr.rl
grep -F -q 'extern "C" void make_wrap__out(i32 a0, i32 a1, i32 a2, i32 a3, *mut i32 __out_pts_0__x, *mut i32 __out_pts_0__y, *mut i32 __out_pts_1__x, *mut i32 __out_pts_1__y);' build/narr.rl
[ -f build/narr.rl.shim.c ]
cat > build/narr_impl.c << 'C'
#include "narr.h"
int sum_wrap(struct Wrap w){ return w.pts[0].x + w.pts[0].y + w.pts[1].x + w.pts[1].y; }
struct Wrap make_wrap(int a, int b, int c, int d){ struct Wrap w; w.pts[0].x=a; w.pts[0].y=b; w.pts[1].x=c; w.pts[1].y=d; return w; }
C
cat > build/use_narr.rl << 'RL'
import "narr.rl";
i32 main() {
    mut i32 a = 0;
    mut i32 b = 0;
    mut i32 c = 0;
    mut i32 d = 0;
    make_wrap__out(10, 11, 9, 12, &mut a, &mut b, &mut c, &mut d);
    mut i32 s = sum_wrap__flat(a, b, c, d);
    if (s == 42) { return 42; }
    0
}
RL
"$BIN" emit-c build/use_narr.rl -o build/use_narr.c
cc -Wall -Werror -O2 -Ibuild -o build/use_narr_c build/use_narr.c build/narr_impl.c build/narr.rl.shim.c
set +e; ./build/use_narr_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_narr.rl -o build/use_narr.s
cc -no-pie -O2 -Ibuild -o build/use_narr_n build/use_narr.s build/narr_impl.c build/narr.rl.shim.c
set +e; ./build/use_narr_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zf] bind fnptr-field struct-by-value param flat shim (cross-target)"
cat > build/fnf.h << 'H'
struct S { int (*cb)(int); int x; };
int call_s(struct S s);
void* get_add1(void);
H
"$BIN" bind build/fnf.h -o build/fnf.rl
grep -F -q 'extern "C" i32 call_s__flat(*mut u8 a0, i32 a1);' build/fnf.rl
[ -f build/fnf.rl.shim.c ]
cat > build/fnf_impl.c << 'C'
#include "fnf.h"
int call_s(struct S s){ return s.cb(s.x); }
static int add1(int x){ return x + 1; }
void* get_add1(void){ return (void*)add1; }
C
cat > build/use_fnf.rl << 'RL'
import "fnf.rl";
i32 main() {
    mut *mut u8 fp = get_add1();
    call_s__flat(fp, 41)
}
RL
"$BIN" emit-c build/use_fnf.rl -o build/use_fnf.c
cc -Wall -Werror -O2 -Ibuild -o build/use_fnf_c build/use_fnf.c build/fnf_impl.c build/fnf.rl.shim.c
set +e; ./build/use_fnf_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_fnf.rl -o build/use_fnf.s
cc -no-pie -O2 -Ibuild -o build/use_fnf_n build/use_fnf.s build/fnf_impl.c build/fnf.rl.shim.c
set +e; ./build/use_fnf_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zg] bind fnptr-field struct-return field-wise out shim (cross-target)"
cat > build/fnret.h << 'H'
struct S { int (*cb)(int); int x; };
struct S make_s(void* cb, int x);
void* get_add1(void);
int invoke_cb(void* cb, int x);
H
"$BIN" bind build/fnret.h -o build/fnret.rl
grep -F -q 'extern "C" void make_s__out(*mut u8 a0, i32 a1, *mut *mut u8 __out_cb, *mut i32 __out_x);' build/fnret.rl
[ -f build/fnret.rl.shim.c ]
cat > build/fnret_impl.c << 'C'
#include "fnret.h"
static int add1(int x){ return x + 1; }
void* get_add1(void){ return (void*)add1; }
struct S make_s(void* cb, int x){ struct S s; s.cb = (int(*)(int))cb; s.x = x; return s; }
int invoke_cb(void* cb, int x){ return ((int(*)(int))cb)(x); }
C
cat > build/use_fnret.rl << 'RL'
import "fnret.rl";
i32 main() {
    mut *mut u8 cb = get_add1();
    mut i32 x = 0;
    mut *mut u8 fp = get_add1();
    make_s__out(fp, 41, &mut cb, &mut x);
    invoke_cb(cb, x)
}
RL
"$BIN" emit-c build/use_fnret.rl -o build/use_fnret.c
cc -Wall -Werror -O2 -Ibuild -o build/use_fnret_c build/use_fnret.c build/fnret_impl.c build/fnret.rl.shim.c
set +e; ./build/use_fnret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_fnret.rl -o build/use_fnret.s
cc -no-pie -O2 -Ibuild -o build/use_fnret_n build/use_fnret.s build/fnret_impl.c build/fnret.rl.shim.c
set +e; ./build/use_fnret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zh] bind HFA (f64 fields) struct-return out-pointer shim (cross-target, f64 field arith)"
cat > build/hfaret.h << 'H'
struct V2 { double x; double y; };
struct V2 make_v2(double x, double y);
H
"$BIN" bind build/hfaret.h -o build/hfaret.rl
grep -F -q 'extern "C" void make_v2__out(*mut u8 out, f64 a0, f64 a1);' build/hfaret.rl
[ -f build/hfaret.rl.shim.c ]
cat > build/hfaret_impl.c << 'C'
#include "hfaret.h"
struct V2 make_v2(double x, double y){ struct V2 v; v.x=x; v.y=y; return v; }
C
cat > build/use_hfaret.rl << 'RL'
import "hfaret.rl";
extern "C" i32 d_ok(f64 v);
struct V2 { f64 x; f64 y; }
i32 main() {
    mut V2 v = V2 { x: 0.0, y: 0.0 };
    mut *mut V2 vp = &mut v;
    make_v2__out(vp as *mut u8, 20.0, 22.0);
    mut f64 s = v.x + v.y;
    d_ok(s)
}
RL
cat > build/dok_hfa.c << 'C'
int d_ok(double v){ return (v > 41.9 && v < 42.1) ? 42 : 0; }
C
"$BIN" emit-c build/use_hfaret.rl -o build/use_hfaret.c
cc -Wall -Werror -O2 -Ibuild -o build/use_hfaret_c build/use_hfaret.c build/hfaret_impl.c build/hfaret.rl.shim.c build/dok_hfa.c
set +e; ./build/use_hfaret_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_hfaret.rl -o build/use_hfaret.s
cc -no-pie -O2 -Ibuild -o build/use_hfaret_n build/use_hfaret.s build/hfaret_impl.c build/hfaret.rl.shim.c build/dok_hfa.c
set +e; ./build/use_hfaret_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[7zi] bind unspecified-params (K&R/ambiguous) declaration skipped with diagnostic (no misbind)"
cat > build/kr.h << 'H'
int oldstyle();
int modern(void);
int real(int x);
H
"$BIN" bind build/kr.h -o build/kr.rl
grep -q "skipped unspecified-params declaration (K&R/ambiguous; use explicit prototype): oldstyle" build/kr.rl
grep -q 'extern "C" i32 modern();' build/kr.rl
grep -q 'extern "C" i32 real(i32 a0);' build/kr.rl
# ensure oldstyle was NOT emitted as a callable extern
! grep -q 'extern "C" i32 oldstyle();' build/kr.rl

echo "[7zj] bind opaque forward-decl struct-by-value signatures skipped with diagnostic (no misbind)"
cat > build/opaque.h << 'H'
struct Opaque;
struct Opaque make_opaque(void);
int take_opaque(struct Opaque o);
int ok_after_opaque(int x);
H
"$BIN" bind build/opaque.h -o build/opaque.rl
grep -q "skipped unsupported signature" build/opaque.rl
grep -q "make_opaque" build/opaque.rl
grep -q "take_opaque" build/opaque.rl
grep -q 'extern "C" i32 ok_after_opaque(i32 a0);' build/opaque.rl
! grep -q 'extern "C".*make_opaque' build/opaque.rl
! grep -q 'extern "C".*take_opaque' build/opaque.rl

echo "[7zn] bind maps const int* to *mut i32 (not *mut i64 misbind)"
cat > build/constptr.h << 'H'
int sum(const int* p, int n);
unsigned long read_u64(const unsigned long* p);
H
"$BIN" bind build/constptr.h -o build/constptr.rl
grep -F -q 'extern "C" i32 sum(*mut i32 a0, i32 a1);' build/constptr.rl
grep -F -q 'extern "C" u64 read_u64(*mut u64 a0);' build/constptr.rl
! grep -q 'i64' build/constptr.rl

echo "[7zm] bind ignores function-like macros / keeps real decls (no misbind)"
cat > build/macros.h << 'H'
#define ADD(a,b) ((a)+(b))
#define CONST 42
int real_fn(int x);
H
"$BIN" bind build/macros.h -o build/macros.rl
grep -q 'extern "C" i32 real_fn(i32 a0);' build/macros.rl
! grep -q 'ADD' build/macros.rl
! grep -q 'CONST' build/macros.rl

echo "[7zl] bind unsupported __int128 signature skipped with diagnostic (no misbind)"
cat > build/int128.h << 'H'
__int128 big128(__int128 x);
int ok_after128(int x);
H
"$BIN" bind build/int128.h -o build/int128.rl
grep -q 'skipped unsupported signature' build/int128.rl
grep -q 'big128' build/int128.rl
! grep -q 'extern "C".*big128' build/int128.rl
grep -q 'extern "C" i32 ok_after128(i32 a0);' build/int128.rl

echo "[7zk] bind common C typedefs mapped; long double skipped with diagnostic (no misbind)"
cat > build/types.h << 'H'
#include <stddef.h>
long foo_long(long x);
unsigned long foo_ulong(unsigned long x);
size_t foo_size(size_t n);
long double foo_ld(long double x);
H
"$BIN" bind build/types.h -o build/types.rl
grep -q 'extern "C" i64 foo_long(i64 a0);' build/types.rl
grep -q 'extern "C" u64 foo_ulong(u64 a0);' build/types.rl
grep -q 'extern "C" usize foo_size(usize a0);' build/types.rl
grep -q 'skipped unsupported signature' build/types.rl
grep -q 'foo_ld' build/types.rl
! grep -q 'extern "C".*foo_ld' build/types.rl

echo "[7zo] bind fnptr params with nested commas / variadic callback (shim compiles, no misbind)"
cat > build/fnptr_commas.h << 'H'
void f_cb(void (*cb)(int, int), int x);
void f_vargs(void (*cb)(int, ...), int x);
H
"$BIN" bind build/fnptr_commas.h -o build/fnptr_commas.rl
# exactly two params for each: *mut u8 + i32 (not three from splitting inner commas)
grep -q 'extern "C" void f_cb__cb(\*mut u8 a0, i32 a1);' build/fnptr_commas.rl
grep -q 'extern "C" void f_vargs__cb(\*mut u8 a0, i32 a1);' build/fnptr_commas.rl
! grep -q 'i32 a2' build/fnptr_commas.rl
# generated shim must be valid C under -Wall -Werror
[ -f build/fnptr_commas.rl.shim.c ]
cc -Wall -Werror -c build/fnptr_commas.rl.shim.c -Ibuild -o build/fnptr_commas_shim.o
grep -q 'void (\*)(int, int)' build/fnptr_commas.rl.shim.c
grep -q 'void (\*)(int, ...)' build/fnptr_commas.rl.shim.c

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

echo "[9g] f32 native arithmetic + comparison in Relic (cross-target)"
cat > build/f32arith_impl.c << 'C'
int gt41(float v){ return (v > 41.0f) ? 42 : 0; }
C
cat > build/use_f32arith.rl << 'RL'
extern "C" i32 gt41(f32 v);
i32 cmp(f32 s) {
    if (s > 41.0f) { return gt41(s); }
    return 0;
}
i32 main() {
    mut f32 a = 20.0f;
    mut f32 b = 22.0f;
    mut f32 s = a + b;
    cmp(s)
}
RL
"$BIN" emit-c build/use_f32arith.rl -o build/use_f32arith.c
cc -Wall -Werror -O2 -o build/use_f32arith_c build/use_f32arith.c build/f32arith_impl.c
set +e; ./build/use_f32arith_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/use_f32arith.rl -o build/use_f32arith.s
cc -no-pie -O2 -o build/use_f32arith_n build/use_f32arith.s build/f32arith_impl.c
set +e; ./build/use_f32arith_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6ay] 12-byte 3xi32 aggregate-by-value (2 INTEGER eightbytes regpair) direct native+c (no shim)"
cat > build/agg_i32x3.rl << 'RL'
struct T { i32 a; i32 b; i32 c; }
extern "C" T make_t(i32 a, i32 b, i32 c);
extern "C" i32 sum_t(T t);
i32 main() {
    mut T t = make_t(10, 12, 20);
    sum_t(t)
}
RL
cat > build/agg_i32x3_impl.c << 'C'
struct T { int a; int b; int c; };
struct T make_t(int a,int b,int c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
int sum_t(struct T t){ return t.a+t.b+t.c; }
C
"$BIN" emit-c build/agg_i32x3.rl -o build/agg_i32x3.c
cc -Wall -Werror -O2 -o build/agg_i32x3_c build/agg_i32x3.c build/agg_i32x3_impl.c
set +e; ./build/agg_i32x3_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_i32x3.rl -o build/agg_i32x3.s
cc -no-pie -O2 -o build/agg_i32x3_n build/agg_i32x3.s build/agg_i32x3_impl.c
set +e; ./build/agg_i32x3_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# 4xi32 (16 bytes, 2 fully-packed INTEGER eightbytes) same path
cat > build/agg_i32x4.rl << 'RL'
struct T4 { i32 a; i32 b; i32 c; i32 d; }
extern "C" T4 make_t4(i32 a, i32 b, i32 c, i32 d);
extern "C" i32 sum_t4(T4 t);
i32 main() {
    mut T4 t = make_t4(10, 12, -5, 25);
    sum_t4(t)
}
RL
cat > build/agg_i32x4_impl.c << 'C'
struct T4 { int a; int b; int c; int d; };
struct T4 make_t4(int a,int b,int c,int d){ struct T4 t; t.a=a;t.b=b;t.c=c;t.d=d; return t; }
int sum_t4(struct T4 t){ return t.a+t.b+t.c+t.d; }
C
"$BIN" emit-c build/agg_i32x4.rl -o build/agg_i32x4.c
cc -Wall -Werror -O2 -o build/agg_i32x4_c build/agg_i32x4.c build/agg_i32x4_impl.c
set +e; ./build/agg_i32x4_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_i32x4.rl -o build/agg_i32x4.s
cc -no-pie -O2 -o build/agg_i32x4_n build/agg_i32x4.s build/agg_i32x4_impl.c
set +e; ./build/agg_i32x4_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# mixing a 3xi32 regpair with another aggregate stays guarded (no silent miscompile)
cat > build/agg_i32x3_mix.rl << 'RL'
struct T { i32 a; i32 b; i32 c; }
struct D { i64 a; i64 b; }
extern "C" i32 bad(T t, D d);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_i32x3_mix.rl -o build/agg_i32x3_mix_n >build/agg_i32x3_mix.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "3/4xi32 regpair" build/agg_i32x3_mix.out

echo "[6ba] 2-eightbyte regpair with mixed 4B/8B fields ({i32,i32,i64}, {i64,i32,i32}) direct native+c (no shim)"
cat > build/agg_2eb_448.rl << 'RL'
struct T { i32 a; i32 b; i64 c; }
extern "C" T make_t(i32 a, i32 b, i64 c);
extern "C" i64 sum_t(T t);
i32 main() {
    mut T t = make_t(10, 12, 20 as i64);
    sum_t(t) as i32
}
RL
cat > build/agg_2eb_448_impl.c << 'C'
struct T { int a; int b; long c; };
struct T make_t(int a,int b,long c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
long sum_t(struct T t){ return (long)t.a + (long)t.b + t.c; }
C
"$BIN" emit-c build/agg_2eb_448.rl -o build/agg_2eb_448.c
cc -Wall -Werror -O2 -o build/agg_2eb_448_c build/agg_2eb_448.c build/agg_2eb_448_impl.c
set +e; ./build/agg_2eb_448_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_2eb_448.rl -o build/agg_2eb_448.s
cc -no-pie -O2 -o build/agg_2eb_448_n build/agg_2eb_448.s build/agg_2eb_448_impl.c
set +e; ./build/agg_2eb_448_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_2eb_844.rl << 'RL'
struct T2 { i64 a; i32 b; i32 c; }
extern "C" T2 make_t2(i64 a, i32 b, i32 c);
extern "C" i64 sum_t2(T2 t);
i32 main() {
    mut T2 t = make_t2(10 as i64, 12, 20);
    sum_t2(t) as i32
}
RL
cat > build/agg_2eb_844_impl.c << 'C'
struct T2 { long a; int b; int c; };
struct T2 make_t2(long a,int b,int c){ struct T2 t; t.a=a;t.b=b;t.c=c; return t; }
long sum_t2(struct T2 t){ return t.a + (long)t.b + (long)t.c; }
C
"$BIN" emit-c build/agg_2eb_844.rl -o build/agg_2eb_844.c
cc -Wall -Werror -O2 -o build/agg_2eb_844_c build/agg_2eb_844.c build/agg_2eb_844_impl.c
set +e; ./build/agg_2eb_844_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_2eb_844.rl -o build/agg_2eb_844.s
cc -no-pie -O2 -o build/agg_2eb_844_n build/agg_2eb_844.s build/agg_2eb_844_impl.c
set +e; ./build/agg_2eb_844_n; rc=$?; set -e
[ "$rc" -eq 42 ]

echo "[6bb] mixed-class 2-eightbyte regpair (SSE f64 + INTEGER 2xi32: {f64,i32,i32}/{i32,i32,f64}) direct native+c (no shim)"
cat > build/agg_mixsse.rl << 'RL'
struct T { f64 a; i32 b; i32 c; }
extern "C" T make_t(f64 a, i32 b, i32 c);
extern "C" f64 get_a(T t);
extern "C" i32 sum_bc(T t);
extern "C" i32 check(f64 a, i32 b);
i32 main() {
    mut T t = make_t(40.0, 18, 24);
    check(get_a(t), sum_bc(t))
}
RL
cat > build/agg_mixsse_impl.c << 'C'
struct T { double a; int b; int c; };
struct T make_t(double a,int b,int c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
double get_a(struct T t){ return t.a; }
int sum_bc(struct T t){ return t.b+t.c; }
int check(double a,int b){ return (b==42 && a>39.9 && a<40.1)?42:0; }
C
"$BIN" emit-c build/agg_mixsse.rl -o build/agg_mixsse.c
cc -Wall -Werror -O2 -o build/agg_mixsse_c build/agg_mixsse.c build/agg_mixsse_impl.c
set +e; ./build/agg_mixsse_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mixsse.rl -o build/agg_mixsse.s
cc -no-pie -O2 -o build/agg_mixsse_n build/agg_mixsse.s build/agg_mixsse_impl.c
set +e; ./build/agg_mixsse_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_mixsse2.rl << 'RL'
struct T { i32 a; i32 b; f64 c; }
extern "C" T make_t2(i32 a, i32 b, f64 c);
extern "C" i32 sum_ab(T t);
extern "C" f64 get_c(T t);
extern "C" i32 check2(i32 b, f64 c);
i32 main() {
    mut T t = make_t2(18, 24, 40.0);
    check2(sum_ab(t), get_c(t))
}
RL
cat > build/agg_mixsse2_impl.c << 'C'
struct T { int a; int b; double c; };
struct T make_t2(int a,int b,double c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
int sum_ab(struct T t){ return t.a+t.b; }
double get_c(struct T t){ return t.c; }
int check2(int b,double c){ return (b==42 && c>39.9 && c<40.1)?42:0; }
C
"$BIN" emit-c build/agg_mixsse2.rl -o build/agg_mixsse2.c
cc -Wall -Werror -O2 -o build/agg_mixsse2_c build/agg_mixsse2.c build/agg_mixsse2_impl.c
set +e; ./build/agg_mixsse2_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_mixsse2.rl -o build/agg_mixsse2.s
cc -no-pie -O2 -o build/agg_mixsse2_n build/agg_mixsse2.s build/agg_mixsse2_impl.c
set +e; ./build/agg_mixsse2_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# >2 eightbytes with mixed classes stays guarded (no silent miscompile)
cat > build/agg_mixsse_bad.rl << 'RL'
struct T { f64 a; i32 b; i32 c; f64 d; }
extern "C" i64 sum_bad(T t);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_mixsse_bad.rl -o build/agg_mixsse_bad_n >build/agg_mixsse_bad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_mixsse_bad.out

echo "[6bc] packed 2xf32 SSE eightbyte in 2-eightbyte regpair ({f32,f32,i32}, {f64,f32,f32}) direct native+c (no shim)"
cat > build/agg_ssef32.rl << 'RL'
struct T { f32 a; f32 b; i32 c; }
extern "C" T make_t(f32 a, f32 b, i32 c);
extern "C" f32 get_a(T t);
extern "C" f32 get_b(T t);
extern "C" i32 get_c(T t);
extern "C" i32 check(f32 a, f32 b, i32 c);
i32 main() {
    mut T t = make_t(20.0 as f32, 22.0 as f32, 42);
    check(get_a(t), get_b(t), get_c(t))
}
RL
cat > build/agg_ssef32_impl.c << 'C'
struct T { float a; float b; int c; };
struct T make_t(float a,float b,int c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
float get_a(struct T t){ return t.a; }
float get_b(struct T t){ return t.b; }
int get_c(struct T t){ return t.c; }
int check(float a,float b,int c){ return (c==42 && a>19.9f && a<20.1f && b>21.9f && b<22.1f)?42:0; }
C
"$BIN" emit-c build/agg_ssef32.rl -o build/agg_ssef32.c
cc -Wall -Werror -O2 -o build/agg_ssef32_c build/agg_ssef32.c build/agg_ssef32_impl.c
set +e; ./build/agg_ssef32_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_ssef32.rl -o build/agg_ssef32.s
cc -no-pie -O2 -o build/agg_ssef32_n build/agg_ssef32.s build/agg_ssef32_impl.c
set +e; ./build/agg_ssef32_n; rc=$?; set -e
[ "$rc" -eq 42 ]
cat > build/agg_sseall.rl << 'RL'
struct T { f64 a; f32 b; f32 c; }
extern "C" T make_t2(f64 a, f32 b, f32 c);
extern "C" f64 get_a2(T t);
extern "C" f32 get_b2(T t);
extern "C" f32 get_c2(T t);
extern "C" i32 check2(f64 a, f32 b, f32 c);
i32 main() {
    mut T t = make_t2(20.0, 21.0 as f32, 1.0 as f32);
    check2(get_a2(t), get_b2(t), get_c2(t))
}
RL
cat > build/agg_sseall_impl.c << 'C'
struct T { double a; float b; float c; };
struct T make_t2(double a,float b,float c){ struct T t; t.a=a;t.b=b;t.c=c; return t; }
double get_a2(struct T t){ return t.a; }
float get_b2(struct T t){ return t.b; }
float get_c2(struct T t){ return t.c; }
int check2(double a,float b,float c){ return (a>19.9&&a<20.1 && b>20.9f&&b<21.1f && c>0.9f&&c<1.1f)?42:0; }
C
"$BIN" emit-c build/agg_sseall.rl -o build/agg_sseall.c
cc -Wall -Werror -O2 -o build/agg_sseall_c build/agg_sseall.c build/agg_sseall_impl.c
set +e; ./build/agg_sseall_c; rc=$?; set -e
[ "$rc" -eq 42 ]
"$BIN" emit-asm build/agg_sseall.rl -o build/agg_sseall.s
cc -no-pie -O2 -o build/agg_sseall_n build/agg_sseall.s build/agg_sseall_impl.c
set +e; ./build/agg_sseall_n; rc=$?; set -e
[ "$rc" -eq 42 ]
# mixed-class eightbyte (int + float sharing one eightbyte) stays guarded (no silent miscompile)
cat > build/agg_ssef32_bad.rl << 'RL'
struct T { i32 a; f32 b; f32 c; }
extern "C" i32 sum_bad(T t);
i32 main() { 0 }
RL
set +e
"$BIN" build build/agg_ssef32_bad.rl -o build/agg_ssef32_bad_n >build/agg_ssef32_bad.out 2>&1
rc=$?
set -e
[ "$rc" -ne 0 ]
grep -q "extern aggregate-by-value" build/agg_ssef32_bad.out

bash "$(dirname "$0")/pkg_graph_smoke.sh"
echo "ALL FULL TESTS PASSED"
