# Relic Package/Registry Spec (Draft, schema v1)

Status: draft. This documents the currently implemented behavior; not a final stable release contract.

## Lockfile (`relic.lock`)

Required top-level:
- `lock_schema = 1`
- `target = "<target>"` (written by current tooling)

Each `[[dependency]]` entry:
- `name` (string, required)
- `version` (string, required)
- `source` (string, required: `auto|system|registry|path|git|relic` as emitted)
- `resolved_version` (string, required for registry-resolved deps)
- `resolved_url` (string, required for registry-resolved deps)
- `sha256` (string, required for registry-resolved deps)
- `resolved_path` (string, required for registry-resolved deps)
- `size` (integer, optional; artifact bytes when known)
- `requires` (string, optional; comma-separated direct dependency names / graph edges)
- `registry`, `path`, `git`, `rev`, `tag`, `branch` (optional, provenance)

Validation (`--locked`): schema==1, target match, dependency present, no duplicates, requires edges resolve to known deps, registry deps have resolved_version/url/sha256/resolved_path.

## Resolve metadata (registry)

Required fields (v1):
- `schema` = `"1"`
- `version` = string
- `url` (or `artifact_url`) = string
- `sha256` = string

Backends: `index-file/file`, `index-git/git`, `index-http/api`.
Artifact URLs: `file://`, local path, `http(s)://`.

## Package manifest (`package.toml`)

Supported fields (v1, current parser):
- `schema = "1"` (recommended/validated when present)
- `binds` / `bind`
- `include_dirs` / `include_dir`
- `lib_dirs` / `lib_dir`
- `link`

## Notes / Not final
- Full target matrix, mirrors, signatures/trust metadata, yanked/pre-release policy, and full graph solver semantics are not finalized.
