# Examples

Build/run single-file examples from repo root:

```bash
./relicc build examples/hello_world.rl -o /tmp/hello
/tmp/hello

./relicc run examples/fib.rl      # exit code 55
./relicc run examples/generic_id.rl
```

Module examples:

```bash
./relicc run examples/modules/main.rl
```

Project examples:

```bash
cd examples/project && ../../relicc run
```

C-dependency project example:

```bash
cd examples/project_cdep
cc -O2 -c c/add.c -o c/add.o
ar rcs c/libadd2.a c/add.o
../../relicc build -o build/app
./build/app
```

Notes:
- `mutability_error.rl` and `enum_payload_bad.rl` are intentional negative examples.
- `std_*.rl` examples import modules from `std/`.
