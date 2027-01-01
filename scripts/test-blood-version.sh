#!/usr/bin/env bash
# Smoke test for scripts/blood-version.sh using a temporary fixture copy.
set -euo pipefail
root="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
python3 - "$root" <<'PY'
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1]).resolve()
config = json.loads((root / "scripts" / "blood-version.json").read_text(encoding="utf-8"))


def fill(template, version, sha=""):
    return template.replace("{version}", version).replace("{sha256}", sha)


with tempfile.TemporaryDirectory(prefix="blood-version-test-") as tmp:
    fixture = Path(tmp)

    def copy(rel):
        target = fixture / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / rel, target)

    for rel in (
        "scripts/blood-version.sh",
        "scripts/blood_version.py",
        "scripts/blood-version.json",
        "scripts/blood-checksums.txt",
    ):
        copy(rel)
    lock_paths = [lock if isinstance(lock, str) else lock["path"] for lock in config.get("locks", [])]
    files = {
        config["canonical"],
        *config.get("manifests", []),
        *lock_paths,
        *(entry["file"] for entry in config.get("docker", [])),
        *(rule["file"] for rule in config.get("rules", [])),
    }
    for rel in files:
        copy(rel)

    def run(*args):
        return subprocess.run(
            ["bash", str(fixture / "scripts" / "blood-version.sh"), *args],
            cwd=fixture,
            text=True,
            capture_output=True,
        )

    show = run("show")
    assert show.returncode == 0, show.stderr
    version = show.stdout.strip()
    assert re.match(r"^\d+\.\d+\.\d+$", version), version
    check = run("check")
    assert check.returncode == 0, check.stderr

    rule = config["rules"][0]
    expected = fill(rule["template"], version)
    target = fixture / rule["file"]
    text = target.read_text(encoding="utf-8")
    assert expected in text, f"fixture {rule['file']} lacks managed reference"
    marker = "<!-- historical Blood 0.0.26 mention -->\n"
    target.write_text(text.replace(expected, expected.replace(version, "9.9.9")) + marker, encoding="utf-8")
    failed = run("check")
    assert failed.returncode != 0, "check must fail when a managed reference drifts"
    output = failed.stdout + failed.stderr
    assert rule["file"] in output and "9.9.9" in output, output
    synced = run("sync")
    assert synced.returncode == 0, synced.stderr
    repaired = target.read_text(encoding="utf-8")
    assert expected in repaired and marker in repaired and "9.9.9" not in repaired, repaired
    assert run("check").returncode == 0

    if config.get("docker"):
        docker = config["docker"][0]
        checksums = {}
        for line in (fixture / config["checksums"]).read_text(encoding="utf-8").splitlines():
            if line and not line.startswith("#"):
                entry_version, platform, digest = line.split()
                checksums[(entry_version, platform)] = digest
        sha = checksums[(version, docker["platform"])]
        sha_template = next(template for template in docker["templates"] if "{sha256}" in template)
        docker_file = fixture / docker["file"]
        docker_text = docker_file.read_text(encoding="utf-8")
        expected_sha = fill(sha_template, version, sha)
        assert expected_sha in docker_text, f"fixture {docker['file']} lacks pinned checksum"
        docker_file.write_text(
            docker_text.replace(expected_sha, fill(sha_template, version, "0" * 64)),
            encoding="utf-8",
        )
        failed = run("check")
        assert failed.returncode != 0, "check must fail when the Docker checksum drifts"
        output = failed.stdout + failed.stderr
        assert docker["file"] in output and expected_sha in output, output
        synced = run("sync")
        assert synced.returncode == 0, synced.stderr
        assert expected_sha in docker_file.read_text(encoding="utf-8")
        assert run("check").returncode == 0

    ref = f"refs/tags/v{version}"
    for rel in lock_paths:
        lock_file = fixture / rel
        lock_text = lock_file.read_text(encoding="utf-8")
        if "https://github.com/anomalyco/blood.git" not in lock_text or ref not in lock_text:
            continue
        lock_file.write_text(lock_text.replace(ref, "refs/tags/v9.9.9"), encoding="utf-8")
        failed = run("check")
        assert failed.returncode != 0, "check must fail on stale lock refs"
        output = failed.stdout + failed.stderr
        assert rel in output and "refs/tags/v9.9.9" in output and ref in output, output
        lock_file.write_text(lock_text, encoding="utf-8")
        assert run("check").returncode == 0
        break

print(f"ok: blood-version tests passed at Blood {version}")
PY
