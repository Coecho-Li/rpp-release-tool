#!/usr/bin/env bash
# Exercise debian/rpp-release-tool.postinst against a fake systemctl.
# Requires a host with a real /run/systemd/system directory (the maintainer
# script intentionally does nothing without systemd); otherwise skips (77).
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
POSTINST=${1:-"$ROOT/debian/rpp-release-tool.postinst"}

[ -f "$POSTINST" ] || { echo "missing $POSTINST" >&2; exit 1; }
sh -n "$POSTINST"

if [ ! -d /run/systemd/system ]; then
  echo "SKIP: no /run/systemd/system on this host"
  exit 77
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin"
STATE="$TMP/units.tsv"
LOG="$TMP/systemctl.log"
FAIL="$TMP/fail-units"
STDERR="$TMP/stderr"
STDOUT="$TMP/stdout"

cat >"$TMP/bin/systemctl" <<'EOF'
#!/usr/bin/env bash
set -u
STATE="${FAKE_SYSTEMCTL_STATE:?}"
LOG="${FAKE_SYSTEMCTL_LOG:?}"
FAIL="${FAKE_SYSTEMCTL_FAIL:-/nonexistent}"

quiet=0
value=0
prop=""
type=""
state_filter=""
cmd=""
args=()
while (($#)); do
  case "$1" in
    --quiet|-q) quiet=1 ;;
    --value) value=1 ;;
    --property=*) prop="${1#--property=}" ;;
    --property) prop="$2"; shift ;;
    --type=*) type="${1#--type=}" ;;
    --type) type="$2"; shift ;;
    --state=*) state_filter="${1#--state=}" ;;
    --state) state_filter="$2"; shift ;;
    --no-ask-password|--no-pager|--plain|--no-legend) ;;
    --) ;;
    -*) ;;
    *)
      if [ -z "$cmd" ]; then
        cmd=$1
      else
        args+=("$1")
      fi
      ;;
  esac
  shift
done

field() {
  awk -F '\t' -v u="$1" -v c="$2" '$1 == u { print $c; found=1 } END { exit !found }' "$STATE"
}

case "$cmd" in
  is-active)
    unit=${args[0]:-}
    state=$(field "$unit" 2 2>/dev/null || true)
    if [ "$state" = "active" ]; then
      [ "$quiet" = 1 ] || echo active
      exit 0
    fi
    [ "$quiet" = 1 ] || echo inactive
    exit 3
    ;;
  show)
    unit=${args[0]:-}
    case "$prop" in
      ExecStart) out=$(awk -F '\t' -v u="$unit" '$1 == u { print $4 }' "$STATE") ;;
      Triggers) out=$(awk -F '\t' -v u="$unit" '$1 == u { print $3 }' "$STATE") ;;
      *) out="" ;;
    esac
    if [ "$value" = 1 ]; then
      printf '%s\n' "$out"
    else
      printf '%s=%s\n' "$prop" "$out"
    fi
    ;;
  list-units)
    while IFS=$'\t' read -r unit state triggers execstart; do
      [ "$state" = "active" ] || continue
      if [ -n "$type" ]; then
        case "$unit" in *."$type") ;; *) continue ;; esac
      fi
      if [ "$state_filter" = "active" ] && [ "$state" != "active" ]; then
        continue
      fi
      if [ "${#args[@]}" -gt 0 ]; then
        matched=0
        for pat in "${args[@]}"; do
          # shellcheck disable=SC2053
          if [[ "$unit" == $pat ]]; then
            matched=1
            break
          fi
        done
        [ "$matched" = 1 ] || continue
      fi
      printf '%s loaded active running fake unit\n' "$unit"
    done <"$STATE"
    ;;
  restart)
    unit=${args[0]:-}
    printf 'restart %s\n' "$unit" >>"$LOG"
    if grep -Fxq "$unit" "$FAIL" 2>/dev/null; then
      echo "Failed to restart $unit" >&2
      exit 1
    fi
    ;;
  *)
    echo "unexpected systemctl command: $cmd" >&2
    exit 1
    ;;
esac
EOF
chmod +x "$TMP/bin/systemctl"

FAILED=0
CASE=""

