#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RELICC="$ROOT/relicc"
TMP="$(mktemp -d /tmp/relic_pkg_graph.XXXXXX)"
cleanup(){ rm -rf "$TMP"; }
trap cleanup EXIT

mkdir -p "$TMP/index/v1/packages/mymath/1.0.0" "$TMP/index/v1/packages/mymath/1.1.0" "$TMP/index/v1/packages/libb/1.0.0" "$TMP/pkgm" "$TMP/pkgb"

cat > "$TMP/pkgm/mymath.rl" << 'RL'
pub i32 add(i32 a, i32 b) { return a + b; }
RL
printf 'schema = "1"\n' > "$TMP/pkgm/package.toml"
tar -cf "$TMP/m.tar" -C "$TMP/pkgm" package.toml mymath.rl
SHA_M=$(sha256sum "$TMP/m.tar" | awk '{print $1}')

cat > "$TMP/pkgb/libb.rl" << 'RL'
import mymath;
pub i32 add2(i32 a, i32 b) { return mymath::add(a,b); }
RL
printf 'schema = "1"\n' > "$TMP/pkgb/package.toml"
cat > "$TMP/pkgb/relic.toml" << 'TOML'
[package]
name = "libb"
version = "1.0.0"
[dependencies]
mymath = "^1.0.0"
TOML
tar -cf "$TMP/b.tar" -C "$TMP/pkgb" package.toml libb.rl relic.toml
SHA_B=$(sha256sum "$TMP/b.tar" | awk '{print $1}')

cat > "$TMP/index/v1/packages/mymath/versions.json" << 'JSON'
{"versions":["1.0.0","1.1.0","2.0.0"]}
JSON
cat > "$TMP/index/v1/packages/mymath/1.1.0/resolve.json" << JSON
{"schema":"1","version":"1.1.0","url":"file://$TMP/m.tar","sha256":"$SHA_M"}
JSON
cat > "$TMP/index/v1/packages/libb/versions.json" << 'JSON'
{"versions":["1.0.0"]}
JSON
cat > "$TMP/index/v1/packages/libb/1.0.0/resolve.json" << JSON
{"schema":"1","version":"1.0.0","url":"file://$TMP/b.tar","sha256":"$SHA_B"}
JSON

mkdir -p "$TMP/proj/src"
cat > "$TMP/proj/relic.toml" << TOML
[package]
name = "demo"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
libb = "1.0.0"
TOML
cat > "$TMP/proj/src/main.rl" << 'RL'
import libb;
i32 main() { return libb::add2(40, 2); }
RL

cd "$TMP/proj"
"$RELICC" lock >"$TMP/lock.out" 2>&1
grep -q 'lock_schema = 1' relic.lock
grep -q 'name = "libb"' relic.lock
grep -q 'name = "mymath"' relic.lock
grep -q 'resolved_version = "1.1.0"' relic.lock
grep -q 'requires = "mymath"' relic.lock
grep -q "sha256 = \"$SHA_B\"" relic.lock
grep -q "sha256 = \"$SHA_M\"" relic.lock
cp relic.lock relic.lock.first
"$RELICC" lock >"$TMP/lock2.out" 2>&1
diff -u relic.lock.first relic.lock >"$TMP/lock.diff"

set +e
"$RELICC" run --offline --locked >"$TMP/run.out" 2>&1
RC=$?
set -e
[ "$RC" = "42" ]

# --locked without lock fails
mkdir -p "$TMP/proj2/src"
cp "$TMP/proj/relic.toml" "$TMP/proj2/relic.toml"
cp "$TMP/proj/src/main.rl" "$TMP/proj2/src/main.rl"
set +e
(cd "$TMP/proj2" && "$RELICC" lock --locked >"$TMP/nolock.out" 2>&1)
RC2=$?
set -e
[ "$RC2" != "0" ]
grep -q "requires relic.lock" "$TMP/nolock.out"

