#!/usr/bin/env bash
# Verify Blood Donor: version references, vendor integrity, then Blood check and tests.
set -euo pipefail
root="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$root"

echo "== Blood version references"
"$root/scripts/blood-version.sh" check
bash "$root/scripts/test-blood-version.sh"

echo "== Vendor integrity"
"$root/scripts/refresh-vendor.sh" --check
bash "$root/scripts/test-vendor.sh"

echo "== Lint policy and debt baseline"
node "$root/tools/blood-lint/cli.mjs"
node "$root/tools/blood-lint/cli.mjs" --debt
node --test "$root/tests/lint-policy.test.mjs"

echo "== Blood gates"
"$root/scripts/blood.sh" check
"$root/scripts/blood.sh" test

echo "== done"
