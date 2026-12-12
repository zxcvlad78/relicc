# Relic Documentation Book

## Table of Contents

### Part I. Introduction

#### Chapter 1. About Relic
1.1. Project Overview
- relicc is a small C-like systems language/compiler
- Focused on zero-overhead output (no GC/VM/hidden runtime)
- Direct C FFI (`extern "C"`)
- Dual backends: native x86_64 (`--target native`) and portable C (`--target c`)
- Target audience: systems programmers, language learners, embedded developers

1.2. History and Motivation
- Created as a research project for systems programming language design
- Goals: simplicity, predictability, portability
- Philosophy: "you only pay for what you use"

1.3. License and Community
- MIT or Apache-2.0 license (whichever the project uses)
- Community channels (if applicable)
- Contribution guidelines

1.4. Roadmap
- Current development status
- Planned features (generics, better float support, etc.)
- Versioning scheme

#### Chapter 2. Quick Start
2.1. Building the Compiler
```bash
git clone https://github.com/rel-lang/relicc.git
cd relicc
make           # or: make release for production build
./relicc --version
```

2.2. "Hello, World!" Program
```relicc
i32 main() {
    print("Hello, World!");
    0
}
```

2.3. Building and Running
```bash
# Method 1: Compile and run directly
./relicc run examples/hello_world.rl

# Method 2: Build then execute
./relicc build examples/hello_world.rl -o my_hello
./my_hello

# Method 3: Compile to C, then compile manually
./relicc emit-c examples/hello_world.rl -o hello.c
cc -o hello hello.c
./hello
```

2.4. Your First Real Program
Step-by-step tutorial for writing a useful program, covering:
- Variable declarations
- Functions
- Structs
- The full development workflow

### Part II. Tutorial

#### Chapter 3. Language Basics
3.1. Lexical Structure
- Case sensitivity
- Keywords vs. identifiers
- Comments (`//` line comments, `/* */` block comments)
- Whitespace handling
- Line continuation (if supported)

3.2. Types and Declarations
- Integer types: `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`
- Floating-point types: `f32`, `f64`
- Boolean type: `bool` (true, false)
- Character type: `char`
- Void type: `void` (for functions returning nothing)
- Type inference and explicit annotations
- `sizeof` operator (if supported)

3.3. Variables and Mutability
- Variable declaration: `let` vs. `mut`
- Scope rules
- Initialization requirements
- Shadowing vs. overriding

3.4. Literals
- Integer literals: decimal, hex (`0x`), octal (`0o`)
- Floating-point literals: `1.0`, `1.0f` (f32 suffix)
- Boolean literals: `true`, `false`
- Character literals: `'a'`, `'\n'` escape sequences
- String literals: `"hello"`, raw strings (if supported)

#### Chapter 4. Functions

4.1. Function Declaration Syntax
```relicc
i32 add(i32 a, i32 b) {
    return a + b;
}
```
- Parameter listing and types
- Return type specification
- Function body braces

4.2. Return Values
- Explicit `return` statement
- Implicit return (last expression value)
- `no_return` attribute / `noreturn` function type
- Return by value for aggregates

4.3. Function Parameters
- Positional parameters
- Named parameters (if supported)
- Default parameter values (if supported)
- Variadic functions
- `extern "C"` function conventions

4.4. Recursion and Tail Calls
- Recursive function examples
- Stack depth considerations
- Tail call optimization (status and limitations)
- Self-referential functions

4.5. Inline Functions
- `inline` keyword or macro-based inlining
- When inlining is beneficial
- Debugging considerations

#### Chapter 5. Structs and Unions

5.1. Struct Declaration
```relicc
struct Point {
    i32 x;
    i32 y;
    f32 radius;
};
```
- Field types and names
- Aggregate type size and alignment
- Empty struct size (typically 1 byte)

5.2. Struct Initialization
```relicc
mut Point p = Point { x: 10, y: 20 };
Point q = Point { .x: 5, .y: 5 };  // designated initializers
Point r = Point { 1, 2 };          // positional initializers
```

5.3. Field Access and Mutation
```relicc
p.x = 15;          // mutation
let x = p.x;       // read-only access
p.radius = p.radius * 1.1;  // arithmetic on fields
```

5.4. Struct Passing Semantics
- By value vs. by reference
- Copy semantics vs. move semantics
- `const` qualification effects
- `ref`/`mut ref` parameters (if supported)

