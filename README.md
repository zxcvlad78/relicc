# Relic <img src="docs/icon-256.png" alt="Relic" height="32">

A small C-like systems language/compiler focused on zero-overhead output, direct C FFI, and dual backends.

## Quick Start

```bash
make                # build the compiler
./relicc check examples/hello.rl     # check syntax
./relicc build examples/hello.rl -o myapp  # build native executable
./myapp                     # run it
./relicc run examples/fib.rl        # run directly
./relicc emit-asm examples/hello.rl -o s.asm  # emit assembly
./relicc emit-c examples/struct_point.rl -o p.c  # emit C code
./relicc bind /usr/include/stdio.h -o bind.rl   # bind C headers

# project mode (relic.toml)
./relicc init myapp
./relicc add raylib          # one command (pkg-config + auto-bind)
./relicc build
./relicc run
```

## CLI Commands

| Command | Description |
|---------|-------------|
| `init [name]` | Create `relic.toml` + `src/main.rl` |
| `check [file]` | Check syntax and semantics (project-aware) |
| `build [file] -o <output>` | Compile to native executable (project-aware) |
| `build [file] -o <output> --target c` | Compile to portable C code |
| `run [file]` | Compile and run (project-aware) |
| `emit-asm <file> -o <output>` | Emit x86_64 assembly |
| `emit-c <file> -o <output>` | Emit C code |
| `bind <header> -o <output> [-I dir]` | Bind C header to Relic declarations |
| `add c <name> ...` | Add C dependency to `relic.toml` (one-line dep) |
| `--version` | Print version |

## Language Highlights

- **Structs** with field access and mutation
- **Enums** with `match` and exhaustiveness checking
- **Modules** via `import` with `pub` exports
- **C FFI** via `extern "C"`
- **Pointers** (`*mut T`, `&`, deref)
- **Dual backends**: `--target native` (x86_64) and `--target c`

## Examples

See the `examples/` directory:
- `hello_world.rl` - basic program
- `struct_point.rl` - struct usage
- `enum_struct_payload.rl` - enums with struct payload
- `fib.rl` - recursive functions
- `modules/` - modular programming
- `ffi_*.rl` - C FFI examples
- `enum_match.rl` - pattern matching
- `ptr_basic.rl` - pointer operations

## Project manifest + C deps (no-overhead)

`relic.toml` is supported by `relicc build/run/check`.

### Dependency sources (C packages)

```toml
[dependencies]
raylib = "5.5"                              # auto: system -> official repo
glfw   = { version = "3.4", source = "system" }
imgui  = { version = "1.0", source = "official" }

[registry]
url = "https://packages.relic-lang.org"    # dynamic index (or env RELIC_REGISTRY)
```

Official package resolve (dynamic index): `GET /v1/packages/{name}/{version}/resolve?target=...` returns JSON with `url` and `sha256`.
Downloaded packages are cached in `~/.cache/relicc/packages/` (or `.relicc/packages/`). `relic.lock` is generated.


```toml
[package]
name = "demo"
version = "0.1.0"

[build]
entry = "src/main.rl"
target = "native"

[dependencies.c]
# 1-line C dependency (compile-time bind + direct link, no runtime overhead)
mymath = { header = "c/mymath.h", include_dirs = ["c"], lib_dirs = ["c"], link = ["mymath"] }
# or pkg-config based:
# raylib = "raylib"
```

`relicc add raylib` adds a C dependency (defaults: pkg-config + `<name>.h` bind). You can override with `--header/--pkg-config/--link/-I/-L`.

## Status

Verified subset is production-ready. Run `bash tests/smoke_full.sh` for the enforced gate. See `docs/STATUS.md` for detailed verification findings.

## Learning Resources

- `docs/USER_GUIDE.md` - comprehensive user guide
- `docs/RELICC_DOCUMENTATION_BOOK.md` - full documentation book (300+ pages)
- `docs/STATUS.md` - developer-focused verification status