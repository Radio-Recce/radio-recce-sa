"""Exercise the linked Spectrum action using synthetic RF and the ARM UI."""
import struct
import sys
from pathlib import Path

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0

from sa_sim import Display
from test_receiver import hook
from test_rf_controls import Board, PORT_A, SPI
from test_sa_sim import lcd_string, simulated_jog, tap_home
from test_usb_recovery import MODELS


class Live(Display):
    def __init__(self, elf, model, portrait=False, theme="normal"):
        self.writes = []
        self.readings = []
        self.events = []
        super().__init__(elf, portrait, theme == "night", sunlight=theme == "sun")
        self.call("factory_hardware", *MODELS[model])
        tap_home(self, 4)
        self.put("_f_start", 88000000, 8)
        self.put("_f_delta", 50000, 8)
        self.put("setup_frequency_step", 50000, 8)
        self.put("actual_rbw_x10", 1000, 2)
        self.put("dirty", 0)
        self.put("old_attenuation", 8)
        # F303 settings and marker layout. Marker 0, bin 200, 98 MHz.
        self.base = self.sym["setting"]
        for offset, fmt, val in [(454, "H", 1), (458, "H", 450), (460, "h", 8),
                                 (468, "h", -1), (560, "Q", 50000),
                                 (617, "B", 1), (620, "h", 200), (624, "Q", 98000000)]:
            self.cpu.mem_write(self.base+offset, struct.pack("<"+fmt, val))
        addr = self.sym["drawMessageBox"] & ~1
        self.cpu.hook_add(UC_HOOK_CODE, self.message, None, addr, addr)

    def use_pad_driver(self):
        # Run the linked driver through the SPI write and latch. The jog
        # simulator maps its own GPIO page, so exercise jog separately.
        self.cpu.mem_map(PORT_A, 4096)
        self.cpu.mem_map(SPI, 4096)
        self.cpu.mem_write(SPI+8, b"\x03")
        for base in (PORT_A, SPI):
            self.cpu.hook_add(UC_HOOK_MEM_WRITE, Board.write.__get__(self), None, base, base+31)
        hook(self, "set_SPI_mode", 0)
        hook(self, "my_microsecond_delay", 0)
        self.driver = True

    def message(self, cpu, *args):
        self.text = lcd_string(cpu, cpu.reg_read(UC_ARM_REG_R0+1))

    def stub(self, cpu, addr, size, value):
        if addr == self.sym["PE4302_Write_Byte"] & ~1:
            pad = cpu.reg_read(UC_ARM_REG_R0)
            self.writes.append(pad)
            if getattr(self, "driver", False):
                return
            self.put("old_attenuation", pad)
        super().stub(cpu, addr, size, value)

    def sample(self):
        assert self.cpu.reg_read(UC_ARM_REG_R0+1) == 1
        f = self.cpu.reg_read(UC_ARM_REG_R0+2) + (self.cpu.reg_read(UC_ARM_REG_R0+3) << 32)
        assert f == [97800000, 98200000, 98000000][len(self.readings) % 3]
        self.readings.append(f)
        return next(self.sequence)*32

    def run_check(self, expected, drop=6, change=None, jog=None, output=None):
        self.writes.clear()
        self.events.clear()
        self.readings.clear()
        self.text = ""
        pad = self.get("old_attenuation")
        series = []
        order = (0, 1, 1, 0)*2
        for high in order:
            series.extend([-102, -98, -60-high*drop])
        if change:
            series[change[0]] = change[1]
        self.sequence = iter(series)
        def snapshot():
            return [self.cpu.mem_read(self.sym[n], count) for n, count in
                    (("setting", 1584), ("measured", 7200), ("peaks", 1280), ("config", 3176))]
        before = snapshot()
        if jog:
            jog(1, long=True)
            jog(0x20)
            jog(0x20)
            assert self.get("quick") == 5
            jog(1)
        else:
            self.tap(30, 14)
            assert self.get("quick") == 0
            if output:
                self.image.save(str(output)+"-actions.png")
            self.tap(202 if self.width == 320 else 380, self.height-(86 if self.width == 320 else 28))
        assert expected in self.text, (expected, self.text, self.writes)
        assert self.get("quick") == 255 and self.get("old_attenuation") == pad
        assert snapshot() == before
        if getattr(self, "driver", False):
            assert Board.controls(self) == [("pad", v) for v in self.writes]
        if self.writes:
            assert self.writes == [pad+12*b for b in order[:len(self.writes)-1]] + [pad]
            assert "98" in self.text
            assert change or len(self.readings) == 24
        else:
            assert not self.readings and expected in ("Check unavailable", "Center the peak", "Select a peak")
        if output:
            self.popup.save(str(output)+"-result.png")


