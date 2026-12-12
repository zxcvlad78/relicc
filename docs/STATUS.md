# Relic Status (Prod-ready baseline)

## Verified cross-target (native + C backend)
- structs (decl/literal/field access/pass to function)
- pointers (`&`, `*`, deref assignment)
- no-payload enums + `match`
- payload enums (scalar + struct payload) + `match` binding + exhaustiveness check
- combined scenario: struct + enum + pointer
- workflow scenario: struct + payload-enum + loop + calls
- numeric FFI (`extern "C"`) on native and C
- FFI + enum payload workflow (native + C)
- module + FFI + struct + enum workflow (native + C)
- module + aggregate returns + FFI workflow (native + C)
- aggregate conditionals/loops/calls workflow (native + C)
- aggregate stress (struct copy init, match-return aggregate, loop+assign, nested calls) (native + C)
- stress mix workflow (struct + pointer + enum payload + FFI + calls, native + C)
- aggregate return by value (struct + enum, incl. struct-payload enum) cross-target, including call-chain/arg/nested usage, match-on-call scrutinee, and match/call workflows
- aggregate assignment (struct + payload-enum), including call/ident/literal sources (native + C)
- string literals in native codegen (used by libc FFI calls)

## Verified (C backend / FFI)
- `extern "C"` calls to libc (`puts`)
- C backend codegen for structs/enums/match/pointers

## Tooling
- `relicc check|emit-ir|emit-asm|emit-c|build|run|bind`
- `--target native|c`
- module imports: `import foo.bar;` and `import "path.rl";`
- cargo-like default: `src/main.rl`

## Bind (best-effort, hardened)
- parses clang AST JSON and emits typed `extern "C"` declarations
- maps common C types (`int/long/short/char/_Bool/size_t/ssize_t/ptrdiff_t/(u)intptr_t/fixed-width`, pointers)
- skips variadic signatures (with comment) and function-pointer signatures
- dedupes declarations
- verified e2e: generated bindings imported/compiled/linked/run (stub + libc-like subset)
- representative libc-like bind case compiles with `cc -Wall -Werror` (C backend emit) and runs cross-target
- broader header subset (u64/char*/void*/variadic/fnptr skip) verified with generated bindings compiled/linked (-Werror) and run (C emit + native asm link)
- real libc API header bind exercised with real libc symbols (getpid/atoi/strlen/abs), variadic/fnptr skip, `-Wall -Werror`, cross-target run

## Known limits / notes
- Native aggregate ABI is simplified (sret-style lowering for aggregate returns / pointer-based aggregate passing). Verified on covered cases.
- Nested aggregate struct fields (native + C, covered cases): nested struct literal/init, field access (`b.p.a`), nested-field arg passing (`f(b.p)`), param/return/copy paths verified.
- Multi-aggregate args / mixed arg+aggregate calls verified (native+C); x64 codegen saves SysV arg regs on entry to avoid clobber (fixed).
- Bind mapping is best-effort for complex C APIs/macros/variadics (unsupported cases are skipped/commented).
- Function-pointer *parameters* are auto-lowered by `relicc bind` into opaque callback wrapper + generated C shim (`<out>.shim.c`) (verified cross-target, `-Wall -Werror`).
- Fnptr-return (when return is fnptr and params are normal/non-fnptr, incl. non-void-arg) is auto-lowered via shim returning opaque `void*` (verified cross-target, `-Wall -Werror`).
- Variadic functions: bind emits native `extern "C" ...(... )` decls; direct variadic calls supported (native+C, integer/pointer args, SysV AL=0) and explicit fixed-arity wrapper spec (`<header>.varargs`) also supported (verified cross-target, `-Wall -Werror`).
- Fnptr-return+fnptr-param combos are auto-lowered via shim (opaque `void*` return/params as needed) (verified cross-target, `-Wall -Werror`). Macro-heavy/ambiguous signatures may still be skipped or require manual wrappers.
- Stdlib is minimal (`std/core.rl`, `std/math.rl`, `std/io.rl`).


## Prod-ready contract (verified subset)
- Status: **prod-ready for the verified supported subset** (not claimed for every C ABI/signature/macro).
- Verification: `make clean && make` and `bash tests/smoke_full.sh` (PASS).
- Supported/verified: dual backend (native x86_64 Linux + C), C-like syntax/FFI, structs/enums/match/generics/modules/imports, aggregate workflows (incl. nested structs) on covered cases, bind auto-lowering for fnptr-param (incl. typedef/desugared AST), fnptr-return (normal params), fnptr-return+fnptr-param combos, and typedef/macro-heavy param/return resolution (desugared AST + TypedefDecl), variadic extern/calls (native+C, integer/pointer args, SysV AL=0) plus explicit `<header>.varargs` fixed-arity shim, f32/f64 type/bind + C/native ABI pass-through (params/returns/calls), f64/f32 literals (`1.0`/`1.0f`), f64 arith/compare, int<->f64 and f32<->f64 casts (`as`), and SysV float varargs incl. literal double args (AL/XMM), stdlib math/core/str.
- Explicit limits: float support is a minimal slice (f32/f64 types/bind/mapping, native SysV XMM arg/return/call pass-through, f64 literals + basic arith/compare, int<->f64 casts, f32<->f64 casts via `as`; f32 values carried as float-precision in f64 slots internally). No f32 literal suffix, no full float math stdlib, NaN/edge semantics beyond basic ucomisd. Macro-heavy/ambiguous/unknown-typedef C signatures may be safely skipped/manual wrapper; native >6 integer/pointer args/params supported via SysV stack spill (verified); native aggregate ABI is simplified sret/pointer-based (covered-case proof).


## Recent verified additions
- `[7r]` bind struct-by-value param: C-compatible flattened-field shim (scalar fields extracted from clang AST), cross-target C/native (-Wall -Werror).

## Production contract
- **Production-ready (verified subset):** native x86_64 Linux + C backend parity on `tests/smoke_full.sh` (green). This is the enforced gate.
- **Guaranteed behavior in verified scope:** no silent miscompile on guarded unsupported native paths (explicit diagnostics), safe bind skip/comment for unsupported/ambiguous signatures.
- **Not claimed:** universal support for every C ABI/signature/macro/header, full SysV aggregate ABI classification, or full float NaN/semantics/math ecosystem.