# transitive conflict fails (root requires ^2.0.0, libb requires ^1.0.0)
mkdir -p "$TMP/index/v1/packages/mymath/2.0.0"
cat > "$TMP/index/v1/packages/mymath/2.0.0/resolve.json" << JSON
{"schema":"1","version":"2.0.0","url":"file://$TMP/m.tar","sha256":"$SHA_M"}
JSON
mkdir -p "$TMP/proj3/src"
cat > "$TMP/proj3/relic.toml" << TOML
[package]
name = "demo3"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "^2.0.0"
libb = "1.0.0"
TOML
cat > "$TMP/proj3/src/main.rl" << 'RL'
import libb;
i32 main() { return libb::add2(1, 2); }
RL
set +e
(cd "$TMP/proj3" && "$RELICC" lock >"$TMP/conflict.out" 2>&1)
RC3=$?
set -e
[ "$RC3" != "0" ]
grep -q "transitive dependency conflict for 'mymath'" "$TMP/conflict.out"

# index-git backend smoke (local git repo)
mkdir -p "$TMP/gitrepo/v1/packages/mymath/1.1.0"
cp "$TMP/index/v1/packages/mymath/versions.json" "$TMP/gitrepo/v1/packages/mymath/versions.json"
cp "$TMP/index/v1/packages/mymath/1.1.0/resolve.json" "$TMP/gitrepo/v1/packages/mymath/1.1.0/resolve.json"
(cd "$TMP/gitrepo" && git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)

mkdir -p "$TMP/projgit/src"
cat > "$TMP/projgit/relic.toml" << TOML
[package]
name = "demogit"
version = "0.1.0"
[registries.localgit]
kind = "index-git"
url = "$TMP/gitrepo"
default = true
[dependencies]
mymath = "1.1.0"
TOML
cat > "$TMP/projgit/src/main.rl" << 'RL'
import mymath;
i32 main() { return mymath::add(40, 2); }
RL
(cd "$TMP/projgit" && "$RELICC" lock >"$TMP/gitlock.out" 2>&1)
grep -q 'name = "mymath"' "$TMP/projgit/relic.lock"
grep -q 'resolved_version = "1.1.0"' "$TMP/projgit/relic.lock"
set +e
(cd "$TMP/projgit" && "$RELICC" run --offline --locked >"$TMP/gitrun.out" 2>&1)
RC4=$?
set -e
[ "$RC4" = "42" ]

# bad resolve schema fails
mkdir -p "$TMP/badindex/v1/packages/bad/1.0.0"
cat > "$TMP/badindex/v1/packages/bad/versions.json" << 'JSON'
{"versions":["1.0.0"]}
JSON
cat > "$TMP/badindex/v1/packages/bad/1.0.0/resolve.json" << JSON
{"schema":"2","version":"1.0.0","url":"file://$TMP/m.tar","sha256":"$SHA_M"}
JSON
mkdir -p "$TMP/projbad/src"
cat > "$TMP/projbad/relic.toml" << TOML
[package]
name = "bad"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/badindex"
default = true
[dependencies]
bad = "1.0.0"
TOML
cat > "$TMP/projbad/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbad" && "$RELICC" lock >"$TMP/badschema.out" 2>&1)
RC5=$?
set -e
[ "$RC5" != "0" ]
grep -q "unsupported resolve schema" "$TMP/badschema.out"

# bad lock schema fails
mkdir -p "$TMP/projbadlock/src"
cp "$TMP/proj/relic.toml" "$TMP/projbadlock/relic.toml"
cp "$TMP/proj/src/main.rl" "$TMP/projbadlock/src/main.rl"
cat > "$TMP/projbadlock/relic.lock" << 'LOCK'
lock_schema = 2
target = "native"
LOCK
set +e
(cd "$TMP/projbadlock" && "$RELICC" lock --locked >"$TMP/badlock.out" 2>&1)
RC7=$?
set -e
[ "$RC7" != "0" ]
grep -q "unsupported lock schema" "$TMP/badlock.out"

