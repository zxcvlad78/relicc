# Relic Package/Registry Spec (v1)

Status: **stable v1 (implemented contract)** for the fields and behaviors documented below.  
Future-compatible extensions must use new schema versions or additive optional fields.

## Scope

This spec defines the v1 contract used by `relicc` for:
- registry index metadata (`versions.json`, `resolve.json`)
- dependency resolution/lockfile (`relic.lock`)
- package manifest (`package.toml`) fields consumed by `relicc`

## Versioning / migration policy

- `lock_schema` / `schema` are versioned integers/strings (`"1"` / `1` for v1).
- v1 readers (`relicc`) MUST reject unknown unsupported schema versions.
- v1-compatible changes are additive optional fields only.
- Breaking semantic/format changes require schema v2+ and explicit migration tooling/docs.

## Registry index layout (index-git / index-file)

```text
v1/
  packages/
    <name>/
      versions.json
      <version>/
        resolve.json
```

### `versions.json` (v1)
```json
{ "schema": "1", "versions": ["0.1.0", "0.2.0"] }
```

Rules:
- `schema` must be `"1"`.
- `versions` is a list of version strings.

### `resolve.json` (v1)
```json
{
  "schema": "1",
  "version": "0.1.0",
  "url": "https://.../pkg-0.1.0.tar.gz",
  "sha256": "<hex>"
}
```

Required:
- `schema` = `"1"`
- `version` = non-empty string
- `url` (or `artifact_url`) = artifact location
- `sha256` = hex digest (required)

Supported artifact locations: `https://`/`http://`, `file://`, local path.

## Registry backends

Supported by `relicc`:
- `index-file` / `file` (local index directory)
- `index-git` / `git` (git-cloned index, URL or local path)
- `index-http` / `api` (HTTP index endpoint)

Selection in `relic.toml`:
```toml
[registries.official]
kind = "index-git"
url = "https://github.com/zxcvlad78/relic-registry.git"
default = true
```

## Dependency resolution policy (v1)

- Version selectors: exact, `*`/`latest`, caret (`^x.y.z`), tilde (`~x.y.z`), `>=x.y.z`, wildcard (`x.y.*`).
- Resolution is deterministic for the same inputs and selected versions.
- `relic.lock` is authoritative when `--locked` is used.
- `--offline` forbids network fetch/index refresh and requires cached/resolved data.
- `--update` allows refreshing resolution (subject to constraints).
- Transitive dependencies are merged; incompatible constraints/versions produce a conflict error.
- Registry artifacts MUST pass sha256 verification before use.

## Lockfile (`relic.lock`, v1)

Top-level:
- `lock_schema = 1` (required)
- `target = "<target>"` (required)

`[[dependency]]` fields:
- `name` (required)
- `version` (required)
- `source` (required; e.g. `registry|path|git|system|auto|relic`)
- `resolved_version` (required for registry deps)
- `resolved_url` (required for registry deps)
- `sha256` (required for registry deps)
- `resolved_path` (required for registry deps)
- `size` (optional)
- `requires` (optional, comma-separated dependency names / graph edges)
- provenance: `registry`, `path`, `git`, `rev`, `tag`, `branch` (optional)

`--locked` validation enforces: schema match, target match, no duplicate deps, required fields present, requires edges resolvable, registry metadata present.

## Package manifest (`package.toml`, v1 fields consumed)

Supported/validated fields (current):
- `schema = "1"` (recommended)
- `name`, `version` (package identity)
- `binds` / `bind`
- `include_dirs` / `include_dir`
- `lib_dirs` / `lib_dir`
- `link`

Unknown fields may be ignored by v1 tooling unless explicitly validated.

## Trust / signatures (v1)

- Artifact integrity: **sha256 is mandatory** for registry-resolved artifacts.
- Release authenticity: project releases publish `SHA256SUMS` signed by minisign2 (`SHA256SUMS.minisig`) and a public key in `keys/relic-release.pub`.
- `relicc` verifies sha256 for resolved artifacts during fetch/install (enforced runtime gate).
- `relicc verify --checksums SHA256SUMS --sig SHA256SUMS.minisig --pubkey keys/relic-release.pub` verifies release checksum manifests and (when minisign is installed) the minisign2 signature.

## ABI / stability policy (v1)

- v1 package/lock/resolve schemas documented here are stable.
- Compiler/language ABI is not declared stable across minor compiler releases yet; native codegen is target-specific (x86_64 ELF-oriented) and C backend is the portability path.
- Breaking package schema/contract changes require schema bump (v2+).

## Non-goals / reserved (future)

Not part of v1 contract (may be added additively or in v2): mirrors/fallbacks, signature metadata inside resolve manifests, yanked packages policy, richer solver SAT features, and full package signing/transparency metadata.
