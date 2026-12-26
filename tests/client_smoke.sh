#!/usr/bin/env bash
# Smoke-test the standalone rpp-client CLI against a real --web server.  It
# covers the client config, TCP and Unix-socket transports, uploads, upload
# details, smart fixes, preview/publish confirmation gates, sync config,
# overrides, error/exit codes and JSON output without needing reprepro.
set -euo pipefail

CLIENT=${1:?usage: client_smoke.sh <rpp-client> <rpp-release-tool>}
SERVER=${2:?usage: client_smoke.sh <rpp-client> <rpp-release-tool>}
WORK=$(mktemp -d /tmp/rpp-client-XXXXXX)
SERVER_PID=
UNIX_PID=
cleanup() {
  for pid in "$SERVER_PID" "$UNIX_PID"; do
    if [ -n "$pid" ]; then
      kill "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
    fi
  done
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

cat > "$WORK/jget.py" <<'PYEOF'
import json
import sys

value = json.load(open(sys.argv[1]))
for part in sys.argv[2].split("."):
    if not part:
        continue
    if isinstance(value, list):
        value = value[int(part)]
    else:
        value = value[part]
if isinstance(value, bool):
    print("true" if value else "false")
elif value is None:
    print("null")
else:
    print(value)
PYEOF

jget() { python3 "$WORK/jget.py" "$1" "$2"; }
expect_eq() { [ "$1" = "$2" ] || fail "$3: expected '$2', got '$1'"; }

mkdir -p "$WORK/repo/conf"
cat > "$WORK/repo/conf/distributions" <<'DISTEOF'
Origin: smoke
Label: smoke
Codename: trixie
Architectures: amd64 source
Components: main
Description: client smoke test
DISTEOF

cat > "$WORK/config.toml" <<CFGEOF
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

[[sync]]
name = "extras"
uri = "http://mirror.example/debian"
suite = "sid"
components = ["main"]
architectures = ["amd64"]
packages = ["hello"]
include_source = false
target_repo = "smoke"
target_codename = "trixie"
target_component = "main"
CFGEOF

cat > "$WORK/client.toml" <<CLIENTEOF
[client]
server = "$BASE"
notify = false
CLIENTEOF

rpp() { "$CLIENT" --config "$WORK/client.toml" "$@"; }

mkdir -p "$WORK/pkg/DEBIAN" "$WORK/pkg/usr/share/doc/hello"
cat > "$WORK/pkg/DEBIAN/control" <<CTRLEOF
Package: hello
Version: 1.0-1
Architecture: amd64
Maintainer: Test <test@example.com>
Section: utils
Priority: optional
Description: client smoke package
CTRLEOF
printf 'hello\n' > "$WORK/pkg/usr/share/doc/hello/README"
dpkg-deb --build --root-owner-group "$WORK/pkg" "$WORK/hello_1.0-1_amd64.deb" >/dev/null

say "starting server on $BASE"
"$SERVER" --web --config "$WORK/config.toml" >"$WORK/server.log" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 100); do
  if curl -sS --max-time 1 "$BASE/api/v1/info" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
curl -sS --max-time 2 "$BASE/api/v1/info" >/dev/null || {
  cat "$WORK/server.log" >&2
  fail "server did not become healthy"
}

say "version, help, info, repos, packages"
same_version=$("$CLIENT" --version)
case "$same_version" in rpp-client\ *) ;; *) fail "unexpected --version output: $same_version" ;; esac
help_out=$("$CLIENT" --help)
case "$help_out" in *'Command-line client'*) ;; *) fail "help text missing" ;; esac
"$CLIENT" -c "$WORK/client.toml" -s "$BASE" --lang en-US info | grep -q 'API version: 1' ||
  fail "short -c/-s options or --lang failed"