# index-http backend smoke (local python server)
PORT_HTTP=$(python3 -c "import socket; s=socket.socket(); s.bind(('127.0.0.1',0)); print(s.getsockname()[1]); s.close()")
mkdir -p "$TMP/httpindex/v1/packages/mymath/1.1.0"
cat > "$TMP/httpindex/v1/packages/mymath/versions.json" << 'JSON'
{"versions":["1.1.0"]}
JSON
cat > "$TMP/httpindex/v1/packages/mymath/1.1.0/resolve.json" << JSON
{"schema":"1","version":"1.1.0","url":"http://127.0.0.1:$PORT_HTTP/m.tar","sha256":"$SHA_M"}
JSON
mkdir -p "$TMP/projhttp/src"
cat > "$TMP/projhttp/relic.toml" << TOML
[package]
name = "demohttp"
version = "0.1.0"
[registries.localhttp]
kind = "index-http"
url = "http://127.0.0.1:$PORT_HTTP/httpindex"
default = true
[dependencies]
mymath = "1.1.0"
TOML
cat > "$TMP/projhttp/src/main.rl" << 'RL'
import mymath;
i32 main() { return mymath::add(40, 2); }
RL

python3 -m http.server "$PORT_HTTP" --bind 127.0.0.1 --directory "$TMP" >"$TMP/http.log" 2>&1 &
SRV_PID=$!
trap 'kill $SRV_PID 2>/dev/null || true; cleanup' EXIT
sleep 0.2
(cd "$TMP/projhttp" && "$RELICC" lock >"$TMP/httplock.out" 2>&1)
grep -q 'name = "mymath"' "$TMP/projhttp/relic.lock"
grep -q 'resolved_version = "1.1.0"' "$TMP/projhttp/relic.lock"
set +e
(cd "$TMP/projhttp" && "$RELICC" run --offline --locked >"$TMP/httprun.out" 2>&1)
RC6=$?
set -e
[ "$RC6" = "42" ]
kill $SRV_PID 2>/dev/null || true
trap cleanup EXIT

# bad lock requires unknown dep fails
mkdir -p "$TMP/projbadreq/src"
cp "$TMP/proj/relic.toml" "$TMP/projbadreq/relic.toml"
cp "$TMP/proj/src/main.rl" "$TMP/projbadreq/src/main.rl"
cp "$TMP/proj/relic.lock" "$TMP/projbadreq/relic.lock"
python3 -c "p='$TMP/projbadreq/relic.lock'; s=open(p).read(); s=s.replace('requires = \"mymath\"','requires = \"ghost\"',1); open(p,'w').write(s)"
set +e
(cd "$TMP/projbadreq" && "$RELICC" lock --locked >"$TMP/badreq.out" 2>&1)
RC8=$?
set -e
[ "$RC8" != "0" ]
grep -q "requires unknown dep" "$TMP/badreq.out"

# security regressions
mkdir -p "$TMP/sec/src"
cat > "$TMP/sec/relic.toml" << TOML
[package]
name = "sec"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "1.1.0"
TOML
cat > "$TMP/sec/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
(cd "$TMP/sec" && "$RELICC" lock >"$TMP/sec_lock.out" 2>&1)
# bad sha256 in lock must be rejected
python3 - <<PYY
p='$TMP/sec/relic.lock'
s=open(p).read()
# corrupt sha256
import re
m=re.search(r'sha256 = "([0-9a-f]{64})"', s)
assert m, s
bad = s.replace(m.group(1), 'Z'*64, 1)
open(p,'w').write(bad)
PYY
set +e
(cd "$TMP/sec" && "$RELICC" fetch --locked >"$TMP/badsha.out" 2>&1)
RC_BADSHA=$?
set -e
[ "$RC_BADSHA" != "0" ]

# immutable pointer write must be rejected
cat > "$TMP/immut.rl" << 'RL'
i32 main() {
    mut i32 x = 1;
    *i32 p = &x;
    *p = 2;
    return x;
}
RL
set +e
"$RELICC" check "$TMP/immut.rl" >"$TMP/immut.out" 2>&1
RC_IMMUT=$?
set -e
[ "$RC_IMMUT" != "0" ]
grep -q "immutable pointer" "$TMP/immut.out"

# mutable ref to immutable var must be rejected
cat > "$TMP/immutref.rl" << 'RL'
i32 main() {
    i32 x = 1;
    *mut i32 p = &mut x;
    return *p;
}
RL
set +e
"$RELICC" check "$TMP/immutref.rl" >"$TMP/immutref.out" 2>&1
RC_IMMUTREF=$?
set -e
[ "$RC_IMMUTREF" != "0" ]

