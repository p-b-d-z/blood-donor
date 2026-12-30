#!/bin/sh
# Build the Blood Donor desktop app and CLI into dist/.
# Needs Blood 0.0.28+ on PATH (https://github.com/anomalyco/blood) and Clang 16+
# (set BLOOD_CC=/path/to/clang if it is not the default clang).
set -eu
cd "$(dirname "$0")/.."
BLOOD="$PWD/scripts/blood.sh"
if ! "$BLOOD" --version >/dev/null 2>&1; then
  echo "blood is not installed; run: curl -fsSL https://blood-lang.org/install.sh | sh" >&2
  exit 1
fi
# Builds need the full UI sysroot (Wayland/XCB/font headers); tests use the
# sandbox-safe system-header wrapper in scripts/blood-clang.
if [ -z "${BLOOD_CC:-}" ] && [ -x /tmp/opencode/bin/blood-clang ]; then
  export BLOOD_CC=/tmp/opencode/bin/blood-clang
fi
mkdir -p dist
"$BLOOD" pkg lock
"$BLOOD" build donor.main -o dist/donor
"$BLOOD" build donor.cli.main -o dist/donor-cli
# Best-effort desktop integration for the freshly built executable (icon theme, launcher, GVfs icon).
chmod +x scripts/install-desktop.sh
"$PWD/scripts/install-desktop.sh" "$PWD/dist/donor"
echo "built dist/donor (UI) and dist/donor-cli (headless)"
