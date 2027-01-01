# Live Cloudflare R2 test (UI under Xephyr + CLI)

Date: 2026-12-30. Remote Data: Cloudflare R2, bucket `blood-donor`, key prefix `test-laptop`.
The credentials came from the user's share link and were entered through the app's wizard (sealed
into the ML-KEM-768 vault). The Secret Access Key was never captured in any screenshot and no
credential is stored in this repository; the Access Key ID (an identifier, not the secret) is
visible in the Remote Data and settings fields of two screenshots.

Screenshots are in `screenshots/r2/`. (This run predates the per-path modes and manifest
approvals; **Make active** is now the Sync row's cog → **Use this version everywhere**, and the
machine-wide sync direction control was removed.)

## 1. Direct R2 connectivity probe (before the app)

- `ListBuckets` -> `AccessDenied` (the token is bucket-scoped), expected.
- `ListObjectsV2` on `blood-donor` -> ok, 0 objects.
- `HeadBucket` -> ok.
- `PutObject` / `GetObject` / `DeleteObject` of a probe object -> ok.

## 2. Setup through the native UI (Xephyr `:5`, `dist/donor`)

Fresh data directory, HOME = a test home (~742 KB across 5 files: text documents, a 700 KB
binary blob, pictures, caches, `node_modules`, `*.log`, `*.tmp`).

1. Wizard: Local Data -> Exclusions (added the 9 suggested presets) -> Preview
   (`01-wizard-sources.png`, `02-preview.png`).
2. Remote Data step: picked **Cloudflare R2**, entered Cloudflare account ID, bucket
   `blood-donor`, prefix `test-laptop`, Access Key ID, Secret Access Key
   (`03-r2-destination-filled.png` was captured before the secret was typed).
3. **Test connection** -> passed; **Finish setup** ->
   *"Setup complete. remote data is reachable. Your machine id is m_33c8b33992e2d0ff."*
   (`04-setup-complete.png`).

## 3. Backup (UI)

- First backup (`05-backup-r2.png`): snapshot `s_20261230-033703_4c88acfa`,
  5 files, 2 folders, 742.5 KB, **5 new chunks (684.8 KB)**, 0 reused, 1 compressed / 4 raw,
  **3212 ms**.
- Objects in R2 under `test-laptop/` after the first backup (verified with an independent
  boto3 listing): 7 objects, 704,709 bytes
  - 5 chunks under `chunks/<hh>/<blake3>` (700,014 B binary chunk + four small text chunks)
  - `machines/m_33c8b33992e2d0ff/manifest.json` (1,021 B)
  - `machines/m_33c8b33992e2d0ff/snapshots/s_20261230-033703_4c88acfa.json` (2,805 B)
- Second (incremental) backup (`05b-backup-incremental.png`): snapshot
  `s_20261230-033752_64694548`, **0 new chunks, 0 B uploaded**, 5 cached files, **693 ms**.
  The snapshot is listed from R2 in the "Snapshots in Remote Data" card.

## 4. Sync and promotion (UI)

- Enabled sync for `r2-home/Documents` (3 files); **Sync now** (`06-sync-r2.png`):
  pushed 3, pulled 0, **0 chunks uploaded** (chunks written by the backup were reused),
  774 ms, 0 conflicts. R2 manifest grew to 2,361 B with the sync entries.
- **Make active everywhere** (`07-promote-r2.png`): signed promoted records written to
  `test-laptop/sync/active.json` (2,193 B) for `Documents/debug.log`, `Documents/notes.txt`,
  `Documents/plan.md` (128-hex-char Ed25519 signatures verified on read). Row shows
  "active everywhere" + "syncing", notice: *"r2-home/Documents is now the active data set
  everywhere. Peers adopt it on their next sync."*

## 5. Restore from R2

