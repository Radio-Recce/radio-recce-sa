"""Offline ARM checks for the F303 receiver port. No device or saved user data."""
import struct
import sys

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_S0

from sa_sim import Display


def hook(s, name, result):
    address = s.sym[name] & ~1
    s.cpu.hook_add(UC_HOOK_CODE, s.stub, result, address, address)


def checksum(data):
    value = 0
    for word, in struct.iter_unpack('<I', data[:-8]):
        value = (((value << 1) | (value >> 31)) + word) & 0xffffffff
    struct.pack_into('<Q', data, len(data)-8, value)


def config_tests(path):
    s = Display(path)
    cfg = s.sym['config']
    def snapshot():
        return bytes(s.cpu.mem_read(cfg, 3176))
    writes = []
    hook(s, 'config_save', lambda: writes.append(snapshot()) or 0)
    def recall(data):
        s.cpu.mem_write(0x803c000, bytes(data))
        s.call('config_recall')
        return s.cpu.reg_read(UC_ARM_REG_R0)

    # Build 462 saved layout. Realistic old offsets must not activate a curve.
    old = bytearray(snapshot())
    assert len(old) == 3176 and struct.unpack_from('<I', old)[0] == 0x434f4e6e
    old[72:80] = struct.pack('<4h', 420, 600, 3500, 3321)
    old[128:140] = struct.pack('<3f', -0.5, 0.5, 3.0)
    old[3136:3139] = bytes([1, 1, 0])
    old[1148:1156] = struct.pack('<Q', 123456789)
    checksum(old)
    assert recall(old) == 0 and snapshot() == old and not writes
    bad = old.copy()
    bad[130] ^= 1
    assert recall(bad) != 0 and snapshot() == old and not writes

    # A synthetic 151 record tests the field-by-field migration including
    # the four-byte shift before the grids. Only this path should save.
    legacy = bytearray(3168)
    struct.pack_into('<I', legacy, 0, 0x434f4e67)
    legacy[72:80] = old[72:80]
    legacy[128:140] = old[128:140]
    legacy[1144:3064] = old[1148:3068]
    legacy[3076:3084] = old[3080:3088]
    legacy[3132:3135] = old[3136:3139]
    checksum(legacy)
    assert recall(legacy) == 0 and writes == [snapshot()]
    for start, end in [(72,80),(128,140),(1148,3068),(3080,3088),(3136,3139)]:
        assert snapshot()[start:end] == old[start:end]

    centre = 977400000
    def limits(blob, rbw, delta=0):
        s.cpu.mem_write(cfg+128, blob)
        s.cpu.mem_write(cfg+3080, struct.pack('<Q', centre))
        s.cpu.mem_write(s.sym['setting']+592, struct.pack('<Q', centre+delta))
        s.put('actual_rbw_x10', rbw, 2)
        s.put('dynamic_spur_IF', 0, 8)
        s.call('fill_spur_table')
        return s.get('spur_shift_min',4), s.get('spur_shift_max',4)

    curve = struct.pack('<12b', -40,-20,-10,1, -5,0,-4,2, -7,-11,-15,3)
    for rbw in (3000, 6000, 8500):
        assert limits(bytes(old[128:140]), rbw) == (450000,450000)
        for marker in (3,7,11):
            partial = bytearray(curve)
            partial[marker] = 0
            assert limits(bytes(partial), rbw) == (450000,450000)
        assert limits(curve, rbw) == (625000,1000000)
        assert limits(curve, rbw, 2500000) == (450000,450000)
    for delta, expected in [(-1250000,-128),(-625000,-48),(0,0),(125000,-6),(1250000,-48)]:
        s.call('bpf_curve_level', centre+delta, 0)
        assert s.cpu.reg_read(UC_ARM_REG_R0) & 0xffff == expected & 0xffff

    # The three retired names must not write floats into a measured curve.
    hook(s, 'shell_printf', 0)
    for key in ('shift', 'shift1', 'shift2', 'shift3', 'drive2'):
        base = 0x2000f100
        s.cpu.mem_write(base, struct.pack('<II',base+8,base+32))
        s.cpu.mem_write(base+8, key.encode()+b'\0')
        s.cpu.mem_write(base+32, b'2.5\0')
        expected = bytearray(snapshot())
        if key in ('shift3','drive2'):
            struct.pack_into('<f', expected, 140 if key == 'shift3' else 152, 2.5)
        s.call('cmd_leveloffset', 2, base)
        assert snapshot() == expected, key
    assert len(writes) == 1
    print('Settings, migration, bad checksum, curve limits, interpolation and console passed')


