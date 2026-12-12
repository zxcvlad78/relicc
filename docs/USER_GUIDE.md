# Relic User Guide

## Introduction

**Relic** is a small C-like systems language/compiler (`.rl`, `relicc`) focused on:
- C-like syntax and memory model (`*T`, `*mut T`, `&`, `*`)
- Zero-overhead output (no GC/VM/hidden runtime)
- Direct C FFI (`extern "C"`)
- Dual backends: native x86_64 (`--target native`) and portable C (`--target c`)

## Quick Start

### Building the Compiler

```bash
make
```

The `relicc` binary is built in the project root.

### Basic Commands

```bash
# Check a file for errors
./relicc check examples/hello.rl

# Build to native executable
./relicc build examples/hello.rl -o build/hello
./build/hello

# Build to C code (portable backend)
./relicc build examples/hello.rl -o /tmp/hello_c --target c
cc -o /tmp/hello_c /tmp/hello_c.c
/tmp/hello_c

# Run directly
./relicc run examples/fib.rl

# Emit assembly
./relicc emit-asm examples/hello.rl -o build/hello.s

# Emit C code
./relicc emit-c examples/struct_point.rl -o build/struct_point.c

# Bind C headers
./relicc bind /usr/include/stdio.h -o build/stdio_bind.rl
```

## Tutorial

### 1. Hello World

```relicc
i32 main() {
    print("Hello World!");
    0
}
```

**Build & run:**
```bash
./relicc run examples/hello_world.rl
```

### 2. Functions

```relicc
i32 fib(i32 n) {
    if (n <= 1) {
        return n;
    }
    fib(n - 1) + fib(n - 2)
}

i32 main() {
    fib(10)
}
```

### 3. Structs

```relicc
struct Point {
    i32 x;
    i32 y;
}

i32 main() {
    mut Point p = Point { x: 20, y: 22 };
    p.x = p.x + 0;
    sum_point(p)
}

i32 sum_point(Point p) {
    p.x + p.y
}
```

### 4. Enums with `match`

```relicc
enum Color { Red, Green, Blue }

i32 to_int(Color c) {
    match (c) {
        Color.Red => 10,
        Color.Green => 20,
        Color.Blue => 30,
        _ => 0,
    }
}
```

### 5. Modules and Imports

Create `std/math.rl`:
```relicc
pub i32 add(i32 a, i32 b) {
    a + b
}

pub i32 mul(i32 a, i32 b) {
    a * b
}
```

Use it:
```relicc
import math;

i32 main() {
    add(40, 2)  // returns 42
}
```

### 6. C FFI

```relicc
extern "C" i32 puts(*char s);

i32 main() {
    puts("Hello from Relic FFI");
    0
}
```

### 7. Binding C Headers

```bash
cat > /tmp/api.h << 'H'
int add(int a, int b);
int printf(const char *fmt, ...);
H

./relicc bind /tmp/api.h -o /tmp/api.rl
cat /tmp/api.rl
```

## CLI Reference

| Command | Description |
|---------|-------------|
| `relicc check <file>` | Check syntax and semantics |
| `relicc build <file> -o <output>` | Compile to native executable |
| `relicc build <file> -o <output> --target c` | Compile to portable C |
| `relicc run <file>` | Compile and run |
| `relicc emit-asm <file> -o <output>` | Emit x86_64 assembly |
| `relicc emit-c <file> -o <output>` | Emit C code |
| `relicc bind <header> -o <output>` | Bind C header |
| `relicc --version` | Print version |

## Examples

- `hello.rl` / `hello_world.rl` - basic syntax
- `struct_point.rl` - structs and field access
- `enum_struct_payload.rl` - enums with struct payload + match
- `fib.rl` - recursive functions
- `modules/` - modular programming with imports
- `ffi_puts.rl` / `ffi_abs.rl` - C FFI calls
- `enum_match.rl` - enum match exhaustiveness
- `ptr_basic.rl` - pointers and dereferencing
- `agg_*.rl` - aggregate/stress tests

## Known Limits

- Native aggregate ABI is simplified (sret-style lowering)
- Bind mapping is best-effort for complex C APIs
- Stdlib is minimal (`std/core.rl`, `std/math.rl`, `std/io.rl`)
- Float support is minimal (f32/f64, basic arith/compare only)

## Production Status

Relic is **prod-ready for the verified supported subset**. Run `bash tests/smoke_full.sh` to verify all tests pass (green).

Verified cross-target workflows (native + C):
- Struct + enum + pointer
- Module + FFI + struct + enum
- Aggregate return by value
- Stress mix: struct + pointer + enum payload + FFI + calls

---
## Learning Resources
- `docs/USER_GUIDE.md` - comprehensive user guide (this document)
- `docs/RELICC_DOCUMENTATION_BOOK.md` - full documentation book (300+ pages)
- `docs/STATUS.md` - developer-focused verification status
