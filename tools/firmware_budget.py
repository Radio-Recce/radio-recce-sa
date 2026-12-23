"""Inspect linked Radio Recce SA F303 builds offline. Requires pyelftools.

Give one or more build directories containing tinySA4.elf and tinySA4.bin.
Use --reserve 5120 to require the project's flash headroom on the last build.
"""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct

from elftools.elf.elffile import ELFFile

BASE = 0x08000000
LIMIT = 240 * 1024
REGIONS = (
    "vectors",
    ".fwinfo",
    ".text",
    ".rodata",
    ".ARM.exidx",
    ".data",
    ".ram4_init",
    ".fwtrailer",
)
PINNED = (
    "config",
    "setting",
    "waThread1",
    "waThread2",
    "waMSC",
    "spi_buffer",
    "measured",
    "trace_index_y",
)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def inspect(directory):
    binary = (directory / "tinySA4.bin").read_bytes()
    used = len(binary)
    require(504 <= used <= LIMIT, "F303 application length out of bounds")
    header = struct.unpack_from("<8sHHIIII", binary, 416)
    require(header == (b"tinySAFW", 1, 76, 4, BASE, used, 0), "incorrect F303 header")
    require(
        struct.unpack_from("<4sI", binary, used - 12) == (b"FEND", used),
        "incorrect trailer",
    )
    with (directory / "tinySA4.elf").open("rb") as fp:
        elf = ELFFile(fp)
        symbols = {s.name: s for s in elf.get_section_by_name(".symtab").iter_symbols()}
        sections = {
            s.name: s["sh_size"] for s in elf.iter_sections() if s["sh_flags"] & 2
        }

        def addr(k):
            return symbols[k]["st_value"]

        require(
            addr("__fw_image_size__") == used
            and addr("__fw_image_end__") == BASE + used,
            "ELF image extent mismatch",
        )
        loaded = {
            s.name
            for s in elf.iter_sections()
            if s["sh_flags"] & 2 and s["sh_size"] and s["sh_type"] != "SHT_NOBITS"
        }
        require(loaded == set(REGIONS), "unrecognized F303 image section")
        padding = used - sum(sections[k] for k in REGIONS)
        require(padding >= 0, "overlapping image sections")
        pos = 0
        for seg in sorted(elf.iter_segments(), key=lambda x: x["p_paddr"]):
            if seg["p_type"] != "PT_LOAD" or not seg["p_filesz"]:
                continue
            n = seg["p_filesz"]
            require(
                seg["p_paddr"] == BASE + pos and binary[pos : pos + n] == seg.data(),
                "ELF and image differ",
            )
            pos += n
        require(pos == used, "unmatched image suffix")
        require(
            addr("__heap_end__") == 0x2000A000 and addr("__ram4_end__") == 0x10002000,
            "unexpected RAM map",
        )
        ram = addr("__heap_end__") - addr("__heap_base__")
        ccm = addr("__ram4_end__") - addr("__ram4_free__")
        require(min(ram, ccm) >= 0, "RAM overflow")
        offsets = addr("commands") - BASE
        size = symbols["commands"]["st_size"]
        commands = []
        table = binary[offsets : offsets + size]
        require(
            len(table) == size and size % 10 == 0 and table[-10:] == bytes(10),
            "unexpected command table",
        )
        for name, fn, flags in struct.iter_unpack("<IIH", table[:-10]):
            require(
                BASE <= name < BASE + used and BASE <= fn < BASE + used and fn & 1,
                "invalid shell command pointer",
            )
            idx = name - BASE
            commands.append((binary[idx : binary.index(0, idx)].decode("ascii"), flags))
        sizes = {
            k: s["st_size"]
            for k, s in symbols.items()
            if s["st_size"]
            and (
                BASE <= s["st_value"] < BASE + used
                or 0x10000000 <= s["st_value"] < 0x10002000
                or 0x20000000 <= s["st_value"] < 0x2000A000
            )
        }
        frames = {}
        for path in directory.glob("tinySA4.elf*.su"):
            for line in path.read_text().splitlines():
                loc, n, kind = line.split("\t")
                name = loc.rsplit(":", 1)[-1]
                frames[name] = max(frames.get(name, 0), int(n))
        return dict(
            directory=str(directory),
            sha256=sha256(binary).hexdigest(),
            bytes=used,
            flash_padding=padding,
            flash_free=LIMIT - used,
            sram_free=ram,
            ccm_free=ccm,
            sections=sections,
            commands=commands,
            sizes=sizes,
            frames=frames,
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directories", nargs="+", type=Path)
    parser.add_argument("--reserve", type=int, default=0)
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    rows = [inspect(path) for path in args.directories]
    for row in rows:
        if not args.json:
            print(
                row["directory"],
                "bytes",
                row["bytes"],
                "free flash/SRAM/CCM",
                row["flash_free"],
                row["sram_free"],
                row["ccm_free"],
                "commands",
                len(row["commands"]),
            )
        require(
            row["commands"] == rows[0]["commands"], "USB names, order or flags changed"
        )
        for k in PINNED:
            require(row["sizes"][k] == rows[0]["sizes"][k], k + " size changed")
        for k in (".pstack", ".mstack"):
            require(row["sections"][k] == rows[0]["sections"][k], k + " size changed")
    if args.json:
        print(json.dumps(rows, indent=2, sort_keys=True))
    require(
        rows[-1]["flash_free"] >= args.reserve, "last image below requested reserve"
    )


if __name__ == "__main__":
    main()