def failure_test(path, hardware):
    # Exercise only control flow. Replace RF, acquisition, display and storage
    # with mocks. Fail after two successful stages and check rollback in RAM.
    controls = []
    refs = []
    class Released(Display):
        def stub(self,cpu,addr,size,value):
            if 'field_input' in self.sym:
                for name in ('enable_extra_lna', 'PE4302_Write_Byte'):
                    if addr == (self.sym[name] & ~1):
                        controls.append((name, cpu.reg_read(UC_ARM_REG_R0)))
            if addr==(self.sym['touch_check']&~1):
                if 'field_input' in self.sym and len(stages) >= 5:
                    assert controls[-2:] == [('PE4302_Write_Byte', 60), ('enable_extra_lna', 0)]
                    assert refs[-1] == 0xffffffff  # CAL off before the operator wait
                value=3  # EVT_TOUCH_RELEASED, including inlined wait loops
            super().stub(cpu,addr,size,value)
    s = Released(path)
    s.call('factory_hardware', *hardware)
    writes = []
    hook(s, 'config_save', lambda: writes.append(True) or 0)
    hook(s, 'set_refer_output', lambda: refs.append(s.cpu.reg_read(UC_ARM_REG_R0)) or 0)
    for name in ('selftest','test_prepare','test_acquire','test_validate',
                 'determine_direct_test_freq','set_RBW','set_sweep_frequency',
                 'set_attenuation','set_sweep_points','set_average','draw_all',
                 'set_trace_scale','set_reflevel','plot_into_index',
                 'calibration_busy','ili9341_clear_screen','ili9341_drawstring_7x13',
                 'reset_settings','ADF4351_recalculate_PFDRFout'):
        hook(s, name, 0)
    def floating(value):
        s.cpu.reg_write(UC_ARM_REG_S0, struct.unpack('<I',struct.pack('<f',value))[0])
        return 0
    hook(s,'measure_jump',lambda: floating(0))
    stages = []
    def marker():
        stages.append(True)
        return floating(-25 if len(stages) < 5 else -100)
    hook(s,'marker_to_value',marker)
    s.put('peakFreq',30100000,8)
    s.cpu.mem_write(s.sym['peakLevel'],struct.pack('<f', -35))
    cfg = s.sym['config']
    s.cpu.mem_write(cfg+3136, bytes([0,1,1]))
    s.cpu.mem_write(cfg+128, struct.pack('<3f', 1.0, 0.5, 3.0))
    original = bytes(s.cpu.mem_read(cfg,3176))
    s.call('calibrate')
    if 'field_input' in s.sym:
        assert controls[-2:] == [('PE4302_Write_Byte', 60), ('enable_extra_lna', 0)]
    assert len(stages)>=5 and not writes and not s.get('in_calibration')
    assert bytes(s.cpu.mem_read(cfg,3176)) == original
    print('Simulated late failure preserved the complete previous configuration')

    controls.clear()
    refs.clear()
    s.cpu.mem_write(s.sym['peakLevel'], struct.pack('<f', -110))
    s.call('calibrate_harmonic')
    assert not writes and refs[-1] == 0xffffffff
    assert controls[-2:] == [('PE4302_Write_Byte', 60), ('enable_extra_lna', 0)]
    assert bytes(s.cpu.mem_read(cfg, 3176)) == original, 'harmonic correction changed on failure'
    print('Weak harmonic reference preserved calibration and shut down CAL before waiting')


def backup_tests(path):
    """A failed SD restore must never reach flash or overwrite the running config."""
    s=Display(path)
    cfg=s.sym['config']
    original=bytes(s.cpu.mem_read(cfg,3176))
    valid=bytearray(original)
    valid[72:80]=struct.pack('<4h',420,600,3500,3321)
    checksum(valid)
    writes=[]
    def read():
        nonlocal offset
        _,ptr,size,count=[s.cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
        data=bytes(card[offset:offset+size])
        s.cpu.mem_write(ptr,data)
        s.cpu.mem_write(count,struct.pack('<I',len(data)))
        offset+=len(data)
        return 0
    hook(s,'f_read',read)
    hook(s,'f_close',lambda:close_error)
    hook(s,'config_save',lambda:writes.append(bytes(s.cpu.mem_read(cfg,3176))) or 0)
    corrupt=valid.copy()
    corrupt[110]^=1
    wrong=valid.copy()
    wrong[0]^=1
    checksum(wrong)
    bad_touch=valid.copy()
    bad_touch[72:80]=bytes(8)
    checksum(bad_touch)
    for card,size,close_error in ((bad_touch,3176,0),(valid,3175,0),(valid[:600],3176,0),(valid[:-1],3176,0),
                                  (corrupt,3176,0),(wrong,3176,0),(valid,3176,1)):
        offset=0
        s.call('restore_device',size)
        assert not s.cpu.reg_read(UC_ARM_REG_R0) and not writes
        assert s.cpu.mem_read(cfg,3176)==original
    card,offset,close_error=valid,0,0
    s.put('history_row',0,2)
    s.call('restore_device',3176)
    assert not writes and offset==0
    s.put('history_row',65535,2)
    s.call('restore_device',3176)
    assert s.cpu.reg_read(UC_ARM_REG_R0) and len(writes)==1
    assert writes[0][72:80]==valid[72:80]
    print('SD backup integrity, short read, close failure and valid restore passed')


if __name__ == '__main__':
    backup_tests(sys.argv[1])
    config_tests(sys.argv[1])
    from test_usb_recovery import MODELS
    for model, hardware in MODELS.items():
        print(model)
        failure_test(sys.argv[1], hardware)
