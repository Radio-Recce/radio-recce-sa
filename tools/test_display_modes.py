"""Exercise the linked ARM display controls with simulated flash, LCD and DAC."""
import struct
import sys
from pathlib import Path

from test_receiver import checksum, hook
from test_sa_sim import check_history_jog, tap_home
from test_sd_assets import Screen
from test_usb_recovery import MODELS

FLAGS = 3164
DAC = 0x40007414


def check(elf, model, portrait):
    files = {f"RRSA/HELP/{n}.TXT": (elf.parent / f"RRSA/HELP/{n}.TXT").read_bytes()
             for n in ("02", "03")}
    saved = []
    # Seed RR572 Night with separate recording, layout and UI preferences.
    prefs = (4 << 16) | 60 | (2 if portrait else 0)

    def start(record=None):
        s = Screen(elf, files, portrait)
        s.call("factory_hardware", *MODELS[model])
        s.cpu.mem_map(0x40007000, 4096)
        cfg = s.sym["config"]
        hook(s, "config_save", lambda: saved.append(s.cpu.mem_read(cfg, 3176)) or 0)
        if record is None:
            record = s.cpu.mem_read(cfg, 3176)
            struct.pack_into("<I", record, FLAGS, prefs | 1 | (8 << 8))
        checksum(record)
        s.cpu.mem_write(0x803c000, bytes(record))
        s.call("config_recall")
        assert s.reg(0) == 0 and s.cpu.mem_read(cfg, 3176) == record
        s.call("sigint_apply_theme")
        s.call("survey_home")
        tap_home(s, 5)
        s.tap(42, 88)
        return s

    def verify(mode, level):
        assert s.get("sigint_night") == (mode == 2)
        assert s.get("sigint_sunlight") == (mode == 1)
        assert int.from_bytes(s.cpu.mem_read(DAC, 4), "little") == 40 * level
        if mode == 2:
            assert s.image.getextrema()[1:] == ((0, 0), (0, 0))
        if mode == 1:
            assert s.image.getpixel((0, 0)) == (248, 252, 248)
            colors = []
            for step in range(32):
                s.call("sigint_wf_color", step * 8)
                colors.append(s.reg(0))
            assert len(set(colors)) == 32 and 0xffff not in colors

    s = start()
    verify(2, 8)
    assert not saved
    # Mode buttons 0..2 and brightness choices 3..8 retain the callback indices.
    for button, mode, level in [(1, 1, 100), (3, 1, 5), (8, 1, 100), (6, 1, 50),
                                (0, 0, 70), (4, 0, 15), (2, 2, 8), (7, 2, 15),
                                (5, 2, 4), (1, 1, 50), (0, 0, 15), (2, 2, 4)]:
        before = len(saved)
        if button >= 3:
            s.tap(45, s.height // 2)
            cols, rows = (2, 3) if portrait else (3, 2)
            index = button - 3
        else:
            cols = rows = 3
            index = button
        xy = (s.width * (1 + 2 * (index % cols)) // (2 * cols),
              56 + (s.height - 112) * (1 + 2 * (index // cols)) // (2 * rows))
        s.tap(*xy)
        verify(mode, level)
        s.tap(*xy)
        assert len(saved) == before + 1  # Re-selecting does not wear flash.
        assert struct.unpack_from("<I", saved[-1], FLAGS)[0] & 0x00ff00be == prefs
        if button >= 3:
            s.tap(s.width - 35, s.height - 28)
            assert s.get("field_help_open") and s.opened[-1] == "RRSA/HELP/03.TXT"
            s.tap(s.width - 35, 24)
            s.tap(s.width - 35, 24)
            verify(mode, level)
        s = start(saved[-1])
        verify(mode, level)
        prior = s.image.tobytes()
        s.tap(s.width - 35, s.height - 28)
        assert s.get("field_help_open") and s.opened[-1] == "RRSA/HELP/02.TXT"
        s.tap(s.width - 35, 24)
        assert not s.get("field_help_open") and prior == s.image.tobytes()
    print(model, s.width, "mode, level, recall, Help and saved preferences passed")


def check_layout(elf, model, mode):
    s = Screen(elf, {}, night=mode == 2, sunlight=mode == 1)
    s.call("factory_hardware", *MODELS[model])
    saved = []
    hook(s, "config_save", lambda: saved.append(s.cpu.mem_read(s.sym["config"], 3176)) or 0)

    def page(menu):
        addr = s.sym["menu_stack"] + 4 * s.get("menu_current_level")
        assert int.from_bytes(s.cpu.mem_read(addr, 4), "little") == s.sym[menu], menu

    tap_home(s, 5)
    s.tap(42, 88)
    for vertical in (True, False):
        page("menu_sigint_view")
        s.tap(s.width // 2, s.height // 2)
        page("menu_layout")
        before = len(saved)
        target = (240, 150) if vertical else (150, 90)
        s.tap(*target)
        page("menu_layout")
        assert s.image.size == ((320, 480) if vertical else (480, 320))
        assert s.get("sigint_portrait") == vertical and len(saved) == before + 1
        assert bool(saved[-1][FLAGS] & 2) == vertical
        normal = 0x48 if vertical else 0x28
        assert s.rotation == normal
        active = (160, 240) if vertical else (80, 150)
        s.tap(*active)
        assert len(saved) == before + 1
        flip = (160, 360) if vertical else (400, 150)
        original = s.image.tobytes()
        s.tap(*flip)
        assert s.rotation == (normal ^ 0xc0) and s.image.tobytes() != original
        s.tap(*flip)
        assert s.rotation == normal and len(saved) == before + 3
        s.tap(*active)  # Restore focus before comparing the two frames.
        assert s.image.tobytes() == original
        s.tap(s.width - 35, s.height - 28)
        assert s.get("field_help_open")
        s.tap(s.width - 35, 24)
        page("menu_layout")
        assert s.image.tobytes() == original
        s.tap(s.width - 35, 24)
        page("menu_sigint_view")
    s.tap(s.width - 35, 24)
    page("menu_device")
    print(model, mode, "rotation, flip, redraw, Help and Back passed")


if __name__ == "__main__":
    path = Path(sys.argv[1])
    for vertical in (False, True):
        for board in MODELS:
            check(path, board, vertical)
        check_history_jog(path, vertical, False, sunlight=True)
    for board in MODELS:
        for mode in range(3):
            check_layout(path, board, mode)
