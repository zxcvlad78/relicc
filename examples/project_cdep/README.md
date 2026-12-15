# C dependency example (no-overhead)

Build the tiny C library, then build/run the Relic project:

```bash
cc -O2 -c c/add.c -o c/add.o
ar rcs c/libadd2.a c/add.o
../../relicc build -o build/app
./build/app   # exits with 42
```

The C dependency is declared in one line in `relic.toml`:

```toml
[dependencies.c]
add = { header = "c/add.h", include_dirs = ["c"], lib_dirs = ["c"], link = ["add2"] }
```

`relicc` auto-binds the header at build time (compile-time only, no runtime overhead) and passes link flags to `cc`.
