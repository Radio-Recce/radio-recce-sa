"""Regenerate the SA 10x14 lookup from the original Font10x14.c bitmap."""
from pathlib import Path
from hashlib import sha256
import re

root = Path(__file__).resolve().parents[1]
source = (root / "Font10x14.c").read_text(encoding="latin1")
widths = dict(re.findall(r"#define (CW_\d+)\s+(0x\w+)", source))
rows = [int(bits, 2) | int(widths.get(width, "0"), 16)
        for bits, width in re.findall(r"_BMP16\(0b([01]+)(?:\|(CW_\d+))?\)", source)]
assert len(rows) == 105*14
assert sha256(b"".join(v.to_bytes(2, "big") for v in rows)).hexdigest() == \
    "4b0b8d6daae08bec4c562c5bcb95015d5c18d7afda34ca490d7aed8bd65f3305"
table = list(dict.fromkeys(rows))
assert len(table) <= 256
lines = ["// Generated from Font10x14.c by tools/pack_font10.py. Same license.",
         "static const uint16_t row_bits[] = {"]
for i in range(0, len(table), 10):
    lines.append("  " + ", ".join(f"0x{v:04x}" for v in table[i:i+10]) + ",")
lines.extend(["};", "static const uint8_t glyph_rows[][14] = {"])
for i in range(0, len(rows), 14):
    lines.append("  {" + ",".join(f"{table.index(v):3d}" for v in rows[i:i+14]) + "},")
lines.append("};")
(root / "font10_rows.inc").write_bytes(("\n".join(lines)+"\n").encode("ascii"))
