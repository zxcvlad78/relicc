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
- `relicc check|emit-ir|emit-asm|emit-c|build|run|bind|init|add`
- `--target native|c`
- module imports: `import foo.bar;` and `import "path.rl";`
- cargo-like default: `src/main.rl`
- project manifest: `relic.toml` (`relicc init/build/run/check`), C deps via `[dependencies.c]` (header bind + include/lib/link/pkg-config flags, compile-time only / no runtime overhead), `relicc add c ...`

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
- Explicit limits: float support is a minimal slice (f32/f64 types/bind/mapping, native SysV XMM arg/return/call pass-through, f32/f64 literals incl. `f` suffix, basic f32/f64 arith/compare in Relic and via extern, int<->f64 casts, f32<->f64 casts via `as`; f32 values carried as float-precision in f64 slots internally). Verified `[9f]` f32 literal suffix and `[9g]` f32 native arith + compare cross-target. No full float math stdlib, no exhaustive NaN/Inf/signed-zero/rounding-mode semantics beyond basic ucomisd. Macro-heavy/ambiguous/unknown-typedef C signatures may be safely skipped/manual wrapper; native >6 integer/pointer args/params supported via SysV stack spill (verified); native aggregate ABI is simplified sret/pointer-based (covered-case proof).


## Recent verified additions
- `[7r]` bind struct-by-value param: C-compatible flattened-field shim (scalar fields extracted from clang AST), cross-target C/native (-Wall -Werror).
- `[7u]` nested struct-by-value param flat shim (cross-target).
- `[7v]` fixed-size scalar-array field sbv flat shim; opaque sbv safely skipped (cross-target).
- `[7w]` bitfield sbv flat shim (C-side assignment) verified; union-by-value param/return lowered via C-layout-safe bits shim (`__bits`, memcpy + `_Static_assert(sizeof<=8)`, cross-target).
- `[7x]` HFA-like double-field sbv flat shim verified; union return bits shim verified (cross-target round-trip).
- `[7z]` non-8B struct-by-value return lowered via field-wise out-param C shim (C-layout safe, cross-target; prevents prior C=42/native=20 mismatch). 8B-safe cases keep out-pointer shim (`[7t]`).
- `[7za]` nested non-8B struct-by-value return lowered via flattened field-wise out-param C shim (cross-target).
- `[7zb]` mixed int/double struct-by-value return lowered via field-wise out-param C shim (cross-target); struct containing union field remains safe-skip (no-silent-miscompile).
- `[7zc]` >8B union-by-value: bits shim emitted with C `_Static_assert(sizeof<=8)` (explicit compile-time diagnostic, no silent miscompile); other symbols remain usable cross-target.
- `[7zd]` array-field struct-by-value return lowered via field-wise out-param C shim (cross-target).
- `[7ze]` array-of-structs sbv param/return lowered via flattened field-wise C shims (cross-target).
- `[7zf]` fnptr-field inside struct-by-value param lowered via flat shim (`*mut u8` + C cast, cross-target).
- `[7zg]` fnptr-field inside struct-by-value return lowered via field-wise out shim (`*mut *mut u8` out, cross-target).

