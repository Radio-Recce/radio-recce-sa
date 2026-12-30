"""Exercise RR575 control order and error paths in the linked ARM image.

Run with the F303 ELF. The radio, SPI status, timing and USB host are synthetic.
No radio, filesystem on the receiver or host serial ports are accessed.
"""
import struct
import sys

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_PC

from sa_sim import Display
from test_receiver import hook, checksum
from test_usb_recovery import Receiver, MODELS, RESET, SUSPEND, DECONFIGURE, ACTIVE

PORT_A, PORT_B, SPI, DAC = 0x48000000, 0x48000400, 0x40013000, 0x40007400
END = 0x803FF01


class Board(Display):
    def __init__(self, elf, model):
        self.events = []
        self.fail = self.wrong = self.bad_clock = self.config_fail = 0
        self.clock = 0
        super().__init__(elf)
        self.cpu.mem_map(PORT_A, 0x2000)
        self.cpu.mem_map(SPI, 4096)
        self.cpu.mem_map(DAC & ~4095, 4096)
        self.cpu.mem_write(SPI + 8, b"\x03")
        self.cpu.hook_add(UC_HOOK_MEM_WRITE, self.write, None, PORT_A, PORT_B + 1023)
        self.cpu.hook_add(UC_HOOK_MEM_WRITE, self.write, None, SPI, SPI + 15)
        for name, fn in [('SI4463_do_api', self.api), ('set_SPI_mode', 0),
                         ('my_microsecond_delay', self.delay), ('SI4463_wait_CTS', 0),
                         ('draw_all', 0), ('Si446x_get_temp', 0), ('clock_above_48MHz', 0),
                         ('clock_at_48MHz', 0), ('calculate_static_correction', 0),
                         ('get_frequency_correction', 0)]:
            if name in self.sym:
                hook(self, name, fn)
        self.call('factory_hardware', *MODELS[model])
        self.call('reset_settings', 0)
        self.events.clear()

    def reg(self, i=0):
        return self.cpu.reg_read(UC_ARM_REG_R0 + i)

    def stub(self, cpu, addr, size, value):
        if getattr(self, 'stuck_dma', False) and addr in (
                self.sym['set_SPI_mode'] & ~1, self.sym['dmaChannelWaitCompletionRxTx'] & ~1):
            return
        if any(addr == (self.sym[n] & ~1) for n in
               ('perform', 'PE4302_Write_Byte', 'enable_extra_lna', 'get_attenuation')):
            return  # Execute the actual branch and attenuator drivers.
        if addr == (self.sym['chThdSleep'] & ~1):
            self.events.append(('ticks', self.reg()))
            if self.reg() == 10000:
                cpu.reg_write(UC_ARM_REG_PC, END)  # terminal error wait
                return
        super().stub(cpu, addr, size, value)

    def delay(self):
        self.events.append(('us', self.reg()))
        return 0

    def write(self, cpu, access, addr, size, value, user):
        if addr == PORT_A + 20:
            self.events.append(('initial', (value >> 8) & 1))
        if addr == SPI + 12:
            self.events.append(('spi', value))
        if addr in (PORT_A + 24, PORT_A + 26):
            if value & 256:
                self.events.append(('amp', int(addr == PORT_A + 24)))
            if value & 32768:
                self.events.append(('latch', int(addr == PORT_A + 24)))
        if addr == PORT_B + 24 and value & 128:
            self.events.append(('shutdown', 1))

    def api(self):
        cmd = bytes(self.cpu.mem_read(self.reg(), self.reg(1)))
        if not cmd:  # Configuration terminator
            return 0
        if self.config_fail:
            self.config_fail -= 1
            return -1
        if cmd[0] == 0x13:
            self.events.append(('gpio', cmd[1:6]))
            if self.fail:
                self.fail -= 1
                return -1
            if self.reg(3):
                assert self.reg(3) == 7
                reply = bytearray(c | 128 for c in cmd[1:])
                if self.wrong:
                    self.wrong -= 1
                    reply[0] ^= 1
                self.cpu.mem_write(self.reg(2), bytes(reply))
        if cmd[:4] == bytes([0x11, 0, 1, 1]):
            self.clock = cmd[4]
        if cmd == bytes([0x12, 0, 1, 1]):
            self.events.append(('read', self.clock))
            self.cpu.mem_write(self.reg(2), bytes([self.clock ^ bool(self.bad_clock)]))
            self.bad_clock = max(self.bad_clock - 1, 0)
        assert cmd[0] != 0x31  # START_TX
        return 0

    def first_point(self):
        # Stop just after input routing, before synthesizer tuning.
        def stop(cpu, addr, size, user):
            self.events.append(('oscillator', self.reg(), self.reg(1)))
            cpu.reg_write(UC_ARM_REG_PC, END)
        addr = self.sym['enable_ADF_output'] & ~1
        h = self.cpu.hook_add(UC_HOOK_CODE, stop, None, addr, addr)
        self.put('dirty', 1)
        self.call('perform', 0, 0, 30000000, 0)
        self.cpu.hook_del(h)
        assert self.events[-1][0] == 'oscillator'

    def controls(self):
        data = None
        result = []
        for event in self.events:
            if event[0] == 'spi':
                data = event[1]
            if event == ('latch', 1):
                result.append(('pad', data))
            if event[0] in ('amp', 'ticks'):
                result.append(event)
        return result

    def startup(self):
        self.call('initgpio', PORT_A, self.sym['pal_default_config'])
        self.call('PE4302_Write_Byte', 60)
        self.call('SI4463_init_rx')
        assert self.events[0] == ('initial', 0)
        assert ('amp', 1) not in self.events
        assert self.controls()[0] == ('pad', 60)

    def gpio(self):
        return [v for k, v in self.events if k == 'gpio']

    def stopped(self):
        assert self.events[-1] == ('ticks', 10000), self.events[-8:]
        assert ('shutdown', 1) in self.events[self.events.index(('amp', 0)):]
        assert ('amp', 1) not in self.events

    def usb(self):
        self.cpu.mem_map(0x1ffff000, 4096)
        self.cpu.mem_map(0x40005000, 4096)
        for name in ('bqResetI', 'chSchRescheduleS', 'touch_start_watchdog'):
            hook(self, name, 0)
        self.put('USBD1', ACTIVE)
        self.put('shell_stream', self.sym['SDU1'], 4)
        self.cpu.mem_write(self.sym['SDU1'] + 1152, struct.pack('<I', self.sym['serusbcfg']))


