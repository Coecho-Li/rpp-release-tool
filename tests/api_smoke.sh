#!/usr/bin/env bash
# Smoke-test the versioned /api/v1 JSON API end to end.  Like web_smoke.sh it
# does not need a real reprepro installation: publishing is exercised up to the
# confirmation gate and repository maintenance only checks job submission.
set -euo pipefail

BIN=${1:?usage: api_smoke.sh <rpp-release-tool>}
WORK=$(mktemp -d /tmp/rpp-api-XXXXXX)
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

cat > "$WORK/jget.py" <<'PY'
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
PY

jget() { python3 "$WORK/jget.py" "$WORK/resp.json" "$1"; }

api_get() {
  curl -sS -o "$WORK/resp.json" -w '%{http_code}' "$BASE$1"
}

api_post() {
  local path=$1
  local body=${2-}
  curl -sS -o "$WORK/resp.json" -w '%{http_code}' \
    -H 'Content-Type: application/json' --data-binary "$body" "$BASE$path"
}

expect_eq() {
  [ "$1" = "$2" ] || fail "$3: expected '$2', got '$1'"
}

expect_error() {
  if [ "$CODE" != "$1" ]; then
    cat "$WORK/resp.json" >&2
    fail "$3: expected HTTP $1, got $CODE"
  fi
  local got
  got=$(jget error.code)
  if [ "$got" != "$2" ]; then
    cat "$WORK/resp.json" >&2
    fail "$3: expected error code '$2', got '$got'"
  fi
}

wait_job() {
  local id=$1
  local state=
  for _ in $(seq 1 150); do
    CODE=$(api_get "/api/v1/jobs/$id")
    [ "$CODE" = 200 ] || { cat "$WORK/resp.json" >&2; fail "job $id disappeared"; }
    state=$(jget state)
    case "$state" in
      done) return 0 ;;
      failed)
        cat "$WORK/resp.json" >&2
        fail "job $id failed"
        ;;
    esac
    sleep 0.1
  done
  fail "job $id timed out"
}

mkdir -p "$WORK/repo/conf"
cat > "$WORK/repo/conf/distributions" <<'EOF'
Origin: smoke
Label: smoke
Codename: trixie
Architectures: amd64 source
Components: main
Description: api smoke test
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
EOF

mkdir -p "$WORK/pkg/DEBIAN" "$WORK/pkg/usr/share/doc/hello"
cat > "$WORK/pkg/DEBIAN/control" <<'EOF'
Package: hello
Version: 1.0-1
Architecture: amd64
Maintainer: Test <test@example.com>
Section: utils
Priority: optional
Description: api smoke package
EOF
printf 'hello\n' > "$WORK/pkg/usr/share/doc/hello/README"
dpkg-deb --build --root-owner-group "$WORK/pkg" "$WORK/hello_1.0-1_amd64.deb" >/dev/null

say "starting server on $BASE"
"$BIN" --web --config "$WORK/config.toml" >"$WORK/server.log" 2>&1 &
SERVER_PID=$!

for _ in $(seq 1 100); do
  if curl -sS --max-time 1 "$BASE/api/v1/info" >/dev/null 2>&1; then break; fi
  sleep 0.1
done
[ -s "$WORK/config.toml" ] || fail "config vanished"

say "info and conventions"
CODE=$(curl -sS -D "$WORK/headers" -o "$WORK/resp.json" -w '%{http_code}' "$BASE/api/v1/info")
[ "$CODE" = 200 ] || fail "info returned HTTP $CODE"
grep -qi '^content-type: application/json; charset=utf-8' "$WORK/headers" ||
  fail "info Content-Type is not JSON"
expect_eq "$(jget api_version)" "1" "info api_version"
expect_eq "$(jget name)" "rpp-release-tool" "info name"
[ "$(jget version)" != "unknown" ] || fail "info version was not compiled in"

say "repos"
CODE=$(api_get /api/v1/repos)
expect_eq "$CODE" "200" "repos status"
expect_eq "$(jget repos.0.name)" "smoke" "repo name"
expect_eq "$(jget repos.0.distributions.0.codename)" "trixie" "repo codename"
expect_eq "$(jget repos.0.distributions.0.components.0)" "main" "repo component"
CODE=$(api_get /api/v1/repos/smoke/trixie/main/packages)
expect_eq "$CODE" "200" "packages status"
expect_eq "$(jget repo)" "smoke" "packages repo"

say "upload"
CODE=$(curl -sS -o "$WORK/resp.json" -w '%{http_code}' \
  -F "files=@$WORK/hello_1.0-1_amd64.deb" \
  -F "target_repo=smoke" -F "target_codename=trixie" -F "target_component=main" \
  "$BASE/api/v1/uploads")
