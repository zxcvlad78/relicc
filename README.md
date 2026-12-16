# Relic <img src="docs/icon-256.png" alt="Relic" height="32">

Small C-like systems language/compiler focused on zero-overhead output, direct C FFI, and dual backends.

## Install (release binary)

Download a release asset from GitHub Releases and verify checksums/signature:

```bash
# verify (minisign2)
minisign -Vm SHA256SUMS -p keys/relic-release.pub -x SHA256SUMS.minisig
sha256sum -c SHA256SUMS --ignore-missing

chmod +x ./relicc-linux-x86_64
./relicc-linux-x86_64 version
```

Release: https://github.com/zxcvlad78/relicc/releases

## Build from source

```bash
make
./relicc version
bash tests/smoke_full.sh
```

## Quick start

```bash
./relicc init myapp
cd myapp
../relicc build
../relicc run

# or single-file
./relicc check examples/hello.rl
./relicc build examples/hello.rl -o hello
./relicc run examples/fib.rl
```

## CLI

| Command | Description |
|---|---|
| `init [name]` | Create `relic.toml` + `src/main.rl` |
| `check [file]` | Type/check (project-aware) |
| `build [file] -o <out> [--target native|c]` | Build executable (native or C backend) |
| `run [file] [--target native|c]` | Build and run |
| `emit-ir <file>` | Emit IR |
| `emit-asm <file> [-o out.s]` | Emit x86_64 assembly |
| `emit-c <file> [-o out.c]` | Emit C |
| `bind <header.h> -o out.rl [-I dir]` | Generate Relic C bindings |
| `add <name> [--header ...] [--pkg-config ...] [--link ...] [-I/-L ...]` | Add C dependency to `relic.toml` |
| `lock [--locked] [--update] [--offline]` | Resolve deps and write `relic.lock` |
| `fetch [--locked] [--update] [--offline]` | Fetch resolved deps into cache |
| `tree` | Show dependency tree |
| `doctor` | Check environment/toolchain/deps |
| `verify --checksums SHA256SUMS [--sig ... --pubkey ...]` | Verify release checksums/signature |

## Project manifest (`relic.toml`)

```toml
[package]
name = "demo"
version = "0.1.0"

[build]
entry = "src/main.rl"
target = "native" # or "c"
```

### C dependencies (no runtime overhead)

```toml
[dependencies.c]
mymath = { header = "c/mymath.h", include_dirs = ["c"], lib_dirs = ["c"], link = ["mymath"] }
# raylib = "raylib" # pkg-config form
```

`relicc add ...` updates `relic.toml` (compile-time bind + direct link, no runtime marshaling).

## Package registry (index-git, v1)

Official registry index: https://github.com/zxcvlad78/relic-registry

`relic.toml`:

```toml
[registries.official]
kind = "index-git"
url = "https://github.com/zxcvlad78/relic-registry.git"
default = true

[dependencies]
math = "0.1.0"
```

Then:

```bash
relicc lock
relicc build --locked
```

Notes:
- Registry backends: `index-git`/`git`, `index-file`/`file`, `index-http`/`api` (and local path/git/registry sources in manifest).
- Resolve metadata is schema v1 (`version`, `url`/`artifact_url`, `sha256`); artifacts are verified by sha256.
- `relic.lock` pins resolved versions/URLs/sha256/paths and dependency graph edges (`requires`).
- Semver ranges supported (exact, `*`, `^`, `~`, `>=`, `x.y.*`); `--locked/--offline/--update` control resolution.

## Examples

See `examples/` (all positive examples build with current `relicc`):

- `hello_world.rl` — basic C FFI + hello world
- `fib.rl` — recursion
- `struct_point.rl` / `ret_struct.rl` — structs
- `enum_match.rl` / `enum_payload.rl` / `enum_struct_payload.rl` — enums + match
- `generic_id.rl` — generics
- `ptr_basic.rl` — pointers
- `ffi_*.rl` — C FFI
- `modules/` — imports/modules (`math::`, `util::`, ...)
- `std_*.rl` — std module usage (`std.math`, `std.str`, `std.core`, `std.io`)
- `project/` — minimal `relic.toml` project
- `project_cdep/` — C dependency project (header bind + link)

Negative examples (expected errors): `mutability_error.rl`, `enum_payload_bad.rl`.

## Backends / platform notes

- `--target native`: x86_64 native codegen (currently ELF-oriented).
- `--target c`: portable C backend (use for macOS/Windows/ARM portability).

## Status

The v0.1.0 release ships cross-platform binaries and a signed checksum manifest. The language/tooling is actively evolving; see:

- `docs/STATUS.md` (verification status)
- `docs/PACKAGE_SPEC.md` (package/lock/resolve draft spec)
- `docs/RELEASE.md` (release process)

## License

MIT (see `LICENSE`).
