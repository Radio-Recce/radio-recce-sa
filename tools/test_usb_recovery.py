"""Synthetic F303 USB recovery checks. No hardware, real files or RF inputs."""
import struct
import sys

from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP

from sa_sim import Display
from test_receiver import hook
from test_sa_sim import lcd_string, mount_card, tap_home


# main.c hardware table, ChibiOS USB state/event values and F303 ABI.
MODELS = {'ZS405': (2, 0), 'ZS406': (3, 1), 'ZS407': (103, 1)}
RESET, DECONFIGURE, SUSPEND = 0, 2, 3
ACTIVE = 4
PRESS, TAP, CANCEL = 1, 3, 4


class Receiver(Display):
    interrupt_press = False

    def __init__(self, path, model):
        super().__init__(path, real_touch=True)
        self.call('factory_hardware', *MODELS[model])
        assert self.get('max2871') == (model == 'ZS407')
        assert self.get('NORMAL_MAX_FREQ', 8) == (900000000 if MODELS[model][1] else 800000000)
        self.cpu.mem_map(0x1ffff000, 4096)  # synthetic UID for bus reset
        self.cpu.mem_map(0x40005000, 4096)  # USB endpoint registers
        self.cpu.mem_map(0x48000000, 4096)  # idle jog input
        for name in ('bqResetI', 'chSchRescheduleS', 'touch_start_watchdog'):
            hook(self, name, 0)
        self.put('USBD1', ACTIVE)
        self.put('shell_stream', self.sym['SDU1'], 4)
        self.cpu.mem_write(self.sym['SDU1'] + 1152, struct.pack('<I', self.sym['serusbcfg']))
        with open(path, 'rb') as f:
            symbols = ELFFile(f).get_section_by_name('.symtab')
            self.sizes = {sym.name: sym['st_size'] for sym in symbols.iter_symbols()
                          if sym.name in ('sv', 'p', 'watched', 'config')}

    def snapshot(self):
        return tuple(bytes(self.cpu.mem_read(self.sym[key], self.sizes[key]))
                     for key in ('sv', 'p', 'watched', 'config'))

    def stub(self, cpu, addr, size, value):
        if self.interrupt_press:
            if addr == self.sym['touch_wait_release'] & ~1:
                return  # exercise the linked wait loop, including touch_check
            if addr == self.sym['chThdSleep'] & ~1:
                # Substitute a suspend interrupt for one wait-loop sleep.
                self.interrupt_press = False
                self.put('USBD1', 5)
                cpu.reg_write(UC_ARM_REG_R0, self.sym['USBD1'])
                cpu.reg_write(UC_ARM_REG_R0+1, SUSPEND)
                cpu.reg_write(UC_ARM_REG_PC, self.sym['usb_event'] | 1)
                return
        super().stub(cpu, addr, size, value)

    def disconnect(self, event):
        self.put('USBD1', 5 if event == SUSPEND else 3)
        self.call('usb_event', self.sym['USBD1'], event)

    def command(self, name, *args):
        argv = 0x2000d000
        for i, arg in enumerate(args):
            ptr = argv + 16*(i+1)
            self.cpu.mem_write(argv + 4*i, struct.pack('<I', ptr))
            self.cpu.mem_write(ptr, arg.encode('ascii') + b'\0')
        self.call('cmd_' + name, len(args), argv)


def loss(path, model):
    for event in (SUSPEND, RESET, DECONFIGURE):
        s = Receiver(path, model)
        before = s.snapshot()
        s.call('set_ui', 0)
        assert s.get('ui_off')
        s.put('auto_capture', 2)
        s.put('remote_mouse_down', TAP if event == RESET else PRESS)
        s.disconnect(event)
        assert not s.get('auto_capture') and s.get('remote_mouse_down') == CANCEL
        assert s.get('bulk_failed') and s.get('ui_off')  # no drawing in ISR
        s.put('USBD1', ACTIVE)  # re-enumerated before the sweep loop could poll
        s.call('shell_run_pending', 0)
        assert not s.get('ui_off') and not s.get('ui_on_notice')
        assert s.snapshot() == before
        assert not s.get('auto_capture')
        # A late chunk from the interrupted reply cannot cross into a
        # new connection, even when the new host would accept it.
        transfers = []
        hook(s, 'bqCopyTimeout', lambda: transfers.append(True) or 1)
        s.call('shell_bulk_write', s.sym['shell_line'], 1)
        assert not transfers and not s.cpu.reg_read(UC_ARM_REG_R0)
        replies = []

        def reply():
            fmt, word = [lcd_string(s.cpu, s.cpu.reg_read(UC_ARM_REG_R0+i)) for i in (0, 1)]
            replies.append(fmt % word)
            return 0
        hook(s, 'shell_printf', reply)
        s.call('cmd_ui', 0, 0)
        assert replies == ['ui on\r\n']

    # Drop queued work before it can leave the local screen, and release
    # the waiting shell so the next session can run its own commands.
    s = Receiver(path, model)
    wakeups = []
    hook(s, 'chThdDequeueNextI', lambda: wakeups.append(True) or 0)
    s.put('shell_function', s.sym['cmd_ui'] | 1, 4)
    s.put('shell_function_flags', 1)
    s.put('shell_nargs', 1, 2)
    stale = []
    hook(s, 'cmd_ui', lambda: stale.append(True) or 0)
    s.disconnect(RESET)
    s.put('USBD1', ACTIVE)
    s.call('shell_run_pending', 0)
    assert not stale and not s.get('shell_function', 4) and len(wakeups) == 1

    # A USB event must not interrupt an independent serial console.
    s = Receiver(path, model)
    mode = s.sym['config'] + 3139
    s.cpu.mem_write(mode, bytes([s.cpu.mem_read(mode, 1)[0] | 4]))
    s.put('remote_mouse_down', PRESS)
    s.call('set_ui', 0)
    s.disconnect(SUSPEND)
    s.call('shell_run_pending', 0)
    assert s.get('remote_mouse_down') == PRESS and s.get('ui_off')


