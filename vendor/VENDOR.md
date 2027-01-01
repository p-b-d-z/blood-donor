# Vendored packages

`vendor/` is a maintained, pinned artifact, not a scratch copy. Blood Donor vendors three groups:

1. **First-party Blood packages** under `vendor/patched/` copied from **Blood v0.0.28**
   (`c3b7430d145ebedb7248e0b92a86780d14c8c211`) plus local patches: `ui`, `ui-app`,
   `ui.authority`, `ui.doc`, `ui.handoff`, `ui.render_plan`, `ui.tokens`.
2. **Third-party `bloodpdf`** under `vendor/bloodpdf/` (MIT, package version 1.4.0).
3. **Third-party `bqr` and `barcode`** under `vendor/bqr/` and `vendor/barcode/` (MIT).

Machine-readable inventory: [`manifest.json`](manifest.json). Explicit local patches:
[`patches/`](patches/). Third-party content hashes: [`third-party.sha256`](third-party.sha256).
First-party Blood license copy: `vendor/BLOOD-LICENSE.txt`.

## Upstream pin discrepancy (documented, not hidden)

`workspace.blood` pins the **toolchain** to Blood `0.0.30` (managed by
`scripts/blood-version.sh`), while the vendored `vendor/patched/` source files are based on
**Blood v0.0.28** (`pkg/ui` and split UI packages). This is real and deliberate in the current
state:

- Comparing `vendor/patched/` against `/tmp/blood-0.0.30/pkg` differs in hundreds of UI files;
  comparing it against the official v0.0.28 source (`blood-v0.0.28` tag / tarball) shows all
  non-test vendored files are byte-identical after applying the three explicit patches below.
- The local `ui/package.blood` and `ui.render_plan/package.blood` patches update dependency and
  FFI syntax for the 0.0.30 toolchain (`.Blood` deps, `links:` form, no `test_deps`), and the Linux
  C patch adds window operations. The rest of the UI source remains v0.0.28.
- `scripts/refresh-vendor.sh` therefore uses the **vendored upstream pin** recorded in
  `vendor/manifest.json` (`upstreams.blood.tag = v0.0.28`, commit `c3b7430...`) for
  `vendor/patched/`, and reports the workspace toolchain pin separately. `README.md` and this file
  record both facts rather than pretending the vendored snapshot is 0.0.30.
- Rebasing `vendor/patched/` onto Blood v0.0.30 would be a deliberate UI upgrade requiring
  patch regeneration and full check/test/build verification; it is not silently performed by a
  vendor refresh. The current 0.0.28-based snapshot with 0.0.30 compatibility patches is preserved.

Non-vendored dependencies such as `motion`, `abi`, `color`, `gpu`, `image`, `http`, `tls`,
`svg`, `ml_kem`, `aws`, `blood_icons` are fetched through `.Blood`/`.Git` dependencies in
`package.blood`; they are not under `vendor/` and are not part of the vendor check.

## First-party vendored packages (`vendor/patched/`)

Source: <https://github.com/anomalyco/blood.git>, tag `v0.0.28`, commit
`c3b7430d145ebedb7248e0b92a86780d14c8c211`. License: MIT (`vendor/BLOOD-LICENSE.txt`).

Files are copied from `pkg/...` with tests omitted (`*_tests.blood`, `*_test.blood`). `pkg/ui`
also omits the separate packages/directories `android`, `app`, `authority`, `desktop`, `doc`,
`examples`, `handoff`, `render_plan`, `terminal`, `tokens`, and `web`; the split UI packages are
vendored separately below.