- UI (`08-restore-r2.png`): Restore page listed the two snapshots from R2; restored the first
  snapshot to `/tmp/opencode/r2-restore`:
  *"Restored 5 file(s), 2 folder(s), 0 symlink(s) (742.5 KB) in 1624 ms"*, 5 chunks verified.
  SHA-256 of all 5 restored files matched the local files.
- CLI on the same state (`dist/donor-cli restore s_20261230-033703_4c88acfa --target ...`):
  5 files, 5 chunks, 742.5 KB, 970 ms, 5/5 SHA-256 match.

## 6. CLI verification against the same R2 state

```
$ donor-cli status
machine      m_33c8b33992e2d0ff (machine)
mode         backup · publishes backups
vault        present · data /tmp/opencode/r2-state
remote data  Cloudflare R2 blood-donor
sync paths   1 enabled, 1 active everywhere   (r2-home/Documents [active everywhere])

$ donor-cli check-remote-data
ok: remote data is reachable

$ donor-cli machines
m_33c8b33992e2d0ff  machine  self  ebd2:b2de:ba8d  snapshots=2

$ donor-cli sync
sync done  (388 ms)
  pushed 0, pulled 0 (0 B), deletions 0
  uploaded 0 chunks (0 B), dedup 0
  promoted datasets applied 0, conflicts 0
```

## 7. Vault and permissions check (and a fix)

- The R2 secret access key does not appear in `config.json` or `vault.json`; `vault.json` holds
  `ML-KEM-768 + HKDF-SHA256 + ChaCha20-Poly1305`, a 1,184-byte encapsulation key, a 1,088-byte
  KEM ciphertext and the sealed credentials blob.
- **Issue found by this test:** the secret files were created with mode 0644 by `write_atomic`.
  Fixed in `secure.blood` (`donor.secure.restrict_private` via `fchmod`): `device.key`,
  `machine.json` (Ed25519 seed) and `vault.json` are now created 0600, exported recovery kits
  are restricted to 0600, and existing loose files are repaired on read/unlock (`identity.load`,
  `vault.load_doc`, `vault.unlock`). Added `secure_tests.blood`; `package.blood` now declares
  `ffi: Ffi {}` solely for `fchmod`/`lstat`.
- Verified after the fix: a fresh `init` produces `device.key`, `vault.json`, `machine.json` at
  600 (config stays 644, it holds no secrets); the existing test state was repaired to 600 on
  the next CLI unlock; `check-remote-data` against R2 still returned ok.

## 8. Test data left in the bucket

`test-laptop/` holds 9 objects (~711 KB) from this run: 5 chunks, 2 snapshot documents, the
updated manifest and `sync/active.json`. Delete the `test-laptop/` prefix in the R2 dashboard
(or with any S3 tool) to remove it.

## Screenshots

| File | Shows |
|---|---|
| `screenshots/r2/01-wizard-sources.png` | Wizard step 1 (Local Data) |
| `screenshots/r2/02-preview.png` | Wizard preview: 5 files/2.2 KB included, 3 items excluded |
| `screenshots/r2/03-r2-destination-filled.png` | Cloudflare R2 selected; account ID, bucket, prefix, access key ID typed (secret empty) |
| `screenshots/r2/04-setup-complete.png` | "Setup complete. remote data is reachable." on the Backup page |
| `screenshots/r2/05-backup-r2.png` | First backup: 5 new chunks, 684.8 KB, 3212 ms, snapshot listed from R2 |
| `screenshots/r2/05b-backup-incremental.png` | Second backup: 0 new chunks, 693 ms, 5 cached files |
| `screenshots/r2/06-sync-r2.png` | Sync now: pushed 3, 0 chunks uploaded, 774 ms |
| `screenshots/r2/07-promote-r2.png` | "Make active everywhere" applied to `r2-home/Documents` |
| `screenshots/r2/08-restore-r2.png` | Restore from R2: 5 files, 742.5 KB, 1624 ms, 5 chunks verified |
| `screenshots/r2/09-settings-r2.png` | Settings: R2 Remote Data, ML-KEM-768 vault, stored key hint |
