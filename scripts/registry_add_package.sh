#!/usr/bin/env bash
set -euo pipefail
# Usage: scripts/registry_add_package.sh <registry_dir> <name> <version> <artifact_url> <artifact_file>
REG_DIR="$1" NAME="$2" VER="$3" URL="$4" ART="$5"
SHA=$(sha256sum "$ART" | awk '{print $1}')
PKG_DIR="$REG_DIR/v1/packages/$NAME"
mkdir -p "$PKG_DIR/$VER"
cat > "$PKG_DIR/$VER/resolve.json" << JSON
{
  "schema": "1",
  "version": "$VER",
  "url": "$URL",
  "sha256": "$SHA"
}
JSON
VERSIONS="$PKG_DIR/versions.json"
python3 - "$VERSIONS" "$VER" << 'PY'
import json,sys
p,ver=sys.argv[1],sys.argv[2]
try:
  data=json.load(open(p))
  vs=data.get('versions',[])
except Exception:
  vs=[]
if ver not in vs:
  vs.append(ver)
vs=sorted(set(vs))
open(p,'w').write(json.dumps({"schema":"1","versions":vs}, indent=2) + "\n")
PY
echo "OK: $NAME@$VER -> $PKG_DIR/$VER/resolve.json (sha256=$SHA)"
