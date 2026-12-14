#!/usr/bin/env python3
import gzip
import sys
from pathlib import Path

def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <input_html> <output_hpp>", file=sys.stderr)
        return 1
    in_path = Path(sys.argv[1])
    out_path = Path(sys.argv[2])
    text = in_path.read_text(encoding="utf-8")
    compact_lines = []
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith("//"):
            continue
        compact_lines.append(s)
    raw = ("\n".join(compact_lines) + "\n").encode("utf-8")
    gz = gzip.compress(raw, compresslevel=9, mtime=0)
    if len(gz) > 16384:
        print(f"ERROR: gzipped web client is {len(gz)} bytes (> 16384 limit)", file=sys.stderr)
        return 2

    out_path.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace web {",
        "",
        f"inline constexpr size_t kWebIndexHtmlGzLen = {len(gz)};",
        "static_assert(kWebIndexHtmlGzLen <= 16384, \"Embedded web client must stay <= 16 KB gzipped\");",
        "",
        "inline constexpr uint8_t kWebIndexHtmlGz[] = {",
    ]
    for i in range(0, len(gz), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in gz[i:i+16])
        lines.append(f"    {chunk},")
    lines.extend([
        "};",
        "",
        "inline constexpr const auto& web_index_html_gz = kWebIndexHtmlGz;",
        "static_assert(sizeof(web_index_html_gz) <= 16384, \"Embedded web client must stay <= 16 KB gzipped\");",
        "",
        "} // namespace web",
        "",
    ])
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Embedded {in_path.name}: raw={len(raw)} B -> gzip={len(gz)} B")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