| Package | Vendor path | Upstream path | Patch status | Direct app / workspace use |
| --- | --- | --- | --- | --- |
| `ui` | `vendor/patched/ui` | `pkg/ui` | patched (2 patches) | `package.blood`; `main.blood`, `ui_app.blood`, `ui_draw.blood`, `ui_tests.blood`, `refreshjob_tests.blood`; dependency of `ui.app` |
| `ui.app` | `vendor/patched/ui-app` | `pkg/ui/app` | unpatched | `package.blood`; `main.blood` (`ui.app.WindowSpec`, `Shell`, `Main`, `MAIN`, `Runner`, `QuitPolicy`) |
| `ui.authority` | `vendor/patched/ui.authority` | `pkg/ui/authority` | unpatched | dependency of `ui` (`ui.authority` used in 14 `ui` files) |
| `ui.doc` | `vendor/patched/ui.doc` | `pkg/ui/doc` | unpatched | dependency of `ui` (`ui.doc` used in 8 `ui` files) |
| `ui.handoff` | `vendor/patched/ui.handoff` | `pkg/ui/handoff` | unpatched | dependency of `ui` (`ui.handoff` used in `motion/morph.blood`, `motion/style.blood`) |
| `ui.render_plan` | `vendor/patched/ui.render_plan` | `pkg/ui/render_plan` | patched (1 patch) | dependency of `ui` (`ui.render_plan` used in `gpu/render_queue.blood`); depends `gpu` from `.Blood` |
| `ui.tokens` | `vendor/patched/ui.tokens` | `pkg/ui/tokens` | unpatched | `package.blood`; `ui_draw.blood` (`ui.tokens.fit`, `ui.tokens.Cut`); dependency of `ui` and `ui.app` (`ui.tokens` used in 38 `ui` files) |

### First-party local patches

Patches are unified diffs rooted at the clean upstream package directory (`a/...`, `b/...`).
Apply with `patch -p1` or `git apply` from that clean directory in lexical order:

- `patches/blood-ui/01-package-manifest.patch`: `ui/package.blood` updates `abi`, `color`,
  `gpu`, `motion` deps to `source: .Blood`, removes `test_deps` (tests are not vendored), and
  converts the FFI `common/macos/linux/windows` link declarations to the 0.0.30 `links: [Link { ... }]`
  form.
- `patches/blood-ui/02-linux-window-operations.patch`: `ui/linux/{shell_linux.c,shell_linux.h,
  ui_linux.h,wayland_linux.c,x11_linux.c}` adds CSD detection, `begin_move`, `minimize`,
  `set_maximized`, `is_maximized`, Wayland decoration configure/maximize state and pointer press
  serial tracking, and X11 `_NET_WM_STATE_MAXIMIZED_*` / `_NET_WM_MOVERESIZE` / `WM_CHANGE_STATE`
  support.
- `patches/blood-ui.render_plan/01-package-deps.patch`: `ui.render_plan/package.blood` marks the
  `gpu` dependency as `source: .Blood` for the 0.0.30 toolchain.

`vendor/patched/ui` also includes upstream `AGENTS.md`, `README.md`, and test C helpers exactly as
shipped by Blood v0.0.28; only the patches above differ from upstream.

## Third-party vendored packages

All three are MIT-licensed and pinned by SHA-256 in `vendor/third-party.sha256` (51 files including
licenses/notices and package manifests). The inventory covers every file under `vendor/bloodpdf`,
`vendor/bqr`, and `vendor/barcode`, including local compatibility/trimming patches.

