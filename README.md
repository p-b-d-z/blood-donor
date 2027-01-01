# Blood Donor

[![Written in Blood](https://shieldcn.dev/badge/written%20in-Blood-DC1F3A.svg?logo=blood&logoColor=fff&variant=branded)](https://blood-lang.org)

A Blood-native Linux app for backing up a home directory, syncing chosen folders and files
between your machines, and restoring signed snapshots from any trusted machine — all through a
bucket (S3-compatible, Cloudflare R2, AWS S3 IAM or assumed role), a local folder, or both.

Built with [Blood](https://github.com/anomalyco/blood) 0.0.30. The desktop UI uses Blood's native
GPU UI (`pkg/ui`), [Blood Mono](https://bloodcode.dev/mono/) for all text, and 34 icon images rendered
from the [Blood Icons](https://bloodcode.dev/icons/) set. The same engines power a headless CLI.

> **Blood 0.0.30 is early pre-alpha.** Blood's `std.crypto`, BLAKE3 binding and TLS are labelled
> unaudited, and the `ml_kem` package is unaudited too. Don't rely on this as the only copy of
> data you cannot lose yet. See [Security notes](#security-notes).

![Backup page](screenshots/backup.png)

## Features

- **First-run wizard** starts with the machine's purpose (Backup, Sync or Restore). Backup and
  sync-with-backup then walk Local Data -> Exclusions -> Preview -> Remote Data; sync-only and
  restore skip the Local Data/exclusion/preview gates and only ask where data/snapshots go.
- **Preview before the first backup**: files/size included, items/size excluded, and a clickable
  ncdu-style folder-size breakdown with a pie chart of the top folders; clicking a folder, bar,
  slice, or legend row drills into that path.
- **Exclusions** by folder (whole subtree), file (name or glob) or extension, with suggested
  presets and per-rule on/off switches.
- **Remote Data**: S3-compatible (endpoint + bucket + key pair), Cloudflare R2 (account ID +
  key pair), AWS S3 with IAM keys (or `AWS_*` env vars), AWS S3 assuming a role through STS, and
  a local folder. Local Data is what this machine backs up and syncs; Remote Data is the shared
  store it talks to.
- **Post-quantum credential vault**: a random master key encrypted with ChaCha20-Poly1305 wraps
  the Remote Data credentials; that master key is wrapped by **ML-KEM-768** (FIPS 203) to this
  machine's device key, and optionally by an **Argon2id** passphrase envelope for recovery kits.
  Secrets never appear in `config.json`.
- **Fast, incremental, deduplicated backups**: content-defined (FastCDC) or fixed chunking,
  BLAKE3 content ids, zstd compression, a size+mtime scan cache, Remote Data chunk cache and
  batched uploads. Defaults were chosen from benchmarks (see [docs/benchmarks.md](docs/benchmarks.md)).
- **Signed manifests and snapshots** (Ed25519), a machine ID generated at first run, and pinned
  peer keys. Any machine with Remote Data access and a pinned key can restore any snapshot.
- **Per-path sync modes** for one or more machines: each folder or file is **Not synced**,
  **Receive only**, **Send only** or **Bidirectional sync**. Concurrent edits never overwrite
  each other — the local file stays and the remote version is saved as
  `<name>.conflict-<machine>-<hash>`. Deletions move to Donor's trash.
- **Manifest-based receiver approvals**: sync-only/restore machines browse the primary
  publisher's signed file manifest and choose **Sync all new files/folders immediately** or
  **Require file/folder approval**. Approving a folder also accepts future descendants; items can
  be ignored and restored later.
- **Rolling sync history** on the Sync page: paginated newest-first list of files that were added
  or changed by sync, with the file name, pushed/pulled/conflict action, timestamp and size
  (latest 100 changes kept in `sync-history.json`).
- **Live operation status**: while a backup, sync, promote or restore runs (manual or daemon),
  `operation-status.json` records what is running, whether it came from the background daemon,
  its pid and start time. The Sync and Automation pages show a progress banner and disable
  conflicting actions; refused runs name the active operation and elapsed time instead of a raw
  lock error.
- **Path options** (cog on a row): one-time **Use this version everywhere** (`promote`) publishes
  the current local content as the dataset every other machine adopts on its next sync, keeping
  any differing local work as a conflict copy; **Withdraw published version** removes it.
- **Three machine modes**: Backup, Sync (with an optional "also publish backups" switch) and
  Restore (receive-only: pulls synced data and restores, never uploads or publishes).
- **Hands-off daemon**: a `systemd --user` service (`donor.service`) runs scheduled backups
  (manual/continuous/every-N-minutes/hourly/nightly) and automatic sync (manual/immediate/delayed
  with a settle window), with catch-up after sleep/startup, exponential failure backoff, and a
  persisted status file for the UI and CLI. On Linux sync changes are detected with an inotify
  watcher (falling back to metadata polling + periodic reconcile), with remote pulls and
  directory re-arming on new/removed subtrees/overflow. Install/uninstall/start/stop are managed
  from the Settings page or `donor-cli service`.
- **Headless CLI** (`donor-cli`) for setup, daemon/service management, scheduled backups, sync,
  restore, trust, recovery kits and benchmarks.

| Wizard preview | Sync |
|---|---|
| ![Preview](screenshots/preview.png) | ![Sync](screenshots/sync.png) |
| **Restore** | **Settings** |
| ![Restore](screenshots/restore.png) | ![Settings](screenshots/settings.png) |

## Build

### Development environment (reproducible setup)

The development and test environment is Ubuntu 24.04 (x86-64) with:

- Blood 0.0.30 (pinned)
- Clang/LLVM 21.1.8 (Clang 16+ is required; LLVM 21 is what the workstation uses)
- `wgpu-native` v29.0.1.1 (the Blood UI GPU backend)
- FFmpeg 8.1 shared build (optional; `ffmpeg` on `PATH` is used for camera QR scanning)
- Wayland, XCB, xkbcommon, FreeType, HarfBuzz, Fontconfig, FriBidi, GLib, Cairo, libpng, zlib,
  ICU, libexif, GLU, D-Bus, FFmpeg and Vulkan runtime/development packages (see Blood's
  `pkg/ui/README.md`)

The repository wrappers locate the toolchain automatically: `scripts/blood.sh` resolves
Blood from `$BLOOD`, `PATH`, `~/.blood/bin/blood`, then `~/.blood/default/blood` (a symlink
to the active toolchain), and resolves `BLOOD_CC` from `$BLOOD_CC`, `scripts/blood-clang`,
`clang` on `PATH`, then `~/.local/llvm-18`. `scripts/blood-clang` prefers a local sysroot at
`/tmp/opencode/sysroot`, then `clang` on `PATH`, then `~/.local/llvm-18`. It passes
`/tmp/opencode/include` to the native icon/tray build when present.

1. Install Blood 0.0.30:

```sh
curl -fsSL https://blood-lang.org/install.sh | sh -s -- --version 0.0.30
export PATH="$HOME/.blood/bin:$PATH"
blood --version            # blood 0.0.30 ...
```

2. Install the Ubuntu 24.04 native packages:

```sh
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential clang git curl unzip xz-utils pkg-config python3 \
  libvulkan1 mesa-vulkan-drivers \
  libwayland-dev libxcb1-dev libxcb-keysyms1-dev libxcb-render0-dev \
  libxcb-shape0-dev libxcb-shm0-dev libxcb-xfixes0-dev \
  libxkbcommon-dev libxkbcommon-x11-dev libdbus-1-dev \
  libfreetype-dev libharfbuzz-dev libfontconfig-dev libfribidi-dev \
  libglib2.0-dev libcairo2-dev libpng-dev zlib1g-dev libicu-dev libexif-dev \
  libglu1-mesa-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev \
  libpcre2-dev libbz2-dev libbrotli-dev libpixman-1-dev
```

The workstation runs without root and keeps the same Ubuntu packages plus LLVM 21 under
`/tmp/opencode/sysroot`; to reproduce that layout, unpack the `.deb` files into it instead:

```sh
mkdir -p /tmp/opencode/sysroot /tmp/opencode/debs
# Download the packages listed above plus the LLVM 21/clang-21 packages into debs/,
# then:
for deb in /tmp/opencode/debs/*.deb; do
  dpkg-deb -x "$deb" /tmp/opencode/sysroot
done
mkdir -p /tmp/opencode/include
cp -a /tmp/opencode/sysroot/usr/include/. /tmp/opencode/include/
```

3. Install `wgpu-native` v29.0.1.1:

```sh
mkdir -p "$HOME/.local/opt/wgpu-29"
curl -fsSL -o /tmp/wgpu.zip \
  https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-linux-x86_64-release.zip
unzip -qo /tmp/wgpu.zip -d "$HOME/.local/opt/wgpu-29"
```

4. Optional FFmpeg 8.1 shared build (or use the distro `ffmpeg` package):

```sh
mkdir -p /tmp/opencode/ffmpeg8
curl -fsSL \
  https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-linux64-gpl-shared-8.1.tar.xz \
  | tar -xJ --strip-components=1 -C /tmp/opencode/ffmpeg8
export PATH="/tmp/opencode/ffmpeg8/bin:$PATH"
```

5. Export the paths used by the wrappers (add to your shell profile if you like):

```sh
export PATH="$HOME/.blood/bin:$PATH"
export SYSROOT=/tmp/opencode/sysroot
export WGPU_HOME="$HOME/.local/opt/wgpu-29"
export CPATH="$SYSROOT/usr/include:$SYSROOT/usr/include/x86_64-linux-gnu:$SYSROOT/usr/include/fribidi:$SYSROOT/usr/include/freetype2:$SYSROOT/usr/include/harfbuzz:$SYSROOT/usr/include/glib-2.0:$SYSROOT/usr/lib/x86_64-linux-gnu/glib-2.0/include:$WGPU_HOME/include:/tmp/opencode/include${CPATH:+:$CPATH}"
export LIBRARY_PATH="$WGPU_HOME/lib:$SYSROOT/usr/lib/x86_64-linux-gnu${LIBRARY_PATH:+:$LIBRARY_PATH}"
export LD_LIBRARY_PATH="$WGPU_HOME/lib:/tmp/opencode/ffmpeg8/lib:$SYSROOT/usr/lib/llvm-21/lib:$SYSROOT/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PKG_CONFIG_PATH="$SYSROOT/usr/lib/x86_64-linux-gnu/pkgconfig:$SYSROOT/usr/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
```

Then build, check and test:

```sh
scripts/build.sh            # -> dist/donor (desktop) and dist/donor-cli (headless)
scripts/install.sh          # optional: ~/.local/bin + Blood Mono assets + desktop icon/launcher
scripts/install-desktop.sh  # optional: install icon theme, launcher and binary icon for dist/donor
./scripts/blood.sh check
./scripts/blood.sh test     # unit and integration tests: chunker, vault, backup/restore, sync, daemon, UI, secure files
./scripts/blood.sh bench    # micro-benchmarks
scripts/e2e-mock-s3.sh dist/donor-cli   # optional: S3/R2/IAM/AssumeRole against the SigV4-checking mock
```

`scripts/build.sh` builds through `scripts/blood.sh`. When the prepared full-UI wrapper at
`/tmp/opencode/bin/blood-clang` is present it uses that; otherwise Clang is resolved by
`scripts/blood.sh` (`$BLOOD_CC`, `scripts/blood-clang`, `PATH`, then `~/.local/llvm-18`). Set
`BLOOD` or `BLOOD_CC` to override the toolchain or C compiler.

Blood version references are managed from the `workspace.blood` `toolchain` pin:
`./scripts/blood-version.sh show|check|sync` (and `set X.Y.Z` to bump the pin). `sync`
refreshes `package.lock` with official `blood pkg update`; `./scripts/verify.sh` runs the
version check, its script tests, vendor integrity checks and tests, `blood check` and `blood test`.
Lint uses `node tools/blood-lint/cli.mjs` (`tools/blood-lint/policy.json` and `debt.json`):
blocking correctness, dead code and custom anti-slop findings fail the gate, and style/API-shape
rules report in the advisory lane. Lint debt is at zero (0 blocking, 0 waived, 0 advisory, no
waivers and `blood-lint.json` `allow: []`), while the debt ratchet remains active: any new
blocking, waived or advisory finding fails `bash scripts/lint-debt.sh` until fixed or explicitly
reviewed into the baseline (`--update-debt`). Any future tolerated debt would need a justified
waiver with `max_count` and review metadata. Review policy and waiver entries on every Blood
toolchain upgrade; see [`tools/blood-lint/README.md`](tools/blood-lint/README.md) and
[`docs/LINT_DEBT.md`](docs/LINT_DEBT.md) for the policy model and scheduled debt pass.
Vendored packages are documented in [`vendor/VENDOR.md`](vendor/VENDOR.md) and
[`vendor/manifest.json`](vendor/manifest.json); `./scripts/refresh-vendor.sh --check` verifies
`vendor/patched/` against pinned Blood v0.0.28 source + explicit `vendor/patches/` and checks
third-party packages against `vendor/third-party.sha256`.

The app looks for Blood Mono in `$DONOR_FONT`, `<data_dir>/assets/BloodMono.ttf`, or copies it
from `assets/BloodMono.ttf` relative to the working directory on first run. The icon and font
licences are in `assets/`.

Desktop icon and tray integration: `scripts/install-desktop.sh [path-to-donor]` installs the
generated hicolor PNG/SVG icon set and a `blood-donor.desktop` launcher under `~/.local/share`
(or `$XDG_DATA_HOME`), and sets a GVfs `metadata::custom-icon` on the executable (and its sibling
`donor-cli`) when `gio` is available. The running window sets X11 `_NET_WM_ICON` from the same
embedded icon, and a StatusNotifierItem tray icon (live status line, Show Blood Donor, Backup,
Sync, Restore, Settings and Quit) is registered on the session bus. Closing the window hides it
to the tray; the sidebar has Hide to tray and Quit actions. On Wayland, where GNOME does not
provide server-side window decorations, the app draws its own client-side titlebar with drag,
minimize, maximize/restore and close controls. A bare ELF binary has no portable embedded
file-manager icon, so the launcher and icon-theme files are what desktop panels and file managers
use.

## Use

### Desktop app

```sh
dist/donor
```

First run opens the wizard with **Purpose -> (conditional setup) -> Remote Data**. The purpose step
comes first and chooses **Backup**, **Sync** (with an optional "also publish backups" switch) or
**Restore**:

- **Backup** and **Sync + backups**: **Local Data -> Exclusions -> Preview -> Remote Data**, where
  the last step asks *Where should snapshots live?*
- **Sync only**: skips Local Data, exclusions and preview. Its Remote Data step asks *Where should
  the data go?* (original location or alternate location) and *Where are the snapshots stored?*
- **Restore**: skips backup setup and asks *Where are the snapshots stored?*

Progress is saved as each step is edited, so closing and reopening resumes at the same step;
credentials and passphrases are never written to `config.json`. Finishing creates the machine
identity, seals credentials in the vault and opens the main window with up to four pages:

- **Backup** (only for machines that publish backups) — run a backup now (closing the app leaves it running and
  reopens back into it, or auto-resumes an interrupted run), see the most recent report, cached
  protected/pending data sizes and snapshot history.
- **Sync** — publishing machines browse their Local Data folders and choose a mode per folder or
  file (`Not synced`, `Receive only`, `Send only`, `Bidirectional sync`). The cog on a send-capable
  row opens path options for one-time publish-as-current actions. Sync-only clients see the file
  manifest shared by the primary publisher and either sync new files/folders immediately or
  approve/ignore them; approving a folder covers future descendants.
- **Restore** — pick a machine (pin an untrusted key after comparing its fingerprint), pick a
  snapshot, browse to a target folder, choose options, and restore.
- **Settings** — machine mode and incoming-sync placement/retention/primary publisher
  controls, automation card for the daemon (service status/install/start/stop, backup schedule,
  sync frequency/timing, last/next run), Local Data, exclusions, Remote Data editor with
  *Save Remote Data* / *Test connection*, recovery passphrase (set/clear), **Export recovery
  kit** and **Import recovery kit** (camera QR, code paste or manual fields), plus pinned keys.

### Headless CLI (`donor-cli`)

```sh
# First-run setup without the UI (credentials come from env and go into the vault)
DONOR_ACCESS_KEY=... DONOR_SECRET_KEY=... \
  donor-cli init --name laptop --local-data "$HOME" \
    --exclude folder:.cache --exclude 'file:*.log' --exclude ext:iso \
    --remote-kind r2 --account-id <account> --bucket <bucket> --prefix laptop

donor-cli status
donor-cli backup
donor-cli snapshots
donor-cli restore <snapshot-id> --target /tmp/restore [--machine <id>] [--only Documents]
donor-cli machines
donor-cli trust <machine-id> <ed25519-public-hex>
donor-cli sync
donor-cli sync-enable home/Documents                      # Bidirectional by default; folder covers subtree
donor-cli sync-enable home/Documents send                 # receive | send | bidirectional
donor-cli sync-enable home/Documents receive
donor-cli sync-disable home/Documents
donor-cli promote home/Documents          # use this version everywhere (publish as current)
donor-cli unpromote home/Documents
donor-cli passphrase set --passphrase '...'
donor-cli kit export kit.pdf --passphrase '...'
donor-cli kit import kit.pdf --passphrase '...'
donor-cli check-remote-data

# Automation daemon and schedules
donor-cli schedule                       # current cadence, daemon state, last/next runs
donor-cli backup-schedule hourly         # manual | continuous | every | hourly | nightly
donor-cli backup-schedule nightly --at 02:30
donor-cli backup-schedule every --minutes 15
donor-cli sync-frequency immediate       # manual | immediate | delayed
donor-cli sync-frequency delayed --delay-secs 30 --poll-secs 5 --reconcile-secs 60
donor-cli daemon --once                  # run one planning pass now (tests/scripts)
donor-cli daemon                         # foreground loop (what systemd runs)
donor-cli service install [--linger]     # write + enable + start donor.service (systemd --user)
donor-cli service start | stop | restart | status | uninstall
donor-cli daemon-status
donor-cli bench [CORPUS_DIR]
```

`donor-cli init` accepts `--backup-schedule`, `--backup-minutes`, `--nightly-at`,
`--sync-frequency`, `--sync-delay-secs`, `--sync-poll-secs`, `--sync-reconcile-secs` and
`--service [--linger]` to set the schedule and install the service in one step. `donor-cli help`
lists every flag.
`DONOR_HOME` overrides the data directory (default `~/.local/share/blood-donor`), which is handy
for tests and portable installs. `DONOR_FONT` overrides the font path.

`--remote-kind` accepts `s3` (S3-compatible), `r2`, `aws` (IAM), `aws-role` (STS AssumeRole) and
`dir` (local folder). For `aws-role` pass `--role-arn` and optionally `--external-id`; the base
key pair is the vault key pair or `AWS_ACCESS_KEY_ID`/`AWS_SECRET_ACCESS_KEY`. For AWS IAM the
key pair may also come from those environment variables.

### Recovery kit and adding a machine

On machine A: **Settings -> Export recovery kit** (writes `<data_dir>/recovery-kit.pdf` and opens it in the default PDF viewer) or
`donor-cli kit export FILE.pdf --passphrase P`. The kit is a printable PDF cover sheet with a
passphrase envelope of the workspace master key, the encrypted credentials blob, A's machine id
and its trusted keys. It includes a scannable QR code and the same data as a copyable `BDK1:`
recovery code (deflated JSON, base64url); the exact JSON payload is also embedded in the PDF as
the `recovery-kit.json` attachment.

On machine B, import the kit in the desktop app via **Settings -> Import recovery kit**:
scan the PDF QR code with the system camera (uses `ffmpeg`; default `/dev/video0`, override with
`DONOR_CAMERA_DEVICE` / `DONOR_CAMERA_FORMAT`), paste the `BDK1:` recovery code, or expand
**Enter details manually** and type the kit fields. Or use
`donor-cli kit import FILE --passphrase P`, which accepts the PDF, its JSON attachment, a legacy
JSON kit, or a file containing a `BDK1:` recovery code. B unwraps the master key, generates a
**new local ML-KEM-768 device key**, re-wraps the master key to it, stores the same credentials,
and pins A's signing key. Configure B's Local Data and Remote Data (same bucket/folder), enable the
same sync paths, and sync. A still needs to pin B's key (`donor-cli trust ...` or the **Trust
key** button on the Restore page) before it accepts B's manifest or B's sync changes.

## Automated backups and sync (daemon)

The daemon runs one process per data directory under `systemd --user`. `donor-cli service install`
writes `~/.config/systemd/user/donor.service` (ExecStart runs `donor-cli daemon`, with
`DONOR_HOME` pinned to the app's data dir) and runs `systemctl --user daemon-reload` plus
`enable --now donor.service`. `--linger` also calls `loginctl enable-linger` so it starts at
boot without a login session. The desktop Settings page has the same install/start/stop controls.
Logs go to journald (`journalctl --user -u donor.service`).

- **Backups** run when due according to `cfg.schedule.backup`:
  `Manual` (off), `Continuous` / `Every` (every `interval_minutes`, minimum 1), `Hourly`
  (every 60 minutes), or `Nightly` at local `HH:MM`. A machine that never backed up is due
  immediately; a missed interval/nightly slot is caught up with one run, then normal cadence
  resumes. Scheduled snapshots carry reason `scheduled`.
- **Sync** is driven by `cfg.schedule.sync` when at least one path has a sync policy (or a
  receive-only machine has automatic or approved paths):
  `Manual` (off), `Immediate` (check for local changes and pull remote changes every
  `poll_secs`, default 5s; a change syncs after one poll interval of stability), or `Delayed`
  (check every `poll_secs`, wait `delay_secs` of stability before syncing — default 30s — and
  pull peers at most once per delay window). The first sync on a never-synced machine runs
  immediately. On Linux the daemon watches sync-enabled directories with **inotify**, so local
  edits wake a fingerprint check immediately (still debounced by the settle window) instead of
  waiting for the next metadata poll. The watcher prunes exclusions, re-arms on new/deleted/moved
  directories and queue overflow, and falls back to metadata polling when unavailable (non-Linux,
  watch limits, network filesystems). A metadata rescan of sync-enabled paths still runs as a
  safety net every `reconcile_secs` (default 60s), and remote pulls still happen on the
  poll/delay cadence even while local changes are idle. Fingerprints cover path/kind/size/mtime/
  mode/symlink-target only (exclusions respected), never file contents.
- **Reliability**: one daemon per data dir via `flock` on `.daemon.lock`; every mutating
  operation (backup, sync, promote, restore, manual or daemon) takes a shared `.op.lock`, so
  state is never written concurrently; the holder publishes `operation-status.json` for live
  status and human-readable busy errors. Failed backups/syncs back off 30s → 60s → … → 1h.
  `SIGTERM`/`SIGINT` stop cleanly and mark the service stopped.
- **Status**: `<data_dir>/daemon-status.json` records pid/running, last/next backup and sync,
  failures/retries, last snapshot, sync push/pull/conflict counts and pending settle state. The
  UI and `donor-cli daemon-status` read it even when the daemon is stopped.
- **Fresh installs** default to hourly backups and immediate sync; old configs without a
  `schedule` field decode with manual defaults until changed.

## How sync behaves

- Sync is **off by default**. Each folder or file policy (`root_label/path`, or `root_label/.`
  for all Local Data under a label) chooses **Receive only**, **Send only** or
  **Bidirectional sync**; paths without a policy are **Not synced**. Backup is the shared
  repository, so sync only ever covers paths inside your Local Data.
- **Receive only** pulls updates from the primary publisher authoritatively and never publishes
  local changes. **Send only** publishes local changes and never pulls. **Bidirectional sync**
  publishes and pulls with conflict copies. Policies apply per path, so one machine can use
  different modes for different folders.
- A publishing machine advertises only Send-only and Bidirectional policies in its signed
  manifest, with the file tree receivers can browse. `Not synced` and Receive-only content is
  never offered. Sync-only clients see that manifest and choose either **Sync all new
  files/folders immediately** or **Require file/folder approval**. Approving a folder accepts its
  current and future descendants; ignoring overrides approval, and ignored items can be restored.
  Approvals are scoped to the current primary publisher. Incoming data uses **original paths** by
  default or an **alternate folder** (`<alternate>/<root>/<path>`).
- Sync-only and Restore machines never publish local data. Legacy configs with binary
  `sync.enabled` and a machine-wide `sync.direction` are migrated on load: publisher keys become
  per-path policies, receiver subscriptions become approvals, and the direction field is retired.
- Receive-only replication is authoritative: replaced or deleted local files are moved under
  `<data_dir>/trash/<timestamp>/...` first, and trash older than the configurable retention window
  is purged (`0` keeps it forever).
- Each publishing machine publishes a signed manifest with its latest revision per synced path.
  Chunks are content-addressed and shared with backups.
- A machine in **Restore** mode or a sync-only client never uploads chunks or publishes a
  manifest; it only pulls and restores. A per-path **Receive only** policy on a publisher pulls
  authoritatively from the primary publisher without publishing that path.
- One-sided changes fast-forward. If both sides changed away from their shared baseline (Bidirectional),
  the local file stays and the remote version is saved as `<name>.conflict-<machine6>-<hash8>` next
  to it; the path is marked conflicted until it converges or is promoted. A remote deletion
  against a locally edited file keeps the local file. A local deletion against a remote edit
  resurrects the edited file and reports a conflict.
- **Use this version everywhere** (path options → promote; CLI `promote`) signs the current local
  content into the bucket's `sync/active.json`. Machines whose baseline predates that promotion
  adopt it on their next sync, saving any differing local files as conflict copies first.
  Subsequent edits flow normally. **Withdraw published version** removes that record; the path
  keeps syncing.
- Deletions propagate as tombstones; the peer moves its file to `<data_dir>/trash/<stamp>/...`
  rather than erasing it.
- **Permissions** are preserved by default on restore and sync: POSIX rwx bits for files and
  directories travel in signed entries, chmod-only changes propagate (with mode-only divergence
  recorded as a conflict without a duplicate copy), and directory modes are applied deepest-first
  after children are written. setuid/setgid/sticky are stripped, symlinks are never chmodded,
  and ownership, ACLs and xattrs are not transported (restored/synced objects belong to the local
  user). Opt out per machine with `"apply_permissions": false` in `config.json`, or per restore
  with `donor-cli restore --no-permissions` / `RestoreOptions.permissions`. Mtime is not restored.

Details and edge cases are in [docs/architecture.md](docs/architecture.md).

## Benchmarks

Defaults are the result of measurements, not assumptions. Full tables are in
[docs/benchmarks.md](docs/benchmarks.md); raw output is in `docs/benchmarks-micro.txt` and
`docs/benchmarks-e2e.txt`.

Highlights on this workstation (i7-13700H, Blood 0.0.26 native; historical run):

- FastCDC chunking 2.5 GB/s, BLAKE3 3.9 GB/s, zstd encode 0.4–0.5 GB/s, zstd decode 1.1 GB/s.
- Whole single-thread pipeline (FastCDC + BLAKE3 + zstd): **~520 MB/s**.
- 32 MiB cold backup to a directory store: **80 ms (421 MB/s)**, stored 61.6% of the input.
- Warm no-change backup: **0.4–0.5 ms** (scan cache).
- Insert 100 bytes at the start of a 4 MiB document: FastCDC re-uploads 312 KB (64K/256K/1M:
  28 KB) versus 977 KB for fixed chunking.
- Restore: **1.1 GB/s**.

Default: FastCDC 256 KiB / 1 MiB / 4 MiB, BLAKE3 ids, zstd.

## Security notes

- **Vault**: ML-KEM-768 device envelope + optional Argon2id (64 MiB, 3 iterations) passphrase
  envelope around a 256-bit master key; credentials sealed with ChaCha20-Poly1305 under
  HKDF-SHA256 subkeys. `device.key`, `machine.json` (Ed25519 seed), `vault.json` and exported
  recovery kits are written with 0600 permissions (loose permissions on older files are repaired
  on read/unlock). They are not hardware-backed (no TPM/keyring integration). Losing both
  `device.key` and the passphrase makes the credentials unrecoverable.
- **Restored/synced permissions:** preserving `0600` on synced or restored files protects the
  local copies on disk. It does not encrypt backed-up/synced chunks in the bucket (they are
  compressed, not client-side encrypted), so bucket credentials and access control remain the
  confidentiality boundary for stored data such as `.ssh` keys.
- **Signing**: machine identity is Ed25519; manifests, snapshots and promoted datasets are signed
  and verified. Peers are only accepted once their key is pinned (recovery kit import, CLI
  `trust`, or the UI's explicit **Trust key** button showing a fingerprint).
- **Unaudited crypto**: Blood's `std.crypto`, BLAKE3, TLS stack and the `ml_kem` package are
  explicitly pre-alpha and unaudited. The HTTP client's TLS is Blood's AWS-LC-backed
  `tls.awslc` TLS 1.3 implementation (`tls.Tls`), statically linked with no system
  OpenSSL dependency. Treat this as a working design, not a production security boundary.
- The vault export file (`recovery-kit.pdf`, with its QR code, `BDK1:` recovery code and
  embedded `recovery-kit.json` payload) and its passphrase together grant full workspace access;
  keep them apart. The QR/code carry only the encrypted envelope and secrets, never the passphrase.

## Limitations / not done yet

- UI operations (preview scan, backup, sync, restore, connection tests) run synchronously on the
  UI thread; there is no progress bar or cancel button while they run. Large trees will freeze
  the window for the duration.
- No retention/pruning or garbage collection of old snapshots/chunks yet; scheduled backups
  always create a snapshot when due (unchanged files are reused from the scan cache, but there is
  no skip-if-unchanged option yet).
- Linux sync change detection uses inotify over sync-enabled directories with metadata polling and
  periodic reconcile as fallback; watch limits/network filesystems can make polling dominate, and
  very large sync trees still make the reconcile scan expensive. Backups read live files rather
  than filesystem snapshots (no VSS-style app-consistency layer yet; see the Linux
  snapshot/fsfreeze discussion in `docs/architecture.md`).
- Restore does not apply stored mtime (permission bits are preserved by default; see the
  permission-preservation notes above).
- Sync conflict resolution is manual (edit, or use **Use this version everywhere** on one side);
  conflict copies are ordinary files and are synced like any other file.
- Uploads are batched in flushes of up to 32 MiB, sent in waves of up to 16 concurrent PUTs,
  with retries on transient network and server errors; there is no multipart upload and no
  parallel compression yet. FastCDC+zstd is single-threaded (~420–520 MB/s here).
- Large files are read fully into memory before chunking.
- AWS: IAM via key pair or environment only (no instance metadata, SSO or config files);
  AssumeRole credentials are fetched per operation, not cached across runs.
- Passphrase and secret fields are not masked in the UI.
- macOS/Windows are untested; the UI build target is Linux.

## Project layout

See [docs/architecture.md](docs/architecture.md) for module-by-module detail.

```
main.blood        UI entry + window loop (fonts, icons, services)
host_icons.blood  Blood FFI declarations for the Linux desktop icon and tray host
host_icons.c      X11 _NET_WM_ICON and StatusNotifierItem tray icon
host_icons_data.h embedded 16/32/64 px ARGB app icon pixels
ui_app.blood      App state, messages, actions, icon upload, font lookup
ui_draw.blood     Drawing for wizard and all pages
dispatch.blood    Store-aware operations shared by UI and CLI
cli.blood         donor-cli implementation
benchmarks.blood  blood bench cases; benchrun.blood: donor-cli bench
model / config / identity / vault / kitpdf / exclude / scan / chunker / upload / store / s3 /
manifest / backup / restore / sync / state / schedule / watcher / daemon / service / icons
secure.blood      Owner-only secret permissions plus shared POSIX mode helpers (fchmod)
*_tests.blood     Unit and integration tests
assets/           Blood Mono, Blood Icons licences and generated icons/hicolor app icons
docs/             architecture.md, benchmarks.md, raw benchmark outputs
scripts/          build.sh, install.sh, install-desktop.sh, mock_s3.py, e2e-mock-s3.sh,
                  blood-version.sh, refresh-vendor.sh, test-vendor.sh
vendor/           bloodpdf (PDF), bqr (QR encode), barcode (QR decode) — MIT, pinned by third-party.sha256
vendor/patched/   Blood pkg/ui workspace members (ui, ui.app, ui.tokens, …) — MIT, based on Blood v0.0.28 + patches
vendor/VENDOR.md  vendored package inventory, patch layout, refresh workflow and upstream pin caveats
vendor/manifest.json  machine-readable package manifest (origin, pin, license, patches, usage)
vendor/patches/   explicit local patches (blood-ui/*.patch, blood-ui.render_plan/*.patch)
vendor/third-party.sha256  SHA-256 inventory for bloodpdf, bqr, barcode and their licenses/notices
screenshots/      Captured from the native app under Xephyr
```

## Live R2 test

The app was driven through a real Cloudflare R2 bucket in Xephyr: wizard + *Test connection*,
first backup (5 new chunks, 3.2 s), incremental backup (0 new chunks, 0.7 s), sync (0 chunks
re-uploaded), *Use this version everywhere* (`promote`), restore (5/5 checksums match) and CLI checks. The full
log, object listing and screenshots are in [docs/r2-live-test.md](docs/r2-live-test.md) and
`screenshots/r2/`. That test also found and led to the fix of secret-file permissions.

## Testing the cloud paths locally

`scripts/mock_s3.py` is a small S3 + STS server that verifies AWS SigV4 signatures on every
request. `scripts/e2e-mock-s3.sh dist/donor-cli` starts it and runs init, backup, listing and
restore for S3-compatible, Cloudflare R2, AWS IAM and AWS assumed-role (STS) Remote Data kinds.
`http.Client` is told to allow loopback cleartext only because the endpoint is `http://127.0.0.1`.

## Third-party and licences

- [Blood](https://github.com/anomalyco/blood) — MIT.
- [Blood Mono](https://github.com/decocereus/blood-mono) — MIT (`assets/LICENSE-Blood-Mono.txt`).
- [Blood Icons](https://github.com/decocereus/blood-icons) — MIT, based on Lucide
  (`assets/LICENSE-Blood-Icons.txt`, `assets/NOTICE-Blood-Icons.txt`).
- `ml_kem` (wavey-ai/ml-kem-blood v0.2.0) — MIT.
- `aws` (adonm/blood-aws v0.2.3) — Apache-2.0.
- Blood `pkg/ui` (v0.0.28, commit `c3b7430d145ebedb7248e0b92a86780d14c8c211`) — MIT, patched
  copies in `vendor/patched/`; this snapshot is intentionally on the v0.0.28 source base while the
  workspace toolchain pin is 0.0.30. See [`vendor/VENDOR.md`](vendor/VENDOR.md).
- [bloodpdf](https://github.com/ilyasakin/bloodpdf) — MIT (`vendor/bloodpdf/LICENSE`), package
  version 1.4.0; vendored snapshot matched observed upstream commit `62e4d33` with local
  compatibility patches in `src/css.blood` and `src/layout.blood`.
- [bqr](https://github.com/B-Kingston/bqr) tag `v0.2.1` (`1480a81`) — MIT (`vendor/bqr/LICENSE`,
  `vendor/bqr/THIRD_PARTY_NOTICES`).
- [barcode-detector](https://github.com/jacksierkstra/barcode-detector) tag `v0.2.2` (`70a5622`) —
  MIT (`vendor/barcode/LICENSE`), trimmed to a QR-only core.
- Vendor hashes and exact local changes are in [`vendor/third-party.sha256`](vendor/third-party.sha256)
  and [`vendor/manifest.json`](vendor/manifest.json).