expect_eq "$CODE" "202" "upload status"
UP=$(jget upload_id)
JOB=$(jget job_id)
[ -n "$UP" ] && [ -n "$JOB" ] || fail "upload did not return upload_id/job_id"
expect_eq "$(jget target.repo)" "smoke" "upload pinned target"
wait_job "$JOB"
expect_eq "$(jget kind)" "extract" "extract job kind"
CODE=$(api_get "/api/v1/uploads/$UP")
expect_eq "$CODE" "200" "upload details status"
expect_eq "$(jget id)" "$UP" "upload id"
expect_eq "$(jget have_artifacts)" "true" "upload artifacts"
expect_eq "$(jget sets.0.source)" "hello" "upload set source"
expect_eq "$(jget sets.0.version)" "1.0-1" "upload set version"
expect_eq "$(jget target_pinned.codename)" "trixie" "upload pinned codename"
expect_eq "$(jget archives.0.name)" "hello_1.0-1_amd64.deb" "upload archive name"
CODE=$(api_get /api/v1/uploads)
expect_eq "$CODE" "200" "uploads list status"
expect_eq "$(jget uploads.0.id)" "$UP" "uploads list id"

say "preview and publish confirmation"
CODE=$(api_post "/api/v1/uploads/$UP/previews" '{}')
expect_eq "$CODE" "201" "preview status"
PV=$(jget id)
[ -n "$PV" ] || fail "preview did not return id"
expect_eq "$(jget target.repo)" "smoke" "preview inferred pinned target"
expect_eq "$(jget target.codename)" "trixie" "preview codename"
expect_eq "$(jget needs_ack)" "true" "preview needs_ack"
expect_eq "$(jget blocked)" "false" "preview blocked"
CODE=$(api_get "/api/v1/previews/$PV")
expect_eq "$CODE" "200" "preview lookup status"
expect_eq "$(jget id)" "$PV" "preview lookup id"
CODE=$(api_post "/api/v1/previews/$PV/publish" '{}')
expect_error 422 ack_required "publish without ack"
CODE=$(api_get "/api/v1/previews/$PV")
expect_eq "$CODE" "200" "failed publish consumed preview"
CODE=$(api_post "/api/v1/uploads/$UP/previews" '{"sets":[]}')
expect_error 422 no_sets_selected "empty sets"
CODE=$(api_post "/api/v1/previews/$PV/publish" '{"ack":"yes"}')
expect_error 400 invalid_argument "publish invalid ack"
CODE=$(api_post "/api/v1/uploads/$UP/previews" \
  '{"target":{"repo":"smoke","codename":"trixie","component":"main"},"sets":[0]}')
expect_eq "$CODE" "201" "explicit preview status"
CODE=$(api_post "/api/v1/uploads/$UP/previews" \
  '{"target":{"repo":"smoke","codename":"nope","component":"main"}}')
expect_error 400 target_invalid "invalid preview target"

say "smart fixes"
mkdir -p "$WORK/dup/a" "$WORK/dup/b"
printf 'Source: hello\nVersion: 1.0-1\n' > "$WORK/dup/a/hello_1.0-1.dsc"
cp "$WORK/dup/a/hello_1.0-1.dsc" "$WORK/dup/b/hello_1.0-1.dsc"
tar -C "$WORK/dup" -czf "$WORK/dup.tgz" a b
CODE=$(curl -sS -o "$WORK/resp.json" -w '%{http_code}' \
  -F "files=@$WORK/dup.tgz" "$BASE/api/v1/uploads")
expect_eq "$CODE" "202" "duplicate upload status"
DUP_UP=$(jget upload_id)
DUP_JOB=$(jget job_id)
wait_job "$DUP_JOB"
CODE=$(api_get "/api/v1/uploads/$DUP_UP")
expect_eq "$CODE" "200" "duplicate upload details"
FIX_ID=$(jget fixes.0.id)
[ -n "$FIX_ID" ] || fail "no duplicate .dsc fix suggested"
CODE=$(api_post "/api/v1/uploads/$DUP_UP/fixes" "{\"fix_ids\":[\"$FIX_ID\"]}")
expect_eq "$CODE" "200" "fix status"
expect_eq "$(jget applied.0)" "$FIX_ID" "applied fix id"
[ "$(jget log)" != "" ] || fail "fix log is empty"
COUNT=$(find "$WORK/uploads/$DUP_UP/content" -name 'hello_1.0-1.dsc' ! -path '*/rejected/*' | wc -l)
expect_eq "$COUNT" "1" "duplicate .dsc count after fix"

