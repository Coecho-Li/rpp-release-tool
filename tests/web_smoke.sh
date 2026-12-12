#!/usr/bin/env bash
# Smoke-test the optional browser UI end to end.  It deliberately does not need
# a real reprepro: publishing is not attempted, only upload, unpack, scan,
# preview, repository browse and download.
set -euo pipefail

BIN=${1:?usage: web_smoke.sh <rpp-release-tool>}
WORK=$(mktemp -d /tmp/rpp-web-XXXXXX)
SERVER_PID=
cleanup() {
  if [ -n "$SERVER_PID" ]; then
    kill "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  rm -rf "$WORK"
}
trap cleanup EXIT

say() { printf '  %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

for tool in curl tar dpkg-deb python3; do
  command -v "$tool" >/dev/null 2>&1 || { echo "SKIP: $tool not available"; exit 77; }
done

PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
BASE="http://127.0.0.1:$PORT"

mkdir -p "$WORK/repo/conf"
cat > "$WORK/repo/conf/distributions" <<'EOF'
Origin: smoke
Label: smoke
Codename: trixie
Architectures: amd64 source
Components: main
Description: web smoke test
EOF

cat > "$WORK/config.toml" <<EOF
version = 1
default_repo = "smoke"

[ui]
language = "en-US"

[web]
upload_dir = "$WORK/uploads"
max_upload_mb = 64
listen = "127.0.0.1:$PORT"

[[repo]]
name = "smoke"
base = "$WORK/repo"
codename = "trixie"
component = "main"
EOF

say "systemd sample"
"$BIN" --print-systemd --config "$WORK/config.toml" | grep -q 'ExecStart=.*--web' || fail "no systemd sample"
"$BIN" --print-nginx --config "$WORK/config.toml" | grep -q 'client_max_body_size' || fail "no nginx sample"

# A tiny binary package inside a tar.gz upload container.
mkdir -p "$WORK/pkg/DEBIAN" "$WORK/pkg/usr/share/doc/hello"
cat > "$WORK/pkg/DEBIAN/control" <<'EOF'
Package: hello
Version: 1.0-1
Architecture: amd64
Maintainer: Test <test@example.com>
Section: utils
Priority: optional
Description: smoke package
EOF
printf 'hello\n' > "$WORK/pkg/usr/share/doc/hello/README"
dpkg-deb --build --root-owner-group "$WORK/pkg" "$WORK/hello_1.0-1_amd64.deb" >/dev/null
tar -C "$WORK" -czf "$WORK/bundle.tgz" hello_1.0-1_amd64.deb

say "starting server on $BASE"
"$BIN" --web --config "$WORK/config.toml" >"$WORK/server.log" 2>&1 &
SERVER_PID=$!

for _ in $(seq 1 100); do
  if curl -sS --max-time 1 "$BASE/healthz" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
curl -sS --max-time 2 "$BASE/healthz" | grep -q '"ok":true' || {
  cat "$WORK/server.log" >&2
  fail "server did not become healthy"
}

say "home page"
curl -sS "$BASE/" > "$WORK/home.html"
TOKEN=$(grep -o 'name="csrf" value="[^"]*"' "$WORK/home.html" | head -1 | sed 's/.*value="//;s/"//')
[ -n "$TOKEN" ] || fail "no CSRF token on home page"

say "upload"
curl -sS -D "$WORK/up.h" -o /dev/null -F "csrf=$TOKEN" -F "files=@$WORK/bundle.tgz" "$BASE/upload"
LOC=$(grep -i '^location:' "$WORK/up.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
JOB=$(printf '%s' "$LOC" | sed 's|.*/jobs/||;s|?.*||')
UPLOAD=$(printf '%s' "$LOC" | sed 's|.*/uploads/||')
[ -n "$JOB" ] && [ -n "$UPLOAD" ] || fail "upload did not return a job: $LOC"

for _ in $(seq 1 100); do
  JSON=$(curl -sS "$BASE/api/jobs/$JOB")
  case "$JSON" in
    *'"state":"done"'*) break ;;
    *'"state":"failed"'*)
      printf '%s\n' "$JSON" >&2
      fail "extraction failed"
      ;;
  esac
  sleep 0.1
done
case "$JSON" in *'"state":"done"'*) ;; *) fail "extraction timed out" ;; esac

say "scan result"
curl -sS "$BASE/uploads/$UPLOAD" > "$WORK/upload.html"
grep -q 'hello' "$WORK/upload.html" || fail "package name missing from upload page"
grep -q '1.0-1' "$WORK/upload.html" || fail "version missing from upload page"