def cases(elf, model):
    s = Live(elf, model)
    s.use_pad_driver()
    for db, expected in [(6, "Level consistent"), (0, "Possible internal peak"),
                         (2, "Possible internal peak"), (4, "Level consistent"),
                         (3, "Inconclusive"), (10, "Inconclusive")]:
        s.run_check(expected, db)
    for change in [(0, -65), (4, -70), (5, -80), (8, 300), (10, -160), (23, -95)]:
        s.run_check("Inconclusive", change=change)
    for offset, value in [(7, 1), (408, 2), (435, 1), (436, 1), (450, 1),
                          (454, 5), (468, 0), (1533, 1)]:
        addr = s.base+offset
        size = 2 if offset == 468 else 1
        old = bytes(s.cpu.mem_read(addr, size))
        s.cpu.mem_write(addr, value.to_bytes(size, "little"))
        s.run_check("Check unavailable")
        s.cpu.mem_write(addr, old)
    for name, value in [("dirty", 1), ("old_attenuation", 7), ("host_lna", 1),
                        ("host_cal", 1), ("force_signal_path", 1), ("vbwSteps", 9)]:
        old = s.get(name)
        s.put(name, value)
        s.run_check("Check unavailable")
        s.put(name, old)
    for pad in (48, 49, 60):
        s.put("old_attenuation", pad)
        s.cpu.mem_write(s.base+460, bytes([pad]))
        s.run_check("Check unavailable" if pad > 48 else "Level consistent")
    s.put("old_attenuation", 8)
    s.cpu.mem_write(s.base+460, b"\x08")
    s.cpu.mem_write(s.base+624, struct.pack("<Q", 88000000))
    s.run_check("Center the peak")
    s.cpu.mem_write(s.base+437, b"\xff")
    s.run_check("Select a peak")
    for name, value in [("history_row", 0), ("sweep_mode", 0), ("sigint_rec", 1)]:
        size = 2 if name == "history_row" else 1
        old = s.get(name, size)
        s.put(name, value, size)
        s.call("quick_open")
        s.call("quick_count")
        assert s.cpu.reg_read(UC_ARM_REG_R0) == 6
        s.tap(440, s.height-28)
        assert s.get("quick") == 255 and not s.writes
        s.put(name, old, size)
    print(model, "synthetic levels, busy states, restoration and limits passed")


def strings(elf):
    s = Display(elf)
    def call(name, *args):
        s.call("__wrap_str"+name, *args)
        return s.cpu.reg_read(UC_ARM_REG_R0)
    a, b = 0x2000c001, 0x2000c403
    for data in (b"", b"a", b"\xff\x80", b"123456789"*64):
        s.cpu.mem_write(a, data+b"\0X")
        s.cpu.mem_write(b, b"."*(len(data)+2))
        assert call("len", a) == len(data)
        assert call("cpy", b, a) == b
        assert s.cpu.mem_read(b, len(data)+2) == data+b"\0."
        assert call("cmp", a, b) == 0
        for byte in (0, 97, 56, 255, 300):
            i = (data+b"\0").find(bytes([byte & 255]))
            assert call("chr", a, byte) == (0 if i < 0 else a+i)
        s.cpu.mem_write(b, b"\x7f\0")
        diff = call("cmp", a, b)
        assert bool(diff >> 31) == (data < b"\x7f")
    print("linked string routines passed")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Enable assertions")
    elf = sys.argv[1]
    strings(elf)
    for model in MODELS:
        cases(elf, model)
    for portrait in (False, True):
        for theme in ("normal", "night", "sun"):
            s = Live(elf, "ZS406", portrait, theme)
            out = Path(sys.argv[2])/f"{s.width}-{theme}" if len(sys.argv) > 2 else None
            s.run_check("Possible internal peak", 0, output=out)
            s.run_check("Level consistent", jog=simulated_jog(s))
    print("touch and jog passed in both orientations and all three themes")
