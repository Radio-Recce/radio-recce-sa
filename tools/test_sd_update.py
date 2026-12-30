"""Run the linked F303 FatFs and update preflight against a synthetic FAT16 card.

Only the block interface and display are simulated. Never enter the flash writer.
"""

import struct
import sys
import zipfile
from zlib import crc32
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_LR
from sa_sim import Display
from test_receiver import hook


def volume(name, data, gap):
    sectors = 8192
    card = bytearray(sectors * 512)
    card[:11] = b"\xeb\x3c\x90MSDOS5.0"
    struct.pack_into("<HBHBHHBHHH", card, 11, 512, 1, 1, 1, 32, sectors, 248, 32, 32, 2)
    card[38] = 41
    card[54:62] = b"FAT16   "
    card[510:512] = b"\x55\xaa"
    struct.pack_into("<HH", card, 512, 0xFFF8, 0xFFFF)
    root = 33 * 512
    stem, ext = name.upper().split(".")
    struct.pack_into(
        "<8s3sB14xHI",
        card,
        root,
        stem.ljust(8).encode(),
        ext.encode(),
        32,
        2,
        len(data),
    )
    n = (len(data) + 511) // 512

    def cluster(i):
        return 2 + i + (i // gap if gap else 0)

    for i in range(n):
        struct.pack_into(
            "<H", card, 512 + 2 * cluster(i), cluster(i + 1) if i + 1 < n else 0xFFFF
        )
        pos = (35 + cluster(i) - 2) * 512
        block = data[i * 512 : (i + 1) * 512]
        card[pos : pos + len(block)] = block
    return card


class Card(Display):
    def stub(self, cpu, addr, size, value):
        if addr == self.sym["f_mount"] & ~1:
            return
        super().stub(cpu, addr, size, value)

    def __init__(self, path):
        super().__init__(path)
        self.card = True
        self.put("Stat", 0)

        def forbidden():
            raise AssertionError("unexpected write")

        for name in ("disk_write", "fwu_start", "fwu_flash_erase", "fwu_flash_program"):
            hook(self, name, forbidden)
        for name, val in [
            ("disk_initialize", 0),
            ("disk_read", self.read),
            ("fwu_sd_read_sector", self.raw),
            ("set_SPI_mode", 0),
            ("SD_BlockAddressing", 1),
        ]:
            hook(self, name, val)

    def reg(self, i):
        return self.cpu.reg_read(UC_ARM_REG_R0 + i)

    def read(self):
        pos = self.reg(2) * 512
        self.cpu.mem_write(self.reg(1), bytes(self.disk[pos : pos + self.reg(3) * 512]))
        return 0

    def raw(self):
        pos = self.reg(0) * 512
        block = self.disk[pos : pos + 512]
        if self.bad and self.seen == 1:
            block[2] ^= 1
        self.cpu.mem_write(self.reg(1), bytes(block))
        self.seen += 1
        return 1

    def prepare(self, name, data, gap=0, bad=False):
        self.disk = volume(name, data, gap)
        self.bad = bad
        self.seen = 0
        p, h = 0x2000B000, 0x2000B100
        self.cpu.mem_write(p, name.encode() + b"\0")
        self.call("fwu_read_header", p, h)
        if self.reg(0):
            return self.reg(0)
        # Allow for three CRC passes and the full raw page read.
        end = 0x803FF00
        self.cpu.reg_write(UC_ARM_REG_SP, 0x2000FFF0)
        self.cpu.reg_write(UC_ARM_REG_LR, end + 1)
        self.cpu.reg_write(UC_ARM_REG_R0, p)
        self.cpu.reg_write(UC_ARM_REG_R0 + 1, h)
        self.cpu.emu_start(self.sym["fwu_prepare"] | 1, end, count=170000000)
        assert self.cpu.reg_read(UC_ARM_REG_PC) == end
        return self.reg(0)


def check(path, archive):
    with zipfile.ZipFile(archive) as z:
        (name,) = [k for k in z.namelist() if k.lower().endswith(".bin")]
        data = z.read(name)
    assert struct.unpack("<I", data[-4:])[0] == crc32(data[:-4]) != 0xFFFFFFFF
    s = Card(path)
    for gap in (0, 40):
        result = s.prepare(name, data, gap)
        assert result == 0, (gap, result)
        assert s.seen == (len(data) + 511) // 512
        s.call("fwu_extent_count")
        print(s.seen, "raw sectors verified in", s.reg(0), "extents", flush=True)
    for pos, err in [(416, 6), (428, 7), (4, 9), (-12, 10), (2048, 11), (-1, 11)]:
        changed = bytearray(data)
        changed[pos] ^= 1
        result = s.prepare(name, changed)
        assert result == err, (pos, result, err)
    assert s.prepare(name, data[:-1]) == 8
    assert s.prepare(name, data, gap=1) == 12
    assert s.prepare(name, data, bad=True) == 13
    print(
        "Rejected bad header, model, reset vector, trailer, body, CRC, truncation, excess fragmentation and raw read mismatch"
    )


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Enable assertions")
    check(*sys.argv[1:])