rpp info | grep -q 'API version: 1' || fail "info output missing API version"
rpp --lang zh-CN info | grep -q 'API 版本: 1' || fail "zh-CN info output missing localized API version"
rpp --script info > "$WORK/script-info.json"
expect_eq "$(jget "$WORK/script-info.json" api_version)" "1" "script mode implies JSON output"
rpp --json info > "$WORK/info.json"
expect_eq "$(jget "$WORK/info.json" name)" "rpp-release-tool" "info name"
expect_eq "$(jget "$WORK/info.json" api_version)" "1" "info api_version"
rpp repos | grep -q 'trixie' || fail "repos output missing codename"
rpp packages smoke trixie main | grep -q 'No published packages' || fail "packages output unexpected"

say "upload and job polling"
rpp --json upload --target 'smoke|trixie|main' "$WORK/hello_1.0-1_amd64.deb" > "$WORK/upload.json"
UP=$(jget "$WORK/upload.json" upload_id)
JOB=$(jget "$WORK/upload.json" job.id)
[ -n "$UP" ] && [ -n "$JOB" ] || fail "upload JSON missing upload_id/job.id"
expect_eq "$(jget "$WORK/upload.json" upload.sets.0.source)" "hello" "uploaded set source"
expect_eq "$(jget "$WORK/upload.json" upload.sets.0.version)" "1.0-1" "uploaded set version"
expect_eq "$(jget "$WORK/upload.json" upload.target_pinned.codename)" "trixie" "uploaded target pin"
rpp uploads | grep -q "$UP" || fail "uploads listing missing $UP"
rpp --json upload-show "$UP" > "$WORK/show.json"
expect_eq "$(jget "$WORK/show.json" id)" "$UP" "upload-show id"
python3 - "$CLIENT" "$WORK/client.toml" "$UP" <<'PYEOF' || fail "interactive inline selector failed"
import os, pty, subprocess, sys, time
client, cfg, up = sys.argv[1:4]
for keys, label in ((b"\x1b[B\x1b[A\r", "arrow+enter"), (b"1\r", "number fallback")):
    master, slave = pty.openpty()
    p = subprocess.Popen([client, "--config", cfg, "--lang", "en-US", "upload-show"],
                         stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         close_fds=True)
    os.close(slave)
    time.sleep(0.3)
    os.write(master, keys)
    try:
        out, err = p.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill(); out, err = p.communicate()
        raise SystemExit(f"{label} timed out")
    finally:
        os.close(master)
    if p.returncode != 0:
        raise SystemExit(f"{label} returned {p.returncode}: {err.decode(errors='replace')}")
    if up.encode() not in out:
        raise SystemExit(f"{label} did not print selected upload: {out.decode(errors='replace')}")
PYEOF
rpp job "$JOB" | grep -q 'State: done' || fail "job output did not show done"
rpp --json job "$JOB" > "$WORK/job.json"
expect_eq "$(jget "$WORK/job.json" kind)" "extract" "extract job kind"

say "preview and publish confirmation gates"
rpp --json preview "$UP" --target 'smoke|trixie|main' > "$WORK/preview.json"
PV=$(jget "$WORK/preview.json" id)
[ -n "$PV" ] || fail "preview missing id"
expect_eq "$(jget "$WORK/preview.json" target.codename)" "trixie" "preview target"
expect_eq "$(jget "$WORK/preview.json" blocked)" "false" "preview blocked"
rpp publish --preview "$PV" --dry-run | grep -q "Preview $PV" || fail "dry-run did not print preview"
rpp --json preview show "$PV" > /dev/null || fail "dry-run consumed preview"

rpp --json preview "$UP" > "$WORK/preview2.json"
PV2=$(jget "$WORK/preview2.json" id)
set +e
rpp --json publish --preview "$PV2" --yes > "$WORK/out.json" 2> "$WORK/err.json"
RC=$?
set -e
[ "$RC" = 2 ] || fail "publish without ack returned $RC (expected 2)"
python3 - "$WORK/err.json" <<'PYEOF' || fail "expected ack_required JSON error"
import json, sys
e = json.load(open(sys.argv[1]))
raise SystemExit(0 if e["error"]["code"] == "ack_required" else 1)
PYEOF

