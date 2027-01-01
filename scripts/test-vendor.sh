#!/usr/bin/env bash
# Vendor drift and patch-application tests using temporary fixture copies.
set -euo pipefail
root="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
python3 - "$root" <<'PY'
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1]).resolve()
script = root / "scripts" / "refresh-vendor.sh"
manifest = json.loads((root / "vendor" / "manifest.json").read_text(encoding="utf-8"))

first_packages = [p for p in manifest["packages"] if p["kind"] == "blood-first-party"]
third_packages = [p for p in manifest["packages"] if p["kind"] == "third-party"]
assert sorted(p["vendor_path"].split("/")[-1] for p in first_packages) == sorted(
    p.name for p in (root / "vendor" / "patched").iterdir() if p.is_dir()
), "manifest first-party packages must match vendor/patched directories"
assert sorted(p["vendor_path"] for p in third_packages) == sorted(
    str(p.relative_to(root))
    for p in (root / "vendor").iterdir()
    if p.is_dir() and p.name not in ("patched", "patches")
), "manifest third-party packages must match vendor directories"
for pkg in manifest["packages"]:
    assert (root / pkg["vendor_path"]).is_dir(), f"missing {pkg['vendor_path']}"
    for patch in pkg.get("patches", []):
        assert (root / patch).is_file(), f"missing patch {patch}"
    for key in ("license_file", "notice_file"):
        if key in pkg:
            assert (root / pkg[key]).is_file(), f"missing {pkg[key]}"
    for notice in pkg.get("notice_files", []):
        assert (root / notice).is_file(), f"missing {notice}"


def run_vendor(args, cwd=root, env=None):
    environment = os.environ.copy()
    if env:
        environment.update(env)
    return subprocess.run(
        ["bash", str(script), *args],
        cwd=cwd,
        text=True,
        capture_output=True,
        env=environment,
    )


def make_fixture(base):
    fixture = Path(base)
    shutil.copytree(root / "vendor", fixture / "vendor")
    shutil.copy2(root / "workspace.blood", fixture / "workspace.blood")
    version_file = root / ".blood-version"
    if version_file.is_file():
        shutil.copy2(version_file, fixture / ".blood-version")
    return fixture


def list_files(base):
    return sorted(str(p.relative_to(base)) for p in base.rglob("*") if p.is_file())


def assert_trees_equal(left, right):
    assert list_files(left) == list_files(right), f"file lists differ: {left} vs {right}"
    for rel in list_files(right):
        assert (left / rel).read_bytes() == (right / rel).read_bytes(), f"file differs: {rel}"


def apply_patches(directory, patches, reverse=False, git=False):
    ordered = list(reversed(patches)) if reverse else patches
    for patch in ordered:
        if git:
            args = ["git", "apply"] + (["-R"] if reverse else []) + [str(patch)]
        else:
            args = [
                "patch",
                "-p1",
                "-R" if reverse else "--forward",
                "--batch",
                "--fuzz=0",
                "--silent",
                "--no-backup-if-mismatch",
                "-d",
                str(directory),
            ]
        result = subprocess.run(
            args,
            input=None if git else Path(patch).read_text(encoding="utf-8"),
            text=True,
            capture_output=True,
            cwd=str(directory) if git else None,
        )
        assert result.returncode == 0, f"patch failed for {patch}: {result.stdout}{result.stderr}"


# Baseline repository check.
result = run_vendor(["--check"])
assert result.returncode == 0, result.stdout + result.stderr
assert "Blood 0.0.28" in result.stdout

with tempfile.TemporaryDirectory(prefix="blood-donor-vendor-test-") as tmp:
    tmp = Path(tmp)

    # First-party drift is detected, and refresh restores the patched tree.
    fixture = make_fixture(tmp / "first-party")
    baseline = run_vendor(["--root", str(fixture), "--check"])
    assert baseline.returncode == 0, baseline.stdout + baseline.stderr

    x11 = fixture / "vendor" / "patched" / "ui" / "linux" / "x11_linux.c"
    with x11.open("a", encoding="utf-8") as fh:
        fh.write("\n// vendor drift test\n")
    drifted = run_vendor(["--root", str(fixture), "--check"])
    assert drifted.returncode != 0, "first-party drift must fail --check"
    combined = drifted.stdout + drifted.stderr
    assert "vendor/patched/ui differs from Blood" in combined, combined
    assert "vendor drift test" in combined, combined

    refreshed = run_vendor(["--root", str(fixture)])
    assert refreshed.returncode == 0, refreshed.stdout + refreshed.stderr
    assert "refreshed vendor/patched/ui" in refreshed.stdout, refreshed.stdout
    restored = run_vendor(["--root", str(fixture), "--check"])
    assert restored.returncode == 0, restored.stdout + restored.stderr

    # Third-party content drift, missing/extra files, and refresh refusal.
    third_fixture = make_fixture(tmp / "third-party")
    barcode_pkg = third_fixture / "vendor" / "barcode" / "package.blood"
    with barcode_pkg.open("a", encoding="utf-8") as fh:
        fh.write("\n// third-party drift test\n")
    third_drift = run_vendor(["--root", str(third_fixture), "--check"])
    assert third_drift.returncode != 0, "third-party drift must fail --check"
    third_text = third_drift.stdout + third_drift.stderr
    assert "third-party vendor file content changed" in third_text, third_text
    assert "vendor/barcode/package.blood" in third_text, third_text
    refused = run_vendor(["--root", str(third_fixture)])
    assert refused.returncode != 0, "refresh must refuse third-party drift"
    assert "refusing to refresh while third-party vendor drift exists" in refused.stderr, refused.stderr

    extra_fixture = make_fixture(tmp / "third-party-extra")
    (extra_fixture / "vendor" / "bqr" / "extra.blood").write_text("// extra\n", encoding="utf-8")
    extra_check = run_vendor(["--root", str(extra_fixture), "--check"])
    assert extra_check.returncode != 0, "extra third-party file must fail --check"
    assert "third-party vendor files do not match" in (
        extra_check.stdout + extra_check.stderr
    ), extra_check.stdout + extra_check.stderr

    # Patches apply cleanly from reverse-reconstructed clean upstream trees with
    # both patch -p1 and git apply, reproducing the checked-in vendor packages.
    for pkg in first_packages:
        patches = [root / patch for patch in pkg.get("patches", [])]
        if not patches:
            continue
        actual = root / pkg["vendor_path"]
        clean = tmp / f"clean-{pkg['vendor_path'].split('/')[-1]}"
        shutil.copytree(actual, clean)
        apply_patches(clean, patches, reverse=True)
        via_patch = tmp / f"via-patch-{pkg['vendor_path'].split('/')[-1]}"
        via_git = tmp / f"via-git-{pkg['vendor_path'].split('/')[-1]}"
        shutil.copytree(clean, via_patch)
        shutil.copytree(clean, via_git)
        apply_patches(via_patch, patches)
        apply_patches(via_git, patches, git=True)
        assert_trees_equal(via_patch, actual)
        assert_trees_equal(via_git, actual)

print("ok: vendor tests passed (manifest, drift checks, refresh restore, patch apply)")
PY
