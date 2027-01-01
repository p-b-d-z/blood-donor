#!/usr/bin/env bash
# Refresh or verify the vendored packages under vendor/patched/ and the
# third-party inventory under vendor/.
#
# First-party packages under vendor/patched/ are filtered copies of the pinned
# Blood release source tree (pkg/... with tests and non-vendored subpackages
# omitted) plus the explicit patch files in vendor/patches/blood-<dir>/.
# The vendored upstream pin is recorded in vendor/manifest.json; it is kept
# separate from the workspace toolchain pin (scripts/blood-version.sh).
set -euo pipefail

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
CHECK=0
SOURCE_DIR=${BLOOD_SOURCE:-}
CACHE_DIR=${BLOOD_VENDOR_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/blood-donor/vendor}

FIRST_PARTY_DIRS=(ui ui-app ui.authority ui.doc ui.handoff ui.render_plan ui.tokens)
THIRD_PARTY_DIRS=(vendor/bloodpdf vendor/bqr vendor/barcode)
UI_EXCLUDED_DIRS=(android app authority desktop doc examples handoff render_plan terminal tokens web)

usage() {
  cat <<'EOF'
usage: scripts/refresh-vendor.sh [--check] [--source DIR] [--cache-dir DIR] [--root DIR]

Refresh (default) or verify (--check) the first-party Blood packages under
vendor/patched/ from the pinned Blood source release, applying the explicit
patch files under vendor/patches/blood-<dir>/ after copying. Checks the
third-party packages (bloodpdf, bqr, barcode) against vendor/third-party.sha256.

Options:
  --check         Verify vendor/ without changing the repository tree. Checks
                  vendor/patched against clean pinned Blood source + patches and
                  third-party packages against vendor/third-party.sha256. Exits
                  non-zero with a diff or mismatched-file list on drift.
  --source DIR    Blood source tree containing pkg/ (default: $BLOOD_SOURCE, else
                  a cached checkout under the cache directory).
  --cache-dir DIR Directory for cached Blood source tarballs/checkouts
                  (default: $BLOOD_VENDOR_CACHE, else
                  ${XDG_CACHE_HOME:-$HOME/.cache}/blood-donor/vendor).
  --root DIR      Repository root to read/write (default: this script's repository;
                  useful for testing against a temporary copy).
  -h, --help      Show this help.

Pins:
  The canonical workspace toolchain pin (.blood-version if present, else
  workspace.blood toolchain:) is reported for context. The vendored UI snapshot
  has its own upstream pin in vendor/manifest.json (upstreams.blood.tag/commit,
  currently v0.0.28: vendor/patched was copied from that release and patched;
  it intentionally predates the 0.0.30 workspace toolchain). Refresh/check use
  the manifest's vendored upstream pin so the snapshot stays reproducible.

Environment:
  BLOOD_SOURCE         Default for --source.
  BLOOD_VENDOR_CACHE   Default for --cache-dir.
  BLOOD_SOURCE_URL     Override the Blood source tarball URL. Default:
                       https://github.com/anomalyco/blood/archive/refs/tags/v<version>.tar.gz
  BLOOD_OFFLINE=1      Refuse network downloads; use an explicit/local source or
                       an already populated cache.

Third-party packages are not downloaded automatically; they are pinned by
inventory hashes in vendor/third-party.sha256 and described in
vendor/manifest.json and vendor/VENDOR.md.
EOF
}

fail() {
  echo "refresh-vendor: $*" >&2
  exit 1
}