5.5. Nested Structs
```relicc
struct Box {
    Point origin;
    i32 width;
    i32 height;
};
```
- Access: `box.origin.x`
- Initialization with nesting
- Function parameters with nested structs

5.6. Unions
```relicc
union Value {
    i32 int_val;
    f64 float_val;
    char *string_val;
};
```
- Memory layout and size (largest member)
- Active member tracking
- Safe usage patterns

#### Chapter 6. Enums and Pattern Matching

6.1. Enum Declaration
```relicc
enum Color { Red, Green, Blue };
enum Status { OK, Error(i32), Retry };
```
- Tagless (simple) enums
- Payload enums (scalar and struct)
- Enum size and representation

6.2. Pattern Matching with `match`
```relicc
i32 to_int(Color c) {
    match (c) {
        Color.Red    => 1,
        Color.Green  => 2,
        Color.Blue   => 3,
        _            => 0,  // wildcard
    }
}
```
- Exhaustiveness checking
- Wildcard pattern `_`
- Variable binding in patterns
- Guard conditions (`if` after pattern)

6.3. Enum Match Examples
- Simple enum match
- Enum with scalar payload
- Enum with struct payload
- Nested enum match
- Partial match (non-exhaustive with warning/error)

6.4. `match` in Expressions vs. Statements
- Expression form: `let x = match (e) { ... };`
- Statement form: `match (e) { ... };`
- Differences and use cases

#### Chapter 7. Modules and Imports

7.1. Module Structure
- File organization: `module_name/structs.rl`, `module_name/math.rl`
- Root module vs. sub-modules
- Directory-based module system

7.2. `import` Statement
```relicc
import math;
import "path/to/module.rl";
import foo::bar;  // qualified import
```

7.3. `pub` Export modifier
- Functions: `pub i32 add(i32 a, i32 b) { ... }`
- Types: `pub struct Point { ... }`
- Enums: `pub enum Color { ... }`
- Without `pub`: private to module

7.4. Circular Dependencies
- Detection and error handling
- Workarounds (forward declarations, module splitting)

7.5. Conditional Compilation
- `if defined(...)` / `if !defined(...)`
- Command-line define flags: `-DNAME`
- Feature toggle patterns

#### Chapter 8. Pointers and Memory

8.1. Pointer Types
```relicc
i32 *mut p;   // mutable pointer to i32
i32 *const p; // immutable pointer to i32
const i32 *p; // pointer to const i32
i32 &r;       // reference (if supported)
```
- Pointer representation and size
- Null pointer constant (`NULL`, `0`, or `null`)
- Pointer arithmetic (limitations and safety)

8.2. Address-of Operator
```relicc
i32 x = 42;
i32 *mut p = &x;  // p points to x
```
- Restrictions on & (e.g., not on literals)
- Lifetime considerations

8.3. Dereference Operator
```relicc
*p = 100;          // write through pointer
let y = *p;        // read through pointer
*i32 q = p;        // copy pointer value
```

8.4. Null Pointer Safety
- Null checks before dereference
- `if (p != NULL) { ... }` patterns
- Optional types (if implemented)
- Panic vs. error on null dereference

8.4. Memory Layout
- Stack allocation for local variables
- Heap allocation (if `malloc`/`free` via FFI)
- Static/global variable layout
- Alignment and padding rules

#### Chapter 9. C FFI

9.1. `extern "C"` Declarations
```relicc
extern "C" i32 puts(*char s);
extern "C" i32 abs(i32 x);
```
- Linkage specification
- Name mangling suppression
- Calling convention implications

9.2. FFI Types Mapping
- relicc ↔ C type mapping table
- `i32` <-> `int`
- `i64` <-> `long` / `int64_t`
- `f64` <-> `double`
- `*char` <-> `char *` / `const char *`
- `bool` <-> `_Bool` / `bool`
- Opaque pointer types `*mut u8` for opaque callbacks

9.3. Calling Conventions
- System V AMD64 ABI (native backend)
- MSVC ABI (if Windows support)
- Variadic function handling
- `extern "C"` vs. native calling convention differences

9.4. String FFI
- `*char` null-terminated strings
- Length-prefixed strings (if supported)
- Converting between relicc strings and C strings
- Memory ownership and lifetime

9.5. Struct FFI
- Passing structs to C functions
- Field-by-field vs. memcpy-based passing
- Alignment and padding considerations
- Returning structs from C functions

