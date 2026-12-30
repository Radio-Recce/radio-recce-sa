"""Exercise linked F303 optional SD assets. Uses synthetic FatFs and LCD only.

Arguments are the original, numbered-help and boot-gated ELF, then the generated
RRSA folder. The latter two builds must have identical numbered help pages.
"""

import sys
from pathlib import Path
from struct import pack
from sa_sim import Display
from test_receiver import hook
from test_sa_sim import lcd_string
from unicorn.arm_const import UC_ARM_REG_R0

# Order of the packer slots. Drive the actual Help control using the menu identity.
MENUS = """menu_device menu_graph menu_sigint_view menu_sigint_light data_files
menu_hunt_options menu_sweep_speed menu_sigint_info menu_field_limits menu_custom
menu_sigint_hunt menu_sigint_watch menu_sigint_watchlist menu_tools
menu_sigint_bands menu_watch_options menu_summary""".split()


class Screen(Display):
    def __init__(self, elf, files, portrait=False, night=False, *, sunlight=False):
        self.error = ""
        self.opened = []
        self.closes = 0
        self.mounts = 0
        self.files = files
        super().__init__(elf, portrait, night, sunlight=sunlight)
        self.card = True
        hook(self, "f_open", self.open_file)
        hook(self, "f_read", self.read)
        hook(self, "f_close", self.close)

    def stub(self, cpu, addr, size, value):
        if addr == self.sym["f_mount"] & ~1:
            self.mounts += 1
            if self.error == "mount":
                value = 3
        super().stub(cpu, addr, size, value)

    def reg(self, i):
        return self.cpu.reg_read(UC_ARM_REG_R0 + i)

    def open_file(self):
        assert self.reg(2) == 1  # read only
        key = lcd_string(self.cpu, self.reg(1))
        self.opened.append(key)
        if self.error == "open" or key not in self.files:
            return 4
        self.data = self.files[key]
        if self.error == "crc":
            self.data = b"X" + self.data[1:]
        if self.error == "empty":
            self.data = b""
        if self.error == "oversize":
            self.data += b"?" * 300
        self.cpu.mem_write(self.reg(0) + 16, pack("<Q", len(self.data)))
        return 0

    def read(self):
        assert self.reg(1) == self.sym["spi_buffer"]
        data = self.data[: self.reg(2)]
        if self.error == "short":
            data = data[:-1]
        self.cpu.mem_write(self.reg(1), data)
        self.cpu.mem_write(self.reg(3), pack("<I", len(data)))
        return int(self.error == "read")

    def close(self):
        self.closes += 1
        return int(self.error == "close")

    def help(self, menu):
        self.put("field_help_open", 0)
        self.put("menu_current_level", 0)
        self.put("menu_stack", self.sym[menu], 4)
        self.tap(self.width - 35, self.height - 28)
        assert self.get("field_help_open")
        return self.image.tobytes()

    def logo(self, boot=True):
        self.call("draw_startup", int(boot))
        return self.image.tobytes()


def check(original, numbered, gated, folder):
    root = Path(folder)
    files = {
        p.relative_to(root.parent).as_posix(): p.read_bytes()
        for p in root.rglob("*")
        if p.is_file()
    }
    assert len(MENUS) == 17 and len(files) == 18
    for portrait in (False, True):
        for night in (False, True):
            a, b, c = [
                Screen(p, files, portrait, night) for p in (original, numbered, gated)
            ]
            assert a.logo() == b.logo() == c.logo()
            assert not b.opened and c.opened == ["RRSA/LOGO.RLE"]
            for i, menu in enumerate(MENUS):
                path = f"RRSA/HELP/{i:02}.TXT"
                ref = a.help(menu)
                for s in (b, c):
                    assert s.help(menu) == ref, (menu, s.opened[-1:])
                    assert s.opened[-1] == path and s.closes == len(s.opened)
                    assert (
                        lcd_string(s.cpu, s.sym["field_line"]).encode() == files[path]
                    )
            for menu in (
                "menu_backup",
                "menu_sigint_expert",
                "menu_sigint_sd",
                "menu_sigint_setup",
            ):
                ref = a.help(menu)
                for s in (b, c):
                    mounts = s.mounts
                    assert s.help(menu) == ref and mounts == s.mounts, menu
            print("Full pages, local instructions and artwork passed", a.width, night)
    for elf in (numbered, gated):
        for logo in ([False, True] if elf == gated else [False]):
            s = Screen(elf, files)

            def paint():
                if logo:
                    return s.logo()
                s.help("menu_graph")
                # Only the card status icon changes on removal.
                frame = s.image.copy()
                frame.paste((0, 0, 0), (42, 4, 66, 24))
                return frame.tobytes()

            good = paint()
            s.card = False
            fallback = paint()
            assert good != fallback
            if not logo:
                assert "waterfall" in lcd_string(s.cpu, s.sym["field_line"])
            s.card = True
            if logo:
                mounts = s.mounts
                assert s.logo(False) == fallback and mounts == s.mounts
            for flag in ["msc_disk_mode", "msc_enter_request"] + (
                [] if logo else ["sigint_rec", "sigint_watch_scanning", "field_shelved"]
            ):
                s.put(flag, 1)
                mounts = s.mounts
                assert paint() == fallback and s.mounts == mounts, flag
                s.put(flag, 0)
            for error in (
                "mount",
                "open",
                "empty",
                "oversize",
                "short",
                "read",
                "crc",
                "close",
            ):
                count = s.closes
                s.error = error
                assert paint() == fallback, error
                assert s.closes - count == int(error not in ("mount", "open")), error
                s.error = ""
                assert paint() == good, error
            print(
                elf, "art" if logo else "Help", "faults, contention and recovery passed"
            )


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 5:
        raise SystemExit(__doc__)
    check(*sys.argv[1:])
