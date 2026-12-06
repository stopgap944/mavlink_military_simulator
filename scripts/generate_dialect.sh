#!/usr/bin/env bash
# Generate the MAVLink-M dialect C headers from the pinned dialect definitions.
#
# The dialect has two halves and each is a checkout under deps/, pinned by commit
# and by the content hash of the definition file it reads:
#
#   deps/mavlink-military  Dronecode/mavlink-military  military.xml  (the dialect)
#   deps/mavlink           mavlink/mavlink              common.xml    (the standard half)
#
# Neither half's definitions come from the installed pymavlink any more: pymavlink
# supplies only the generator, so a clean clone on another machine generates the
# same headers rather than whatever the local library copy happens to hold.
#
# The generated tree is not committed. The build adds the output root to its
# include path, so DIALECT_OUT below and DIALECT_INCLUDE_DIR in CMakeLists.txt and
# payload_manager_firmware/tests/CMakeLists.txt must name the same directory.
#
# Provenance (re-checkable): both pins are recorded below and verified against the
# actual checkouts before generating. Override the check with
# ALLOW_UNPINNED_DIALECT=1 only when deliberately moving a pin.
#
# Usage: ./scripts/generate_dialect.sh
# Env:   PYMAVLINK_PYTHON  python with pymavlink (auto-detected if unset, see
#        resolve_python below; the chosen interpreter must resolve
#        pymavlink.tools.mavgen)
#        DIALECT_OUT       output root (default deps/generated/include/mavlink/v2.0)
set -euo pipefail

PINNED_MILITARY_COMMIT="6375c3447c08ee41efc4803d4533af6d64478c8c"
PINNED_MILITARY_BLOB="f2398fd6aa7354c1e126bf2404cd69d93019ff56"

# mavlink/mavlink is the mainline standard half. Pinned to its master as of the
# base swap; the hash is of message_definitions/v1.0/common.xml, the file the
# military dialect includes.
PINNED_MAVLINK_COMMIT="4e2d89b80930fcf03b5f55b50adffa43547e1157"
PINNED_MAVLINK_BLOB="241061a383bf9de7d00504b87f1ba21a334b8842"

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# A fresh worktree has empty submodule dirs; DEPS_ROOT points at a checkout
# that has them (the main checkout) without symlinking anything into the worktree.
deps_root="${DEPS_ROOT:-$repo_root/deps}"
military_dir="$deps_root/mavlink-military"
mavlink_dir="$deps_root/mavlink"
std_dir="$mavlink_dir/message_definitions/v1.0"
out_dir="${DIALECT_OUT:-$repo_root/deps/generated/include/mavlink/v2.0}"

# --- verify each half's provenance against its pinned commit and definition ---
verify_pin() {
  local label="$1" dir="$2" file="$3" want_commit="$4" want_blob="$5"
  if [ ! -d "$dir/.git" ] && [ ! -f "$dir/.git" ]; then
    echo "error: $label not checked out at $dir." >&2
    echo "       Run: git submodule update --init ${dir#"$repo_root"/}" >&2
    exit 1
  fi
  local actual_commit actual_blob
  actual_commit="$(git -C "$dir" rev-parse HEAD)"
  actual_blob="$(git -C "$dir" hash-object "$file")"
  if [ "$actual_commit" != "$want_commit" ]; then
    echo "error: $label is at $actual_commit, not the pinned $want_commit." >&2
    echo "       Run: git -C ${dir#"$repo_root"/} checkout $want_commit" >&2
    [ "${ALLOW_UNPINNED_DIALECT:-0}" = "1" ] || exit 1
  fi
  if [ "$actual_blob" != "$want_blob" ]; then
    echo "error: $label/$file hashes to $actual_blob, not the pinned $want_blob." >&2
    [ "${ALLOW_UNPINNED_DIALECT:-0}" = "1" ] || exit 1
  fi
  echo "$label provenance OK: commit $actual_commit, $file blob $actual_blob"
}

verify_pin "Military dialect" "$military_dir" "military.xml" \
  "$PINNED_MILITARY_COMMIT" "$PINNED_MILITARY_BLOB"
verify_pin "Mainline standard half" "$mavlink_dir" \
  "message_definitions/v1.0/common.xml" "$PINNED_MAVLINK_COMMIT" "$PINNED_MAVLINK_BLOB"

# --- locate the generator (pymavlink supplies mavgen, not the definitions) ---
# Any python with pymavlink works: honour PYMAVLINK_PYTHON when set, otherwise
# try the repo's client venv, then python3/python from PATH. A candidate is
# only accepted if the mavgen module resolves in it - checked with find_spec,
# not an import, because mavgen parses argv at import time - so a python
# without pymavlink fails here with guidance instead of at generation time.
resolve_python() {
  local candidates=()
  if [ -n "${PYMAVLINK_PYTHON:-}" ]; then
    # An explicit choice is an explicit choice: it must work, no fallback.
    if command -v "$PYMAVLINK_PYTHON" >/dev/null 2>&1 &&
       "$PYMAVLINK_PYTHON" -c 'import importlib.util, sys; sys.exit(0 if importlib.util.find_spec("pymavlink.tools.mavgen") else 1)' >/dev/null 2>&1; then
      gen_python="$PYMAVLINK_PYTHON"
      return 0
    fi
    echo "error: PYMAVLINK_PYTHON=$PYMAVLINK_PYTHON has no pymavlink." >&2
    echo "       Install it: $PYMAVLINK_PYTHON -m pip install pymavlink" >&2
    return 1
  fi
  candidates+=("$repo_root/client_simulator/.client_venv/bin/python" python3 python)
  local py
  for py in "${candidates[@]}"; do
    if command -v "$py" >/dev/null 2>&1 &&
       "$py" -c 'import importlib.util, sys; sys.exit(0 if importlib.util.find_spec("pymavlink.tools.mavgen") else 1)' >/dev/null 2>&1; then
      gen_python="$py"
      return 0
    fi
  done
  echo "error: no python with pymavlink found (tried: ${candidates[*]})." >&2
  echo "       Set PYMAVLINK_PYTHON=<path>, or install it: <python> -m pip install pymavlink" >&2
  return 1
}
resolve_python

# --- stage so military.xml's <include>common.xml</include> resolves ---
# The mainline checkout carries its own message_definitions/v1.0/military.xml, the
# old upstream military dialect, which is not this project's dialect: the
# Dronecode definition is copied last so it is the one that wins.
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
cp "$std_dir"/*.xml "$stage"/
cp "$military_dir"/military.xml "$stage"/

rm -rf "$out_dir"
mkdir -p "$out_dir"
"$gen_python" -m pymavlink.tools.mavgen \
  --lang=C --wire-protocol=2.0 --strict-units \
  --output="$out_dir" \
  "$stage/military.xml" >/dev/null

if [ ! -f "$out_dir/military/mavlink.h" ]; then
  echo "error: generation did not produce $out_dir/military/mavlink.h." >&2
  exit 1
fi

echo "Generated dialect headers into: $out_dir"
