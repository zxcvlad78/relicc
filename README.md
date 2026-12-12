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
```

## CLI Commands

| Command | Description |
|---------|-------------|
| `check <file>` | Check syntax and semantics |
| `build <file> -o <output>` | Compile to native executable |
| `build <file> -o <output> --target c` | Compile to portable C code |
| `run <file>` | Compile and run |
| `emit-asm <file> -o <output>` | Emit x86_64 assembly |
| `emit-c <file> -o <output>` | Emit C code |
| `bind <header> -o <output>` | Bind C header to Relic declarations |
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

## Status

Verified subset is production-ready. Run `bash tests/smoke_full.sh` for the enforced gate. See `docs/STATUS.md` for detailed verification findings.

## Learning Resources

- `docs/USER_GUIDE.md` - comprehensive user guide
- `docs/RELICC_DOCUMENTATION_BOOK.md` - full documentation book (300+ pages)
- `docs/STATUS.md` - developer-focused verification status