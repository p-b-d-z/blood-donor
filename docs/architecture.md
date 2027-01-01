# Blood Donor architecture

Blood Donor is a single Blood package (`donor`) with a native desktop app (`donor.main`) and a
headless CLI (`donor.cli.main`) that share the same engines.

```
main.blood          UI entry: opens the window, loads Blood Mono + Blood Icons, runs the loop
ui_app.blood        App state, Msg, handle() actions, icon upload, font lookup
ui_draw.blood       Pure drawing: wizard, backup, sync, restore, settings
dispatch.blood      Store-aware entry points used by UI and CLI (local folder | S3 layer)
cli.blood           donor-cli: init, status, backup, sync, restore, trust, promote, kit, bench
benchrun.blood      End-to-end benchmark runner; benchmarks.blood holds `blood bench` cases
model.blood         Every persisted record (config, snapshot, manifest, sync, vault) + helpers
config.blood        <data_dir>/config.json load/save and policy helpers
identity.blood      machine id + Ed25519 signing key (<data_dir>/machine.json)
vault.blood         Post-quantum credential vault (ML-KEM-768 + HKDF + ChaCha20-Poly1305 + Argon2id)
kitpdf.blood        Recovery kit PDF (QR + BDK1 code + JSON attachment), parser and camera QR scan
secure.blood        Owner-only permissions for secret files/recovery kits, plus shared POSIX mode helpers
exclude.blood       Folder / file-glob / extension exclusion rules
scan.blood          Local Data walker + preview statistics (included/excluded by rule)
chunker.blood       FastCDC + fixed chunking, BLAKE3 ids, zstd framing, chunk wire format
upload.blood        Chunk uploader: Remote Data cache, chunk listing, compression, batched flush
store.blood         BlobStore service + layered Dir (local folder) backend
s3.blood            S3-compatible / R2 / AWS IAM / AWS AssumeRole BlobStore layer
manifest.blood      Signed manifests, snapshots and promoted datasets; store layout helpers
backup.blood        Backup engine (scan -> chunk -> upload -> sign snapshot -> update manifest)
restore.blood       Restore engine (verify snapshot -> fetch/verify chunks -> atomic writes)
sync.blood          Three-way path-scoped sync engine, conflict copies, promote/unpromote
state.blood         <data_dir>/state.json: scan cache, sync baselines, conflicts, chunk caches
schedule.blood      Pure schedule math: backup due/next, nightly local time, sync settle/pull/reconcile, backoff
watcher.blood       Linux inotify watcher over sync-enabled dirs (rearm on dir changes/overflow, polling fallback)
daemon.blood        Daemon loop, tick planner, singleton/operation locks, daemon-status.json
service.blood       systemd --user unit rendering and systemctl install/start/stop/status
icons.blood         Renders Blood Icons SVG rows to RGBA8 with pkg/svg
```

## On-disk state (`<data_dir>`, default `~/.local/share/blood-donor`)

| File | Purpose |
|---|---|
| `config.json` | local data, exclusions, remote data (no secrets), mode, sync policy, schedule (`backup`/`sync`), pinned keys, `apply_permissions` |
| `machine.json` | machine id (`m_` + 64 random bits), Ed25519 public key + seed (0600) |
| `device.key` | ML-KEM-768 decapsulation key for this machine, hex (0600) |
| `vault.json` | master-key envelopes + encrypted credentials blob (0600) |
| `state.json` | scan cache (size+mtime -> hash/chunks), sync baselines, conflict records, last-run times |
| `dashboard-cache.json` | last dashboard refresh keyed by the config JSON and `state.json` stamp: protected local data bytes, pending bytes, remote data bytes, conflicts and snapshots (invalidated by state changes) |
| `backup-progress.txt` / `backup-result.txt` / `backup-control.txt` | live backup worker pid/phase/bytes, final result, and pause/resume flag; a non-DONE progress file without a result is auto-resumed on the next launch |
| `daemon-status.json` | daemon pid/running, last/next backup and sync, watcher mode/dir count, errors/retries, sync fingerprints/pending settle, conflict count |
| `operation-status.json` | marker written by the holder of `.op.lock` (`kind`, `origin`, pid, start time), used for live UI status and clear "already running" messages; removed before unlock |
| `sync-history.json` | rolling log of the latest 100 added/changed synced files (newest first) with file key, timestamp, pushed/pulled/conflict action and byte size |
| `.daemon.lock`, `.op.lock` | `flock` sentinels: singleton daemon and serialized mutating operations |
| `manifest.json` | local copy of the signed manifest this machine publishes |
| `cache/<remote_data_id>.json` | chunk object keys known to exist in Remote Data |
| `trash/<stamp>/<root>/<path>` | files removed by sync (deletions are never hard-deleted) |
| `assets/BloodMono.ttf` | Blood Mono font (copied from `assets/` on first run if present) |
| `recovery-kit.pdf` | written by "Export recovery kit"; embedded `recovery-kit.json` payload |