#### Chapter 10. Binding C Headers

10.1. `relicc bind` Command
```bash
./relicc bind /usr/include/stdio.h -o stdio.rl
./relicc bind ./my_header.h -o my_header.rl
```

10.2. Auto-Lowering of Function Pointers
- Opaque callback wrapper generation
- C shim file generation (`<output>.shim.c`)
- Use cases: callback registration, async I/O, qsort comparator

10.3. Variadic Function Handling
- Automatic detection and handling
- `<header>.varargs` fixed-arity specification
- Explicit arity specification syntax

10.4. Unsupported Signatures
- What gets skipped and why
- Explicit diagnostic messages
- Manual wrapper generation pattern
- Example: K&R function declarations

10.5. Struct-by-Value Binding
- Flat shim generation for struct parameters
- Nested struct flat shim
- Bitfield struct handling
- Size and alignment guards

10.6. Advanced Bind Scenarios
- Function-pointer return types
- Callback-based API binding
- Opaque type handling
- Cross-target bind compatibility

### Part III. Language Reference

#### Chapter 11. Complete Syntax Reference
11.1. Grammar Overview
- EBNF or similar grammar notation
- Non-terminal and terminal symbols
- Start symbol

11.2. Syntax Categories
- Declaration statements
- Expression statements
- Control flow statements
- Match expressions
- Import statements
- Extern declarations

11.3. Precedence and Associativity
- Full operator table with precedence levels
- Left-to-right vs. right-to-left associativity
- Parenthesization recommendations

11.4. Grammar Rules (selected)
- `func_def` → `ident "(" params ")" block`
- `match_expr` → `match "(" expr ")" "{"
  ( case_tail ")" )* "}"`
- `struct_type` → `struct "{" field_list "}"`
- etc.

#### Chapter 12. Semantics

12.1. Evaluation Order
- Left-to-right evaluation of function arguments
- Sequence points (if any)
- Side effects ordering

12.2. Type System
- Subtyping (if any)
- Type safety guarantees
- Compile-time type checking
- Runtime type information (if any)

12.3. Memory Model
- Ownership rules (if enforced)
- Borrow checker concepts (if present)
- Aliasing rules
- Strict aliasing violations and defined behavior

12.4. Error Handling
- Panic vs. error enumeration
- `unwrap`/`expect` patterns
- Result/Optional types (if supported)
- Error propagation patterns

#### Chapter 13. Standard Library

13.1. Library Organization
- `std/core` - fundamental types and operations
- `std/math` - mathematical functions
- `std/io` - input/output
- `std/string` - string manipulation
- `std/algorithms` - sorting, searching
- `std/debug` - debugging utilities

13.2. `std/core` Details
- Type definitions: `i8`, `i16`, `i32`, `i64`, etc.
- `bool` constants: `true`, `false`
- `nil`/`None` equivalent
- `sizeof` and `alignof` macros/functions
- `assert()` macro

13.3. `std/math` Details
- Trigonometric: `sin`, `cos`, `tan`
- Inverse trigonometric: `asin`, `acos`, `atan`
- Hyperbolic: `sinh`, `cosh`, `tanh`
- Exponential/logarithmic: `exp`, `log`, `log10`, `log2`
- Power: `pow`, `sqrt`
- `i32_to_f64`, `f64_to_i32` conversion functions
- Constant: `PI`, `E`

13.4. `std/io` Details
- `print(...)` - formatted output
- `println()` - print with newline
- `print_err(...)` - stderr output
- `read_line()` - input from stdin
- File I/O: `open`, `read`, `write`, `close`
- `printf`-style formatted output (limited)

13.5. `std/string` Details
- `String` type (if allocated/heap-based)
- `str` type (string view / slice)
- Concatenation operations
- Substring extraction
- Search and replace
- Split and join
- Conversion to/from `i32`, `f64`

13.6. `std/algorithms` Details
- `sort(array)` - in-place sorting
- `find(array, value)` - linear search
- `binary_search(array, value)` - requires sorted
- `min(array)`, `max(array)`
- `swap(a, b)` - element swap

#### Chapter 14. Attributes and Pragmas

14.1. Attribute Syntax
- `#[attr]` or `#[attr(value)]` format
- Position vs. named attributes

14.2. Common Attributes
- `#[inline]` - hint to inline
- `#[no_mangle]` - prevent name mangling (for FFI)
- `#[export]` - export symbol
- `#[deprecated]` - deprecation warning
- `#[must_use]` - warn if value unused