while (($#)); do
  case "$1" in
    --check)
      CHECK=1
      shift
      ;;
    --source)
      [[ $# -ge 2 ]] || fail "--source needs a directory path"
      SOURCE_DIR=$2
      shift 2
      ;;
    --source=*)
      SOURCE_DIR=${1#*=}
      shift
      ;;
    --cache-dir)
      [[ $# -ge 2 ]] || fail "--cache-dir needs a directory path"
      CACHE_DIR=$2
      shift 2
      ;;
    --cache-dir=*)
      CACHE_DIR=${1#*=}
      shift
      ;;
    --root)
      [[ $# -ge 2 ]] || fail "--root needs a directory path"
      ROOT=$2
      shift 2
      ;;
    --root=*)
      ROOT=${1#*=}
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      fail "unknown argument: $1 (try --help)"
      ;;
  esac
done

[[ -d "$ROOT" ]] || fail "repository root not found: $ROOT"
ROOT=$(CDPATH= cd -- "$ROOT" && pwd)

TMP_WORK=$(mktemp -d "${TMPDIR:-/tmp}/blood-vendor.XXXXXX")
cleanup() {
  rm -rf "$TMP_WORK"
}
trap cleanup EXIT

resolve_toolchain_version() {
  local raw=""
  if [[ -f "$ROOT/.blood-version" ]]; then
    raw=$(grep -v '^[[:space:]]*#' "$ROOT/.blood-version" | grep -v '^[[:space:]]*$' | head -n 1 || true)
  fi
  if [[ -z "$raw" && -f "$ROOT/workspace.blood" ]]; then
    raw=$(sed -n 's/.*toolchain:[[:space:]]*"\([^"]*\)".*/\1/p' "$ROOT/workspace.blood" | head -n 1 || true)
  fi
  if [[ -z "$raw" && -f "$ROOT/package.blood" ]]; then
    raw=$(sed -n 's/.*toolchain:[[:space:]]*"\([^"]*\)".*/\1/p' "$ROOT/package.blood" | head -n 1 || true)
  fi
  if [[ "$raw" =~ ([0-9]+\.[0-9]+\.[0-9]+) ]]; then
    printf '%s\n' "${BASH_REMATCH[1]}"
  fi
}

read_vendor_pin() {
  local manifest="$ROOT/vendor/manifest.json"
  [[ -f "$manifest" ]] || fail "missing vendored package manifest: vendor/manifest.json"
  local output
  if ! output=$(python3 - "$manifest" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as fh:
    manifest = json.load(fh)
blood = manifest.get("upstreams", {}).get("blood", {})
tag = blood.get("tag")
commit = blood.get("commit")
if not isinstance(tag, str) or not tag:
    raise SystemExit("manifest upstreams.blood.tag is missing")
if not isinstance(commit, str) or not commit:
    raise SystemExit("manifest upstreams.blood.commit is missing")
print(tag)
print(commit)
PY
  ); then
    fail "cannot read vendored Blood pin from vendor/manifest.json (need upstreams.blood.tag and upstreams.blood.commit)"
  fi
  VENDOR_TAG=$(printf '%s\n' "$output" | sed -n '1p')
  VENDOR_COMMIT=$(printf '%s\n' "$output" | sed -n '2p')
  if [[ ! "$VENDOR_TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    fail "invalid vendor upstream tag in vendor/manifest.json: $VENDOR_TAG"
  fi
  VENDOR_VERSION=${VENDOR_TAG#v}
  TOOLCHAIN_VERSION=$(resolve_toolchain_version)
}

resolve_source() {
  if [[ -n "$SOURCE_DIR" ]]; then
    [[ -d "$SOURCE_DIR" ]] || fail "Blood source directory not found: $SOURCE_DIR"
    SOURCE_DIR=$(CDPATH= cd -- "$SOURCE_DIR" && pwd)
    [[ -d "$SOURCE_DIR/pkg" ]] || fail "Blood source tree has no pkg/ directory: $SOURCE_DIR"
    printf '%s\n' "$SOURCE_DIR"
    return
  fi

  if [[ -d "$CACHE_DIR" ]]; then
    CACHE_DIR=$(CDPATH= cd -- "$CACHE_DIR" && pwd)
  fi
  local cached_tree="$CACHE_DIR/blood-$VENDOR_VERSION"
  if [[ -d "$cached_tree/pkg" ]]; then
    printf '%s\n' "$cached_tree"
    return
  fi

  local tarball="$CACHE_DIR/blood-src-$VENDOR_VERSION.tar.gz"
  if [[ ! -f "$tarball" ]]; then
    if [[ -n "${BLOOD_OFFLINE:-}" && "${BLOOD_OFFLINE}" != "0" ]]; then
      fail "Blood $VENDOR_VERSION source is not available locally (cache: $cached_tree); BLOOD_OFFLINE refuses download. Set --source/BLOOD_SOURCE or pre-populate $tarball"
    fi
    mkdir -p "$CACHE_DIR" || fail "cannot create cache directory: $CACHE_DIR"
    local url="${BLOOD_SOURCE_URL:-https://github.com/anomalyco/blood/archive/refs/tags/$VENDOR_TAG.tar.gz}"
    local dl
    dl=$(mktemp "$CACHE_DIR/.blood-src-$VENDOR_VERSION.XXXXXX")
    echo "refresh-vendor: downloading Blood $VENDOR_VERSION source from $url" >&2
    if ! curl -fsSL --retry 2 "$url" -o "$dl"; then
      rm -f "$dl"
      fail "failed to download Blood $VENDOR_VERSION source from $url; pass --source /path/to/blood or set BLOOD_SOURCE"
    fi
    mv "$dl" "$tarball"
  fi

  mkdir -p "$CACHE_DIR" || fail "cannot create cache directory: $CACHE_DIR"
  local extract_tmp
  extract_tmp=$(mktemp -d "$CACHE_DIR/.extract-$VENDOR_VERSION.XXXXXX")
  if ! tar -xzf "$tarball" -C "$extract_tmp" --strip-components=1 --wildcards '*/pkg/*' 2>/dev/null || [[ ! -d "$extract_tmp/pkg" ]]; then
    rm -rf "$extract_tmp"
    fail "could not extract pkg/ from cached source tarball: $tarball"
  fi
  if [[ -d "$cached_tree" ]]; then
    rm -rf "$extract_tmp"
  else
    mv "$extract_tmp" "$cached_tree" || {
      rm -rf "$extract_tmp"
      fail "could not populate source cache: $cached_tree"
    }
  fi
  printf '%s\n' "$cached_tree"
}

upstream_package_path() {
  case "$1" in
    ui) printf '%s\n' "pkg/ui" ;;
    ui-app) printf '%s\n' "pkg/ui/app" ;;
    ui.authority) printf '%s\n' "pkg/ui/authority" ;;
    ui.doc) printf '%s\n' "pkg/ui/doc" ;;
    ui.handoff) printf '%s\n' "pkg/ui/handoff" ;;
    ui.render_plan) printf '%s\n' "pkg/ui/render_plan" ;;
    ui.tokens) printf '%s\n' "pkg/ui/tokens" ;;
    *) fail "unknown first-party vendored package: $1" ;;
  esac
}

