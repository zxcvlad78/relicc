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

Generated bindings are a starting point (variadic/complex C signatures/macros may require manual adjustment).

## Tests

```bash
bash tests/smoke.sh
bash tests/smoke_full.sh
```

## Known limits

- Native aggregate ABI is simplified (works for verified Relic-to-Relic cases).
- Bind mapping is best-effort for complex C APIs/macros/variadics.
- Stdlib is minimal (`std/core.rl`, `std/math.rl`, `std/io.rl`).