def mirror(path, model):
    s = Receiver(path, model)
    chunks = []

    def write():
        _, direction, ptr, size = [s.cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
        timeout = int.from_bytes(s.cpu.mem_read(s.cpu.reg_read(UC_ARM_REG_SP), 4), 'little')
        assert direction and 0 < timeout <= 20000
        chunks.append(bytes(s.cpu.mem_read(ptr, size)))
        return size-1 if len(chunks) == fail_at else size

    hook(s, 'bqCopyTimeout', write)
    region, pixels = 0x2000e000, 0x2000e100
    data = b'\x34\x12' * 480
    s.cpu.mem_write(pixels, data)
    for mode in (1, 2):
        def send():
            s.cpu.mem_write(region, struct.pack('<6s4h', b'bulk\r\n', 0, 0, 480, 1))
            s.call('send_region', region, pixels, len(data))

        fail_at = None
        chunks.clear()
        s.command('refresh', 'on' if mode == 1 else 'rle')
        send()
        assert chunks[0][:6] == (b'bulk\r\n' if mode == 1 else b'rle8\r\n')
        assert chunks[-1] == b'ch> ' and s.get('auto_capture') == mode
        if mode == 1:
            assert chunks[1] == data
        normal = chunks[:]
        for fail_at in range(1, len(normal)+1):
            chunks.clear()
            s.command('refresh', 'on' if mode == 1 else 'rle')
            s.put('remote_mouse_down', PRESS)
            send()
            assert not s.get('auto_capture') and s.get('remote_mouse_down') == CANCEL
            send()
            assert chunks == normal[:fail_at]  # no prompt or raw retry after failure


def stream_timeout(path, model):
    # A crashed host can stop reading while the USB device stays configured.
    # Return a short queue write in sweep two without a bus-reset callback.
    for option, writes_per_frame in [('2', 1), ('3', 4)]:
        for fail_at in range(writes_per_frame + 1, 2*writes_per_frame + 1):
            s = Receiver(path, model)
            writes = []

            def stalled():
                _, direction, ptr, size = [s.cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
                timeout = int.from_bytes(s.cpu.mem_read(s.cpu.reg_read(UC_ARM_REG_SP), 4), 'little')
                assert direction and 0 < timeout <= 20000
                writes.append(bytes(s.cpu.mem_read(ptr, size)))
                assert len(writes) <= fail_at
                return size-1 if len(writes) == fail_at else size

            hook(s, 'bqCopyTimeout', stalled)
            s.call('set_ui', 0)
            s.command('abort', 'on')
            s.command('scanraw', '450000000', '480000000', '3', option)
            assert len(writes) == fail_at
            first = b''.join(writes[:writes_per_frame])
            assert len(first) == 11 and first[0:1] == b'{' and first[-1:] == b'}'
            assert s.get('bulk_failed') and s.get('operation_requested')
            assert s.get('sweep_mode') & 1 and s.get('dirty') and not s.get('ui_off')
            # Recovery hosts normalize the console after identifying an idle unit.
            s.command('abort', 'off')
            assert not s.get('abort_enabled')


def results(path, model):
    s = Receiver(path, model)
    s.tap(44, 90)
    s.tap(360, 90)
    ranges = s.image.tobytes()
    s.tap(43, 224)
    s.tap(46, 130)
    for _ in range(80):
        if not s.advance():
            break
    else:
        raise AssertionError('Survey did not finish')
    result = s.image.tobytes()
    s.tap(320, 290)  # Save survey
    # Field and advanced builds have opposite button orders. Observe the
    # linked sv_key(x, y, w, h, label, ...) without replacing its drawing.
    keys = {}

    def record_key(cpu, addr, size, data):
        x, y, w, h = [cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
        ptr = int.from_bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_SP), 4), 'little')
        keys[lcd_string(cpu, ptr)] = (x+w//2, y+h//2)

    address = s.sym['sv_key'] & ~1
    observer = s.cpu.hook_add(UC_HOOK_CODE, record_key, None, address, address)
    s.tap(350, 220)  # Discard survey?
    s.cpu.hook_del(observer)
    before = s.snapshot()
    discard, cancel = keys['Discard'], keys['Cancel']
    s.command('touch', *map(str, discard))
    s.interrupt_press = True
    s.call('ui_process')
    assert not s.interrupt_press and s.get('remote_mouse_down') == CANCEL
    assert not s.get('last_touch_status')
    assert s.snapshot() == before
    s.tap(*cancel)
    assert s.image.tobytes() == result
    # A local press at the interrupted remote coordinate must actually
    # discard the simulated results. Catch future button-order changes.
    s.tap(320, 290)
    s.tap(350, 220)
    s.tap(*discard)
    assert s.image.tobytes() == ranges

    s = Receiver(path, model)
    mount_card(s, {})
    s.watch_demo()
    for _ in range(5):
        assert s.advance()
    s.tap(116, 293)  # Last 20 s
    assert s.get('watch_graph') and s.get('sigint_watch_scanning')
    s.tap(364, 293)  # End watch
    assert not s.get('sigint_watch_scanning') and s.get('watched', 4) == 5
    before = s.snapshot()
    s.disconnect(RESET)
    s.call('shell_run_pending', 0)
    assert s.snapshot() == before
    s.tap(440, 25)  # Back to Watch
    s.tap(100, 200)  # Watch results
    page = s.sym['menu_stack'] + 4*s.get('menu_current_level')
    assert int.from_bytes(s.cpu.mem_read(page, 4), 'little') == s.sym['menu_summary']
    assert s.snapshot() == before


def marker_toolbar(path, model):
    """A host changing tracking must update the Lock/Unlock button on the next draw."""
    s = Receiver(path, model)
    tap_home(s, 4)
    hook(s, 'draw_all_cells', 0)  # The graph does not own the toolbar.
    def bar():
        return s.image.crop((0, 264, 480, 320)).tobytes()
    s.command('marker', '1', '0')
    s.call('draw_sigint_bar')
    locked = bar()
    s.command('marker', '1', 'tracking', 'on')
    s.call('draw_sigint_bar')
    tracking = bar()
    assert locked != tracking
    for args, expected in [(('1', '0'), locked), (('1', 'tracking', 'on'), tracking),
                           (('1', 'tracking', 'off'), locked), (('off',), tracking)]:
        s.put('redraw_request', 0, 2)
        s.command('marker', *args)
        s.call('draw_all', 0)
        assert bar() == expected, args


def interrupted_navigation(path, model):
    """Suspend during the press. The pending action must not fire on release."""
    def interrupt(s, x, y):
        s.command('touch', str(x), str(y))
        s.interrupt_press = True
        s.call('ui_process')
        assert not s.interrupt_press and s.get('remote_mouse_down') == CANCEL

    for task, x, y in ((5, 440, 25), (4, 140, 290), (4, 240, 20)):
        s = Receiver(path, model)
        tap_home(s, task)
        def state():
            return tuple(s.get(k) for k in ('menu_current_level', 'ui_mode', 'sweep_mode'))
        before = state()
        interrupt(s, x, y)  # Settings Back, Spectrum Pause or Ranges
        assert state() == before

    s = Receiver(path, model)
    mount_card(s, {b'ONE.CSV': b''})
    def forbidden():
        raise AssertionError('interrupted confirmation attempted deletion')
    hook(s, 'f_unlink', forbidden)
    tap_home(s, 5)
    s.call('menu_invoke', 3)
    s.call('menu_invoke', 1)
    s.call('browser_key_press', 3)
    s.call('browser_key_press', 7)
    assert s.get('delete_name')
    interrupt(s, 80, 85)
    assert not s.get('delete_name')
    s.call('browser_key_press', 7)  # next press requires fresh confirmation
    assert s.get('delete_name')


if __name__ == '__main__':
    for model in MODELS:
        for check in (loss, mirror, stream_timeout, results, marker_toolbar, interrupted_navigation):
            check(sys.argv[1], model)
            print(model, check.__name__, 'passed')