reset() {
  : >"$STATE"
  : >"$LOG"
  : >"$FAIL"
  : >"$STDERR"
  : >"$STDOUT"
}

# add_unit NAME STATE TRIGGERS EXECSTART
add_unit() {
  printf '%s\t%s\t%s\t%s\n' "$1" "$2" "${3:-}" "${4:-}" >>"$STATE"
}

# run_postinst [action]
run_postinst() {
  local action=${1:-configure}
  local rc=0
  PATH="$TMP/bin:$PATH" \
  FAKE_SYSTEMCTL_STATE="$STATE" \
  FAKE_SYSTEMCTL_LOG="$LOG" \
  FAKE_SYSTEMCTL_FAIL="$FAIL" \
    sh "$POSTINST" "$action" >"$STDOUT" 2>"$STDERR" || rc=$?
  return "$rc"
}

begin() {
  CASE=$1
  reset
}

fail() {
  echo "FAIL [$CASE]: $*" >&2
  echo "  units:" >&2
  sed 's/^/    /' "$STATE" >&2
  echo "  restarts:" >&2
  sed 's/^/    /' "$LOG" >&2
  echo "  stderr:" >&2
  sed 's/^/    /' "$STDERR" >&2
  FAILED=1
}

expect_restarts() {
  local expected=$1
  local actual
  actual=$(cat "$LOG")
  if [ "$actual" != "$expected" ]; then
    fail "expected restarts <$expected>, got <$actual>"
  fi
}

expect_rc() {
  local got=$1 expected=$2
  if [ "$got" != "$expected" ]; then
    fail "expected exit $expected, got $got"
  fi
}

expect_stderr_contains() {
  local text=$1
  if ! grep -Fq -- "$text" "$STDERR"; then
    fail "expected stderr to contain <$text>"
  fi
}

BIN=/usr/bin/rpp-release-tool

begin "active socket wins over active service"
add_unit rpp-web.socket active rpp-web.service ""
add_unit rpp-web.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-web.socket"

begin "packaged example socket is restarted"
add_unit rpp-release-tool-web.socket active rpp-release-tool-web.service ""
add_unit rpp-release-tool-web.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-release-tool-web.socket"

begin "service-only deployment is restarted"
add_unit rpp-web.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-web.service"

begin "inactive socket does not hide active service"
add_unit rpp-web.socket inactive rpp-web.service ""
add_unit rpp-web.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-web.service"

begin "neither deployment does nothing"
add_unit rpp-web.socket inactive rpp-web.service ""
add_unit rpp-web.service inactive "" "path=$BIN ; argv[]=$BIN --web"
add_unit ssh.service active "" "path=/usr/sbin/sshd ; argv[]=/usr/sbin/sshd -D"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts ""

begin "unknown active socket triggering rpp web is discovered"
add_unit custom-web.socket active custom-web.service ""
add_unit custom-web.service inactive "" "path=$BIN ; argv[]=$BIN --web --config /etc/rpp.toml"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart custom-web.socket"

begin "unrelated active socket is ignored"
add_unit ssh.socket active ssh.service ""
add_unit ssh.service inactive "" "path=/usr/sbin/sshd ; argv[]=/usr/sbin/sshd -D"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts ""

begin "unknown active rpp service is discovered"
add_unit rpp-web-alt.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-web-alt.service"

begin "rpp-named service running another binary is ignored"
add_unit rpp-other.service active "" "path=/usr/bin/other ; argv[]=/usr/bin/other"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts ""

begin "failed socket restart warns but does not fail upgrade"
add_unit rpp-web.socket active rpp-web.service ""
add_unit rpp-web.service active "" "path=$BIN ; argv[]=$BIN --web"
echo rpp-web.socket >"$FAIL"
if run_postinst; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts "restart rpp-web.socket"
expect_stderr_contains "warning: failed to restart rpp-web.socket"

begin "other maintainer-script actions do nothing"
add_unit rpp-web.socket active rpp-web.service ""
add_unit rpp-web.service active "" "path=$BIN ; argv[]=$BIN --web"
if run_postinst abort-upgrade; then rc=0; else rc=$?; fi
expect_rc "$rc" 0
expect_restarts ""

if [ "$FAILED" != 0 ]; then
  exit 1
fi

echo "deb postinst smoke: all cases passed"