The data directory is always excluded from scans, even when it lives inside `$HOME`, so the vault
and state never end up in a snapshot.

## Object store layout (prefix is handled by the layer; keys are relative)

```
machines/<machine_id>/manifest.json                  signed ManifestBody, rewritten on each publish
machines/<machine_id>/snapshots/<sid>.json           signed SnapshotBody root (v2 references segments)
machines/<machine_id>/snapshot-segments/<blake3>     content-addressed compressed entry segment (v2)
chunks/<first two hex>/<blake3 hex>                  self-describing chunk object
sync/active.json                                     signed promoted-dataset records (DesiredEntry)
```

The bucket is the hub for sync and off-site backup. A `LocalFolder` Remote Data store uses the same
layout in a directory, so a shared drive or mounted disk works without any bucket.

### Chunk object format

`DNRC` (4) · version `u8` (1) · codec `u8` (1: raw, 2: zstd) · raw length `u64 LE` (8) · payload.
The id is the BLAKE3 hash of the **uncompressed** bytes. zstd is used only when it stores fewer
bytes (`packed.len() + 8 < raw.len()`). The manifest stores `(hash, size)` per chunk so a restore
can verify both the decoded length and the hash before writing.

### Snapshots and manifests

- `SnapshotBody` = machine id, `SnapshotInfo` stats, local data, every directory/file/symlink entry,
  and the exclusion rules in force. A file entry holds its ordered `ChunkRef`s and
  `hash = BLAKE3(raw 32-byte chunk ids concatenated)`. Version 2 snapshots flush entries into
  immutable content-addressed segments (~2048 entries each, zstd-compressed) and sign a small
  root listing segment keys/hashes; legacy v1 inline-entry snapshots remain readable and
  verifiable. Restore streams segments one at a time, and file chunking reads bounded blocks
  (1 MiB) through a streaming FastCDC state machine instead of loading whole files into memory.
- `ManifestBody` = machine metadata, the newest 64 `SnapshotInfo` records, the latest
  `SyncEntry` for every send-capable sync path (tombstones included), the offered policy keys
  (`sync_catalog`) and Local Data mappings (`sync_roots`).
- Manifests, snapshots, and promoted-dataset records are signed with the machine's Ed25519 key
  over the JSON produced by `std.json.encode` at publish time. Readers capture the exact stored
  `body` (or record) bytes with `std.json.Cursor` and verify the signature over those bytes,
  rather than re-encoding the decoded structs. This keeps records signed by older builds valid
  when structs gain fields, and untouched promoted records are spliced back byte-for-byte when
  the active document is rewritten. Restore/sync verify the signature before use.

## Modes

There is no machine-wide sync direction anymore. Each path policy in `cfg.sync.policies` chooses
`ReceiveOnly`, `SendOnly` or `Bidirectional`; absence means **Not synced**. Machine mode only
sets capability:

| Mode | `backup_source` | Backups | Publishes sync / manifest | Receives sync / restores |
|---|---|---|---|---|
| Backup | true | yes | per-path policies (Send only / Bidirectional) | per-path policies (Receive only / Bidirectional) |
| Sync | true (publishes backups) | yes | per-path policies | per-path policies |
| Sync | false (sync-only client) | no | **no** | yes, advertised manifest filtered by approvals |
| Restore | false | no | **no** | yes |

