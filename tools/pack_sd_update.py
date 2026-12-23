"""Package a linked Radio Recce SA F303 build for the tinySA Ultra SD updater."""

import argparse
from hashlib import sha256
from pathlib import Path
import re
import struct
import zipfile
from zlib import crc32

from firmware_budget import inspect, require, BASE


def collect(directory, stem):
    require(re.fullmatch(r"[A-Z0-9]{1,8}", stem), "Use an uppercase 8.3 base name")
    report = inspect(directory)
    require(report["flash_free"] >= 5120, "Flash reserve exceeded")
    image = (directory / "tinySA4.bin").read_bytes()
    require(
        sha256(image).hexdigest() == report["sha256"], "Image changed during validation"
    )
    sp, reset = struct.unpack_from("<II", image)
    require(
        0x20000000 < sp <= 0x2000A000
        and reset & 1
        and BASE + 492 <= reset < BASE + len(image),
        "Invalid F303 vectors",
    )
    version = image[444:492].split(b"\0")[0].decode("ascii")
    require(
        "RadioRecceSA" in version and stem in version.upper(),
        "Image label doesn't match package",
    )
    check = crc32(image[:-4])
    require(
        check != 0xFFFFFFFF
        and struct.unpack_from("<I", image, len(image) - 4)[0] in (0xFFFFFFFF, check),
        "Invalid trailer CRC",
    )
    image = image[:-4] + struct.pack("<I", check)
    files = {stem + ".bin": image}
    # Only ship the matching build assets. Never copy arbitrary user files.
    header = (directory / "field_text.h").read_text(encoding="ascii")
    slots = re.findall(r"^#define HELP_\w+ (\d+), 0x([0-9a-fA-F]+)u$", header, re.M)
    require(
        len(slots) == 17 and [int(x) for x, _ in slots] == list(range(17)),
        "Unexpected Help pack",
    )
    for slot, checksum in slots:
        name = f"RRSA/HELP/{int(slot):02d}.TXT"
        data = (directory / name).read_bytes()
        require(
            0 < len(data) < 260 and crc32(data) == int(checksum, 16),
            "Bad Help page " + name,
        )
        files[name] = data
    name = "RRSA/LOGO.RLE"
    logo = (directory / name).read_bytes()
    require(
        f"#define RR_LOGO_CRC 0x{crc32(logo):08x}u" in header
        and f"#define RR_LOGO_LEN {len(logo)}\n" in header
        and all(x < 192 for x in logo)
        and sum((x & 31) + 1 for x in logo) == 288 * 61,
        "Bad logo",
    )
    files[name] = logo
    return version, files


def pack(directory, stem, out):
    version, files = collect(directory, stem)
    out.mkdir(exist_ok=True, parents=True)
    archive = out / ("RadioRecceSA-" + stem + ".zip")
    with zipfile.ZipFile(archive, "w") as z:
        for name, data in files.items():
            entry = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            # Keep FAT metadata identical on Linux and Windows hosts.
            entry.create_system = 0
            entry.external_attr = 0x20
            z.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(archive) as z:
        require(
            z.namelist() == list(files)
            and all(z.read(k) == v for k, v in files.items()),
            "ZIP verification failed",
        )
    binary = stem + ".bin"
    (out / binary).write_bytes(files[binary])
    (out / (stem + ".sha256")).write_bytes(
        "".join(
            f"{sha256(v).hexdigest()}  {k}\n"
            for k, v in [(archive.name, archive.read_bytes()), *files.items()]
        ).encode("ascii")
    )
    print(
        version,
        len(files[binary]),
        "bytes, installed CRC32",
        f"{crc32(files[binary]):08X}",
        archive,
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("stem")
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    pack(args.build, args.stem, args.out)
