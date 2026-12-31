#!/bin/sh
# Reproducible S3/R2/IAM/AssumeRole check against a local mock that verifies SigV4.
# Usage: scripts/e2e-mock-s3.sh [path-to-donor-cli]
set -eu
CLI="${1:-dist/donor-cli}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="$(mktemp -d /tmp/donor-s3.XXXXXX)"
python3 "$ROOT/scripts/mock_s3.py" 19000 19001 >"$T/mock.log" 2>&1 &
MOCK=$!
trap 'kill $MOCK 2>/dev/null || true; rm -rf "$T"' EXIT
sleep 1
run_kind() {
  KIND="$1"; shift
  D="$T/$KIND"; mkdir -p "$D/home/docs" "$D/restore"
  echo "hello $KIND" > "$D/home/docs/a.txt"
  # Large enough for several chunks and more than one 16-PUT upload wave.
  head -c 40000000 /dev/urandom > "$D/home/blob.bin"
  export DONOR_HOME="$D/state" DONOR_ACCESS_KEY=TESTACCESSKEY \
    DONOR_SECRET_KEY=TESTSECRETKEY0123456789abcdef DONOR_STS_ENDPOINT=http://127.0.0.1:19001
  "$CLI" init --name "box-$KIND" --local-data "$D/home" --remote-kind "$KIND" \
    --endpoint http://127.0.0.1:19000 --bucket test-bucket --region us-east-1 \
    --account-id acct123 --role-arn arn:aws:iam::123456789012:role/backup "$@" >/dev/null
  "$CLI" backup >/dev/null
  SNAP="$("$CLI" snapshots | grep -o 's_[0-9a-zA-Z_-]*' | head -1)"
  "$CLI" restore "$SNAP" --target "$D/restore" >/dev/null
  cmp "$D/home/docs/a.txt" "$D/restore/docs/a.txt"
  echo "ok: $KIND"
}
run_kind s3
run_kind r2
run_kind aws
run_kind aws-role
echo "all remote data kinds verified against SigV4-checking mock"
