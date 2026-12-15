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

## 3) Signing (minisign)
Generate key locally:
```bash
minisign -G -p keys/relic-release.pub -s relic-release.key
```

- Commit `keys/relic-release.pub`
- Add private key contents as GitHub Actions secret: `RELIC_MINISIGN_KEY`
- Never commit private key

## 4) CI / Release
- CI: `.github/workflows/ci.yml` (Linux build + smoke_full)
- Release: `.github/workflows/release.yml` (matrix build, SHA256SUMS, optional minisign, GitHub Release assets on tag)

Trigger release:
```bash
git tag v0.1.0
git push origin v0.1.0
```

## 5) What is still required for "full release"
- Provide CI secret `RELIC_MINISIGN_KEY` (or switch to cosign/sigstore)
- Confirm target matrix/runners (including Linux ARM64 and Windows policy)
- Publish official registry content and artifact hosting
- Finalize schema/spec/docs and ABI/package stability policy