| Package | Vendored path | Upstream origin / observed pin | Local state | App use |
| --- | --- | --- | --- | --- |
| `bloodpdf` | `vendor/bloodpdf` | <https://github.com/ilyasakin/bloodpdf>, package version `1.4.0`, release tag `v1.4.0` (`54f6b90`), vendored source matched local checkout HEAD `62e4d33bdee998db4aa7c9be4c061691b8886377` | Patched: tests omitted; `src/css.blood` and `src/layout.blood` remove unnecessary `.to_owned()` compatibility calls; `package.blood` and `LICENSE` copied from upstream | `kitpdf.blood` (`bloodpdf.RenderOptions`, `FontInput`, `FontStyle`, `PdfAttachment`, `AfRelationship`, `render_html_to_pdf`) |
| `bqr` | `vendor/bqr` | <https://github.com/B-Kingston/bqr>, tag `v0.2.1`, commit `1480a81e82a73302624254aa6a64207eba585baa` | Source files match v0.2.1 `bqr/`; tests and `ported` test fixtures omitted; `LICENSE` and `THIRD_PARTY_NOTICES` copied from repo root | `kitpdf_tests.blood` (`bqr.encode`, `bqr.Options`) |
| `barcode` | `vendor/barcode` | <https://github.com/jacksierkstra/barcode-detector>, tag `v0.2.2`, commit `70a5622dada97dc0a12cf4ae26ed8d8891e35762` | Trimmed QR-only core: `src/root.blood` trimmed, `src/runs.blood` extracted from upstream `src/linear.blood`, `package.blood` trimmed (no toolchain/FFI); other source files match v0.2.2; tests/linear/datamatrix omitted | `kitpdf.blood` (`barcode.binarize`, `barcode.detect`, `barcode.QR`) |

Existing notices are preserved in `vendor/bloodpdf/LICENSE`, `vendor/bqr/LICENSE`,
`vendor/bqr/THIRD_PARTY_NOTICES`, and `vendor/barcode/LICENSE`. The `bqr` notice records its ported
upstream sources (`fast_qr`, `svgtypes`, `roxmltree`, `resvg`, `usvg`, `kurbo`, `data-url`,
`imagesize`, Blood 0.0.22 deflate).

## Refresh and verification

`scripts/refresh-vendor.sh` is the maintenance entry point:

```sh
./scripts/refresh-vendor.sh --check                    # non-mutating verification
./scripts/refresh-vendor.sh --check --source /path/to/blood-v0.0.28
./scripts/refresh-vendor.sh --source /path/to/blood-v0.0.28
```

- The script reads the vendored upstream tag/commit from `vendor/manifest.json`
  (`upstreams.blood.tag = v0.0.28`), reports the workspace toolchain pin (currently `0.0.30`), and
  refuses malformed/missing manifest pins.
- With no `--source`/`BLOOD_SOURCE`, it uses cached source under `$BLOOD_VENDOR_CACHE` (default
  `${XDG_CACHE_HOME:-$HOME/.cache}/blood-donor/vendor`), downloading
  `https://github.com/anomalyco/blood/archive/refs/tags/v0.0.28.tar.gz` into the cache only when
  necessary. `BLOOD_OFFLINE=1` refuses downloads and reports how to supply a source or cache
  tarball. `--cache-dir` and `--root` are supported; `--root` is used by the drift tests.
- `--check` builds each expected `vendor/patched/<package>` tree from upstream source plus
  `vendor/patches/blood-<package>/*.patch`, diffs it against the checked-in tree, and fails with an
  actionable diff. It also verifies every third-party file path and SHA-256 against
  `vendor/third-party.sha256` (modified, missing, or extra files fail).
- Refresh mode verifies third-party integrity first, rebuilds first-party packages from source and
  explicit patches, and leaves unchanged packages untouched. It never rewrites third-party files
  automatically.
- `scripts/verify.sh` runs `scripts/refresh-vendor.sh --check` and `scripts/test-vendor.sh` in
  addition to the version-reference checks and Blood check/test gates.

To update third-party copies intentionally: check out the desired upstream commit/tag, copy the
needed files (keeping the documented trim/compat changes), update `vendor/manifest.json`, and
regenerate `vendor/third-party.sha256` from sorted `sha256sum` output for `vendor/bloodpdf`,
`vendor/bqr`, and `vendor/barcode`. To rebase `vendor/patched/` onto a newer Blood release, first
update the manifest's `upstreams.blood` pin, rebuild the explicit patch files against the new clean
source, then run the refresh script and full validation.