- `[7zh]` HFA-like f64 struct return (`struct V2{double x,y}`) lowered via 8B-safe out-pointer C shim (cross-target). Also fixed native IR float typing for struct field reads (`expr_is_float` handles field access) so f64 field arithmetic works on native.
- `[6ab]` large (24B, MEMORY-class) extern aggregate-by-value: native explicit diagnostic (no silent miscompile), C backend ok (cross-target).
- `[6ac]` HFA (f64 x2) extern aggregate-by-value: native explicit diagnostic (no silent miscompile), C backend ok; shim path covered by `[7zh]`.
- `[6aa]/[6au]` direct extern aggregate-by-value 2x8B INTEGER regpair (i64/u64/ptr, incl. ptr+i64) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ac]` direct extern aggregate-by-value 2x8B SSE/HFA regpair (f64/f64) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ad]` direct extern aggregate-by-value 1-eightbyte scalar (INTEGER/SSE) param+return supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ae]` direct extern mixed INTEGER+SSE 2x8B regpair (e.g. `{i64,f64}`) param+return supported on native SysV x86_64 (no shim), cross-target parity.
- `[6af]` packed 2x`i32`/`u32` aggregate-by-value (1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity (incl. negative i32). `{i32,i32,i32}` (12-byte 2-eightbyte regpair) is supported via `[6ay]`. Other non-8B-scalar/complex cases (e.g. `{i32,i32,i32,i32}`) remain explicitly guarded with diagnostic (no silent miscompile).
- `[6ag]` packed 4x`i16`/`u16` aggregate-by-value (1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity (incl. negative i16).
- `[6ah]` packed 8x`i8`/`u8` aggregate-by-value (1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ai]` mixed-small-field packed aggregates totaling 1 eightbyte (e.g. `{i32,i16,i16}`) supported on native SysV x86_64 via LE pack/unpack (no shim), cross-target parity. Padded/ambiguous C-layout mixed-small cases (e.g. `{i16,i32,i16}`) are explicitly guarded (no silent miscompile; evidence: native!=C mismatch before guard).
- `[6as]` mixed-size 2-eightbyte regpair `{i64,i32}`/`{i32,i64}` (separate eightbytes in C layout) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ar]` mixed `f32`+int 1-eightbyte aggregate-by-value (`{f32,i32}`/`{i32,f32}`) supported on native SysV x86_64 (INTEGER-class eightbyte, f32 bitcast pack/unpack), cross-target parity. Earlier attempted lowering showed native/C mismatch and was reverted to guard; now fixed with evidence (no silent miscompile).
- `[6ax]` mixed `f32` + small-int 1-eightbyte aggregate-by-value (e.g. `{f32,i16,i16}`, INTEGER class) supported on native SysV x86_64 (f32 bitcast pack/unpack in general eightbyte packer), cross-target parity; padded mixed layout (e.g. `{i8,f32}`) remains explicitly guarded (no silent miscompile).
- `[6ay]` 12/16-byte `3xi32`/`4xi32` aggregate-by-value (2 INTEGER eightbytes, GP regpair) supported on native SysV x86_64 (dedicated pack/unpack lowering), cross-target parity (incl. negatives); mixing a 3/4xi32 regpair with another aggregate remains explicitly guarded (no silent miscompile).
- `[6ba]` 2-eightbyte INTEGER regpair with mixed 4B/8B fields (`{i32,i32,i64}`, `{i64,i32,i32}`) supported on native SysV x86_64 (one eightbyte packs two 4B fields, the other holds an 8B field), cross-target parity; 5-field/>2-eightbyte layouts remain explicitly guarded (no silent miscompile).
- `[6bb]` mixed-class 2-eightbyte regpair (SSE f64 eightbyte + INTEGER eightbyte with two packed i32: `{f64,i32,i32}`, `{i32,i32,f64}`) supported on native SysV x86_64 honoring the SSE/INTEGER register split (xmm0 for f64, GP reg for packed ints), cross-target parity; >2-eightbyte mixed-class layouts remain explicitly guarded (no silent miscompile).
- `[6bc]` packed `2xf32` SSE eightbyte in a 2-eightbyte regpair (`{f32,f32,i32}` SSE+INTEGER, `{f64,f32,f32}` all-SSE) supported on native SysV x86_64 via f32-bits pack/unpack into xmm registers, cross-target parity; mixed-class eightbytes (int+float sharing one eightbyte, e.g. `{i32,f32,f32}`) remain explicitly guarded (no silent miscompile).
- `[6ao]` mixed-small no-padding aggregate `{i8,i8,i16}` supported (32-bit, 1 INTEGER eightbyte) with C/native parity; padded `{i8,i16}` remains explicitly guarded (no silent miscompile).
- `[6an]` mixed-small no-padding aggregate `{i16,i8,i8}` (32-bit, 1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity (incl. negative).
- `relicc emit-asm` now enforces the same native ABI guard as `build` (extern aggregate-by-value classification, call arity); previously emit-asm bypassed the guard. Allowed small all-INTEGER aggregates with C-natural (no padding) layout and total <= 8 bytes (`{i8}`, `{i8,i8}`, `{i8,i8,i8,i8}`, `{i16,i16}`, `{i32,i32}`) pass in one INTEGER register (SysV-correct); padded layouts (e.g. `{i8,i16}`) and mixed int/float sharing an eightbyte (e.g. `{i32,f32,f32}`) remain explicitly guarded (no silent miscompile). `emit-c` stays target-independent and unaffected. `check`/`emit-ir` are also target-neutral (no native ABI guard; they analyze IR/C without emitting native code).
- `[6am]` 1-field small-int aggregate-by-value (e.g. `{i8}`/small-int, 1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity (incl. negative).
- `[6aq]` packed 2x`i8` aggregate-by-value (16-bit payload in 1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6al]` packed 4x`i8` aggregate-by-value (32-bit payload in 1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity.
- `[6ak]` packed 2x`i16` aggregate-by-value (32-bit payload in 1 INTEGER eightbyte, LE pack/unpack) supported on native SysV x86_64 (no shim), cross-target parity (incl. negative).
- `[6aj]` 2x`f32` packed aggregate-by-value (1 SSE eightbyte, LE pack/unpack via f32-bits) supported on native SysV x86_64 (no shim), cross-target parity. Remaining unsupported/complex classifications (other packings/sizes/layouts, bitfield/union/opaque/complex/full classifier) still explicitly guarded (no silent miscompile).
- `[7zi]` bind safety: K&R/unspecified-params C declarations (`int foo();`, empty `()`, no prototype) are skipped with explicit diagnostic (no misbind as zero-arg).
- `[7zj]` bind safety: opaque forward-decl struct-by-value signatures are skipped with explicit diagnostic (no misbind), while subsequent valid signatures still bind.
- `[7zn]` bind fix: const-qualified typed pointers map to correct pointee (`const int*` -> `*mut i32`, not `*mut i64` misbind); unknown pointee falls back to opaque `*mut u8`.
- `[7zm]` bind safety: function-like/object macros are not misbound as extern decls; real function declarations still bind.
- `[7zl]` bind safety: unsupported `__int128` signatures skipped with explicit diagnostic (no misbind), while subsequent valid signatures still bind.
- `[7zk]` bind safety: common C typedefs (`long`/`unsigned long`/`size_t`) mapped for x86_64 Linux SysV; unsupported `long double` signatures skipped with explicit diagnostic (no misbind).
- `[7zo]` bind safety: function-pointer params with nested parameter lists (`void (*)(int, int)`) and variadic callbacks (`void (*)(int, ...)`) bind with correct arity and generate `-Wall -Werror`-clean shims (top-level comma/ellipsis splitting); previously split inner commas into bogus extra params and emitted invalid C.
- `[6ab]/[6ap]/[6at]/[6av]/[6az]` MEMORY-class (>=3 scalar fields, each in its own eightbyte; 8B i64/u64/f64/ptr and 4B i32/u32/f32; verified 3x i64, 4x i64, 3x f64, mixed i64/i64/f64, and mixed 8B/4B layouts like {i64,i64,i32}, {i32,i64,i64}) aggregate return via sret + by-value param (stack copy) supported on native SysV x86_64 (no shim), cross-target parity. Aggregate classifications with fields sharing an eightbyte (e.g. {i64,i32,i32}) remain explicitly guarded (no silent miscompile).

## Production contract
- **Production-ready (verified subset):** native x86_64 Linux + C backend parity on `tests/smoke_full.sh` (green). This is the enforced gate.
- **Guaranteed behavior in verified scope:** no silent miscompile on guarded unsupported native paths (explicit diagnostics), safe bind skip/comment for unsupported/ambiguous signatures.
- **Not claimed:** universal support for every C ABI/signature/macro/header, full SysV aggregate ABI classification, or full float NaN/semantics/math ecosystem.
