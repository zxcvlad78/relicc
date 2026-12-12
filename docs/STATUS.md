# Relic Status (Prod-ready baseline)

## Verified cross-target (native + C backend)
- structs (decl/literal/field access/pass to function)
- pointers (`&`, `*`, deref assignment)
- no-payload enums + `match`
- payload enums (scalar + struct payload) + `match` binding + exhaustiveness check
- combined scenario: struct + enum + pointer
- workflow scenario: struct + payload-enum + loop + calls
- numeric FFI (`extern "C"`) on native and C

## Verified (C backend / FFI)
- `extern "C"` calls to libc (`puts`)
- C backend codegen for structs/enums/match/pointers

## Tooling
- `relicc check|emit-ir|emit-asm|emit-c|build|run|bind`
- `--target native|c`
- module imports: `import foo.bar;` and `import "path.rl";`
- cargo-like default: `src/main.rl`

## Bind
- best-effort C signature mapping via `clang -Xclang -ast-dump=json`
- maps common C types (`int/char/long/unsigned/size_t/pointers`) to Relic extern declarations

## Known limits
- native aggregate ABI is simplified for Relic-to-Relic calls (works for verified cases)
- bind mapping is best-effort for complex C signatures/macros
- stdlib is minimal (core/math/io starter modules)