say "direct artifact upload"
curl -sS -D "$WORK/dir.h" -o /dev/null -F "csrf=$TOKEN" \
  -F "files=@$WORK/hello_1.0-1_amd64.deb" "$BASE/upload"
DLOC=$(grep -i '^location:' "$WORK/dir.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
DJOB=$(printf '%s' "$DLOC" | sed 's|.*/jobs/||;s|?.*||')
DUPLOAD=$(printf '%s' "$DLOC" | sed 's|.*/uploads/||')
[ -n "$DJOB" ] && [ -n "$DUPLOAD" ] || fail "direct upload did not return a job: $DLOC"
for _ in $(seq 1 100); do
  DJSON=$(curl -sS "$BASE/api/jobs/$DJOB")
  case "$DJSON" in
    *'"state":"done"'*) break ;;
    *'"state":"failed"'*)
      printf '%s\n' "$DJSON" >&2
      fail "direct upload failed"
      ;;
  esac
  sleep 0.1
done
case "$DJSON" in *'"state":"done"'*) ;; *) fail "direct upload timed out" ;; esac
curl -sS "$BASE/uploads/$DUPLOAD" > "$WORK/direct.html"
grep -q 'hello_1.0-1_amd64.deb' "$WORK/direct.html" || fail "direct .deb was not kept"
grep -q 'hello</td><td class="mono">1.0-1' "$WORK/direct.html" || fail "direct .deb was not scanned"

say "preview"
curl -sS -D "$WORK/pv.h" -o /dev/null \
  -d "csrf=$TOKEN&target=smoke%7Ctrixie%7Cmain&action=quick" \
  "$BASE/uploads/$UPLOAD/preview"
PV=$(grep -i '^location:' "$WORK/pv.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
case "$PV" in /preview/*) ;; *) fail "preview did not redirect: $PV" ;; esac
curl -sS "$BASE$PV" > "$WORK/preview.html"
grep -q 'preview and confirm' "$WORK/preview.html" || fail "preview page not rendered"
grep -q 'publish' "$WORK/preview.html" || fail "publish action missing"
grep -q 'hello' "$WORK/preview.html" || fail "diff does not mention the package"

say "publish confirmation"
STATUS=$(curl -sS -o /dev/null -w '%{http_code}' -d "csrf=$TOKEN" "$BASE$PV/publish")
[ "$STATUS" = "400" ] || fail "publish without ack should be rejected (HTTP $STATUS)"
STATUS=$(curl -sS -o /dev/null -w '%{http_code}' "$BASE$PV")
[ "$STATUS" = "200" ] || fail "a failed confirmation consumed the preview (HTTP $STATUS)"

say "duplicate .dsc fix"
mkdir -p "$WORK/dup/a" "$WORK/dup/b"
printf 'Source: hello\nVersion: 1.0-1\n' > "$WORK/dup/a/hello_1.0-1.dsc"
cp "$WORK/dup/a/hello_1.0-1.dsc" "$WORK/dup/b/hello_1.0-1.dsc"
tar -C "$WORK/dup" -czf "$WORK/dup.tgz" a b
curl -sS -D "$WORK/dup.h" -o /dev/null -F "csrf=$TOKEN" -F "files=@$WORK/dup.tgz" "$BASE/upload"
DUPLOC=$(grep -i '^location:' "$WORK/dup.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
DUPJOB=$(printf '%s' "$DUPLOC" | sed 's|.*/jobs/||;s|?.*||')
DUPUPLOAD=$(printf '%s' "$DUPLOC" | sed 's|.*/uploads/||')
[ -n "$DUPJOB" ] || fail "duplicate upload did not return a job"
for _ in $(seq 1 100); do
  DUPJ=$(curl -sS "$BASE/api/jobs/$DUPJOB")
  case "$DUPJ" in
    *'"state":"done"'*) break ;;
    *'"state":"failed"'*) fail "duplicate upload failed" ;;
  esac
  sleep 0.1
done
curl -sS "$BASE/uploads/$DUPUPLOAD" > "$WORK/dup.html"
FIXID=$(grep -o 'name="fix" value="[^"]*"' "$WORK/dup.html" | head -1 |
        sed 's/.*value="//;s/"$//')
[ -n "$FIXID" ] || fail "no duplicate .dsc fix offered"
curl -sS -o "$WORK/fixed.html" --data-urlencode "csrf=$TOKEN" --data-urlencode "fix=$FIXID" \
  "$BASE/uploads/$DUPUPLOAD/fix"
