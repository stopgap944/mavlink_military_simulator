#!/usr/bin/env bash
# Generate the MAVLink-M dialect C headers from the pinned dialect definition.
#
# The `lib` submodule (Dronecode/mavlink-military) no longer commits generated
# headers, so this script produces them on demand into lib/generated/include,
# which the build adds to its include path. The generated tree is not committed
# (the submodule's .gitignore ignores generated/).
#
# Provenance (re-checkable): the dialect is pinned to a single commit AND the
# content hash of the definition it reads, recorded below and verified against
# the actual checkout before generating. Override the check with
# ALLOW_UNPINNED_DIALECT=1 only when deliberately moving the pin.
#
# Usage: ./scripts/generate_dialect.sh
# Env:   PYMAVLINK_PYTHON  python with pymavlink (default below)
#        DIALECT_OUT       output root (default lib/generated/include)
set -euo pipefail

PINNED_COMMIT="6375c3447c08ee41efc4803d4533af6d64478c8c"
PINNED_XML_BLOB="f2398fd6aa7354c1e126bf2404cd69d93019ff56"

PYMAVLINK_PYTHON="${PYMAVLINK_PYTHON:-/opt/homebrew/Caskroom/miniconda/base/bin/python}"

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
lib_dir="$repo_root/lib"
out_dir="${DIALECT_OUT:-$lib_dir/generated/include}"

# --- verify the dialect provenance against the pinned commit and definition ---
actual_commit="$(git -C "$lib_dir" rev-parse HEAD)"
if [ "$actual_commit" != "$PINNED_COMMIT" ]; then
  echo "error: lib is at $actual_commit, not the pinned dialect commit $PINNED_COMMIT." >&2
  echo "       Run: git -C lib checkout $PINNED_COMMIT" >&2
  [ "${ALLOW_UNPINNED_DIALECT:-0}" = "1" ] || exit 1
fi

actual_xml="$(git -C "$lib_dir" hash-object military.xml)"
if [ "$actual_xml" != "$PINNED_XML_BLOB" ]; then
  echo "error: lib/military.xml hashes to $actual_xml, not the pinned $PINNED_XML_BLOB." >&2
  [ "${ALLOW_UNPINNED_DIALECT:-0}" = "1" ] || exit 1
fi

echo "Dialect provenance OK: commit $actual_commit, military.xml blob $actual_xml"

# --- locate pymavlink's standard message definitions (common -> standard -> minimal) ---
if ! command -v "$PYMAVLINK_PYTHON" >/dev/null 2>&1; then
  echo "error: python not found: $PYMAVLINK_PYTHON (set PYMAVLINK_PYTHON)." >&2
  exit 1
fi
std_dir="$("$PYMAVLINK_PYTHON" -c 'import os, pymavlink; print(os.path.join(os.path.dirname(pymavlink.__file__), "message_definitions", "v1.0"))')"
if [ ! -f "$std_dir/common.xml" ]; then
  echo "error: pymavlink standard definitions not found at $std_dir." >&2
  exit 1
fi

# --- generate into a staging dir so military.xml's <include>common.xml</include> resolves ---
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
cp "$std_dir"/*.xml "$stage"/
cp "$lib_dir"/military.xml "$stage"/

rm -rf "$out_dir"
mkdir -p "$out_dir"
"$PYMAVLINK_PYTHON" -m pymavlink.tools.mavgen \
  --lang=C --wire-protocol=2.0 --strict-units \
  --output="$out_dir" \
  "$stage/military.xml" >/dev/null

if [ ! -f "$out_dir/military/mavlink.h" ]; then
  echo "error: generation did not produce $out_dir/military/mavlink.h." >&2
  exit 1
fi

echo "Generated dialect headers into: $out_dir"