`donor.model.can_publish` is false for Restore and Sync-only (no backup source) machines: they
never upload chunks or write a manifest. Publishing machines can still mix modes per folder/file,
including `ReceiveOnly` paths that pull authoritatively from the primary publisher while other
paths publish. `does_backups` decides whether the Backup tab and "Run backup now" exist, and gates
the first-run wizard: Backup and Sync-with-backup configure Local Data, exclusions and preview;
Sync-only and Restore skip straight from purpose to Remote Data.

Publishing machines publish `sync_catalog` (offered policy keys: Send only and Bidirectional
only), `sync_roots` (Local Data label -> path), and the file-level `sync` tree in their signed
manifest. `Not synced` and Receive-only paths are not offered. Receivers display that manifest
tree and choose `cfg.sync.approval`:

- `Automatic`: accept every advertised path immediately except explicitly ignored keys.
- `Manual`: accept only paths covered by `cfg.sync.approved`; approving a folder also accepts
  future descendants. `cfg.sync.ignored` overrides approved, and ignored items can be restored.
- `cfg.sync.approval_publisher` scopes approvals to the current primary publisher; switching
  primary publishers clears the old approval list unless the first observed publisher inherits
  migrated legacy approvals.

Legacy configs are migrated on load: `sync.enabled` keys become per-path policies on publishers
(using the old machine-wide direction as their mode) or approved paths on receivers, and the old
fields are omitted from newly saved configs. Receiver placement is either original paths
(default, preferring a matching Local Data label and otherwise the publisher's signed path) or
an alternate folder (`<alternate>/<root>/<path>`). Receive-only applies are authoritative: local
files replaced or deleted are moved under `<data_dir>/trash/<timestamp>/...` and timestamp folders
older than `sync.retention_days` are purged (`0` keeps them forever).

## Daemon and schedules

`donor.daemon` is a foreground process (`donor-cli daemon`) run by a `systemd --user` unit
(`donor.service`) written by `donor.service.unit_text`:
`Type=simple`, `ExecStart="<donor-cli>" daemon`, `Environment="DONOR_HOME=<data_dir>"`,
`Restart=on-failure`, `RestartSec=5`, `WantedBy=default.target`. The Settings page and
`donor-cli service install|uninstall|start|stop|restart|status` manage the unit. Logs go to
journald; no self-daemonizing or forking is used.

`donor.schedule` is pure math over `cfg.schedule`:

- Backup: `Manual` (off), `Continuous`/`Every` (`interval_minutes`, min 1), `Hourly` (60 min),
  `Nightly` at local `nightly_hour:nightly_minute`. A never-backed-up machine (`last_backup_at ==
  0`) is due immediately; otherwise a missed interval or nightly slot triggers one catch-up run.
- Sync: only when `donor.model.has_sync_paths(cfg)` (publishers with any policy, or receive-only
  machines with automatic or approved paths). `Manual` off; `Immediate` checks every
  `poll_secs` (default 5) and syncs a changed fingerprint after one poll interval of stability
  and pulls peers every poll; `Delayed` checks every `poll_secs`, requires `delay_secs` (default
  30) of stable fingerprint before syncing, and pulls peers at most every delay window. The first
  sync on a never-synced machine runs immediately. When the inotify watcher is active, a
  metadata rescan is also forced every `reconcile_secs` (default 60) as a safety net.
- The daemon tick computes a metadata fingerprint (`donor.scan.sync_fingerprint`) over only the
  send-capable (Send only / Bidirectional) paths, respecting exclusions and the internal data-dir
  skip. It tracks
  pending-change fingerprints/since timestamps in `daemon-status.json`; while local changes are
  settling, sync waits so a half-written file is not captured. After each successful sync the
  fingerprint is recomputed (a remote pull rewrites local files). Periodic pulls reconcile
  content edits that preserve size+mtime.
- `donor.watcher` uses Linux `inotify` (`std.sys.pal_watch_linux_*`) over the directories
  returned by `donor.scan.sync_dirs` (sync roots/ancestors/descendants minus exclusions/internal
  dir). Events only mark changes for early fingerprint checks; watcher file descriptors live in
  `DaemonRuntime` (inactive by default in tests/non-Linux). Directory create/delete/move and
  `IN_Q_OVERFLOW`/`IN_IGNORED` request a full watch re-arm on the next tick; if watches cannot be
  opened or none succeed, the daemon transparently falls back to metadata polling. The loop wake
  slice is 250 ms while watching, 1 s otherwise. `daemon-status.json` records the backend and
  watched-dir count.
- Failures retry with exponential backoff (30s doubling to 1h cap); status records error text and
  retry time. `SIGTERM`/`SIGINT` are caught via `std.sys.Signals` for a clean `running=false`
  status update.
- Concurrency: `try_acquire_daemon_lock` holds `.daemon.lock` for the daemon lifetime; every
  mutating `dispatch` entry point holds `.op.lock` through `std.sys.Fs.lock_path`, serializing
  daemon runs against manual UI/CLI runs so `state.json` and chunk caches are never written by
  two operations at once.
- Fresh configs (`config.default_config`) default to hourly backups and immediate sync; configs
  missing the `schedule` field (or `sync.reconcile_secs`) decode with defaults (backward
  compatible).

### Filesystem consistency

Linux has no VSS equivalent with app-aware writers. Filesystem snapshots (Btrfs, ZFS, LVM thin)
give point-in-time crash-consistent views, optionally paired with `fsfreeze`; applications with
caches need their own hooks (SQLite backup API, database backup commands). Donor currently reads
live files and relies on the sync settle window plus retries; optional snapshot/hook
support is future work.

## Credential vault (post-quantum)

- A random 256-bit **master key** encrypts `VaultSecrets` (Remote Data key pairs) as one
  ChaCha20-Poly1305 blob. Subkey = HKDF-SHA256(salt `"blood-donor secrets v1"`, ikm master, info
  `"blood-donor subkey v1"`). AAD = `"blood-donor vault v1"`.
- **Device envelope:** at first run a fresh **ML-KEM-768** (FIPS 203) key pair is generated. The
  decapsulation key is stored in `device.key`; the master key is wrapped by a fresh
  encapsulation: `ss = ML-KEM-768.Encaps(ek)`, `key = HKDF-SHA256(salt "blood-donor kem v1",
  ikm ss, info "blood-donor vault master key v1")`, `wrapped = ChaCha20-Poly1305(key, nonce, AAD,
  master)`. Unlock decapsulates `device_ct` with the device key and opens `wrapped`.
  The file is re-encapsulated (new KEM ciphertext and nonce) for every wrapped key.
- **Recovery envelope (optional):** `key = Argon2id(passphrase, 16-byte salt, 64 MiB, 3
  iterations, 1 lane, 32 bytes)`, wrapping the same master key. The passphrase is never stored.
- **Recovery kit:** `RecoveryKit` = passphrase envelope + the encrypted secrets blob + machine id
  + trusted keys. Export renders it with the vendored `bloodpdf` engine as a printable PDF cover
  sheet, a QR code and copyable `BDK1:` recovery code (zlib-compressed JSON, base64url), and
  embeds the JSON payload as the `recovery-kit.json` PDF attachment. The desktop app's
  **Import recovery kit** flow accepts a camera scan of the QR (ffmpeg capture + pure-Blood QR
  decode), the pasted recovery code, or manually entered kit fields. `donor-cli kit import
  FILE --passphrase P` accepts the PDF (embedded payload), a legacy JSON kit or a `BDK1:` code
  file. Import unwraps the master key on the new machine, verifies the secrets blob, generates a
  **new local ML-KEM-768 device key**, re-wraps the master key to it, and pins the kit's trusted
  keys. The old machine's device key is useless on the new machine and vice versa.
- Secrets are never written to `config.json`. `Shared`/random generation uses `std.sys.Random`
  (OS CSPRNG). Deferred zeroization uses `std.mem.volatile_zero`.
- **File permissions:** `device.key`, `machine.json`, `vault.json` and exported recovery kits are
  restricted to 0600 with `fchmod` (`secure.blood`; `package.blood` declares `ffi: Ffi {}` only
  for `fchmod`/`lstat`). `identity.load`, `vault.load_doc` and `vault.unlock` repair files from
  older installs that were created with looser bits. `config.json` stays 0644 because it holds
  no secrets.

Caveats: Blood 0.0.30's `std.crypto`, BLAKE3 binding and TLS are labelled unaudited pre-alpha, and
the `ml_kem` package is self-described as unaudited. The device key file is protected by
filesystem permissions (0600, verified in `secure_tests.blood` and against a live R2 install),
not by a TPM or OS keyring. This is a solid design for a pre-alpha stack, not a production-grade
secrets store.

## Remote Data

| Kind | Endpoint | Region | Credentials |
|---|---|---|---|
| `S3Compatible` | required (`https://host[:port]`) | config (default us-east-1) | vault key pair (+ optional session token) |
| `CloudflareR2` | `https://<account_id>.r2.cloudflarestorage.com` (overridable) | `auto` | vault key pair |
| `AwsIam` | `https://s3.<region>.amazonaws.com` (overridable) | config | vault key pair, or `AWS_ACCESS_KEY_ID` / `AWS_SECRET_ACCESS_KEY` / `AWS_SESSION_TOKEN` |
| `AwsAssumeRole` | S3 endpoint as above | config | base key pair (vault or env) -> STS `AssumeRole` (role ARN, session name, optional external id) -> temporary credentials |
| `LocalFolder` | — | — | folder path in `prefix` (or `endpoint`) |

Requests are signed with SigV4 through the `aws` package's typed S3 request builders
(`s3_put_object_request`, `s3_get_object_request`, `s3_head_object_request`,
`s3_delete_object_request`, `s3_list_objects_v2_request`) and sent with `http.Client`. The
`http.Client.Reactor` uses fail-closed defaults (HTTPS + public addresses only) unless the
Remote Data endpoint is loopback/cleartext, which is allowed only for local emulators and tests.
`scripts/mock_s3.py` is a mock S3 + STS server that verifies SigV4 on every request;
`scripts/e2e-mock-s3.sh` runs backup/restore for all four S3 kinds against it.

## Backup pipeline

1. **Scan** (`scan.blood`): all Local Data is walked with `lstat` (symlinks are recorded, not
   followed). Folder rules prune whole subtrees; file/extension rules remove files; Donor's own
   data directory is skipped silently. The preview reports included counts/size, excluded
   counts/size and a drillable folder hierarchy with folder-size list and pie chart.
2. **Scan cache** (`state.blood`): files whose `(size, mtime_ns)` match the cached record reuse
   their chunk list and hash without reading the file. This makes a no-change backup take
   sub-millisecond CPU time.
   Changed files are read in bounded 1 MiB blocks and chunked incrementally, so peak memory is
   `O(read block + cdc_max)` rather than the file size.
3. **Chunk + hash + compress**: changed files are read once, split with FastCDC (or fixed size),
   each chunk gets a BLAKE3 id; only chunks not already known in the Remote Data cache (or queued
   in this run) are compressed and framed. On a fresh chunk cache the uploader lists the
   Remote Data's `chunks/` keys once, so an existing bucket is reused instead of re-uploaded.
4. **Upload**: chunks are PUT batch-by-batch (flush at 32 MiB or 512 objects) via the `BlobStore`
   service; the S3 layer sends PUTs in waves of up to 16 concurrently with
   `http.Client.execute_all` and retries transient network/server failures. Sending small waves
   keeps each request's connect deadline from starting while it is still queued. The
   Remote Data chunk cache is saved with `complete = true` at the end, so later runs skip the
   chunk listing.
5. **Snapshot**: a `SnapshotBody` is signed and written; the manifest body (reusing the local
   manifest so sync entries and older snapshot summaries are kept) gets the new `SnapshotInfo`,
   `seq += 1`, is signed, written, and cached locally.

## Sync engine

Each policy in `cfg.sync.policies` (`"<root>/<path>"`, where a folder key covers its subtree and
`"<root>/."` covers all Local Data under that label) chooses `ReceiveOnly`, `SendOnly` or
`Bidirectional`; the most specific matching policy wins. `Bidirectional` publishes local changes
and pulls peer changes with conflict copies; `SendOnly` publishes only; `ReceiveOnly` applies the
primary publisher's updates authoritatively and never publishes. Every publishing machine writes
its latest revision per send-capable file, directory metadata entry, or symlink into its signed
manifest as a `SyncEntry`, plus its offered policy keys in `sync_catalog` and Local Data roots in
`sync_roots`:

- `hash` is the file content id, for directories `""`, or for symlinks
  `BLAKE3("symlink:" + target)`.
- `deleted` is a tombstone after a local deletion (directories are never tombstoned; they are
  created and mode-synced only).
- `mode` is the normalized rwx mode (`mode & 0o777`; symlinks carry `0`, which means unknown and
  matches any mode). setuid/setgid/sticky bits are stripped.
- `origin_machine` / `origin_rev` name the machine and its sequence that produced the revision.
  Mirrors on other machines keep these unchanged.
- `has_based_on`, `based_on_hash`, `based_on_deleted`, `based_on_mode` record the state the
  publisher changed away from (its common baseline, or what it had published when it had no
  baseline yet). This is how a peer distinguishes a clean fast-forward from a true conflict
  without a shared clock.
- `rev` is the manifest sequence of the machine whose manifest carries the entry.

Each machine keeps, per key, a `SyncBase`: the common baseline (`has_base`, `base_hash`,
`base_deleted`, `base_mode`, `base_at`) and what it last published (`has_published`,
`local_hash`, `local_deleted`, `local_mode`, `rev`, and the `based_on` of that publication).
State comparison is over `(deleted, hash, normalized mode)`, with mode `0` acting as an unknown
wildcard so older baselines and opt-out machines (`apply_permissions=false`) neither cause chmod
storms nor publish mode changes. Directory mode changes propagate through the same baseline logic
but are not counted as file pushes/pulls and do not create conflict copies; directory modes are
applied deepest-first after all files are written so restrictive parents never block child
creation.

A sync run:

1. Applies **promoted datasets** (`sync/active.json`) for Bidirectional paths: each
   `DesiredEntry` is verified with the promoting machine's pinned key. If the local baseline is
   older than `set_at` (`base_at < set_at`), the promoted state is applied; a differing local file
   is first saved as a conflict copy and the local file is overwritten. This makes **Use this
   version everywhere** / `promote` a one-shot convergence; later edits flow normally.
2. **Publishes** local changes (publishers only): every send-capable path whose current state
   differs from what this machine last published becomes a new `SyncEntry` with a fresh sequence,
   origin and `based_on`; chunks of changed files are uploaded first. Paths that are no longer
   send-capable (Not synced or Receive only) are removed from the manifest and their published
   baselines are dropped as appropriate.
3. **Pulls** every other machine's manifest with `machines/` listing: a manifest must have a valid
   signature and its machine key must be this machine (never for peers) or pinned in
   `trusted_keys`. Receive-only machines' manifests are ignored. Only Bidirectional remote entries
   are pulled here (Send-only is skipped). Per remote entry:
   - both sides equal -> record the common baseline, clear conflict;
   - the entry is our own earlier revision mirrored back (`origin == self && origin_rev <= rev`)
     -> skip;
   - equal to what we last published, or equal to the `based_on` of our last publication (an
     ancestor we already moved past) -> skip;
   - **clean apply** when the remote change was built on our current local state
     (`r.based_on == local`) or we haven't changed since the shared baseline, or it is a brand
     new remote file and we never had it -> apply (file/symlink written atomically, or deletion
     moves the local file to `trash/`; a content-identical mode-only change just chmods the
     existing file, and files are staged with their final mode before data is written), update
     the baseline, and if we publish, mirror the entry into our manifest (origin/based_on
     preserved) so all peers see one agreed value;
   - local deleted vs remote live -> resurrect the remote file (work is never lost) and report a
     conflict; if we publish, mirror it;
   - otherwise **conflict**: keep the local file; if the remote content differs (not a
     mode-only difference) and is live, write it beside the local one as
     `<name>.conflict-<machine6>-<hash8>` with the remote mode applied; record a `Conflict`
     (including both modes) in `state.json` so the same pair is not re-copied on every run. A
     remote deletion against a locally edited file keeps the local file and records a conflict.
     Mode-only divergence keeps the local mode, records the conflict, and writes no copy.
4. Publishes the manifest if anything changed, saves state and baselines.

Concurrent edits in Bidirectional paths never overwrite each other: each side keeps its file and
gains the other side's version as a conflict copy. Resolving means editing the file (or using
**Use this version everywhere** / `promote`), after which baselines converge. Conflict copies are
ordinary files under synced folders, so they replicate too (and a folder promotion includes them).