# immutable field assignment must be rejected
cat > "$TMP/immutfield.rl" << 'RL'
struct P { i32 x; }
i32 main() { P p = P{x:1}; p.x = 2; return p.x; }
RL
set +e
"$RELICC" check "$TMP/immutfield.rl" >"$TMP/immutfield.out" 2>&1
RC_IMMUTFIELD=$?
set -e
[ "$RC_IMMUTFIELD" != "0" ]
grep -q "immutable" "$TMP/immutfield.out"

# semver trailing garbage must be rejected
mkdir -p "$TMP/projbadsem/src"
cat > "$TMP/projbadsem/relic.toml" << TOML
[package]
name = "projbadsem"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "^1.2.3garbage"
TOML
cat > "$TMP/projbadsem/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadsem" && HOME="$TMP/homebadsem" "$RELICC" lock >"$TMP/badsem.out" 2>&1)
RC_BADSEM=$?
set -e
[ "$RC_BADSEM" != "0" ]

# tar bad checksum must be rejected
python3 - "$TMP" <<'PYY'
import tarfile, io, os, sys
p=sys.argv[1]+'/badck.tar'
with tarfile.open(p,'w') as tf:
    info=tarfile.TarInfo(name='ok.txt')
    data=b'hello'
    info.size=len(data)
    tf.addfile(info, io.BytesIO(data))
b=bytearray(open(p,'rb').read())
# corrupt checksum field
b[148] = (b[148] ^ 0xff) & 0xff
open(p,'wb').write(b)
PYY
SHA_BADCK=$(sha256sum "$TMP/badck.tar" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/badck/1.0.0"
cat > "$TMP/index/v1/packages/badck/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/badck/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"badck", "version":"1.0.0", "url":"file://$TMP/badck.tar", "sha256":"$SHA_BADCK" }
JSON
mkdir -p "$TMP/projbadck/src"
cat > "$TMP/projbadck/relic.toml" << TOML
[package]
name = "projbadck"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
badck = "1.0.0"
TOML
cat > "$TMP/projbadck/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadck" && HOME="$TMP/homebadck" "$RELICC" lock >"$TMP/badck.out" 2>&1)
RC_BADCK=$?
set -e
[ "$RC_BADCK" != "0" ]

# zip symlink must be rejected
python3 - "$TMP" <<'PYY'
import zipfile, struct, sys
p=sys.argv[1]+'/badsym.zip'
with zipfile.ZipFile(p,'w') as z:
    z.writestr('link.txt','target')
b=bytearray(open(p,'rb').read())
idx=b.find(b'PK\x01\x02')
assert idx!=-1
b[idx+4]=20
b[idx+5]=3  # unix
mode = 0o120777
b[idx+38:idx+42] = struct.pack('<I', mode << 16)
open(p,'wb').write(b)
PYY
SHA_BADZSYM=$(sha256sum "$TMP/badsym.zip" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/badzsym/1.0.0"
cat > "$TMP/index/v1/packages/badzsym/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/badzsym/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"badzsym", "version":"1.0.0", "url":"file://$TMP/badsym.zip", "sha256":"$SHA_BADZSYM" }
JSON
mkdir -p "$TMP/projbadz/src"
cat > "$TMP/projbadz/relic.toml" << TOML
[package]
name = "projbadz"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
badzsym = "1.0.0"
TOML
cat > "$TMP/projbadz/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadz" && HOME="$TMP/homebadz" "$RELICC" lock >"$TMP/badz.out" 2>&1)
RC_BADZ=$?
set -e
[ "$RC_BADZ" != "0" ]

# zip Unicode Path extra field must be rejected
python3 - "$TMP" <<'PYY'
import zipfile, struct, sys
p=sys.argv[1]+'/badupath.zip'
with zipfile.ZipFile(p,'w', zipfile.ZIP_STORED) as z:
    z.writestr('safe.txt','ok')
