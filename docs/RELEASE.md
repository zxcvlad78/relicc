# Release Checklist (Relic)

## 1) Local gates (must pass)
```bash
make -j4
bash tests/smoke_full.sh
```

## 2) Registry (index-git)
Registry repo: https://github.com/zxcvlad78/relic-registry.git (index-git)

For each package version publish:
- `v1/packages/<name>/versions.json` (`schema=1`)
- `v1/packages/<name>/<version>/resolve.json` (`schema=1`, `version`, `url`, `sha256`)
- artifact `.tar.gz` (HTTPS URL, e.g. GitHub Release asset)

Helper:
```bash
bash scripts/registry_add_package.sh /path/to/relic-registry <name> <version> <artifact_url> <artifact_file>
```

## 3) Signing (minisign2)
Generate an **unencrypted** CI signing key (minisign2 format):
```bash
minisign -G -W -p keys/relic-release.pub -s relic-release.key
```

- Commit `keys/relic-release.pub`
- Add private key contents as GitHub Actions secret: `RELIC_MINISIGN_KEY`
- Never commit private key

Verify a release:
```bash
minisign -Vm SHA256SUMS -p keys/relic-release.pub -x SHA256SUMS.minisig
sha256sum -c SHA256SUMS --ignore-missing
```

## 4) CI / Release
- CI: `.github/workflows/ci.yml` (Linux build + smoke_full)
- Release: `.github/workflows/release.yml` (matrix build, SHA256SUMS, minisign2 signature, GitHub Release assets on tag)

Trigger release:
```bash
git tag vX.Y.Z
git push origin vX.Y.Z
```

## 5) Release status (v0.1.0)
Done:
- Cross-platform release workflow (Linux x86_64/aarch64, macOS x86_64/aarch64, Windows x86_64)
- SHA256SUMS + minisign2 signature
- Public GitHub Release published
- Official registry seeded (`math@0.1.0`)

Still to finalize for a fully stable contract:
- Signature/trust verification in `relicc` tooling (client-side)
- Finalized/stable schemas + migration policy (package/resolve/versions/lock)
- Deterministic dependency solver policy documented as final (beyond current merge/conflict checks)
- Expanded registry content and package authoring docs
- ABI/package stability policy and versioning guarantees
