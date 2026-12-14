#!/usr/bin/env python3
"""Generate GitHub Pages bundle containing web_flasher/, ota/manifest.json, and ESP Web Tools manifests."""

import argparse
import datetime as dt
import hashlib
import json
import shutil
from pathlib import Path

BOARDS = [
    {
        "board_id": "jc3636f118_s31",
        "label": 'Guition JC3636F118C (ESP32-S31)',
        "chip": "esp32s31",
        "chip_family": "ESP32-S31",
        "isa": "riscv32",
    },
    {
        "board_id": "waveshare_18_s3",
        "label": 'Waveshare / Guition V1 1.8" (ESP32-S3)',
        "chip": "esp32s3",
        "chip_family": "ESP32-S3",
        "isa": "xtensa",
    },
    {
        "board_id": "m5dial_s3",
        "label": "M5Stack Dial (ESP32-S3)",
        "chip": "esp32s3",
        "chip_family": "ESP32-S3",
        "isa": "xtensa",
    },
    {
        "board_id": "touch_puck_c3",
        "label": '1.28" Touch Puck (ESP32-C3)',
        "chip": "esp32c3",
        "chip_family": "ESP32-C3",
        "isa": "riscv32",
    },
]


def sha256_file(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
            size += len(chunk)
    return h.hexdigest(), size


def find_binary(binaries_dir: Path, filename: str) -> Path:
    direct = binaries_dir / filename
    if direct.is_file():
        return direct
    matches = list(binaries_dir.rglob(filename))
    if not matches:
        raise FileNotFoundError(f"Required firmware binary not found: {filename} under {binaries_dir}")
    return matches[0]


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate GitHub Pages OTA & WebSerial flasher bundle")
    parser.add_argument("--version", required=True, help="Release SemVer without leading v (e.g. 0.2.0)")
    parser.add_argument("--base-url", required=True, help="Public Pages base URL (e.g. https://owner.github.io/repo)")
    parser.add_argument("--binaries-dir", required=True, type=Path, help="Directory holding built .bin files")
    parser.add_argument("--web-flasher-dir", default=Path("web_flasher"), type=Path, help="Static flasher source directory")
    parser.add_argument("--out-dir", required=True, type=Path, help="Output Pages artifact root")
    parser.add_argument("--published-at", default="", help="ISO-8601 UTC timestamp (optional)")
    args = parser.parse_args()

    version = args.version.lstrip("vV")
    base_url = args.base_url.rstrip("/")
    published_at = args.published_at or dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    out_dir: Path = args.out_dir
    ota_dir = out_dir / "ota"
    manifests_dir = out_dir / "manifests"
    ota_dir.mkdir(parents=True, exist_ok=True)
    manifests_dir.mkdir(parents=True, exist_ok=True)

    index_src = args.web_flasher_dir / "index.html"
    if not index_src.is_file():
        raise FileNotFoundError(f"Missing flasher HTML: {index_src}")
    shutil.copy2(index_src, out_dir / "index.html")
    (out_dir / ".nojekyll").write_text("", encoding="utf-8")

    ota_targets = {}
    for b in BOARDS:
        bid = b["board_id"]
        ota_name = f"open-dial-{bid}-ota.bin"
        merged_name = f"open-dial-{bid}-factory-merged.bin"

        ota_src = find_binary(args.binaries_dir, ota_name)
        merged_src = find_binary(args.binaries_dir, merged_name)
        shutil.copy2(ota_src, ota_dir / ota_name)
        shutil.copy2(merged_src, ota_dir / merged_name)

        sha_hex, byte_size = sha256_file(ota_dir / ota_name)
        ota_targets[bid] = {
            "chip": b["chip"],
            "isa": b["isa"],
            "url": f"{base_url}/ota/{ota_name}",
            "size": byte_size,
            "sha256": sha_hex,
        }

        web_manifest = {
            "name": f"Open Commander Dial - {b['label']}",
            "version": version,
            "new_install_prompt_erase": True,
            "builds": [
                {
                    "chipFamily": b["chip_family"],
                    "parts": [
                        {
                            "path": f"../ota/{merged_name}",
                            "offset": 0,
                        }
                    ],
                }
            ],
        }
        (manifests_dir / f"{bid}.json").write_text(
            json.dumps(web_manifest, indent=2) + "\n", encoding="utf-8"
        )

    ota_manifest = {
        "version": version,
        "published_at": published_at,
        "targets": ota_targets,
    }
    manifest_bytes = (json.dumps(ota_manifest, separators=(",", ":")) + "\n").encode("utf-8")
    if len(manifest_bytes) >= 2048:
        raise ValueError(f"ota/manifest.json exceeds 2048B firmware buffer ({len(manifest_bytes)} B)")
    (ota_dir / "manifest.json").write_bytes(manifest_bytes)

    print(
        f"Generated Pages bundle for v{version}: "
        f"{len(BOARDS)} boards, ota/manifest.json={len(manifest_bytes)} B"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