say "overrides"
CODE=$(api_post /api/v1/repos/smoke/overrides '{"packages":["hello"]}')
expect_eq "$CODE" "200" "override append status"
expect_eq "$(jget added.0)" "hello" "added override"
CODE=$(api_post /api/v1/repos/smoke/overrides '{"packages":["hello"]}')
expect_eq "$CODE" "200" "override duplicate status"
expect_eq "$(jget skipped.0)" "hello" "skipped override"
grep -q '^hello optional misc$' "$WORK/repo/conf/overrides" || fail "override not written"
CODE=$(api_post /api/v1/repos/smoke/overrides '{"packages":["Bad Name"]}')
expect_error 400 invalid_package_name "invalid override package"

say "repository management"
CODE=$(api_post /api/v1/repos/smoke/trixie/main/manage \
  '{"action":"delete","items":[{"type":"deb","name":"hello","version":"1.0-1"}]}')
expect_error 422 confirmation_required "delete without confirmation"
CODE=$(api_post /api/v1/repos/smoke/trixie/main/manage '{"action":"bogus"}')
expect_error 400 invalid_action "invalid manage action"
CODE=$(api_post /api/v1/repos/smoke/trixie/main/manage '{"action":"export"}')
expect_eq "$CODE" "202" "export status"
MJOB=$(jget job_id)
expect_eq "$(jget result_url)" "/repo/smoke/trixie/main" "export result url"
CODE=$(api_get "/api/v1/jobs/$MJOB")
expect_eq "$CODE" "200" "maintenance job lookup"
expect_eq "$(jget kind)" "maintenance" "maintenance job kind"
CODE=$(api_get /api/v1/jobs)
expect_eq "$CODE" "200" "jobs list status"
grep -q "$MJOB" "$WORK/resp.json" || fail "jobs list does not include $MJOB"
CODE=$(api_get /api/v1/previews)
expect_eq "$CODE" "200" "previews list status"
CODE=$(api_get /api/v1/repos/smoke/trixie/main/manage)
expect_eq "$CODE" "405" "manage GET status"
expect_eq "$(jget error.code)" "method_not_allowed" "manage GET code"

say "sync"
CODE=$(api_get /api/v1/sync)
expect_eq "$CODE" "200" "sync list status"
expect_eq "$(jget jobs.0.name)" "extras" "sync job list name"
CODE=$(api_get /api/v1/sync/extras)
expect_eq "$CODE" "200" "sync job status"
expect_eq "$(jget target.repo)" "smoke" "sync job target"
CODE=$(api_post /api/v1/sync/extras/packages '{"packages":["hello","world"]}')
expect_eq "$CODE" "200" "sync packages save status"
expect_eq "$(jget packages.1)" "world" "sync packages saved"
CODE=$(api_post /api/v1/sync/extras/packages '{"packages":[]}')
expect_error 422 empty_packages "empty sync packages"
CODE=$(api_post /api/v1/sync/extras/packages '{"packages":["-bad"]}')
expect_error 400 invalid_argument "unsafe sync package"
CODE=$(api_post /api/v1/sync/missing/run '{}')
expect_error 404 sync_job_not_found "missing sync job"

say "error envelope"
CODE=$(api_get /api/v1/does-not-exist)
expect_error 404 not_found "unknown endpoint"
CODE=$(api_get /api/v1/uploads/nope)
expect_error 404 upload_not_found "missing upload"
CODE=$(api_get /api/v1/previews/nope)
expect_error 404 preview_not_found "missing preview"
CODE=$(api_post /api/v1/repos/smoke/overrides '{')
expect_error 400 invalid_json "malformed JSON"
CODE=$(curl -sS -o "$WORK/resp.json" -w '%{http_code}' \
  -H 'Content-Type: text/plain' --data-binary '{}' "$BASE/api/v1/repos/smoke/overrides")
expect_error 415 unsupported_media_type "wrong Content-Type"
CODE=$(curl -sS -o "$WORK/resp.json" -w '%{http_code}' \
  -H 'Content-Type: application/json' --data-binary '{}' "$BASE/api/v1/uploads")
expect_error 415 unsupported_media_type "upload with JSON Content-Type"
CODE=$(curl -sS -D "$WORK/headers" -o "$WORK/resp.json" -w '%{http_code}' \
  -X PUT "$BASE/api/v1/info")
expect_error 405 method_not_allowed "unsupported method"
grep -qi '^allow: GET, POST' "$WORK/headers" || fail "405 response has no Allow header"

say "legacy routes unchanged"
CODE=$(curl -sS -o "$WORK/resp.json" -w '%{http_code}' "$BASE/healthz")
expect_eq "$CODE" "200" "legacy healthz status"
[ "$(cat "$WORK/resp.json")" = '{"ok":true}' ] || fail "legacy healthz body changed"
CODE=$(api_get /api/jobs/nope)
expect_eq "$CODE" "404" "legacy job lookup status"
[ "$(cat "$WORK/resp.json")" = '{"error":"not found"}' ] ||
  fail "legacy job error body changed"

say "all API checks passed"