14.3. Pragma Commands
- `pragma("option_name", value)`
- `pack_struct(n)` - structure packing
- `alias("new_name")` - type alias at syntax level

14.4. Platform-Specific Attributes
- `#[target("x86-64")]` - target-specific code
- `#[cfg(feature)]` - configuration-based compilation
- Build target detection

### Part IV. Development Tools

#### Chapter 15. The relicc Compiler

15.1. Command-Line Interface (CLI)
```bash
# Basic syntax check
relicc check <file>

# Compile to executable
relicc build <file> -o <output>
relicc build <file> -o <output> --target native
relicc build <file> -o <output> --target c

# Run directly
relicc run <file>

# Emit intermediate representations
relicc emit-asm <file> -o <output.s>
relicc emit-ir <file> -o <output.ir>
relicc emit-c <file> -o <output.c>

# Bind C headers
relicc bind <header> -o <output.rl>

# Other flags
relicc --version
relicc --help
relicc -v    # verbose output
```

15.2. `relicc check` - Detailed Reference
- Error code enumeration
- Warning categories
- Column/line reporting format
- `--target` flag effects on checking

15.3. `relicc build` - Compilation Targets
- `--target native` - native x86_64 code generation
  - Register allocation
  - Stack frame layout
  - ABI compliance
- `--target c` - portable C code generation
  - C99 compatibility
  - Portable type sizes
  - Simplified ABI (sret for aggregates)
- Output file specification with `-o`
- Optimization levels: `-O0`, `-O1`, `-O2` (if supported)
- Debug info: `-g` flag

15.4. `relicc run` - Execution
- Runtime arguments passthrough
- Environment variable propagation
- Exit code reporting
- Memory limit options

15.5. `relicc emit-asm` / `emit-ir` / `emit-c`
- Differences in output format
- Target independence of emit-c
- Assembly format (AT&T vs. Intel, if applicable)
- IR format details (if emitted)

15.6. `relicc bind` - Comprehensive Reference
- Header parsing algorithm
- Declaration emission rules
- Shim file generation
- `--target` effects on bind output
- Verbose mode: `-vv`
- Dependencies output: `--deps`

15.7. Testing and Benchhooting
- `relicc test` - run built-in tests
- `relicc benchmark` - micro-benchmarking (if available)
- Debug options: `-d`, `--dump-ast`, `--dump-ir`
- Integration with external debuggers

#### Chapter 16. Testing Relic Programs

16.1. Unit Testing Framework (if any)
- `test` keyword or macro
- `assert_eq`, `assert_ne` helpers
- `should_panic` annotations

16.2. Property-Based Testing (if supported)
- `proptest` or similar integration
- Random test case generation
- Shrinking counterexamples

16.3. Fuzz Testing
- `afl` or libFuzzer integration
- Writing fuzz targets in relicc
- Common vulnerability patterns to find

16.3. Continuous Integration
- GitHub Actions workflow example
- `make test` target
- `make fmt` for formatting checks
- Cross-platform testing matrix

16.4. Debugging Techniques
- `print`-driven debugging (strategically placed)
- `emit-ir` for manual IR inspection
- Comparative testing: native vs. C backend
- Binary search over commits to find regressions

### Part V. Examples

#### Chapter 17. Complete Example Programs

17.1. Example 1: "Hello, World!" (Beginner)
```relicc
i32 main() {
    print("Hello, World!");
    0
}
```
- Walkthrough of every line
- How to build and run
- What the output means

17.2. Example 2: CLI Calculator (Beginner-Intermediate)
```relicc
extern "C" i32 atoi(*char s);

i32 main(i32 argc, *mut *char argv) {
    if (argc < 2) {
        print("Usage: calc <expression>\n");
        return 1;
    }
    // Simple expression parsing
    // or: use std/str for parsing
    0
}
```

17.3. Example 3: Rectangle Operations (Intermediate)
```relicc
struct Rect { i32 x; i32 y; i32 w; i32 h; };

i32 area(Rect r) { return r.w * r.h; }
i32 perimeter(Rect r) { return 2 * (r.w + r.h); }

i32 main() {
    mut Rect r = Rect { x: 0, y: 0, w: 10, h: 20 };
    print("Area: ");
    print(i32_to_str(area(r)));
    print("\n");
    print("Perimeter: ");
    print(i32_to_str(perimeter(r)));
    print("\n");
    0
}
```