Per-path Receive-only pulls happen in two forms: on a receive-only machine (Sync-only or Restore)
the sync run skips publishing entirely, fetches the primary trusted publisher's manifest
(`sync.primary_machine_id`, or the single/first trusted publisher when unset), filters its
entries through `cfg.sync.approval` / `approved` / `ignored`, and mirrors them authoritatively
into the placement target. On a publishing machine with a Receive-only policy, the same
authoritative pull runs for those paths from the primary publisher while other paths publish
normally. Unchanged cached files are skipped; replaced/deleted local files are moved into
`trash/` before writing or removing, and old trash folders are purged by retention.

### Trust model

Bucket authentication is the outer gate. Inside it, every manifest, snapshot and promoted entry
is signed. A peer's key is only accepted after it is pinned (`trusted_keys`, set by
`donor-cli trust`, the Restore page's "Trust key" button after showing the fingerprint, or a
recovery kit import). A manifest with a bad signature is never used. This means a machine with
the bucket credentials alone cannot make another machine restore attacker-chosen data until the
user pins its key.

## Restore

`dispatch.restore` fetches the machine manifest, checks its signature and trust, fetches the
snapshot, verifies the snapshot signature against the manifest's Ed25519 key and the machine id,
then walks the entries: directories are created (and their stored modes collected for a
deepest-first pass after children exist), symlinks recreated (never chmodded), files fetched chunk
by chunk, each chunk decoded and checked against its BLAKE3 id and recorded size, and the whole
file checked against its file hash, then written atomically with the stored rwx mode staged on
the temp file before any data is written (setuid/setgid/sticky stripped; `permissions=false`
keeps OS defaults). Existing files are only replaced when "Overwrite existing files" is enabled.
Options filter by Local Data label, by a path prefix inside the Local Data, whether the Local Data
label stays as a folder (`with-root`), and whether permissions are preserved (`permissions` /
CLI `--no-permissions`). Ownership, ACLs, xattrs and mtime are not restored.