set +e
rpp --json publish --preview "$PV2" --ack > "$WORK/out.json" 2> "$WORK/err.json"
RC=$?
set -e
[ "$RC" = 2 ] || fail "publish without --yes returned $RC (expected 2)"
python3 - "$WORK/err.json" <<'PYEOF' || fail "expected confirmation_required JSON error"
import json, sys
e = json.load(open(sys.argv[1]))
raise SystemExit(0 if e["error"]["code"] == "confirmation_required" else 1)
PYEOF
rpp preview show "$PV2" | grep -q "Preview $PV2" || fail "failed publish gate consumed preview"

say "interactive default and script mode (no stdin wait)"
rpp --script --json info > /dev/null || fail "--script alias not accepted"
python3 - "$CLIENT" "$WORK/client.toml" "$PV2" <<'PYEOF' || fail "interactive/script mode stdin behavior failed"
import json, os, pty, subprocess, sys

client, cfg, pv = sys.argv[1:4]

# Default mode is interactive when stdin is a terminal: it prompts and accepts "n".
master, slave = pty.openpty()
p = subprocess.Popen(
    [client, "--config", cfg, "publish", "--preview", pv],
    stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
os.close(slave)
os.write(master, b"n\n")
try:
    out, err = p.communicate(timeout=5)
except subprocess.TimeoutExpired:
    p.kill()
    out, err = p.communicate()
    raise SystemExit("default interactive mode did not prompt/read stdin")
finally:
    os.close(master)
if p.returncode != 2 or b"Warnings require acknowledgement" not in err:
    raise SystemExit("default interactive prompt did not cancel warnings")

# Script mode must not wait on stdin even when stdin is a terminal.
master, slave = pty.openpty()
p = subprocess.Popen(
    [client, "--config", cfg, "--non-interactive", "--json", "publish",
     "--preview", pv, "--yes"],
    stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
os.close(slave)
try:
    out, err = p.communicate(timeout=5)
except subprocess.TimeoutExpired:
    p.kill()
    out, err = p.communicate()
    raise SystemExit("script mode waited on stdin")
finally:
    os.close(master)
if p.returncode != 2:
    raise SystemExit(f"script mode returned {p.returncode}, expected 2")
try:
    code = json.loads(err)["error"]["code"]
except Exception:
    raise SystemExit("script mode did not produce JSON ack_required error")
if code != "ack_required":
    raise SystemExit(f"script mode error code {code}, expected ack_required")
PYEOF

say "smart fixes"
mkdir -p "$WORK/dup/a" "$WORK/dup/b"
printf 'Source: hello\nVersion: 1.0-1\n' > "$WORK/dup/a/hello_1.0-1.dsc"
cp "$WORK/dup/a/hello_1.0-1.dsc" "$WORK/dup/b/hello_1.0-1.dsc"
tar -C "$WORK/dup" -czf "$WORK/dup.tgz" a b
rpp --json upload "$WORK/dup.tgz" > "$WORK/dup.json"
DUP_UP=$(jget "$WORK/dup.json" upload_id)
rpp --json upload-show "$DUP_UP" > "$WORK/dup-show.json"
FIX_ID=$(jget "$WORK/dup-show.json" fixes.0.id)
[ -n "$FIX_ID" ] || fail "no duplicate .dsc fix suggested"
rpp upload-fix "$DUP_UP" --all | grep -q 'Applied fixes' || fail "upload-fix output unexpected"
COUNT=$(find "$WORK/uploads/$DUP_UP/content" -name 'hello_1.0-1.dsc' ! -path '*/rejected/*' | wc -l)
expect_eq "$COUNT" "1" "duplicate .dsc count after fix"

say "overrides and dangerous confirmations"
rpp repo override smoke hello --yes | grep -q 'Added: hello' || fail "override not added"
rpp repo override smoke hello --yes | grep -q 'Skipped: hello' || fail "override duplicate not skipped"
grep -q '^hello optional misc$' "$WORK/repo/conf/overrides" || fail "override not written"
set +e
rpp repo override smoke world > /dev/null 2> "$WORK/err.txt"
RC=$?
set -e
[ "$RC" = 2 ] || fail "override without --yes returned $RC (expected 2)"
set +e
rpp repo delete smoke trixie hello=1.0-1 > /dev/null 2> "$WORK/err.txt"
RC=$?
set -e
[ "$RC" = 2 ] || fail "delete without --confirm returned $RC (expected 2)"
set +e
rpp repo clean smoke trixie > /dev/null 2> "$WORK/err.txt"
RC=$?
set -e
[ "$RC" = 2 ] || fail "clean without --confirm returned $RC (expected 2)"

say "sync configuration"
rpp sync list | grep -q 'Sync job extras' || fail "sync list missing extras"
rpp sync packages extras hello world=2.0-1 | grep -q 'world=2.0-1' || fail "sync packages update failed"
rpp --json sync show extras > "$WORK/sync.json"
expect_eq "$(jget "$WORK/sync.json" packages.1)" "world=2.0-1" "saved sync package"

say "package name selection"
mkdir -p "$WORK/repo/dists/trixie/main/binary-amd64"
cat > "$WORK/repo/dists/trixie/main/binary-amd64/Packages" <<'PKGEOF'
Package: hello
Version: 1.0-1
Architecture: amd64
Filename: pool/main/h/hello/hello_1.0-1_amd64.deb
Size: 123
SHA256: 0000000000000000000000000000000000000000000000000000000000000000

Package: foo
Version: 1.0-1
Architecture: amd64
Filename: pool/main/f/foo/foo_1.0-1_amd64.deb
Size: 123
SHA256: 0000000000000000000000000000000000000000000000000000000000000000

Package: foobar
Version: 2.0-1
Architecture: amd64
Filename: pool/main/f/foobar/foobar_2.0-1_amd64.deb
Size: 123
SHA256: 0000000000000000000000000000000000000000000000000000000000000000
PKGEOF
python3 - "$CLIENT" "$WORK/client.toml" <<'PYEOF' || fail "package name selector failed"
import os, pty, subprocess, sys, time
client, cfg = sys.argv[1:3]

def run_case(name, steps, expect_rc, must, must_not_selected=()):
    master, slave = pty.openpty()
    p = subprocess.Popen([client, "--config", cfg, "--lang", "en-US",
                          "repo", "delete", "smoke", "trixie", "--component", "main"],
                         stdin=slave, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         close_fds=True)
    os.close(slave)
    time.sleep(0.4)
    for data, delay in steps:
        os.write(master, data)
        time.sleep(delay)
    try:
        out, err = p.communicate(timeout=6)
    except subprocess.TimeoutExpired:
        p.kill(); out, err = p.communicate()
        raise SystemExit(f"{name}: timed out")
    finally:
        os.close(master)
    text = err.decode(errors="replace")
    if p.returncode != expect_rc:
        raise SystemExit(f"{name}: returned {p.returncode}: {text}")
    for needle in must:
        if needle not in text:
            raise SystemExit(f"{name}: missing {needle!r}: {text}")
    pos = text.rfind("Selected:")
    selected = text[pos:] if pos >= 0 else ""
    for needle in must_not_selected:
        if needle in selected:
            raise SystemExit(f"{name}: unexpected {needle!r} in selection: {selected}")

# Single exact match auto-selects, then wrong codename aborts with code 2.
run_case("exact", [(b"hello\r", 0.3), (b"wrong\r", 0.0)], 2,
         ["Selected: hello  1.0-1  binary  [amd64]"])
# Unknown name re-prompts instead of aborting; then exact match works.
run_case("no-match-retry",
         [(b"nope\r", 0.3), (b"hello\r", 0.3), (b"wrong\r", 0.0)], 2,
         ["No package name matching: nope", "Selected: hello  1.0-1  binary  [amd64]"])
# Separator-only input re-prompts instead of aborting.
run_case("separator-only",
         [(b",,,\r", 0.3), (b"hello\r", 0.3), (b"wrong\r", 0.0)], 2,
         ["No package name matching: ,,,", "Selected: hello  1.0-1  binary  [amd64]"])
# Multi-select: Space toggles with a non-empty filter, and the filtered status
# still shows the selected count.
run_case("multi-filter-space",
         [(b"fo\r", 0.3), (b" ", 0.3), (b"bar", 0.3), (b" ", 0.3), (b"\r", 0.3),
          (b"wrong\r", 0.0)], 2,
         ["Filter: bar · 1 / 2 selected", "Selected: foo  1.0-1  binary  [amd64], foobar  2.0-1  binary  [amd64]"])
# "all" is not a hidden shortcut in the inline multi-selector; it is only a
# filter, so Enter selects just the highlighted item.
run_case("all-is-filter",
         [(b"fo\r", 0.3), (b"all\r", 0.3), (b"\x1b", 0.3), (b"\r", 0.3),
          (b"wrong\r", 0.0)], 2,
         ["Selected: foo  1.0-1  binary  [amd64]"], ["foobar"])
# Unknown CSI/SS3 sequences (e.g. Shift-Tab) are ignored instead of canceling.
run_case("csi-ignore",
         [(b"fo\r", 0.3), (b"\x1b[Z", 0.3), (b"\x1b[1;5C", 0.3), (b"\r", 0.3),
          (b"wrong\r", 0.0)], 2,
         ["Selected: foo  1.0-1  binary  [amd64]"])
# Blank package prompt browses all packages; arrow navigation picks foobar.
run_case("blank-browse",
         [(b"\r", 0.3), (b"\x1b[B", 0.2), (b"\r", 0.3), (b"wrong\r", 0.0)], 2,
         ["Selected: foobar  2.0-1  binary  [amd64]"])
PYEOF
rm -rf "$WORK/repo/dists"

say "unix socket transport"
UNIX_SOCK="$WORK/web.sock"
"$SERVER" --web --listen "unix:$UNIX_SOCK" --config "$WORK/config.toml" >"$WORK/server-unix.log" 2>&1 &
UNIX_PID=$!
UNIX_OK=0
for _ in $(seq 1 100); do
  if "$CLIENT" --no-notify --server "unix:$UNIX_SOCK" --json info > "$WORK/unix-info.json" 2>/dev/null; then
    UNIX_OK=1
    break
  fi
  sleep 0.1
done
[ "$UNIX_OK" = 1 ] || {
  cat "$WORK/server-unix.log" >&2
  fail "client could not talk over unix socket"
}
expect_eq "$(jget "$WORK/unix-info.json" api_version)" "1" "unix socket info"

say "configuration and error exit codes"
set +e
"$CLIENT" --config "$WORK/missing.toml" info > /dev/null 2>&1
RC=$?
set -e
expect_eq "$RC" "3" "missing explicit config exit code"
set +e
rpp unknown-command > /dev/null 2>&1
RC=$?
set -e
expect_eq "$RC" "4" "unknown command exit code"
set +e
rpp --json --server "unix:$WORK/nope.sock" info > /dev/null 2> "$WORK/err.json"
RC=$?
set -e
expect_eq "$RC" "6" "transport failure exit code"
python3 - "$WORK/err.json" <<'PYEOF' || fail "expected network_error JSON error"
import json, sys
e = json.load(open(sys.argv[1]))
raise SystemExit(0 if e["error"]["code"] == "network_error" else 1)
PYEOF

say "all client checks passed"