17.4. Example 4: Linked List (Intermediate)
```relicc
struct Node { i32 val; *mut Node next; }

*i32 find(i32 target, *mut Node head) {
    while (head != null) {
        if (head->val == target) {
            return &head->val;
        }
        head = head->next;
    }
    return null;
}

i32 main() {
    // List creation, insertion, traversal
    0
}
```

17.5. Example 5: FFI to libc (Intermediate)
```relicc
extern "C" i32 printf(*char fmt, ...);
extern "C" i32 scanf(*char fmt, ...);

i32 main() {
    i32 x;
    print("Enter a number: ");
    scanf("%d", &x);
    print("You entered: ");
    print(i32_to_str(x));
    print("\n");
    0
}
```

17.6. Example 6: Enum State Machine (Advanced)
```relicc
enum State { Idle, Working, Error, Shutdown };

i32 transition(State *mut s, Event e) {
    match (*s) {
        State.Idle => {
            if (e == Start) {
                *s = State.Working;
                return 0;
            }
            return -1;
        }
        State.Working => {
            if (e == Stop) {
                *s = State.Idle;
                return 0;
            }
            if (e == Fault) {
                *s = State.Error;
                return -1;
            }
            return 0;
        }
        // ... etc
    }
}
```

17.7. Example 7: Generic-Like Programming (Advanced)
- Using `void*` for opaque data
- Function pointers for callbacks
- Manual dispatch patterns
- Limitations vs. true generics

17.8. Example 8: Cross-Target Build Verification
```bash
# Build for native
relicc build program.rl -o program_native
./program_native

# Build for C backend, compile and run
relicc build program.rl -o program_c --target c
cc -o program_c program_c.c
./program_c

# Verify identical output
diff <(./program_native) <(./program_c)
```

#### Chapter 18. Real-World Projects
- Small standard library implementation
- CLI tool examples
- Embedded system patterns
- Library design patterns

### Part VI. Architecture

#### Chapter 19. Compiler Architecture

19.1. Overall Structure
- Frontend (lexer, parser, AST)
- Middle-end (optimizer, IR generation)
- Backends (native x86_64, C)
- Code generators specifics

19.2. Frontend Details
- Lexer (tokenizer) architecture
- Parser (recursive descent, Pratt parser, etc.)
- AST node types and hierarchy
- Semantic analysis pass
- Error recovery and reporting

19.3. Intermediate Representation
- IR type system
- SSA form (if used)
- Control flow graph (CFG) structure
- Passes and optimizations on IR
- IR dump format for debugging

19.4. Native Backend (x86_64)
- Register allocation algorithm
- Instruction selection (ISel)
- Peephole optimizations
- ABI lowering (sret, by-value, etc.)
- Exception handling model (if any)
- System call interface

19.5. C Backend
- C99-compliant code generation
- Type mapping to C types
- Aggregate return (sret vs. by-value)
- Function prologue/epilogue generation
- Variadic function support
- Alignment and packing

19.6. Code Generator Optimizations
- Dead code elimination
- Constant folding
- Common subexpression elimination
- Inlining decisions
- Tail call optimization status

#### Chapter 20. Bind Architecture

20.1. Header Parsing Strategy
- Clang JSON AST input (if using libclang)
- Alternative: hand-written parser
- Preprocessing step
- Declaration filtering and selection

20.2. Shim Code Generation
- Opaque callback wrapper pattern
- C shim function templates
- `*mut u8` callback pointer type
- JMP table vs. direct dispatch

20.3. Type Resolution
- Typedef unwrapping
- Macro desugaring (limited)
- `const` qualification handling
- Unknown type fallback to `*mut u8`

20.4. Cross-Target Considerations
- Native vs. C backend bind output differences
- ABI compatibility shims
- Test coverage for bind outputs

### Part VII. Appendices