## UI

`main.blood` provides `ui.WindowHost`, `std.sys.Host`, `std.tasks.PoolTasks`, `http.DnsLookup`
at the root so the inline `on` closure passed to `ui.Window.run_with` can call host services
through `donor.ui_app.handle`. The window is opened first so Blood Mono can be registered in the
app font slot (`ui.FACE_USER`) and the Blood Icons can be rasterized (`pkg/svg`) and uploaded as
images before the loop starts. On Linux only `FACE_USER` and above accept app fonts, so every
text style uses that slot. `donor.icons` builds standalone SVG from `blood_icons.line(row)` (the
dry outline of the Blood Icons artwork), rasterizes it at 40×40 for 2× sharpness, and the app
draws it at 13–34 pt.

All operations triggered from the UI run synchronously inside `handle`; the frame after the
action shows the result. Scanning and backups of very large trees therefore pause the window
while they run (see Limitations). The startup dashboard refresh is the exception: `main` posts
`Msg.StartupRefresh` before the loop, the UI loads `dashboard-cache.json` (matched by config) so
the first frame paints cached protected/pending sizes immediately, and reuses it without spawning
a refresh while it is fresh (5 minutes). Otherwise it spawns a detached `donor-cli startup-refresh`
worker, and a 75 ms UI timer polls its JSON result (`startup-refresh.json`, matched by token,
current config, dashboard epoch and `state.json` stamp). Backup/sync state changes invalidate the
dashboard cache and discard in-flight refresh results; a running backup also skips startup refresh
so stale pre-backup numbers cannot overwrite live progress. Protected data is Local Data bytes covered
by the last completed snapshot (Local Data total minus pending), not Remote Data object bytes.
`donor.refreshjob`
owns the result schema, cache and computation shared by the worker and UI. A backup worker runs
detached with progress files; closing the app leaves it running (and unpauses it), while the next
launch auto-adopts a live worker or restarts an interrupted backup from its saved progress marker.