grep -q 'moved' "$WORK/fixed.html" || fail "fix log missing"
COUNT=$(find "$WORK/uploads/$DUPUPLOAD/content" -name 'hello_1.0-1.dsc' ! -path '*/rejected/*' | wc -l)
[ "$COUNT" = "1" ] || fail "dedup left $COUNT duplicate .dsc files"
find "$WORK/uploads/$DUPUPLOAD/content/rejected" -name 'hello_1.0-1.dsc' | grep -q . ||
  fail "duplicate .dsc was not moved to rejected/"

say "priority override flow"
mkdir -p "$WORK/pkg-nopriority/DEBIAN" "$WORK/pkg-nopriority/usr/share/doc/hello"
cat > "$WORK/pkg-nopriority/DEBIAN/control" <<'CONTROL'
Package: hello
Version: 1.0-2
Architecture: amd64
Maintainer: Test <test@example.com>
Section: utils
Description: smoke package without Priority
CONTROL
printf 'hello\n' > "$WORK/pkg-nopriority/usr/share/doc/hello/README"
dpkg-deb --build --root-owner-group "$WORK/pkg-nopriority" \
  "$WORK/hello_1.0-2_amd64.deb" >/dev/null

curl -sS -D "$WORK/np.h" -o /dev/null -F "csrf=$TOKEN" \
  -F "files=@$WORK/hello_1.0-2_amd64.deb" "$BASE/upload"
NPLOC=$(grep -i '^location:' "$WORK/np.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
NPJOB=$(printf '%s' "$NPLOC" | sed 's|.*/jobs/||;s|?.*||')
NPUPLOAD=$(printf '%s' "$NPLOC" | sed 's|.*/uploads/||')
[ -n "$NPJOB" ] || fail "no-priority upload did not return a job"
for _ in $(seq 1 100); do
  NPJ=$(curl -sS "$BASE/api/jobs/$NPJOB")
  case "$NPJ" in
    *'"state":"done"'*) break ;;
    *'"state":"failed"'*) fail "no-priority upload failed" ;;
  esac
  sleep 0.1
done
curl -sS -D "$WORK/npv.h" -o /dev/null \
  -d "csrf=$TOKEN&target=smoke%7Ctrixie%7Cmain&action=quick" \
  "$BASE/uploads/$NPUPLOAD/preview"
NPPV=$(grep -i '^location:' "$WORK/npv.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
case "$NPPV" in /preview/*) ;; *) fail "no-priority preview did not redirect: $NPPV" ;; esac
curl -sS "$BASE$NPPV" > "$WORK/npv.html"
grep -q '>blocked<' "$WORK/npv.html" || fail "missing Priority should block publishing"
grep -q 'hello' "$WORK/npv.html" || fail "override form does not list the package"
curl -sS -D "$WORK/ov.h" -o /dev/null -d "csrf=$TOKEN&repo=smoke&package=hello" \
  "$BASE/repo/overrides"
grep -qi '^location:' "$WORK/ov.h" || fail "override append did not redirect"
grep -q '^hello optional misc$' "$WORK/repo/conf/overrides" || fail "override was not appended"

curl -sS -D "$WORK/npv2.h" -o /dev/null \
  -d "csrf=$TOKEN&target=smoke%7Ctrixie%7Cmain&action=quick" \
  "$BASE/uploads/$NPUPLOAD/preview"
NPPV2=$(grep -i '^location:' "$WORK/npv2.h" | sed 's/^[Ll]ocation: //' | tr -d '\r')
curl -sS "$BASE$NPPV2" > "$WORK/npv2.html"
grep -q '>blocked<' "$WORK/npv2.html" && fail "override did not unblock publishing"

say "repository browse/download"
curl -sS "$BASE/repo/browse?repo=smoke" > "$WORK/browse.html"
grep -q 'conf/' "$WORK/browse.html" || fail "repository browser is empty"
curl -sS "$BASE/repo/download?repo=smoke&path=conf/distributions" > "$WORK/distributions"
grep -q 'Codename: trixie' "$WORK/distributions" || fail "repository download failed"
STATUS=$(curl -sS -o /dev/null -w '%{http_code}' "$BASE/repo/download?repo=smoke&path=/etc/passwd")
case "$STATUS" in 400|404) ;; *) fail "path traversal was not rejected (HTTP $STATUS)" ;; esac

say "all web checks passed"