#### Appendix A. Type Reference
A.1. Primitive Types Table
| relicc Type | Size (bytes) | Alignment | C Equivalent |
|-------------|-------------|-----------|--------------|
| `i8`        | 1           | 1         | `char`       |
| `i16`       | 2           | 2         | `short`      |
| `i32`       | 4           | 4         | `int`        |
| `i64`       | 8           | 8         | `long` / `int64_t` |
| `u8`        | 1           | 1         | `unsigned char` |
| `u16`       | 2           | 2         | `unsigned short` |
| `u32`       | 4           | 4         | `unsigned int` |
| `u64`       | 8           | 8         | `unsigned long` / `uint64_t` |
| `f32`       | 4           | 4         | `float`      |
| `f64`       | 8           | 8         | `double`     |
| `bool`      | 1 (or 4)   | 1 (or 4)  | `_Bool` / `int` |
| `char`      | 1           | 1         | `char`       |
| `*mut T`    | ptr_size    | ptr_size  | `void *`     |

A.2. Aggregate Layout Rules
- Struct alignment = max of field alignments
- Struct size = natural alignment-rounded-up
- Union size = max of member sizes
- Padding rules between fields
- Endianness considerations

A.3. Calling Convention Details
- Parameter passing registers (rdi, rsi, rdx, rcx, r8, r9)
- SSE/XMM register usage for floats
- Stack alignment (16-byte)
- Return value in rax (i32) / xmm0 (f64)
- `struct` return via sret pointer (if > 16 bytes or complex)

#### Appendix B. Error Codes
B.1. Compiler Exit Codes
| Code | Meaning |
|------|---------|
| 0 | Success |
| 1 | Error during compilation |
| 2 | Invalid command-line argument |
| 3 | File not found / I/O error |
| 4 | Internal compiler error (ICE) |
| 5 | Out of memory |

B.2. Error Message Format
```
relicc: error: <code>: <message> (<file>:<line>:<column>)
relicc: warning: <code>: <message> (<file>:<line>:<column>)
relicc: note: <hint> (<file>:<line>:<column>)
```

B.3. Common Error Categories
- Syntax errors (missing semicolon, unexpected token)
- Type errors (mismatched types, undeclared identifiers)
- Binding errors (unsupported C signature, skipped declaration)
- Limit errors (recursion depth, too many fields)
- Internal errors (compiler bug, please report)

#### Appendix C. Development Setup

C.1. Building from Source
```bash
# Dependencies
- gcc or clang (for C backend)
- make (build system)
- readline (for REPL, if available)
- flex/bison (if using custom parser generation)

# Build commands
make          # debug build
make release  # optimized build
make test     # run tests
make clean   # remove build artifacts

# IDE integration
# VS Code: .vscode/ settings
# CLion: CMake integration
# Emacs: flymake-relicc mode
```

C.2. Setting up Editors
- Syntax highlighting definitions
- Indentation rules
- Language server protocol (LSP) configuration
- Common snippets library

C.3. Contributing to relicc
- Pull request workflow
- Code style conventions
- Testing requirements
- Documentation updates (this book!)

#### Appendix D. Glossary

D.1. Key Terms
- **sret**: "struct return" - passing struct by hidden pointer parameter
- **by-value**: returning aggregate by copying on the stack
- **shim**: small interop function bridging two ABIs
- **opaque callback**: callback via `*mut u8` pointer, cast in C shim
- **FFI**: Foreign Function Interface
- **ABI**: Application Binary Interface
- **no_mangle**: prevent name mangling for FFI
- **exhaustiveness**: match case coverage verification

D.2. Technical Terms
- AST: Abstract Syntax Tree
- IR: Intermediate Representation
- CFG: Control Flow Graph
- SSA: Static Single Assignment
- AT&T/Intel: assembly syntax styles
- SysV: System V AMD64 ABI
- C99: ISO C 1999 standard

D.3. Project-Specific Terms
- `relicc`: the compiler binary and language
- `rl`: relicc source file extension
- `target native`/`target c`: backend selection
- `bind`: C header binding tool
- `smoke_full.sh`: the comprehensive test suite

---

## Additional Notes

### Documentation Generation
This book was generated using a documentation system that:
- Reads source code comments (`///` doc comments)
- Parses structured Markdown
- Generates cross-references and indices
- Can be rendered to HTML, PDF, or kept as Markdown

### Keeping Documentation Current
- Update when adding new language features
- Sync with `STATUS.md` for verification status
- Review with each release cycle
- Community contributions welcome

### Rendering Options
- GitHub Markdown for web viewing
- Pandoc PDF generation: `pandoc docs/book.md -o book.pdf`
- Custom HTML template with syntax highlighting
- Print-optimized version for physical distribution

---

*Relic Documentation Book v1.0*
*Generated from relicc project source tree*
*For up-to-date information, see: docs/STATUS.md*