def faults(elf, model):
    for failures in (0, 2, 3):
        s = Board(elf, model)
        s.config_fail = failures
        s.startup()
        assert s.events.count(('us', 100000)) == min(3, 1 + failures)
        if failures == 3:
            s.stopped()
        else:
            assert s.gpio()[-1][0] == 1 and s.clock == 0
    s = Board(elf, model)
    s.bad_clock = 1
    s.call('set_refer_output', 0)
    assert s.events.count(('read', 64)) == 2 and s.gpio()[-1][0] == 7
    s.events.clear()
    s.fail = s.wrong = 1
    s.call('set_refer_output', -1)
    assert [g[0] for g in s.gpio()] == [1, 1, 1]
    s.events.clear()
    s.fail = 1
    s.call('SI4463_set_gpio', 2, 2)
    assert [g[2] for g in s.gpio()] == [2, 2]
    for fault in ('wrong', 'fail', 'bad_clock', 'busy', 'dma'):
        s = Board(elf, model)
        s.call('enable_extra_lna', 1)
        s.events.clear()
        if fault == 'dma':
            s.cpu.mem_map(0x40020000, 4096)
            s.cpu.mem_write(0x40020034, b'\x01')  # DMA1 channel 3, CNDTR
            s.stuck_dma = True
            s.call('field_input', 1)
        elif fault == 'busy':
            s.cpu.mem_write(SPI + 8, b'\x82')
            s.call('field_input', 1)
        else:
            setattr(s, fault, 3)
            s.call('set_refer_output', 0)
        s.stopped()
    print(model, 'startup, retries, wrong replies, stuck bus and terminal shutdown passed')


