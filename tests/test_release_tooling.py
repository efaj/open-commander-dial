#!/usr/bin/env python3
"""Verify GitHub Pages WebSerial bundle generation, release-please wiring, and CI workflow validity."""

import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent


def test_web_flasher_uses_tasmota_v12_3_1():
    html = (ROOT / "web_flasher" / "index.html").read_text(encoding="utf-8")
    assert "tasmota-esp-web-tools@12.3.1/dist/web/install-button.js?module" in html
    assert "esp-web-tools@10" not in html
    assert "180" in html  # USB-C 180-degree flip callout
    for board in ("jc3636f118_s31", "waveshare_18_s3", "m5dial_s3", "touch_puck_c3"):
        assert board in html, f"Missing board {board} in web_flasher/index.html"


def test_pages_bundle_generator():
    boards = ("jc3636f118_s31", "waveshare_18_s3", "m5dial_s3", "touch_puck_c3")
    with tempfile.TemporaryDirectory(prefix="ocd_pages_test_") as td:
        tmp = Path(td)
        bins_dir = tmp / "bins"
        out_dir = tmp / "site"
        bins_dir.mkdir(parents=True, exist_ok=True)

        expected_sha = {}
        for idx, bid in enumerate(boards):
            ota_blob = (f"ota-{bid}-" * 200).encode("utf-8") + bytes([idx])
            merged_blob = (f"merged-{bid}-" * 300).encode("utf-8") + bytes([idx])
            ota_p = bins_dir / f"open-dial-{bid}-ota.bin"
            merged_p = bins_dir / f"open-dial-{bid}-factory-merged.bin"
            ota_p.write_bytes(ota_blob)
            merged_p.write_bytes(merged_blob)
            expected_sha[bid] = (hashlib.sha256(ota_blob).hexdigest(), len(ota_blob))

        subprocess.run(
            [
                sys.executable,
                str(ROOT / "scripts" / "generate_pages_bundle.py"),
                "--version",
                "0.2.0",
                "--base-url",
                "https://efaj.github.io/open-commander-dial",
                "--binaries-dir",
                str(bins_dir),
                "--web-flasher-dir",
                str(ROOT / "web_flasher"),
                "--out-dir",
                str(out_dir),
                "--published-at",
                "2026-12-13T00:00:00Z",
            ],
            check=True,
        )

        assert (out_dir / "index.html").is_file()
        assert (out_dir / ".nojekyll").is_file()

        manifest_path = out_dir / "ota" / "manifest.json"
        raw_manifest = manifest_path.read_bytes()
        assert len(raw_manifest) < 2048, f"Manifest too large: {len(raw_manifest)} B"
        manifest = json.loads(raw_manifest.decode("utf-8"))
        assert manifest["version"] == "0.2.0"
        assert manifest["published_at"] == "2026-12-13T00:00:00Z"

        for bid in boards:
            t = manifest["targets"][bid]
            assert t["sha256"] == expected_sha[bid][0]
            assert t["size"] == expected_sha[bid][1]
            assert t["url"] == f"https://efaj.github.io/open-commander-dial/ota/open-dial-{bid}-ota.bin"
            assert (out_dir / "ota" / f"open-dial-{bid}-ota.bin").is_file()
            assert (out_dir / "ota" / f"open-dial-{bid}-factory-merged.bin").is_file()

            ewt = json.loads((out_dir / "manifests" / f"{bid}.json").read_text(encoding="utf-8"))
            assert ewt["new_install_prompt_erase"] is True
            assert ewt["version"] == "0.2.0"
            assert ewt["builds"][0]["parts"][0]["offset"] == 0
            if bid == "jc3636f118_s31":
                assert ewt["builds"][0]["chipFamily"] == "ESP32-S31"


def test_release_please_and_workflows():
    rp_cfg = json.loads((ROOT / "release-please-config.json").read_text(encoding="utf-8"))
    rp_man = json.loads((ROOT / ".release-please-manifest.json").read_text(encoding="utf-8"))
    ver_h = (ROOT / "components" / "core_commander" / "include" / "open_dial_version.h").read_text(encoding="utf-8")

    assert rp_cfg["release-type"] == "simple"
    assert "components/core_commander/include/open_dial_version.h" in rp_cfg["packages"]["."]["extra-files"]
    m = re.search(r'#define\s+OPEN_DIAL_VERSION_STRING\s+"([^"]+)"\s*//\s*x-release-please-version', ver_h)
    assert m, "Missing OPEN_DIAL_VERSION_STRING with x-release-please-version annotation"
    assert rp_man["."] == m.group(1)

    yaml_files = [
        ROOT / ".github" / "dependabot.yml",
        ROOT / ".github" / "workflows" / "ci.yml",
        ROOT / ".github" / "workflows" / "release.yml",
        ROOT / ".github" / "workflows" / "pr-title.yml",
    ]
    try:
        import yaml  # type: ignore

        for yf in yaml_files:
            parsed = yaml.safe_load(yf.read_text(encoding="utf-8"))
            assert isinstance(parsed, dict) and len(parsed) > 0, f"Invalid YAML in {yf}"
    except ImportError:
        for yf in yaml_files:
            txt = yf.read_text(encoding="utf-8")
            assert "\t" not in txt, f"Tabs forbidden in YAML file {yf}"

    rel_txt = (ROOT / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
    assert "googleapis/release-please-action@v5" in rel_txt
    assert "validate-release-pr" in rel_txt
    assert "CI / Release PR Validation" in rel_txt
    assert "espressif/idf:v6.1.1" in rel_txt
    assert "actions/deploy-pages@v4" in rel_txt
    assert "OPEN_DIAL_GITHUB_REPO" in rel_txt
    assert "owner/open-commander-dial" in rel_txt

    ci_txt = (ROOT / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
    assert "workflow_call:" in ci_txt
    assert "-fsanitize=address,undefined" in ci_txt
    assert "espressif/idf:v6.1.1" in ci_txt
    assert "OPEN_DIAL_GITHUB_REPO" in ci_txt

    cmake_txt = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "OPEN_DIAL_GITHUB_REPO" in cmake_txt


if __name__ == "__main__":
    test_web_flasher_uses_tasmota_v12_3_1()
    test_pages_bundle_generator()
    test_release_please_and_workflows()
    print("test_release_tooling: ALL PASSED")
