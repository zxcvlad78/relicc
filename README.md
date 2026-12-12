# Relic

Relic is a small C-like systems language/compiler (`.rl`, `relicc`) focused on:
- C-like syntax and memory model (`*T`, `*mut T`, `&`, `*`)
- zero-overhead output (no GC/VM/hidden runtime)
- direct C FFI (`extern "C"`)
- dual backends: native x86_64 (`--target native`) and portable C (`--target c`)

## Build

```bash
make
```

## CLI

```bash
./relicc check examples/hello.rl
./relicc build examples/hello.rl -o build/hello
./relicc run examples/fib.rl
./relicc emit-asm examples/hello.rl -o build/hello.s
./relicc emit-c examples/struct_point.rl -o build/struct_point.c
./relicc bind /usr/include/stdio.h -o build/stdio_bind.rl
```

## Language/features (verified)

- functions, `if/while/return`, mutability, integers/bool/char
- pointers (`&`, deref, deref assignment)
- structs (decl/literal/field access/pass to functions)
- enums + `match` (no-payload, scalar payload, struct payload) + basic exhaustiveness check
- modules/imports (`import foo.bar;`, `import "path.rl";`)
- C FFI (`extern "C"`) and `bind` (best-effort C header binding)

## Cross-target examples

```bash
./relicc build examples/struct_point.rl -o /tmp/sp_n && /tmp/sp_n; echo $?
./relicc build examples/struct_point.rl -o /tmp/sp_c --target c && /tmp/sp_c; echo $?

./relicc build examples/enum_struct_payload.rl -o /tmp/e_n && /tmp/e_n; echo $?
./relicc build examples/enum_struct_payload.rl -o /tmp/e_c --target c && /tmp/e_c; echo $?
```

## Bind (best-effort)

```bash
cat > /tmp/api.h << 'H'
int add(int a, int b);
int printf(const char *fmt, ...);
H
./relicc bind /tmp/api.h -o /tmp/api.rl
cat /tmp/api.rl
```

### Verified bind scope (automated)
- Normal C functions/prototypes: generated `extern "C"` bindings (cross-target verified).
- Function-pointer *parameters*: auto-lowered to opaque callback wrapper + C shim (`<out>.shim.c`) (`[7h]`).
- Fnptr-return (return is fnptr, params are normal/non-fnptr; incl. non-void-arg): auto-lowered to opaque `void*` wrapper + C shim (`[7i]`,`[7j]`).
- Variadic functions: bind emits native `extern "C" ...(...)` (direct calls supported for integer/pointer args on SysV, `[7m]`; float/double varargs verified for inferable double args/literals, `[9b]/[9c]`); explicit fixed-arity spec (`<header>.varargs`) can also generate wrapper + C shim (`[7k]`).
- Fnptr-return+fnptr-param combos: auto-lowered via shim (`[7l]`). Typedef/macro-hidden fnptr params are resolved via desugared AST (`[7n]`). Macro-heavy/ambiguous or unknown-typedef signatures may be skipped/commented (manual wrapper required).

Generated bindings are a starting point (variadic/complex C signatures/macros may require manual adjustment).

### Workaround for unsupported signatures (verified)

When bind skips variadic/function-pointer signatures, expose a plain C ABI wrapper and bind/use the wrapper:

```c
// edge_impl.c
int wrap_apply_abs(int v) { return abs(v); } // hides callback/variadic details behind plain ABI
```

```bash
./relicc bind edge_api.h -o edge_api.rl   # unsupported items are commented/skipped
./relicc emit-c app.rl -o app.c
cc -Wall -Werror -O2 -o app app.c edge_impl.c
```

This pattern is covered by automated smoke tests (`[7g]`).

### Function-pointer callback auto-lowering (bind shim, verified)

For function-pointer *parameters* (not fnptr returns), `relicc bind` can auto-generate:
- a Relic extern wrapper using an opaque callback pointer (`*mut u8`)
- a C shim (`<output>.shim.c`) that casts and calls the original C function

```bash
./relicc bind cb_api.h -o cb_api.rl
# generates: cb_api.rl and cb_api.rl.shim.c (when needed)

./relicc emit-c app.rl -o app.c
cc -Wall -Werror -O2 -o app app.c cb_impl.c cb_api.rl.shim.c
```

This is covered by automated smoke tests (`[7h]`, cross-target, `-Wall -Werror`).

Fnptr-return (normal params, incl. non-void-arg) is also auto-lowered via shim (`[7i]`,`[7j]`, cross-target, `-Wall -Werror`).

Variadic C functions can be bound via explicit fixed-arity spec (`<header>.varargs`, no guessing): bind emits Relic extern + C shim wrapper (`[7k]`, cross-target, `-Wall -Werror`).

## Tests

```bash
bash tests/smoke.sh
bash tests/smoke_full.sh
```

## Known limits

- Native aggregate ABI is simplified (works for verified Relic-to-Relic cases).
- Bind mapping is best-effort for complex C APIs/macros/variadics.
- Stdlib is minimal (`std/core.rl`, `std/math.rl`, `std/io.rl`).

**Prod-ready (verified subset):** native x86_64 Linux + C backend parity on `tests/smoke_full.sh` (green). Guaranteed: no silent miscompile on guarded unsupported paths; explicit diagnostics for skipped layouts. Verified cross-target (`--target native|c`), `-Wall -Werror`.
