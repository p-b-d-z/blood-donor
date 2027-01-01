# Blood Donor lint debt and policy review plan

Generated from `tools/blood-lint/debt.json` for Blood 0.0.30. Report with `bash scripts/lint-debt.sh`; refresh only after review with `bash scripts/lint-debt.sh --update-debt`.

## Current inventory

Total baseline: 0 findings (0 blocking, 0 waived, 0 advisory) for Blood 0.0.30.

Debt is cleared to zero. The 2027-01-01 debt pass removed the final six `swappable_str_params`
advisories by grouping ambiguous string parameters into named records (`manifest.TrustQuery`,
`s3.StsExchange`, `scan.SyncWalkDir`, `sync.TrashMove`, and `ui_draw.StatusTile`), and removed
`@derive(Copy)` from `ui_app.BackupLive` so the 72-byte snapshot moves instead of copying (it is
above the 64-byte `unmarked_copy` threshold, so no affine exception is needed). The previous
blocking-debt burn-down removed `silent_catch` (137), `empty_catch_swallow` (48), and
`unwired_export` (18); those waiver entries are gone from `policy.json`, so any regression fails
the blocking gate. Advisory cleanups (`needless_clone`, `clone_in_loop`, `unused_needs`,
`bool_param_flag`, `manual_for_else`, `unmarked_copy` and the other policy-listed style rules) are
also at zero. There are no active waivers and no flat allow entries (`blood-lint.json` stays
`{"allow": []}`).

The debt ratchet remains active with a zero baseline: any new blocking, waived, or advisory
finding makes `bash scripts/lint-debt.sh` fail with a positive delta for that rule (and the main
lint report notes the change), so new debt must be fixed or explicitly reviewed into policy and
`debt.json` with `bash scripts/lint-debt.sh --update-debt`. Cadence: quarterly and every Blood
toolchain upgrade; next debt pass 2027-02-28, policy review 2027-06-30 or next toolchain pin
review.

## Review cadence and triggers

- Review `tools/blood-lint/policy.json` on every Blood toolchain upgrade. Policy validation fails when `review.reviewed_for_version` does not match the canonical pin, when `review.review_by` is past, or when an advisory/waiver entry lacks justification metadata.
- Run the debt pass at least quarterly and after major feature merges. Keep `bash scripts/lint-debt.sh` in the validation gate as a ratchet so totals cannot grow silently.
- Do not re-enable or expand flat `allow` entries. New existing debt that must wait needs a justified waiver with reason, owner, priority, scope, `max_count` and review trigger; new style findings stay in the advisory lane and appear in the debt delta.
- Next policy review date: 2027-06-30, or immediately after the next Blood pin review. Next scheduled debt pass: 2027-02-28.
