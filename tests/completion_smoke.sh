#!/usr/bin/env bash
# Smoke-test the bash completion scripts without needing a real shell session.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CLIENT="$ROOT/completions/bash/rpp-client"
SERVER="$ROOT/completions/bash/rpp-release-tool"

for f in "$CLIENT" "$SERVER" \
         "$ROOT/completions/zsh/_rpp-client" "$ROOT/completions/zsh/_rpp-release-tool" \
         "$ROOT/completions/fish/rpp-client.fish" "$ROOT/completions/fish/rpp-release-tool.fish"; do
  [ -s "$f" ] || { echo "missing completion file: $f" >&2; exit 1; }
done

bash -n "$CLIENT"
bash -n "$SERVER"

check_client() {
  local words=("$@")
  COMP_WORDS=("${words[@]}")
  COMP_CWORD=$(( ${#COMP_WORDS[@]} - 1 ))
  COMPREPLY=()
  _rpp_client
  printf '%s\n' "${COMPREPLY[@]}"
}

has() {
  local needle=$1
  shift
  if [ "$#" -gt 0 ]; then
    printf '%s\n' "$@" | grep -Fxq -- "$needle"
  else
    grep -Fxq -- "$needle"
  fi
}

# shellcheck disable=SC1090
source "$CLIENT"
out=$(check_client rpp-client "")
has upload <<< "$out" || { echo "top-level commands missing upload: $out" >&2; exit 1; }
has menu <<< "$out" || { echo "top-level commands missing menu: $out" >&2; exit 1; }

out=$(check_client rpp-client sync "")
has run <<< "$out" || { echo "sync subcommands missing run: $out" >&2; exit 1; }

out=$(check_client rpp-client upload "--")
has --target <<< "$out" || { echo "upload options missing --target: $out" >&2; exit 1; }

out=$(check_client rpp-client --lang "")
has zh-CN <<< "$out" || { echo "--lang values missing zh-CN: $out" >&2; exit 1; }

out=$(check_client rpp-client help "")
has publish <<< "$out" || { echo "help completion missing publish: $out" >&2; exit 1; }

# shellcheck disable=SC1090
source "$SERVER"
COMP_WORDS=(rpp-release-tool --)
COMP_CWORD=1
COMPREPLY=()
_rpp_release_tool
has --config "${COMPREPLY[@]}" || { echo "server options missing --config" >&2; exit 1; }

COMP_WORDS=(rpp-release-tool --lang "")
COMP_CWORD=2
COMPREPLY=()
_rpp_release_tool
has zh-CN "${COMPREPLY[@]}" || { echo "server --lang values missing zh-CN" >&2; exit 1; }

echo "completion smoke passed"