copy_package() {
  local pkg=$1 src=$2 dest=$3
  local rel
  rel=$(upstream_package_path "$pkg")
  local src_pkg="$src/$rel"
  [[ -d "$src_pkg" ]] || fail "Blood source tree lacks $rel: $src"
  rm -rf "$dest"
  mkdir -p "$dest"
  local excludes=(--exclude='*_tests.blood' --exclude='*_test.blood')
  if [[ "$pkg" == "ui" ]]; then
    local d
    for d in "${UI_EXCLUDED_DIRS[@]}"; do
      excludes+=("--exclude=./$d")
    done
  fi
  (cd "$src_pkg" && tar -cf - "${excludes[@]}" .) | tar -C "$dest" -xf -
}

apply_package_patches() {
  local pkg=$1 dest=$2
  local patch_dir="$ROOT/vendor/patches/blood-$pkg"
  local patches=()
  if [[ -d "$patch_dir" ]]; then
    local p
    while IFS= read -r p; do
      [[ -n "$p" ]] && patches+=("$p")
    done < <(find "$patch_dir" -maxdepth 1 -type f -name '*.patch' -print | LC_ALL=C sort)
  fi
  if [[ ${#patches[@]} -eq 0 ]]; then
    printf '0\n'
    return 0
  fi
  for p in "${patches[@]}"; do
    if ! patch -p1 --batch --forward --fuzz=0 --silent --no-backup-if-mismatch -d "$dest" < "$p"; then
      fail "failed to apply patch ${p#"$ROOT"/} to $pkg from Blood $VENDOR_VERSION; refresh the patch against the pinned source"
    fi
  done
  printf '%s\n' "${#patches[@]}"
}

build_expected_package() {
  local pkg=$1 dest=$2 src=$3
  copy_package "$pkg" "$src" "$dest"
  local count
  count=$(apply_package_patches "$pkg" "$dest")
  LAST_PATCH_COUNT=$count
}

check_third_party() {
  local inv="$ROOT/vendor/third-party.sha256"
  [[ -f "$inv" ]] || fail "missing third-party vendor inventory: vendor/third-party.sha256"
  local expected="$TMP_WORK/third-party-expected"
  local actual="$TMP_WORK/third-party-actual"
  sed -n 's/^[0-9a-f]\{64\}  //p' "$inv" | LC_ALL=C sort > "$expected"
  (
    cd "$ROOT"
    local dir
    for dir in "${THIRD_PARTY_DIRS[@]}"; do
      if [[ -d "$dir" ]]; then
        find "$dir" -type f -print
      fi
    done
  ) | LC_ALL=C sort > "$actual"

  if ! diff -u "$expected" "$actual" > "$TMP_WORK/third-party-files.diff"; then
    echo "FAIL: third-party vendor files do not match vendor/third-party.sha256" >&2
    echo "  expected (inventory) vs actual (vendor tree):" >&2
    sed -n '1,200p' "$TMP_WORK/third-party-files.diff" >&2
    echo "  restore the original files, or intentionally update vendor/manifest.json and regenerate vendor/third-party.sha256" >&2
    return 1
  fi

  if ! (cd "$ROOT" && sha256sum --quiet -c vendor/third-party.sha256) > "$TMP_WORK/third-party-sums.out" 2>&1; then
    echo "FAIL: third-party vendor file content changed from vendor/third-party.sha256" >&2
    sed -n '1,120p' "$TMP_WORK/third-party-sums.out" >&2
    echo "  restore the changed file(s), or intentionally update vendor/manifest.json and the local copies/inventory" >&2
    return 1
  fi
  return 0
}

verify_first_party() {
  local src=$1
  local expected_root="$TMP_WORK/expected"
  local failed=0
  local pkg
  mkdir -p "$expected_root"
  for pkg in "${FIRST_PARTY_DIRS[@]}"; do
    build_expected_package "$pkg" "$expected_root/$pkg" "$src"
    local actual="$ROOT/vendor/patched/$pkg"
    if [[ ! -d "$actual" ]]; then
      echo "FAIL: missing vendored package vendor/patched/$pkg (expected from Blood $VENDOR_VERSION + patches)" >&2
      failed=1
      continue
    fi
    if ! diff -ruN "$actual" "$expected_root/$pkg" > "$TMP_WORK/diff-$pkg"; then
      echo "FAIL: vendor/patched/$pkg differs from Blood $VENDOR_VERSION + local patches" >&2
      if [[ -d "$ROOT/vendor/patches/blood-$pkg" ]]; then
        echo "  restore with: scripts/refresh-vendor.sh --source \"$src\" (or update vendor/patches/blood-$pkg/*.patch)" >&2
      else
        echo "  restore with: scripts/refresh-vendor.sh --source \"$src\"" >&2
      fi
      sed -n '1,240p' "$TMP_WORK/diff-$pkg" >&2
      failed=1
    fi
  done

  if [[ -d "$ROOT/vendor/patched" ]]; then
    local expected_dirs="$TMP_WORK/patched-dirs-expected"
    local actual_dirs="$TMP_WORK/patched-dirs-actual"
    printf '%s\n' "${FIRST_PARTY_DIRS[@]}" | LC_ALL=C sort > "$expected_dirs"
    (cd "$ROOT" && find vendor/patched -mindepth 1 -maxdepth 1 -type d -printf '%f\n') | LC_ALL=C sort > "$actual_dirs"
    if ! diff -u "$expected_dirs" "$actual_dirs" > "$TMP_WORK/patched-dirs.diff"; then
      echo "FAIL: unexpected or missing directories under vendor/patched/" >&2
      sed -n '1,120p' "$TMP_WORK/patched-dirs.diff" >&2
      failed=1
    fi
  fi
  return "$failed"
}

read_vendor_pin
SRC=$(resolve_source)

if (( CHECK )); then
  status=0
  check_third_party || status=1
  verify_first_party "$SRC" || status=1
  if (( status != 0 )); then
    echo "refresh-vendor: vendor check failed" >&2
    exit 1
  fi
  note=""
  if [[ -n "$TOOLCHAIN_VERSION" && "$TOOLCHAIN_VERSION" != "$VENDOR_VERSION" ]]; then
    note=" (workspace toolchain pin $TOOLCHAIN_VERSION; vendored snapshot base $VENDOR_TAG)"
  fi
  echo "ok: vendor/patched matches Blood $VENDOR_VERSION + patches, and third-party inventory matches$note"
  exit 0
fi

# Refresh mode: never silently overwrite unexpected third-party drift.
if ! check_third_party; then
  echo "refresh-vendor: refusing to refresh while third-party vendor drift exists" >&2
  exit 1
fi

for pkg in "${FIRST_PARTY_DIRS[@]}"; do
  expected="$TMP_WORK/refresh-$pkg"
  build_expected_package "$pkg" "$expected" "$SRC"
  count=$LAST_PATCH_COUNT
  target="$ROOT/vendor/patched/$pkg"
  if [[ -d "$target" ]] && diff -rq "$target" "$expected" >/dev/null 2>&1; then
    echo "unchanged vendor/patched/$pkg (Blood $VENDOR_VERSION + $count patch(es))"
    continue
  fi
  rm -rf "$target"
  mv "$expected" "$target"
  echo "refreshed vendor/patched/$pkg from Blood $VENDOR_VERSION + $count patch(es)"
done

echo "done: refreshed first-party vendor packages from Blood $VENDOR_VERSION (source: $SRC)"
