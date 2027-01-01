#!/usr/bin/env bash
# Report lint debt against tools/blood-lint/debt.json; fails when counts grow.
# Pass --update-debt after a reviewed debt change to refresh the baseline.
set -euo pipefail
root="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
exec node "$root/tools/blood-lint/cli.mjs" --debt "$@"