def routes(elf, model):
    s = Board(elf, model)
    s.call('rf_idle')
    s.call('test_prepare', 13)
    s.first_point()
    assert ('amp', 1) in s.events and s.clock == 64
    s.events.clear()
    s.call('rf_idle')
    assert s.controls() == [('pad', 60), ('amp', 0), ('ticks', 5000)]
    assert s.gpio()[-1][0] == 1
    for a in range(8):
        for b in range(8):
            for path in (a, b):
                s.events.clear()
                s.put('test_path', path, 4)
                s.put('force_signal_path', 1, 4)
                s.first_point()
                assert s.events[-1] == ('oscillator', int(path not in (4, 5)), 0)
                assert s.cpu.mem_read(s.sym['setting'] + 1533, 1)[0] == path % 2
            s.events.clear()
            s.call('field_input', 1)
            assert not s.get('force_signal_path', 4)
            assert s.controls() == [('pad', 60)] + ([('amp', 0), ('ticks', 5000)] if b % 2 else [])
    s.call('enable_extra_lna', 1)
    s.call('PE4302_Write_Byte', 0)
    s.events.clear()
    s.call('enable_extra_lna', 0)
    assert s.controls() == [('pad', 60), ('amp', 0), ('ticks', 5000), ('pad', 0)]
    print(model, 'Test 14, 64 ordered selector pairs and zero pad exit passed')


def listen_loss(elf, model):
    # The USB interrupt can run just before Listen enters its RSSI loop.
    # Without a wakeup it would wait for a physical touch or jog indefinitely.
    for event in (RESET, DECONFIGURE, SUSPEND):
        for lna, cal in ((True, False), (False, True), (True, True), (False, False)):
            s = Board(elf, model)
            s.usb()
            s.call('rf_idle')
            if lna:
                Receiver.command(s, 'lna', 'on')
            if cal:
                Receiver.command(s, 'caloutput', '30')
            s.first_point()
            s.events.clear()
            s.put('operation_requested', 0)
            Receiver.disconnect(s, event)
            assert not s.events  # no bus work in the interrupt
            assert not s.get('ui_off')
            if not (lna or cal):
                assert not s.get('operation_requested')
                continue
            reads = []
            def rssi():
                reads.append(1)
                if len(reads) == 2:
                    s.put('operation_requested', 2)  # synthetic touch to bound a failure
                return 0
            hook(s, 'Si446x_readRSSI', rssi)
            s.call('SI4432_Listen', 0)
            assert len(reads) == 1, (model, event, lna, cal, 'Listen needed a touch')
            s.call('shell_run_pending', 0)
            assert not s.get('operation_requested')
            if lna:
                assert s.controls() == [('pad', 60), ('amp', 0), ('ticks', 5000)]
            if cal:
                assert s.gpio()[-1][0] == 1
    print(model, 'Listen exits for USB-owned RF only on reset, deconfigure and suspend')


def interrupt(elf, model):
    for event in (RESET, DECONFIGURE, SUSPEND):
        for host in (True, False):
            s = Board(elf, model)
            s.usb()
            s.call('rf_idle')
            if host:
                Receiver.command(s, 'lna', 'on')
                Receiver.command(s, 'caloutput', '30')
            else:
                s.call('test_prepare', 13)
            s.first_point()
            assert ('amp', 1) in s.events
            s.events.clear()
            Receiver.disconnect(s, event)
            assert not s.events
            s.call('shell_run_pending', 0)
            if host:
                assert s.controls() == [('pad', 60), ('amp', 0), ('ticks', 5000)]
                assert s.gpio()[-1][0] == 1
            else:
                assert not s.events
    s = Board(elf, model)
    Receiver.command(s, 'lna', 'on')
    s.first_point()
    s.events.clear()
    Receiver.command(s, 'lna', 'off')
    assert s.controls() == [('pad', 60), ('amp', 0), ('ticks', 5000)]
    data = bytearray(s.cpu.mem_read(s.sym['setting'], 1584))
    struct.pack_into('<I', data, 0, 0x434f4e6d)
    data[7] = data[11] = data[1533] = 1
    struct.pack_into('<h', data, 468, 0)
    checksum(data)
    s.cpu.mem_write(0x0803d000, bytes(data))
    s.call('caldata_recall', 0)
    ram = s.cpu.mem_read(s.sym['setting'], 1584)
    assert s.reg() == 0 and not any(ram[i] for i in (7, 11, 1533))
    assert struct.unpack_from('<h', ram, 468)[0] == -1
    assert s.cpu.mem_read(0x0803d000, len(data)) == data
    print(model, 'USB loss, local independence, paused off and preset sanitization passed')


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Enable assertions')
    for model in MODELS:
        for case in (listen_loss, faults, routes, interrupt):
            case(sys.argv[1], model)
