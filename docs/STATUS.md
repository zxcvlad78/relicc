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
- stress mix workflow (struct + pointer + enum payload + FFI + calls, native + C)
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

## Known limits / guardrails
- Native aggregate return by value (struct/enum) is currently diagnosed on native backend with a clear error; C backend supports it (verified).
- Native aggregate ABI is simplified for Relic-to-Relic calls (works for verified cases).
- Bind mapping is best-effort for complex C APIs/macros/variadics/function-pointer callbacks (unsupported cases are skipped/commented).
- Stdlib is minimal (`std/core.rl`, `std/math.rl`, `std/io.rl`).