b=bytearray(open(p,'rb').read())
# inject 0x7075 extra field into central directory
idx=b.find(b'PK\x01\x02')
assert idx!=-1
fnlen=struct.unpack('<H', b[idx+28:idx+30])[0]
exlen=struct.unpack('<H', b[idx+30:idx+32])[0]
cmlen=struct.unpack('<H', b[idx+32:idx+34])[0]
# build extra field: id=0x7075, size=5, data 'xxxxx'
extra = struct.pack('<HH', 0x7075, 5) + b'xxxxx'
new_ex = b[idx+46+fnlen:idx+46+fnlen+exlen] + extra
b = b[:idx+30] + struct.pack('<H', len(new_ex)) + b[idx+32:idx+46+fnlen] + new_ex + b[idx+46+fnlen+exlen:]
# also patch local header
lidx=b.find(b'PK\x03\x04')
lfn=struct.unpack('<H', b[lidx+26:lidx+28])[0]
lex=struct.unpack('<H', b[lidx+28:lidx+30])[0]
new_lex = b[lidx+30+lfn:lidx+30+lfn+lex] + extra
b = b[:lidx+28] + struct.pack('<H', len(new_lex)) + b[lidx+30:lidx+30+lfn] + new_lex + b[lidx+30+lfn+lex:]
open(p,'wb').write(b)
PYY
SHA_BADUP=$(sha256sum "$TMP/badupath.zip" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/badup/1.0.0"
cat > "$TMP/index/v1/packages/badup/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/badup/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"badup", "version":"1.0.0", "url":"file://$TMP/badupath.zip", "sha256":"$SHA_BADUP" }
JSON
mkdir -p "$TMP/projbadup/src"
cat > "$TMP/projbadup/relic.toml" << TOML
[package]
name = "projbadup"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
badup = "1.0.0"
TOML
cat > "$TMP/projbadup/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadup" && HOME="$TMP/homebadup" "$RELICC" lock >"$TMP/badup.out" 2>&1)
RC_BADUP=$?
set -e
[ "$RC_BADUP" != "0" ]

# semver leading zero / partial version must be rejected
mkdir -p "$TMP/projbadsem2/src"
cat > "$TMP/projbadsem2/relic.toml" << TOML
[package]
name = "projbadsem2"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "01.2.3"
TOML
cat > "$TMP/projbadsem2/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadsem2" && HOME="$TMP/homebadsem2" "$RELICC" lock >"$TMP/badsem2.out" 2>&1)
RC_BADSEM2=$?
set -e
[ "$RC_BADSEM2" != "0" ]

# semver bad wildcard must be rejected
mkdir -p "$TMP/projbadsem3/src"
cat > "$TMP/projbadsem3/relic.toml" << TOML
[package]
name = "projbadsem3"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "01.2.*"
TOML
cat > "$TMP/projbadsem3/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbadsem3" && HOME="$TMP/homebadsem3" "$RELICC" lock >"$TMP/badsem3.out" 2>&1)
RC_BADSEM3=$?
set -e
[ "$RC_BADSEM3" != "0" ]

# valid zip package should be accepted
mkdir -p "$TMP/pkgzip"
printf 'schema = "1"\n' > "$TMP/pkgzip/package.toml"
printf 'pub i32 zadd(i32 a, i32 b){ return a + b; }\n' > "$TMP/pkgzip/zmath.rl"
python3 - "$TMP/pkgzip" "$TMP/zmath.zip" <<'PYY'
import zipfile, sys, os
src, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out,'w',zipfile.ZIP_DEFLATED) as z:
    for name in ['package.toml','zmath.rl']:
        z.write(os.path.join(src,name), name)
