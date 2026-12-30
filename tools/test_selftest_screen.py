"""Exercise the linked self-test results page with synthetic RF verdicts."""
from pathlib import Path
import struct
import sys

from unicorn.arm_const import UC_ARM_REG_R0
from sa_sim import Display
from test_receiver import hook
from test_usb_recovery import MODELS


class Diagnostic(Display):
    release = False

    def stub(self, cpu, addr, size, value):
        if addr == self.sym['touch_check'] & ~1 and self.release:
            value = 3
            self.release = False
        super().stub(cpu, addr, size, value)


def check(elf, portrait, night, output, scenario, model):
    cable = scenario == 'cable'
    failures = {'pass': (), 'cable': (3,), 'fail': (10, 14)}[scenario]
    pauses = {'pass': [('pass', 14)], 'cable': [('cable', 3)],
              'fail': [('paused', 10), ('last', 14), ('done', 14)]}[scenario]
    s = Diagnostic(elf, portrait, night)
    s.call('factory_hardware', *MODELS[model])
    s.call('reset_settings', 0)
    refs = []
    hook(s, 'set_refer_output', lambda: refs.append(s.cpu.reg_read(UC_ARM_REG_R0)) or 0)
    for name in ('test_prepare', 'test_acquire', 'draw_all',
                 'config_recall', 'set_sweep_frequency'):
        hook(s, name, 0)
    s.cpu.mem_write(s.sym['peakLevel'], struct.pack('<f', -90 if cable else -30))
    seen = []

    def validate():
        i = s.cpu.reg_read(UC_ARM_REG_R0)
        seen.append(i + 1)
        if i + 1 in failures:
            s.cpu.mem_write(0x2000c000, b'Signal level \0')
            s.cpu.mem_write(s.sym['test_fail_cause'] + 4*i, struct.pack('<I', 0x2000c000))
            return 2
        return 1

    hook(s, 'test_validate', validate)
    last = None
    for state, count in pauses:
        refs.clear()
        s.release = last is not None
        s.call('selftest', 0)
        assert refs and refs[-1] == 0xffffffff, state
        assert s.get('test_wait') and seen == list(range(1, count+1))
        page = s.image.copy()
        # The next sweep-thread iteration must leave the same page until release.
        s.call('selftest', 0)
        assert s.image.tobytes() == page.tobytes()
        if night:
            assert all(g == b == 0 for _, (_, g, b) in page.getcolors())
        assert list(s.cpu.mem_read(s.sym['test_status'], 14)) == [
            0 if n > count else 2 if n in failures else 1 for n in range(1, 15)]
        for y in [6, *(32 + 18*i for i in range(14)), 292]:
            row = page.crop((0, y, s.width, y+16))
            assert len(row.getcolors()) > 1, (state, y)
        if last:
            assert page.crop((0,194,s.width,210)).tobytes() == last.crop((0,194,s.width,210)).tobytes()
            assert page.tobytes() != last.tobytes()
        if output:
            page.save(output / f'{s.width}-{int(night)}-{state}.png')
        last = page
    s.release = True
    s.call('selftest', 0)
    assert not s.get('test_wait') and not s.get('in_selftest')


if __name__ == '__main__':
    for model in MODELS:
        folder = Path(sys.argv[2]) / model if len(sys.argv) > 2 else None
        for portrait in (False, True):
            for night in (False, True):
                for scenario in ('pass', 'fail', 'cable'):
                    check(sys.argv[1], portrait, night, folder, scenario, model)
                print(model, 'Self-test results passed', 'portrait' if portrait else 'landscape',
                      'night' if night else 'day')