PYY
SHA_Z=$(sha256sum "$TMP/zmath.zip" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/zmath/1.0.0"
cat > "$TMP/index/v1/packages/zmath/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/zmath/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"zmath", "version":"1.0.0", "url":"file://$TMP/zmath.zip", "sha256":"$SHA_Z" }
JSON
mkdir -p "$TMP/projzip/src"
cat > "$TMP/projzip/relic.toml" << TOML
[package]
name = "projzip"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
zmath = "1.0.0"
TOML
cat > "$TMP/projzip/src/main.rl" << 'RL'
import zmath;
i32 main() { return zmath::zadd(40, 2); }
RL
(cd "$TMP/projzip" && HOME="$TMP/homezip" "$RELICC" lock >"$TMP/ziplock.out" 2>&1)
grep -q 'name = "zmath"' "$TMP/projzip/relic.lock"
set +e
(cd "$TMP/projzip" && HOME="$TMP/homezip" "$RELICC" run --locked --offline >"$TMP/ziprun.out" 2>&1)
RC_ZIPRUN=$?
set -e
[ "$RC_ZIPRUN" = "42" ]

# zip with central dir order different from local order should be accepted
python3 - "$TMP" <<'PYY'
import zipfile, os, struct, sys
tmp=sys.argv[1]
p=os.path.join(tmp,'reorder.zip')
# create zip with two files in local order A,B
with zipfile.ZipFile(p,'w',zipfile.ZIP_STORED) as z:
    z.writestr('a_lib.rl','pub i32 a(){ return 1; }\n')
    z.writestr('package.toml','schema = "1"\n')
b=bytearray(open(p,'rb').read())
# locate central directory entries
cd_start=b.find(b'PK\x01\x02')
assert cd_start!=-1
# find end of central dir (EOCD)
eocd=b.find(b'PK\x05\x06')
assert eocd!=-1
cd=b[cd_start:eocd]
# split into two entries
entries=[]
i=0
while i < len(cd):
    assert cd[i:i+4]==b'PK\x01\x02'
    fnlen=struct.unpack('<H', cd[i+28:i+30])[0]
    exlen=struct.unpack('<H', cd[i+30:i+32])[0]
    cmlen=struct.unpack('<H', cd[i+32:i+34])[0]
    sz=46+fnlen+exlen+cmlen
    entries.append(bytes(cd[i:i+sz]))
    i+=sz
assert len(entries)==2
# swap order B,A
newcd=entries[1]+entries[0]
nb=b[:cd_start]+newcd+b[eocd:]
open(os.path.join(tmp,'reorder.zip'),'wb').write(nb)
PYY
SHA_REORD=$(sha256sum "$TMP/reorder.zip" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/reord/1.0.0" "$TMP/projreord/src"
cat > "$TMP/index/v1/packages/reord/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/reord/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"reord", "version":"1.0.0", "url":"file://$TMP/reorder.zip", "sha256":"$SHA_REORD" }
JSON
cat > "$TMP/projreord/relic.toml" << TOML
[package]
name = "projreord"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
reord = "1.0.0"
TOML
cat > "$TMP/projreord/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
(cd "$TMP/projreord" && HOME="$TMP/homereord" "$RELICC" lock >"$TMP/reord.out" 2>&1)
grep -q 'name = "reord"' "$TMP/projreord/relic.lock"


# archive safety regressions (tar traversal/symlink rejected)
mkdir -p "$TMP/badpkg" "$TMP/projbad/src"
printf 'schema = "1"\n' > "$TMP/badpkg/package.toml"
printf 'pub i32 ok(){ return 1; }\n' > "$TMP/badpkg/ok.rl"
# traversal entry
python3 - "$TMP" <<'PYY'
import tarfile, io, os, sys
p=sys.argv[1]+'/badtrav.tar'
with tarfile.open(p,'w') as tf:
    info=tarfile.TarInfo(name='../evil.txt')
    data=b'evil'
    info.size=len(data)
    tf.addfile(info, io.BytesIO(data))
PYY
SHA_BADTRAV=$(sha256sum "$TMP/badtrav.tar" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/badtrav/1.0.0"
cat > "$TMP/index/v1/packages/badtrav/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/badtrav/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"badtrav", "version":"1.0.0", "url":"file://$TMP/badtrav.tar", "sha256":"$SHA_BADTRAV" }
JSON
cat > "$TMP/projbad/relic.toml" << TOML
[package]
name = "projbad"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
badtrav = "1.0.0"
TOML
cat > "$TMP/projbad/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbad" && HOME="$TMP/homebad" "$RELICC" lock >"$TMP/badtrav.out" 2>&1)
RC_BADTRAV=$?
set -e
[ "$RC_BADTRAV" != "0" ]

# symlink entry
mkdir -p "$TMP/projbad2/src"
python3 - "$TMP" <<'PYY'
import tarfile, os, sys
p=sys.argv[1]+'/badsymlink.tar'
with tarfile.open(p,'w') as tf:
    info=tarfile.TarInfo(name='link')
    info.type=tarfile.SYMTYPE
    info.linkname='/etc/passwd'
    tf.addfile(info)
PYY
SHA_BADSYM=$(sha256sum "$TMP/badsymlink.tar" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/badsym/1.0.0"
cat > "$TMP/index/v1/packages/badsym/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/badsym/1.0.0/resolve.json" << JSON
{ "schema":"1", "name":"badsym", "version":"1.0.0", "url":"file://$TMP/badsymlink.tar", "sha256":"$SHA_BADSYM" }
JSON
cat > "$TMP/projbad2/relic.toml" << TOML
[package]
name = "projbad2"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
badsym = "1.0.0"
TOML
cat > "$TMP/projbad2/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
set +e
(cd "$TMP/projbad2" && HOME="$TMP/homebad2" "$RELICC" lock >"$TMP/badsym.out" 2>&1)
RC_BADSYM=$?
set -e
[ "$RC_BADSYM" != "0" ]

# semver range-vs-range overlap accepted (conservative no more)
mkdir -p "$TMP/projsem/src"
# mymath 1.1.0 exists; require ^1.0.0 and also add a fake dep requiring >=1.1.0 <2.0.0 via two deps? easier test via direct manifest constraints
# Use two packages depending on mymath with overlapping ranges.
mkdir -p "$TMP/pkgsem_a" "$TMP/pkgsem_b"
printf 'schema = "1"\n' > "$TMP/pkgsem_a/package.toml"
printf 'pub i32 aa(){ return 1; }\n' > "$TMP/pkgsem_a/a.rl"
cat > "$TMP/pkgsem_a/relic.toml" << TOML
[package]
name = "pkgsem_a"
version = "1.0.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = "^1.0.0"
TOML
tar -cf "$TMP/a.tar" -C "$TMP/pkgsem_a" package.toml a.rl relic.toml
SHA_A=$(sha256sum "$TMP/a.tar" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/pkgsem_a/1.0.0"
cat > "$TMP/index/v1/packages/pkgsem_a/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/pkgsem_a/1.0.0/resolve.json" << JSON
{ "schema":"1","name":"pkgsem_a","version":"1.0.0","url":"file://$TMP/a.tar","sha256":"$SHA_A" }
JSON
printf 'schema = "1"\n' > "$TMP/pkgsem_b/package.toml"
printf 'pub i32 bb(){ return 1; }\n' > "$TMP/pkgsem_b/b.rl"
cat > "$TMP/pkgsem_b/relic.toml" << TOML
[package]
name = "pkgsem_b"
version = "1.0.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
mymath = ">=1.1.0"
TOML
tar -cf "$TMP/b.tar" -C "$TMP/pkgsem_b" package.toml b.rl relic.toml
SHA_B=$(sha256sum "$TMP/b.tar" | awk '{print $1}')
mkdir -p "$TMP/index/v1/packages/pkgsem_b/1.0.0"
cat > "$TMP/index/v1/packages/pkgsem_b/versions.json" << JSON
{ "versions": ["1.0.0"] }
JSON
cat > "$TMP/index/v1/packages/pkgsem_b/1.0.0/resolve.json" << JSON
{ "schema":"1","name":"pkgsem_b","version":"1.0.0","url":"file://$TMP/b.tar","sha256":"$SHA_B" }
JSON
cat > "$TMP/projsem/relic.toml" << TOML
[package]
name = "projsem"
version = "0.1.0"
[registries.local]
kind = "index-file"
path = "$TMP/index"
default = true
[dependencies]
pkgsem_a = "1.0.0"
pkgsem_b = "1.0.0"
TOML
cat > "$TMP/projsem/src/main.rl" << 'RL'
i32 main() { return 0; }
RL
(cd "$TMP/projsem" && HOME="$TMP/homesem" "$RELICC" lock >"$TMP/sem.out" 2>&1)
grep -q 'name = "mymath"' "$TMP/projsem/relic.lock"
grep -q 'version = "1.1.0"' "$TMP/projsem/relic.lock"

echo "OK: pkg graph smoke"


