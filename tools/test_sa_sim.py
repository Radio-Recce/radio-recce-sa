"""Smoke tests on the actual ARM UI, with a fake LCD, RF and clock."""
import struct
import sys
from sa_sim import Display


def lcd_string(cpu,ptr):
    # A valid short string may end just below the top of simulated RAM.
    data=bytearray()
    while len(data)<260:
        n=min(260-len(data),4096-(ptr&4095))
        chunk=cpu.mem_read(ptr,n)
        data.extend(chunk.split(b'\0',1)[0])
        if 0 in chunk:
            return data.decode('ascii','replace')
        ptr+=n
    raise AssertionError('Unterminated LCD text')


def check_startup(path,portrait,night):
    """Exercise the linked sweep thread up to its first screen, before RF I/O."""
    for spectrum in (False,True):
        startup_screen(Display(path,portrait,night), spectrum)


def startup_screen(s, spectrum):
    """Stop at the first display call and leave the fixture usable for UI tests."""
    from unicorn import UC_HOOK_CODE
    s.put('ui_mode',0)
    # A preset restore can request plot updates while the logo owns the LCD.
    s.call('draw_startup', 1)
    logo=s.image.tobytes()
    s.put('sigint_booting',1)
    s.call('set_level_meter_or_waterfall')
    s.call('plot_init')
    assert s.image.tobytes()==logo
    s.put('sigint_booting',0)

    # F303 ChibiOS ch.rlist.current for chRegSetThreadName, in simulated RAM.
    s.cpu.mem_write(s.sym['ch']+24,(0x2000f000).to_bytes(4,'little'))
    for name in ('ui_init','config_save'):
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,s.stub,0,addr,addr)
    if spectrum:
        s.call('menu_start_page',0,0,0)
    calls=[]
    hooks=[]
    def observe(cpu,addr,size,name):
        calls.append(name)
        if name in ('survey_home','draw_all'):
            cpu.emu_stop()
    for name in ('survey_home','redraw_frame','draw_all'):
        addr=s.sym[name]&~1
        hooks.append(s.cpu.hook_add(UC_HOOK_CODE,observe,name,addr,addr))
    s.cpu.emu_start(s.sym['Thread1']|1,0x803ff00,count=200000)
    assert calls==(['redraw_frame','draw_all'] if spectrum else ['survey_home']),calls
    for hook in hooks:
        s.cpu.hook_del(hook)


def check_frequency_text(s):
    """The extra (fifth) ARM argument follows the 64-bit frequency on the stack."""
    out=0x2000f400
    for hz,prec,text in [(471306667,3,'471.307 MHz'), (471306499,3,'471.306 MHz'),
                         (471306500,3,'471.307 MHz'), (99999999,3,'100.000 MHz'),
                         (5100600000,3,'5.101 GHz'), (8500000,-1,'8.5 MHz'),
                         (10000,-1,'10 kHz'), (750,-1,'750 Hz')]:
        s.cpu.mem_write(0x2000fff0,prec.to_bytes(4,'little',signed=True))
        s.call('sigint_hz',out,24,hz&0xffffffff,hz>>32)
        assert bytes(s.cpu.mem_read(out,24)).split(b'\0')[0].decode()==text


def check_factory(s):
    """Verify the whole base image and all 720 factory pairs against unpacked ARM data."""
    from hashlib import sha256
    import struct
    cfg=s.sym['config']
    initial=bytes(s.cpu.mem_read(cfg,3176))
    def restore():
        s.cpu.mem_write(cfg,b'\xa5'*3176)
        s.call('factory_defaults')
        assert sha256(s.cpu.mem_read(cfg,3176)).hexdigest()=='1577a745f7f3772c3f68dbec0917b55a4181b516d023d861e4adb0c711ccb047'
    for hw,plus,expected in (
        (99,0,None),
        (99,1,'3180d1af1eedd1153f4db1756acd43b332eca56bc34c05571e03f81fad94f549'),
        (100,0,'b85a2bb45b8bce2fb7bbce4e70690e219fe25c9c6f62d05c95eeb0198ae003c6'),
        (100,1,'b85a2bb45b8bce2fb7bbce4e70690e219fe25c9c6f62d05c95eeb0198ae003c6')):
        restore()
        before=s.cpu.mem_read(cfg+188,2880)
        s.put('max2871',0)
        s.call('factory_hardware',hw,plus)
        table=s.cpu.mem_read(cfg+188,2880)
        assert (sha256(table).hexdigest()==expected if expected else table==before)
        assert s.get('max2871')==(hw>=100)
        intermediate=1070100000 if plus else 977400000
        assert struct.unpack('<Q',s.cpu.mem_read(cfg+3080,8))[0]==intermediate
        assert s.get('ULTRA_MAX_FREQ',8)==intermediate+(6300000000 if hw>=100 else 4350000000)
        assert s.get('ULTRA_THRESHOLD',8)==(800000000 if plus else 700000000)
        assert s.get('NORMAL_MAX_FREQ',8)==(900000000 if plus else 800000000)
    s.cpu.mem_write(cfg,initial)


def tap_home(s,i):
    """Six tasks in reading order, including when a Survey is paused."""
    assert 0<=i<6
    cols=2 if s.width==320 else 3
    dx,dy=(s.width-6)//cols,(s.height-56)//(6//cols)
    s.tap(6+i%cols*dx+dx//2,56+i//cols*dy+dy//2)


def check_reset(path):
    """Execute the real reset vector and C runtime up to the first driver init.
    The board oscillator setup is stubbed. This is not a physical power cycle.
    """
    import struct
    from hashlib import sha256
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_PC
    from elftools.elf.elffile import ELFFile
    s=Display(path)
    cpu=s.cpu
    with open(path,'rb') as f:
        for seg in ELFFile(f).iter_segments():
            if seg['p_type']=='PT_LOAD' and seg['p_filesz']:
                cpu.mem_write(seg['p_paddr'],seg.data())
    for base,n in ((0x20000000,40960),(0x10000000,8192)):
        cpu.mem_write(base,b'\xa5'*n)
    sp,pc=struct.unpack('<II',cpu.mem_read(0x8000000,8))
    assert pc==s.sym['Reset_Handler']|1
    cpu.reg_write(UC_ARM_REG_SP,sp)
    early=s.sym['__early_init']&~1
    cpu.hook_add(UC_HOOK_CODE,s.stub,0,early,early)
    factory=s.sym['factory_defaults']&~1
    cpu.ctl_flush_tb()  # Display already ran the initializer before reset.
    cpu.emu_start(pc,factory,count=500000)
    assert cpu.reg_read(UC_ARM_REG_PC)==factory
    ret=cpu.reg_read(UC_ARM_REG_LR)&~1
    cpu.ctl_flush_tb()
    cpu.emu_start(factory|1,ret,count=500000)
    assert cpu.reg_read(UC_ARM_REG_PC)==ret
    assert sha256(cpu.mem_read(s.sym['config'],3176)).hexdigest()=='1577a745f7f3772c3f68dbec0917b55a4181b516d023d861e4adb0c711ccb047'


def check_band_names(s):
    # Build 484 before band label packing, including first-match overlaps.
    import csv
    from hashlib import sha256
    from pathlib import Path
    digest=sha256()
    out=0x2000f300
    with (Path(__file__).resolve().parents[1]/'sigint_band_names.csv').open(newline='') as f:
        for row in csv.DictReader(f):
            lo,hi=int(row['start_kHz'])*1000,int(row['stop_kHz'])*1000
            for freq in (lo-1,lo,(lo+hi)//2,hi-1,hi):
                s.call('simple_band',freq&0xffffffff,freq>>32,out,48)
                label=bytes(s.cpu.mem_read(out,48)).split(b'\0')[0]
                # RR565 shortens two hints for portrait. Keep the 484 boundary oracle.
                original={b'Astronomy / medical':b'Radio astronomy / medical',
                          b'Aircraft ADS-B':b'Aircraft position (ADS-B)'}
                assert label not in original.values()
                digest.update(original.get(label,label)+b'\0')
    assert digest.hexdigest()=='3cb48d6cbb4df8cf1d89fdbd5d7c21ad320f0008525134e9c1214cefaab48057'


def check_fonts(s):
    """Compare all linked glyph pixels and metrics against build 455."""
    from hashlib import sha256
    from unicorn.arm_const import UC_ARM_REG_R0
    digest=sha256()
    advance=0x2000f400  # simulator scratch
    wide=sha256()
    for ch in range(0x16,127):
        s.call('font10_decode',ch,advance)
        glyph=s.cpu.mem_read(advance,28)
        wide.update(glyph)
        s.call('font10_width',ch)
        assert s.cpu.reg_read(UC_ARM_REG_R0)==14-(glyph[1]&7)
    assert wide.hexdigest()=='4b0b8d6daae08bec4c562c5bcb95015d5c18d7afda34ca490d7aed8bd65f3305'
    for name in ('s10','s14','m22','m32'):
        addr=s.sym['sfont_'+name]
        low,high,height,base=s.cpu.mem_read(addr+8,4)  # bits and packed entries pointers
        for i in range(low,high+1):
            s.call('ui_glyph',addr,i,advance)
            adv=int.from_bytes(s.cpu.mem_read(advance,4),'little')
            assert 0<adv<=24
            glyph=s.cpu.reg_read(UC_ARM_REG_R0)
            digest.update(bytes([i,adv,height,base]))
            digest.update(s.cpu.mem_read(glyph,height*((adv+7)//8)))
    assert digest.hexdigest()=='df73e68cba9748357a11fad4c3b72c140aed84b23fddf0fcb7aaaf73cd2a6552'

    # Verify the linked ARM decoder, including escaped icon pixels.
    import re
    from pack_field_pixels import source,values
    names=re.search(r'sicon_bits\[SI_COUNT\] = \{([^}]+)',source)[1].split(',')
    widths=values('sicon_size')
    assert len(names)==len(widths)==20
    for i,name in enumerate(names):
        entry=int.from_bytes(s.cpu.mem_read(s.sym['icons_entries']+2*i,2),'little')
        assert entry&31==widths[i]
        s.call('ui_pixels',s.sym['icons_bits'],entry,widths[i])
        expected=bytes(values(name.strip()))
        assert s.cpu.mem_read(s.cpu.reg_read(UC_ARM_REG_R0),len(expected))==expected



def next_page(w,h):
    return (w-36,h-94) if w==320 else (w-108,26)


def prev_page(w,h):
    return (36,h-94) if w==320 else (w-180,26)


def check_paging(path,portrait,night):
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1
    class BusyBand(Display):
        def sample(self):
            super().sample()
            i=self.cpu.reg_read(UC_ARM_REG_R0+1)
            return (-48 if i in (26,73,101,152,222,263) else -102)*32
    # UHF Wide, timed Auto ID. The fake RTC never moves, so each check must
    # time out independently, leave the rows usable and never invent a match.
    s=BusyBand(path,portrait,night)
    w,h=s.width,s.height
    s.tap(47,94)
    s.tap(w*3//4,94)
    s.tap(44,(h-116)*5//6+54)
    off=s.image.tobytes()
    s.tap(147,h-26)
    assert s.image.tobytes()!=off
    s.tap(35,132)
    for _ in range(90):
        if not s.advance(): break
    headers=set()
    lines=[]
    addr=s.sym['ui_text_clip']&~1
    def trace(cpu,addr,size,data):
        lines.append(lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1)))
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    for j in range(3):
        lines.clear()
        headers.add(s.image.crop((w-86,0,w,32)).tobytes())
        before=s.image.tobytes()
        s.tap(48,105)
        assert before==s.image.tobytes() # no navigation during a check
        s.ticks+=60000
        s.cpu.mem_write(0x40000024,s.ticks.to_bytes(4,'little'))
        s.call('survey_tick')
        if j<2:
            assert 'Auto ID in progress' in lines and 'Preparing receiver' in lines,lines
            assert lines.count('ID check failed')==j+1,lines
            assert lines.count('Waiting to identify')==1-j,lines
    assert len(headers)==3
    assert '3 ID attempts' in lines and lines.count('ID check failed')==3, lines
    assert lines.count('Recheck')==3 and 'Identify' not in lines, lines
    results=s.image.tobytes()
    # Recheck only the middle row. Stop keeps the prior result.
    lines.clear()
    s.tap(w-52,229 if portrait else 154)
    assert 'Preparing receiver' in lines and lines.count('ID check failed')==2, lines
    active=s.image.tobytes()
    s.tap(w-52,134 if portrait else 91)
    assert active==s.image.tobytes()
    s.tap(w-52,229 if portrait else 154)
    assert s.image.tobytes()==results
    s.tap(w-52,229 if portrait else 154)
    s.ticks+=60000
    s.cpu.mem_write(0x40000024,s.ticks.to_bytes(4,'little'))
    s.call('survey_tick')
    assert s.image.tobytes()==results
    # An existing row label opens the explanation without resampling.
    lines.clear()
    s.tap(58,229 if portrait else 165)
    assert {'ID check failed','What to try','Spectrum','Try again'}<=set(lines), lines
    assert 'Details' not in lines
    note=s.image.tobytes()
    s.tap(133,h-27)
    assert s.get('field_return')
    s.call('get_sweep_frequency',2)
    assert abs(s.cpu.reg_read(UC_ARM_REG_R0)-(400000000+round(112000000*73/300)))<=1
    s.tap(38,h-26)
    assert s.image.tobytes()==note
    s.tap(w-36,25)
    assert s.image.tobytes()==results
    s.tap(55,101 if portrait else 72)
    reading=s.image.tobytes()
    s.tap(w//2,99 if portrait else 80)
    s.tap(w-36,25)
    assert s.image.tobytes()==reading
    s.tap(w-36,25)
    assert s.image.tobytes()==results
    s.tap(*next_page(w,h))
    assert s.image.tobytes()!=results
    s.tap(*prev_page(w,h))
    assert s.image.tobytes()==results
    s=BusyBand(path,portrait,night)
    w,h=s.width,s.height
    tap=s.tap
    tap(47,94)
    tap(w*3//4,94)
    tap(44,(h-116)*5//6+54)
    tap(35,132)
    # Both edges of Continue survey resume the same run.
    for x in (16,140):
        tap(30,h-28)
        assert not s.advance()
        tap(x,104)
        assert s.advance()
    for _ in range(3):
        assert s.advance()
    tap(w-33,h-28)
    first=s.image.tobytes()
    first_rows=s.image.crop((0,55,w,h)).tobytes()
    tap(*prev_page(w,h))
    assert s.image.tobytes()==first  # no hidden page-one exit
    tap(*next_page(w,h))
    second=s.image.tobytes()
    assert second!=first
    tap(*next_page(w,h))
    assert s.image.tobytes()==second  # no wrapping
    tap(66,88)
    reading=s.image.tobytes()
    s.put('sweep_mode',0)  # a previously paused analyzer must come back live
    tap(172 if portrait else 221,h-(94 if portrait else 28))  # Identify
    assert s.call_active() and s.image.tobytes()!=reading
    tap(172 if portrait else 221,h-(94 if portrait else 28))  # Stop in place
    assert s.call_active() and s.image.tobytes()==reading
    tap(172 if portrait else 221,h-(94 if portrait else 28))
    s.ticks+=60000
    s.cpu.mem_write(0x40000024,s.ticks.to_bytes(4,'little'))
    s.call('survey_tick')
    assert s.image.tobytes()!=reading
    tap(w//2,99 if portrait else 80) # open the explanation explicitly
    failed=s.image.tobytes()
    tap(w-38,h-28)  # Again
    s.ticks+=60000
    s.cpu.mem_write(0x40000024,s.ticks.to_bytes(4,'little'))
    s.call('survey_tick')
    assert s.image.tobytes()==failed
    tap(130,h-28)  # Failed check -> Spectrum on the selected survey point.
    assert not s.call_active() and s.get('field_return') and s.get('sweep_mode') & 1
    s.call('get_sweep_frequency',2)
    assert abs(s.cpu.reg_read(UC_ARM_REG_R0)-(400000000+round(112000000*152/300)))<=1
    tap(40,h-28)
    assert s.call_active() and s.image.tobytes()==failed
    tap(w-36,24)
    assert s.image.tobytes()!=reading  # ID check failed is now visible in the reading.
    reading=s.image.tobytes()
    tap(w-46,h-28)  # Inspect
    tap(50,83)  # Live spectrum
    assert not s.call_active() and s.get('field_return') and s.get('sweep_mode') & 1
    # First row of page two is bin 152 of UHF Wide. The two span edges
    # can round the integer center down by one Hz.
    for kind,hz in ((2,400000000+round(112000000*152/300)),(3,1000000)):
        s.call('get_sweep_frequency',kind)
        assert abs(s.cpu.reg_read(UC_ARM_REG_R0)-hz)<=1
    tap(40,h-28)
    assert s.call_active() and s.image.tobytes()==reading
    tap(w-36,24) # Back preserves page two
    assert s.image.tobytes()!=second  # Manual labels survive even on page two.
    tap(*prev_page(w,h))
    assert s.image.tobytes()==first
    tap(*next_page(w,h))
    tap(32,h-28)
    tap(50,85)
    tap(108,h-28)
    recent=s.image.tobytes()
    tap(52,78)
    assert s.image.crop((0,55,w,h)).tobytes()==first_rows
    tap(w-36,24)
    assert s.image.tobytes()==recent
    tap(w-36,25)
    tap(33,h-28)
    tap_home(s,1)
    tap(50,h-100)
    assert s.get('menu_current_level')==2
    tap(w-39,26)  # Back from empty Watch results
    assert s.get('menu_current_level')==1 and int.from_bytes(s.cpu.mem_read(s.sym['menu_stack']+4,4),'little')==s.sym['menu_sigint_watch']


def mount_card(s,card,fail_write=False,dates=None):
    """Emulate FatFs only. Run the linked picker, serializer and UI on the ARM."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1
    s.card=True
    opened=[]
    def reg(i):return s.cpu.reg_read(UC_ARM_REG_R0+i)
    def open_file():
        name=bytes(s.cpu.mem_read(reg(1),33)).split(b'\0')[0]
        if reg(2)&2:
            if reg(2)&0x30==0x30:  # FA_OPEN_APPEND
                card.setdefault(name,bytearray())
            elif reg(2)&0x20:  # seek to end of an existing REC file only
                if name not in card: return 4
            elif name in card:
                return 8  # FR_EXIST, try the next suffix
            else:
                card[name]=bytearray()
        elif name not in card:
            return 4
        opened.append((name,reg(2)))
        s.cpu.mem_write(reg(0)+16,len(card[name]).to_bytes(8,'little'))
        return 0
    def write():
        if fail_write: return 1  # FR_DISK_ERR
        card[opened[-1][0]].extend(s.cpu.mem_read(reg(0),reg(1)))
        return 0
    def read():
        data=bytes(card[opened[-1][0]][:reg(2)])
        s.cpu.mem_write(reg(1),data)
        s.cpu.mem_write(reg(3),len(data).to_bytes(4,'little'))
        return 0
    listing=[]
    directory_ptr=None
    def directory():
        nonlocal directory_ptr
        directory_ptr=reg(0)
        folder=bytes(s.cpu.mem_read(reg(1),20)).split(b'\0')[0].rstrip(b'/')
        prefix=folder+b'/' if folder else b''
        listing[:]=[name[len(prefix):] for name in card
                    if name.startswith(prefix) and b'/' not in name[len(prefix):]]
        return 0
    def entry():
        name=listing.pop(0) if listing else b''
        stamp=dates.get(name,0) if dates else 0
        s.cpu.mem_write(reg(1),bytes(8)+struct.pack('<H',stamp)+bytes(16)+name+b'\0')
        return 0
    for name,fn in [('f_open',open_file),('f_read',read),('write_checked',write),('f_close',0),('f_opendir',directory),('f_readdir',entry),('f_closedir',0)]:
        # With LTO FatFs can inline f_closedir. Its validate() needs the
        # synthetic directory to be accepted just like the open/read stubs.
        if name=='f_closedir' and name not in s.sym:
            name='validate'
            def fn():
                assert directory_ptr is not None and reg(0)==directory_ptr
                return 0
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,s.stub,fn,addr,addr)
    # F303 FatFs uses exFAT: FIL.obj.objsize at 16 and FILINFO.fname at 26.
    return opened


def check_coverage(path,portrait,night):
    """Read the ARM display strings before saving and after a fresh boot."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    class Survey(Display):
        def sample(self):
            v=super().sample()
            return v if active else -102*32

    def boot():
        s=Survey(path,portrait,night)
        mount_card(s,card)
        def trace(cpu,addr,size,data):
            ptr=cpu.reg_read(UC_ARM_REG_R1)
            lines.append(lcd_string(cpu,ptr))
        addr=s.sym['ui_text_clip']&~1
        s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
        return s

    for broad,active,steps in [(True,False,0),(True,False,7),(True,True,7),
                               (False,False,0),(False,False,2),(False,True,2)]:
        card,lines={},[]
        s=boot()
        w,h=s.width,s.height
        s.tap(46,90)
        s.tap(46 if broad else w*3//4,90)
        if not broad:
            s.tap(44,54+(h-116)*5//6)
        s.tap(35,132)
        for _ in range(steps):
            assert s.advance()
        if not broad:
            lines.clear()
            s.tap(110,h-28)
            assert 'Paused' in lines and not s.advance()
            assert f'{steps if active else 0} of {steps} checks active' in lines
            if not steps:
                assert 'No data' in lines
        lines.clear()
        s.tap(w-33,h-28)
        for reopened in (False,True):
            if reopened:
                s=boot()
                s.tap(46,85)
                s.tap(w-113,h-28)
                lines.clear()
                s.tap(65,90)
            if broad:
                n=2 if steps else 0
                assert 'Back' in lines
                if not reopened:
                    first=s.image.tobytes()
                    s.tap(*prev_page(w,h))
                    assert first==s.image.tobytes()
                assert 'All ranges Page 1/10' in lines
                assert f'{n} of 28 checked partial' in lines and 'No data' in lines
                if steps:
                    assert ('2 of 2' if active else '0 of 2') in lines
                lines.clear()
                s.tap(*next_page(w,h))
                assert 'All ranges Page 2/10' in lines and f'{n} of 28 checked partial' in lines
                assert 'Prev' in lines
            elif not steps:
                assert 'No data. No complete checks.' in lines
            elif active:
                assert '2 of 2 checks' in lines
            else:
                assert 'No reading reached -80 dBm' in lines and 'Partial  2 checks' in lines
                assert 'Strongest reading' in lines and '-102 dBm' in lines
            s.tap(195 if portrait else 305,h-28)
            lines.clear()
            s.tap(45,54+(h-116)//2)
            assert 'Partial' in lines
            if broad:
                assert f'Ranges: {n} checked, {28-n} unchecked' in lines
                assert any(t.startswith('Most active:') for t in lines)==active
                if not active:
                    assert ('No activity observed' if steps else 'No data') in lines
            if not reopened:
                s.tap(w-33,h-28)
                assert len(card)==2
        if broad and active:
            # Reopened Report -> Saved -> Set as Previous -> Home. A new
            # quiet sweep must compare with the saved active one, not itself.
            s.tap(w-36,24)
            s.tap(w*3//4,84)
            s.tap(32,h-28)
            s.tap(45,90)
            assert s.call_active()  # Survey after returning from a reference
            s.tap(32,h-28)
            lines.clear()
            tap_home(s,3)
            assert 'Compare' in lines and 'All ranges' in lines and any('UTC' in t for t in lines)
            s.tap(w-110,h-28)
            s.tap(35,132)
            active=False
            for _ in range(3):
                assert s.advance()
            lines.clear()
            s.tap(w-33,h-28)
            assert 'Previous 100%' in lines and 'Current 0%' in lines and 'Current unchecked' in lines
            assert len(card)==2
        # Home > Compare opens available saved files immediately on a clean boot.
        # Missing coverage must not silently become a usable Previous.
        s=boot()
        tap_home(s,3)
        picker=s.image.tobytes()
        s.tap(w-34,h-28)
        assert s.image.tobytes()!=picker
        s.tap(w-34,25)
        assert s.image.tobytes()==picker
        lines.clear()
        s.tap(65,90)
        if not steps:
            assert 'Tap a time to run and compare.' not in lines
            assert 'No data' in lines or 'No data. No complete checks.' in lines
            continue
        assert 'Tap a time to run and compare.' in lines and 'Previous survey (partial)' in lines
        s.tap(w-36,25)
        assert s.image.tobytes()==picker
        s.tap(65,90)
        s.tap(40,132)
        for _ in range(steps):
            assert s.advance()
        lines.clear()
        s.tap(w-36,h-28)
        assert ('Changes Page 1/10' if broad else 'What changed?') in lines,lines
        assert len(card)==2


def check_library(path,portrait,night):
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    tap=s.tap
    card={}
    opened=mount_card(s,card)
    def home_tile(i):
        tap_home(s,i)
    def finish():
        tap(30,128)
        for _ in range(4):
            assert s.advance()
        tap(w-34,h-28)
    home_tile(0)
    tap(w*3//4,94)
    picker=s.image.tobytes()
    tap(w-110,h-28)
    assert picker!=s.image.tobytes()
    tap(110,h-28)
    assert picker==s.image.tobytes()
    tap(44,(h-116)*5//6+54)
    finish()
    result=s.image.tobytes()
    original_rows=s.image.crop((0,55,w,h-62)).tobytes()
    tap(195 if portrait else 320,h-28)
    tap(w-55,54+5*(h-116)//6)       # Discard and cancel
    assert result!=s.image.tobytes()
    tap(w-40,h-28)
    assert result==s.image.tobytes()
    tap(195 if portrait else 320,h-28)      # Save, Help, Back, Back
    store=s.image.tobytes()
    tap(w-32,h-28)
    tap(w-36,25)
    assert store==s.image.tobytes()
    tap(w-36,24)
    assert result==s.image.tobytes()
    tap(195 if portrait else 320,h-28)
    tap(58,84)
    assert len(card)==2
    notice=s.image.tobytes()
    tap(w-40,h-28)     # Compare this survey -> duration, no write or start
    assert s.image.tobytes()!=notice
    tap(w-36,25)
    assert s.image.tobytes()==notice and len(card)==2
    csv,rrs=card.values()
    assert b'type=Unspecified' in csv and rrs[:4]==b'RRS2'
    card[b'BAD.RRS']=b'truncated'
    card[b'COPY.RRS']=rrs
    card[b'FOUR.RRS']=rrs
    tap(30,h-28)
    home_tile(0)
    survey_menu=s.image.tobytes()
    tap(w-110,h-28)
    files=s.image.tobytes()
    tap(60,56+(h-118)//2)
    assert s.image.tobytes()==files  # Bad file has no active button
    tap(w-110,h-28)
    page_two=s.image.tobytes()
    tap(w-36,h-28)
    assert s.image.tobytes()!=page_two
    tap(w-36,25)
    assert s.image.tobytes()==page_two
    assert s.image.tobytes()!=files
    tap(110,h-28)
    assert s.image.tobytes()==files
    tap(65,90)
    assert s.image.tobytes()!=files and s.call_active()
    tap(w-36,24)
    assert s.image.tobytes()==files
    tap(w-36,25)
    assert s.image.tobytes()==survey_menu
    tap(30,h-28)
    home_tile(0)
    tap(w*3//4,94)
    tap(w*3//4,(h-116)*5//6+54)  # Different single range, unsaved
    finish()
    unsaved=s.image.crop((0,55,w,h)).tobytes()
    tap(30,h-28)
    home_tile(0)
    tap(w-110,h-28)
    tap(65,90)
    assert s.image.tobytes()!=files
    prompt=s.image.tobytes()
    tap(w-40,h-28)  # Cancel, return to picker
    assert s.image.tobytes()==files
    tap(65,90)
    assert s.image.tobytes()==prompt
    selected=next(name for name in card if name.endswith(b'.RRS'))
    card[selected]=b'truncated'  # card changed while prompt was open
    tap(110,h-28)
    card[selected]=rrs
    tap(w-36,25)
    tap(108,h-28)
    tap(55,85)
    assert s.image.crop((0,55,w,h)).tobytes()==unsaved
    tap(30,h-28)
    home_tile(0)
    tap(w-110,h-28)
    tap(65,90)
    assert s.image.tobytes()==prompt
    assert all(mode==1 for _,mode in opened[2:])
    s.card=False
    tap(195 if portrait else 270,h-28)  # failed save must keep the choice and the work
    assert s.image.tobytes()!=prompt and len(card)==5
    s.card=True
    tap(195 if portrait else 270,h-28)
    assert len(card)==7 and card[selected]==rrs
    assert s.image.crop((0,55,w,h-62)).tobytes()==original_rows
    tap(195 if portrait else 320,h-28)
    tap(w-55,54+5*(h-116)//6)  # Close the loaded copy
    tap(110,h-28)
    # Reinsertion away from Home leaves the card pending until the next idle check.
    from PIL import Image,ImageChops
    diff=ImageChops.difference(s.image,Image.frombytes('RGB',(w,h),files)).getbbox()
    assert diff and diff[0]>=42 and diff[2]<=66 and diff[3]<=24,diff
    assert not s.get('card_checked') and len(card)==7
    # Open only replaces RAM. None of the seven files should change.
    before={name:bytes(data) for name,data in card.items()}
    tap(30,h-28)
    home_tile(0)
    tap(w*3//4,94)
    tap(w*3//4,(h-116)*5//6+54)
    finish()
    tap(30,h-28)
    home_tile(0)
    tap(w-110,h-28)
    tap(65,90)
    assert s.image.tobytes()==prompt
    tap(110,h-28)
    assert s.image.crop((0,55,w,h-62)).tobytes()==original_rows and card==before

    # A Comparison opened from page two returns to that page, not page one.
    tap(34,h-28)
    home_tile(3)
    entry=s.image.tobytes()
    tap(104,h-28)
    tap(w-110,h-28)
    page_two=s.image.tobytes()
    tap(65,90)
    assert s.image.tobytes()!=page_two
    tap(w-36,25)
    assert s.image.tobytes()==page_two
    tap(w-36,25)
    assert s.image.tobytes()==entry and card==before

    # From cold Home to a comparison in three taps, including the duration.
    s=Display(path,portrait,night)
    tap=s.tap
    pair={name:data for name,data in list(card.items())[:2]}
    before={name:bytes(data) for name,data in pair.items()}
    mount_card(s,pair)
    home_tile(3)
    picker=s.image.tobytes()
    tap(70,86)
    plan=s.image.tobytes()
    assert plan!=picker and not s.get('field_return')
    tap(w-36,25)
    assert s.image.tobytes()==picker
    tap(70,86)
    assert s.image.tobytes()==plan
    second_row=101+3*((h-197)//2)//2
    tap(50,second_row)   # Custom time
    custom=s.image.tobytes()
    assert custom!=plan
    tap(w//2,80)        # +10 sec
    assert s.image.tobytes()!=custom
    adjusted=s.image.tobytes()
    tap(w-35,h-28)
    assert s.image.tobytes()!=adjusted
    tap(w-35,25)
    assert s.image.tobytes()==adjusted
    tap(w-36,25)
    assert s.image.tobytes()==plan
    tap(w-55,second_row)  # Until stopped
    for _ in range(4):
        assert s.advance()
    tap(w-30,h-28)
    rows=s.image.tobytes()
    # Returned directly to comparison. Toggle to ordinary results and back.
    def toggle():
        tap(142,h-90) if portrait else tap(220,h-28)
    toggle()
    assert s.image.tobytes()!=rows
    toggle()
    assert s.image.tobytes()==rows
    tap(45,135 if portrait else 100)
    assert s.image.tobytes()!=rows
    tap(w-36,25)
    assert s.image.tobytes()==rows
    assert pair==before


def check_watch_logging(path):
    """Exercise the real state machine, serializer and config flag on the ARM."""
    from test_receiver import checksum, hook
    from unicorn.arm_const import UC_ARM_REG_R0
    log=b'RRSA/LOGS/EV20261212.CSV'
    writes=[]
    def boot():
        s=Display(path)
        def save():
            cfg=bytearray(s.cpu.mem_read(s.sym['config'],3176))
            checksum(cfg)
            writes.append(bytes(cfg))
            return 0
        hook(s,'config_save',save)
        if writes:
            s.cpu.mem_write(0x803c000,writes[-1])
            s.call('config_recall')
            assert s.cpu.reg_read(UC_ARM_REG_R0)==0
        s.put('watch_loaded',1)
        s.put('sigint_watch_n',1)
        s.put('sigint_watch_f',146520000,8)
        return s
    def home(): s.tap(35,289)
    def start():
        s.tap(230,90)
        s.tap(48,95)
        assert s.get('sigint_watch_scanning')
    def toggle():
        home()
        s.tap(230,90)
        s.tap(440,25)  # Back from running meters to Watch controls
        s.tap(220,205)  # Watch > Log this run
    def preference():
        home()
        s.tap(390,270)
        s.tap(390,92)
        s.tap(360,195)
    def active():
        return s.get('sigint_ev_enabled'),s.get('sigint_ev_on')
    s=boot()
    card={}
    mount_card(s,card)
    start()
    s.advance()
    assert active()==(1,1) and not writes
    home()
    assert active()==(1,1) and b',log,off' not in card[log]
    tap_home(s,1)  # Back to Watch
    home()
    def manual_log():
        s.tap(390,270)
        s.tap(60,200)
        s.tap(225,200)
    manual_log()  # Storage cannot change the Watch logger
    assert active()==(1,1) and not writes
    toggle()
    assert active()==(0,0) and not writes and s.get('sigint_watch_scanning')
    preference()
    assert active()==(0,0) and len(writes)==1 and s.get('sigint_watch_scanning')
    assert card[log].count(b',log,off')==1
    s=boot()
    card={}
    mount_card(s,card)
    start()
    s.advance()
    assert active()==(0,0) and not card
    toggle()
    assert active()==(1,1) and len(writes)==1
    preference()
    assert active()==(1,1) and len(writes)==2
    # Card removal and retry must not silently turn off the preference.
    s.card=False
    s.call('sigint_events_update')
    s.advance()
    assert active()==(1,0) and s.get('sigint_watch_scanning')
    s.card=True
    s.ticks+=310000
    s.advance()
    s.call('sigint_events_update')
    assert active()==(1,1) and b',log,resume,gap' in card[log]
    home()
    tap_home(s,1)
    s.tap(364,287)
    assert b',log,off,incomplete' in card[log] and active()==(0,0)
    assert s.get('watch_gap')
    home()
    tap_home(s,1)
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    lines=[]
    addr=s.sym['ui_text_clip'] & ~1
    def trace(cpu,addr,size,data):
        lines.append(lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1)))
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    s.tap(80,200)  # Reopen Watch results after the temporary warning.
    assert s.get('watch_gap') and 'Log incomplete' in lines, lines
    lines.clear()
    s.tap(80,90)
    assert 'Log incomplete' in lines, lines
    s.call("watch_scan_start")
    assert not s.get("watch_gap")
    s=boot()
    card={}
    mount_card(s,card)
    # Manual logging started in Storage resumes independently after Watch.
    manual_log()
    assert active()==(1,1)
    home()
    start()
    s.advance()
    s.tap(364,287)
    assert active()==(1,1) and not s.get('sigint_watch_scanning')
    home()
    manual_log()
    assert active()==(0,0) and len(writes)==2
    assert card[log].count(b',log,on')==card[log].count(b',log,off')==3
    # A present but unwritable card must not be reported as logging.
    s=boot()
    card={}
    mount_card(s,card,fail_write=True)
    start()
    assert active()==(1,0) and not card[log]
    s.advance()
    s.tap(364,287)
    assert active()==(0,0)
    # Missing card with the list already in memory still permits checking.
    s=boot()
    start()
    assert active()==(1,0)
    s.advance()
    s.tap(364,287)
    assert active()==(0,0) and s.get('watched',4)==1


def check_watch_default(path):
    """Arming either option first must use the same default as Start watch."""
    from unicorn.arm_const import UC_ARM_REG_S0
    for first in ('alarm','log','start'):
        s=Display(path)
        s.cpu.reg_write(UC_ARM_REG_S0,struct.unpack('<I',struct.pack('<f',-160.0))[0])
        s.call('set_trigger_level')
        s.call('watch_clear')
        assert struct.unpack('<f',s.cpu.mem_read(s.sym['watch_level'],4))[0]==-160
        s.put('watch_loaded',1)
        s.put('sigint_watch_n',1)
        s.cpu.mem_write(s.sym['sigint_watch_f'],struct.pack('<Q',433600000))
        if first=='log':
            s.tap(390,270)
            s.tap(60,200)
            s.tap(225,200)  # Settings > Storage > Activity log
        elif first=='start':
            s.tap(233,94)
        if first=='start':
            s.tap(54,91)
            assert s.get('sigint_watch_scanning')
        else:
            if first=='alarm':
                s.tap(391,270)
                s.tap(390,92)
                s.tap(50,190)
            assert s.get('sigint_alarm_enabled' if first=='alarm' else 'sigint_ev_enabled')
            s.call('watch_clear')
        assert struct.unpack('<f',s.cpu.mem_read(s.sym['watch_level'],4))[0]==-80


def check_field_controls(path,portrait,night):
    """Bench controls must be absent from the linked image, including title references."""
    s=Display(path,portrait,night)
    for name in ('menu_display','menu_marker_modify','menu_connection','menu_serial_speed','menu_sigint_sd_options',
                 'menu_average','menu_limit_select','menu_measure','cmd_measure',
                 'save_bitmap','made_screenshot','sigint_save_view','menu_save_traces_cb',
                 'menu_record','sigint_save_sweep','menu_traces','menu_sigint_analyzer','menu_internals','menu_trigger'):
        assert name not in s.sym,name
    for name in ('menu_sigint_expert','menu_sigint_info','menu_field_limits','calibrate',
                 'cmd_capture','sigint_rec_update'):
        assert name in s.sym,name
    w,h=s.width,s.height
    tap_home(s,4)
    s.tap(w//2,12)
    s.tap(75 if portrait else 295,390 if portrait else 222)
    assert s.get('menu_current_level')==2
    addr=s.sym['menu_stack']+8
    assert int.from_bytes(s.cpu.mem_read(addr,4),'little')==s.sym['menu_field_limits']
    s.tap(70 if portrait else 399,316 if portrait else 151)
    assert not s.get('ui_mode') and s.get('sweep_mode')&1


def simulated_jog(s):
    from unicorn import UC_HOOK_CODE
    # Feed simulated jog events through the same UI dispatcher as the handheld.
    s.cpu.mem_map(0x48000000,0x20000)
    s.cpu.mem_map(0x50000000,0x10000)
    for name,value in [('btn_check',lambda:press),('btn_wait_release',lambda:release),
                       ('touch_start_watchdog',0),('chSchRescheduleS',0)]:
        if name in s.sym:
            addr=s.sym[name]&~1
            s.cpu.hook_add(UC_HOOK_CODE,s.stub,value,addr,addr)
    def jog(key,long=False):
        nonlocal press,release
        press,release=key,4 if long else 0
        s.put('operation_requested',1)
        s.call('ui_process')
    press=release=0
    return jog


def check_simple_header(path,portrait,night):
    """Change frequency, band and strength without leaving the live view."""
    from PIL import ImageChops,Image
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    s=Display(path,portrait,night)
    w,h=s.width,92 if portrait else 54
    tap_home(s,4)
    s.call('markers_reset')
    s.put('sigint_readout_h',h)
    s.put('sigint_readout_force',1)
    s.card=True
    s.put('card_space',90)
    s.put('sigint_rec',1)
    s.put('sigint_alarm_enabled',1)
    s.put('sigint_ev_enabled',1)
    s.put('sigint_ev_on',1)
    lines=[]
    def trace(cpu,addr,size,data):
        lines.append(lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1)))
    addr=s.sym['ui_text_clip']&~1
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    def render(hz,level):
        lines.clear()
        # F303 setting_t, first marker frequency and first sample.
        s.cpu.mem_write(s.sym['setting']+624,struct.pack('<Q',hz))
        s.cpu.mem_write(s.sym['measured'],struct.pack('<f',level))
        s.call('sigint_draw_readout')
        return s.image.crop((0,0,w,h))
    render(152937000,-70)
    assert 'Business / public safety' in lines,lines
    render(151820000,-70)
    assert 'MURS ch 1' in lines,lines
    base=render(506554000,-80)
    for hz,level in [(506554000,-80),(610000000,-40),(1089900000,-67),(9999999000,-100)]:
        frame=render(hz,level)
        pixels=ImageChops.difference(frame,Image.new('RGB',frame.size,frame.getpixel((0,0))))
        half=63 if portrait else 88
        span=66 if portrait else 100
        for box in [(w//2-half,2,w//2+half,26),(w//2-span,28,w//2+span,52)]:
            x,_,right,_=pixels.crop(box).getbbox()
            assert abs(x+right-(box[2]-box[0]))<=5,(box,x,right)
        for y in (2,28):
            edge=pixels.crop((w//2+span+2,y,w,y+24)).getbbox()
            assert edge and w//2+span+2+edge[2] in (w-7,w-6,w-5),(y,edge)
        for box in ([(0,0,68,26),(190,68,w,90)] if portrait else
                    [(0,0,68,26),(74,4,134,24),(74,28,136,48)]):
            assert pixels.crop(box).getbbox()
            assert frame.crop(box).tobytes()==base.crop(box).tobytes()
    assert render(506554000,-80).tobytes()==base.tobytes()


def check_live_actions(path,portrait,night):
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    # Marker plot redraw touches the LCD controller directly.
    addr=s.sym['redraw_marker']&~1
    s.cpu.hook_add(UC_HOOK_CODE,s.stub,0,addr,addr)
    tap_home(s,4)
    s.call('set_sweep_points',450)
    s.call('markers_reset')
    s.put('sigint_readout_h',92 if portrait else 54)
    s.put('sigint_readout_force',1)
    s.call('sigint_draw_readout')
    def header():
        return s.image.crop((0,0,w,54)).tobytes()
    base=header()
    s.call('sigint_bar_touch',w-30,20)
    assert s.get('simple_reveal_on') and header()!=base
    s.call('sigint_bar_touch',w-30,20)
    assert not s.get('simple_reveal_on') and header()==base
    s.call('sigint_bar_touch',30,15)
    assert s.get('quick')==0
    s.call('sigint_bar_touch',35,h-28)
    s.call('field_running')
    assert lcd_string(s.cpu,s.cpu.reg_read(UC_ARM_REG_R0))=='Audio'
    s.call('sigint_bar_touch',w*3//4 if portrait else w*3//8,h-28)
    s.call('field_running')
    assert not s.cpu.reg_read(UC_ARM_REG_R0)


def check_spectrum_menus(path,portrait,night):
    """Drive real Spectrum menu callbacks with simulated touch events."""
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    s.put('NORMAL_MAX_FREQ',800000000,8)
    back=(w-35,25)
    def tile(i,n=11):
        cols=2 if portrait and n!=9 else (4 if n>9 else 3)
        rows=(n+cols-1)//cols
        s.tap((2*(i%cols)+1)*w//(2*cols),56+(2*(i//cols)+1)*(h-112)//(2*rows))
    def help_page():
        s.tap(w-35,h-28)
        assert s.get('field_help_open')
        s.tap(*back)
        assert not s.get('field_help_open') and s.get('menu_current_level')==2
    # The icons stay separate from Home. Unknown space must not look green.
    def status(space):
        s.put('card_space',space)
        s.call('draw_status',0,0)
        return s.image.crop((36,0,60,20)).tobytes()
    simulated_jog(s)
    missing=status(0)
    s.call('read_card_space')
    assert not s.get('card_checked')
    s.card=True
    s.call('ui_process')
    assert s.get('card_checked') and not s.get('card_space')
    assert status(0)!=missing  # failed free space read
    s.card=False
    s.call('ui_process')
    assert not s.get('card_checked')
    s.card=True
    assert missing!=status(11) and status(51)==status(12)
    if not night:
        assert len({missing,status(0),status(11),status(51),status(52)})==5
    s.put('sigint_rec_error',1)
    failed=status(90)
    s.put('sigint_rec_error',0)
    assert failed!=status(90)
    def settings():
        s.call('survey_home')
        s.tap(w*5//6,h-56)
    def page(name):
        addr=s.sym['menu_stack']+4*s.get('menu_current_level')
        assert int.from_bytes(s.cpu.mem_read(addr,4),'little')==s.sym[name],name
    for i,name in enumerate(('menu_sigint_view','menu_sigint_info','menu_watch_options',
                             'menu_sigint_sd','menu_sigint_setup','menu_sigint_expert')):
        settings()
        tile(i,6)
        page(name)
        help_page()
        s.tap(*back)
        page('menu_device')
    tile(1,6)
    for i in range(4):
        tile(i,6)
        assert s.get('menu_current_level')==3,i
        s.tap(*back)
        page('menu_sigint_info')
    tile(2,6)
    s.tap(w//2,h//2)  # Precise
    page('menu_sigint_info')
    assert s.get('ui_mode')==1
    settings()
    tile(0,6)
    tile(3,9)
    page('menu_sigint_light')
    s.tap(*back)
    tile(5,9)
    page('menu_graph')
    for i in (4,3,2,1,0):
        tile(i,7)
        page('menu_graph')
    from unicorn.arm_const import UC_ARM_REG_S0
    s.cpu.reg_write(UC_ARM_REG_S0,struct.unpack('<I',struct.pack('<f',-92.0))[0])
    s.call('set_trigger_level')
    for _ in range(2):
        tile(5,7)
        page('menu_graph')
        s.call('watch_clear')
        assert struct.unpack('<f',s.cpu.mem_read(s.sym['watch_level'],4))[0]==-92
    s=Display(path,portrait,night)
    jog=simulated_jog(s)
    tap_home(s,4)
    s.tap(w//2,h-(130 if portrait else 66))
    s.tap(44,h-105)
    assert not s.get('ui_mode')
    jog(1)
    assert not s.get('ui_mode')  # Unlock consumes the click.
    jog(1)
    assert not s.get('sweep_mode')&1


def check_spectrum(path,portrait,night):
    """Home, tool pages, peak hold, zoom recovery, hidden controls and jog."""
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    tap=s.tap
    back=(w-35,25)
    tools=(w//2,h-(130 if portrait else 66))
    ranges=(w//2,12)
    tap_home(s,4)
    assert not s.get('ui_mode') and not s.get('field_return')
    tap(240 if portrait else 180,h-28)
    assert not s.get('sweep_mode')&1
    tap(240 if portrait else 180,h-28)
    assert s.get('sweep_mode')&1
    for button in (tools,ranges):
        tap(*button)
        assert s.get('menu_current_level')==1
        page=s.image.tobytes()
        tap(w-38,h-28)
        assert s.get('field_help_open')
        tap(*back)
        assert s.image.tobytes()==page
        if button==ranges:
            tap(230 if portrait else 170,325 if portrait else 220)
            assert s.get('menu_current_level')==2
            tap(230 if portrait else 205,365 if portrait else 220)
            assert s.get('menu_current_level')==3
            tap(*back)
            assert s.get('menu_current_level')==2
            tap(*back)
            assert s.get('menu_current_level')==1
        tap(*back)
        assert s.get('ui_mode')==0
    # Keep peaks stays available through Spectrum tools.
    for _ in range(2):
        tap(*tools)
        tap(50,84)
        assert s.get('ui_mode')==0
    limits=s.cpu.mem_read(s.sym['setting']+568,16)
    s.call('sigint_zoom_in_at',98000000,0)
    assert s.get('zoom_n')==1
    tap(160 if portrait else 335,h-(86 if portrait else 28))
    assert not s.get('zoom_n') and s.cpu.mem_read(s.sym['setting']+568,16)==limits
    jog=simulated_jog(s)
    jog(1,long=True)
    assert s.get('quick')==0
    jog(0x20)
    assert s.get('quick')==6
    jog(1)
    assert s.get('quick')==255
    tap(*tools)
    tap(w*3//4,90)
    assert s.get('sigint_bar_hidden')
    jog(1)
    assert not s.get('sigint_bar_hidden') and not s.get('ui_mode')
    jog(1)
    assert not s.get('sweep_mode')&1
    jog(1)
    assert s.get('sweep_mode')&1
    tap(32,h-28)
    assert s.get('ui_mode')==1 and not s.get('menu_current_level')


def check_history_jog(path,portrait,night,*,sunlight=False):
    """Drive the real jog dispatcher and emulate LCD reads from the displayed pixels."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0
    from sa_sim import rgb
    motion=[]
    class DragDisplay(Display):
        def stub(self,cpu,addr,size,value):
            if addr==self.sym['touch_check']&~1 and motion:
                x,y=motion.pop(0)
                self.put('remote_mouse_down',1)
                self.put('last_touch_x',x,2)
                self.put('last_touch_y',y,2)
                value=1
            super().stub(cpu,addr,size,value)
    s=DragDisplay(path,portrait,night,sunlight=sunlight)
    jog=simulated_jog(s)
    tap_home(s,4)
    def read_strip():
        x,y,w,h=[s.cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
        data=bytearray()
        pixels=iter(s.image.crop((x,y,x+w,y+h)).tobytes())
        for r,g,b in zip(pixels,pixels,pixels):
            data.extend(((r<<8)|(g<<3)|(b>>3)).to_bytes(2,'big'))
        s.cpu.mem_write(s.sym['spi_buffer'],bytes(data))
        return 0
    for name,handler in [('ili9341_read_memory',read_strip),('sigint_watch_save',0)]:
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,s.stub,handler,addr,addr)
    s.call('set_sweep_points',450)
    s.call('markers_reset')
    s.call('graph_style',0,1,0)
    s.call('set_level_meter_or_waterfall')
    s.put('watch_loaded',1)
    top=s.get('sigint_readout_h')+s.get('graph_bottom',2)
    palette=[]
    for i in range(32):
        s.call('sigint_wf_color',i*8)
        palette.append(tuple(rgb(int.from_bytes(s.cpu.reg_read(UC_ARM_REG_R0).to_bytes(2,'little'),'big'))))
    region=(6,top,s.width-44,top+12)
    for y in range(top,top+12):
        for x in range(6,s.width-44):
            s.image.putpixel((x,y),palette[(x+y)%32])
    original=s.image.crop(region).tobytes()
    s.put('rows',2,2)
    s.cpu.mem_write(s.sym['peaks'],struct.pack('<HhIHhI',100,-50,11000,200,-70,10000))
    jog(1)
    assert s.get('history_row',2)==0 and s.get('cursor',2)==100
    assert not s.get('jog_freq')
    for expected in (1,0):
        s.call('sigint_bar_touch',32,36)
        assert s.get('jog_freq')==expected and s.get('cursor',2)==100
    line=s.image.getpixel((6,top))
    assert line==((176,0,0) if night else (0,0,0) if sunlight else (248,252,248)),line
    assert all(s.image.getpixel((i,top))==line for i in range(7,50))
    # History uses the same centered frequency, marker state and meter as live.
    from PIL import Image, ImageChops
    width=s.width
    pixels=ImageChops.difference(s.image,Image.new('RGB',s.image.size,s.image.getpixel((0,0))))
    assert pixels.crop((6,28,70,52)).getbbox()
    assert pixels.crop((width-26,2,width,24)).getbbox()
    x,_,end,_=pixels.crop((width//2-68,28,width//2+68,52)).getbbox()
    assert abs(x+end-136)<=5
    jog(0x20)
    assert s.get('cursor',2)==200
    jog(1,long=True)
    target=s.get('picked',8)
    assert 88000000<target<108000000,target
    jog(0x10)  # Listen, then Add to Watch
    jog(1)
    assert s.get('sigint_watch_n')==1 and s.get('sigint_watch_f',8)==target
    assert s.get('history_row',2)==1
    s.call('sigint_bar_touch',s.width//2,32)
    jog(0x10)
    jog(0x10)
    jog(1)
    jog(0x10)
    assert s.get('history_row',2)==0 and s.get('cursor',2)==200
    s.call('sigint_bar_touch',265 if portrait else 200,s.height-28)
    assert s.get('cursor',2)==100
    jog(1)
    assert s.get('jog_freq') and s.get('history_row',2)==0
    jog(0x10)
    assert s.get('cursor',2)==101 and s.get('history_row',2)==0
    jog(0x20)
    assert s.get('cursor',2)==100 and s.get('history_row',2)==0
    jog(1)  # Moving cancels the double click.
    assert not s.get('jog_freq')
    jog(0x20)
    assert s.get('history_row',2)==1 and s.get('cursor',2)==100
    jog(1)
    s.cpu.mem_write(0x40000024,(5000).to_bytes(4,'little'))
    jog(1)  # Slow presses switch axes.
    assert not s.get('jog_freq') and s.get('history_row',2)==1
    jog(1)  # Rapid second press resumes.
    assert s.get('sweep_mode')&1 and s.get('history_row',2)==65535
    assert s.image.crop(region).tobytes()==original
    # A single waterfall press must select both coordinates immediately.
    # This also covers a USB touch already released by the next poll.
    s.call('sigint_bar_hide',1)
    assert s.get('sigint_bar_hidden')
    s.call('sigint_bar_touch',136,top+1)
    assert not s.get('sigint_bar_hidden') and s.get('history_row',2)==1
    assert s.get('cursor',2)*(width-49)//450==130
    for x,y in [(56,top+1),(186,top+1),(106,top)]:
        motion.append((x,y))
        s.call('sigint_bar_touch',56,top)
        assert not motion and s.get('history_row',2)==y-top
        assert s.get('cursor',2)*(width-49)//450==x-6
    s.put('remote_mouse_down',0)
    for dx,row in [(50,1),(140,0),(0,1),(width-50,0)]:
        s.call('sigint_bar_touch',6+dx,top+row)
        assert not s.get('sweep_mode')&1 and s.get('history_row',2)==row
        assert s.get('cursor',2)*(width-49)//450==dx
    s.call('sigint_bar_touch',265 if portrait else 200,s.height-28)
    assert s.get('cursor',2)==100  # Unlock follows the row peak again.
    # Both graphs must show the same fourfold expansion. Check the original
    # palette survives moving the marker, repeated zooms and a direct Resume.
    zoom=(50,s.height-86) if portrait else (280,s.height-28)
    span=width-49
    for dx in (span//2,0,span-1):
        s.call('sigint_bar_touch',6+dx,top)
        before=s.image.crop(region).tobytes()
        s.call('sigint_bar_touch',*zoom)
        left=s.get('zoom_left',2)
        assert left==max(0,min(dx-span//8,span-1-(span-1)//4)),left
        assert s.image.crop(region).tobytes()!=before
        for i in range(span):
            if abs(i-(dx-left)*4)<=4: continue
            c=s.image.getpixel((6+i,top+1))
            expected=palette[(6+left+i//4+top+1)%32]
            assert all((a&mask)==(b&mask) for a,b,mask in zip(c,expected,(240,240,224))), (i,c,expected)
        s.call('sigint_bar_touch',*zoom)
        assert s.image.crop(region).tobytes()==before
    s.call('sigint_bar_touch',*zoom)
    left=s.get('zoom_left',2)
    for y in (top+1,top-12):
        s.call('sigint_bar_touch',86,y)
        assert s.get('cursor',2)*span//450==left+20
        marker=(248,0,0) if night else (0,0,0) if sunlight else (232,236,240)
        assert s.image.getpixel((86,top-15))==marker, s.image.getpixel((86,top-15))
        assert s.image.getpixel((86,top+9))==line
    s.call('sigint_bar_touch',265 if portrait else 200,s.height-28)
    assert s.get('cursor',2)==200
    assert 0<=200*span//450-s.get('zoom_left',2)<=(span-1)//4
    s.call('sigint_bar_touch',160 if portrait else 120,s.height-28)
    assert s.get('sweep_mode')&1 and s.image.crop(region).tobytes()==original

    # Exercise a full large waterfall, including rows beyond peak storage.
    s.call('graph_style',0,3,0)
    s.call('set_level_meter_or_waterfall')
    top=s.get('sigint_readout_h')+s.get('graph_bottom',2)
    bottom=s.height-s.get('sigint_bar_h')-s.get('sigint_info_h')
    region=(6,top,6+span,bottom)
    for y in range(top,bottom):
        for x in range(6,6+span):
            s.image.putpixel((x,y),palette[(x+y)%32])
    s.put('rows',min(128,bottom-top),2)
    original=s.image.crop(region).tobytes()
    s.call('sigint_bar_touch',86,top+1)
    s.call('sigint_bar_touch',*zoom)
    assert s.image.crop(region).tobytes()!=original
    s.call('sigint_bar_touch',160 if portrait else 120,s.height-28)
    assert s.image.crop(region).tobytes()==original


def wait_after_stop(s):
    # Advance the simulated 10 kHz system clock past the second-tap guard.
    s.ticks+=5000
    s.cpu.mem_write(0x40000024,struct.pack('<I',s.ticks))


def check_watch_routes(path,portrait,night):
    from unicorn.arm_const import UC_ARM_REG_R0
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    back=(w-39,26)
    def page(name):
        addr=s.sym['menu_stack']+4*s.get('menu_current_level')
        assert int.from_bytes(s.cpu.mem_read(addr,4),'little')==s.sym[name],name
    def count():
        s.call('current_menu_get_count')
        return s.cpu.reg_read(UC_ARM_REG_R0)
    jog=simulated_jog(s)
    tap_home(s,1)
    page('menu_sigint_watch')
    s.tap(43,91)  # Unreadable card
    assert s.popup and not s.get('sigint_watch_scanning')
    s.put('watch_loaded',1)
    s.tap(43,91)  # No channels, go straight to add
    page('menu_sigint_watchlist')
    assert count()==3  # manual, marker, Back
    s.tap(*back)
    page('menu_sigint_watch')
    for size in range(1,9):
        s.put('sigint_watch_n',size)
        for i in range(size):
            s.cpu.mem_write(s.sym['sigint_watch_f']+8*i,(146520000+i*25000).to_bytes(8,'little'))
        s.tap(w*3//4,92)
        page('menu_sigint_watchlist')
        assert count()==size+4
        if size==8:
            # A full list cannot accept another frequency or lose a channel.
            s.call('watch_add',147000000,0)
            assert s.get('sigint_watch_n')==8
            s.call('menu_invoke',3)
            assert s.get('watch_pending_delete')==0
            s.tap(w-34,h-28)
            s.tap(*back)
            assert s.get('watch_pending_delete')==255 and s.get('sigint_watch_n')==8
        s.tap(*back)
        page('menu_sigint_watch')
        s.tap(47,95)
        page('menu_summary')
        assert count()==size+3 and s.get('sigint_watch_scanning')
        s.tap(w-122,27)  # former End position is inert
        assert s.get('sigint_watch_scanning')
        if size==8:
            jog(0x10)  # highlight first channel
            assert s.get('selection')==0
            jog(0x20)  # wrap to Back
            assert s.get('selection')==size+2
            jog(0x20)
            jog(0x20)  # Last 20 s
            assert s.get('selection')==size
            jog(1)
            assert s.get('watch_graph') and s.get('sigint_watch_scanning')
            jog(0x10)  # End watch
            assert s.get('selection')==size+1
            jog(1)
        else:
            s.tap(w-116,h-27)
        assert not s.get('sigint_watch_scanning') and count()==size+3
        if size==8:
            wait_after_stop(s)
            jog(0x20)  # Back
            jog(0x20)  # Discard
            assert s.get('selection')==size+1
            jog(1)
            page('watch_confirm')
            jog(0x10)
            assert s.get('selection')==0  # Cancel is first
            jog(1)
            page('menu_summary')
            jog(0x10)  # Back
            assert s.get('selection')==size+2
            jog(1)
        else:
            s.tap(*back)
        page('menu_sigint_watch')
    s.tap(*back)
    assert s.get('menu_current_level')==0


def check_guide_wrap(path,portrait):
    """Render every full-page guide with the linked fonts and check all words fit."""
    import ast
    import re
    from pathlib import Path
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R3
    s=Display(path,portrait,False)
    lines=[]
    def trace(cpu,addr,size,data):
        lines.append((cpu.reg_read(UC_ARM_REG_R3),lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1))))
    addr=s.sym['ui_text_clip']&~1
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    scratch=0x2000f300
    def width(font,word):
        s.cpu.mem_write(scratch,word.encode('ascii')+b'\0')
        s.call('ui_text_w',s.sym[font],scratch)
        return s.cpu.reg_read(UC_ARM_REG_R0)
    root=Path(__file__).resolve().parents[1]
    for file,keys in [('ui.c','custom hunt watch channels spectrum alarms limits csv history display light files hunt_options sd speed info device hardware backup rfcal graph tools resolution atten top utc test power erase level busy edit home marker ultra_range'),
                      ('survey.inc','guide_1 guide_2 guide_3 guide_4 guide_5 guide_6 guide_7 guide_8 paused_home compare_files pick_help custom_help visits_help duration_help compare_time run_time auto_help compare_pick saved_pick result_help range_results compare_help')]:
        text=(root/file).read_text(encoding='latin1')
        for key in keys.split():
            expr=re.search(r'\b(?:FT|GUIDE)\('+key+r',\s*((?:"[^"]*"\s*)+)\)',text).group(1)
            body=ast.literal_eval('('+expr+')')
            if file=='ui.c':
                title,body=body.split('\n',1)
                assert width('sfont_s14',title)<=s.width-148,(title,s.width)
            lines.clear()
            s.cpu.mem_write(scratch,body.encode('ascii')+b'\0')
            s.call('field_body',scratch,56)  # Below the 52-pixel Back target.
            assert ' '.join(line for _,line in lines).split()==body.split(),(key,lines)
            for y,line in lines:
                assert y+16<=s.height-62 and width('sfont_s14',line)<=s.width-20,(key,line)
            if key=='watch' and not portrait:
                assert any(width('sfont_s14',line)>320 for _,line in lines)


def check_watch_meters(path,portrait,night):
    """Check the rendered peak and latest fields against the committed samples."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    s=Display(path,portrait,night)
    mount_card(s,{})
    s.watch_demo()
    lines=[]
    def trace(cpu,addr,size,data):
        lines.append(lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1)))
    addr=s.sym['ui_text_clip']&~1
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    base=s.sym['watched']
    def check(db):
        s.ticks+=10000
        s.cpu.mem_write(0x40000024,struct.pack('<I',s.ticks))
        s.cpu.mem_write(base+16,struct.pack('<f',db))
        s.put('watch_seen',1)
        lines.clear()
        s.call('watch_commit')
        return struct.unpack('<hh',s.cpu.mem_read(base+12,4))
    # A long run on the narrowest tile must leave room for both signed values.
    s.cpu.mem_write(base,struct.pack('<IIIh',4221,573,0,-89))
    assert check(-70)==(-70,-70)
    assert '14%' in lines and lines.count('-70')==2
    assert any('Checks vary' in line for line in lines)
    assert 'No data' in lines and not any('active' in line for line in lines)
    x,y=(15,109) if portrait else (16,104)
    pixel=lambda dx:s.image.getpixel((x+dx,y))
    gold,cutoff=pixel(10),pixel(66)
    assert pixel(87)==gold and pixel(86)!=gold
    assert check(-108.25)==(-70,-109)
    assert '-109' in lines and '-70' in lines
    assert pixel(10)!=gold and pixel(66)==cutoff
    assert pixel(87)==gold and pixel(86)!=gold
    assert check(-80)==(-70,-80) and pixel(10)==gold
    assert check(-54)==(-54,-54)
    assert pixel(121)==gold and pixel(120)!=gold and pixel(86)==gold
    s.cpu.mem_write(base,struct.pack('<II',199999,99999))
    assert check(-115)==(-54,-115)
    assert '50%' in lines and '-54' in lines and '-115' in lines
    s.tap(48,88)
    assert '99999 of 200000 checks active' in lines
    s.tap(s.width-37,26)
    s.cpu.mem_write(base,struct.pack('<II',19999999,100))
    check(-115)
    assert '<1%' in lines
    s.cpu.mem_write(base,struct.pack('<II',199999,199999))
    check(-115)
    assert '>99%' in lines
    lines.clear()
    s.tap(s.width-116,s.height-27)
    assert '-54' in lines and '-115' not in lines
    assert not s.get('sigint_watch_scanning')


def check_watch_totals(path,portrait,night):
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    s=Display(path,portrait,night)
    mount_card(s,{})
    s.watch_demo()
    lines=[]
    def trace(cpu,addr,size,data):
        lines.append(lcd_string(cpu,cpu.reg_read(UC_ARM_REG_R1)))
    addr=s.sym['ui_text_clip']&~1
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    def update(n,seen=255,hits=None):
        if hits is None: hits=n//2
        for i in range(8):
            s.cpu.mem_write(s.sym['watched']+52*i,
                            struct.pack('<IIIhhf',n,hits if i==0 else 0,0,-70,-105,-101))
        s.ticks+=10000
        s.cpu.mem_write(0x40000024,struct.pack('<I',s.ticks))
        s.put('watch_seen',seen)
        lines.clear()
        s.call('watch_commit')
    update(0)
    assert any(' 1 check ' in line for line in lines) and '0%' in lines
    # The worked example in Watch Help uses 14 qualifying checks out of 32.
    update(31,hits=14)
    assert '44%' in lines and any('32 checks' in line for line in lines)
    lines.clear()
    s.tap(s.width-35,s.height-27)
    help_text=' '.join(lines)
    for phrase in ('14 of 32', '44%', 'Airtime is unknown', 'peak dBm', 'Last 20 s', 'Logging saves events'):
        assert phrase in help_text,help_text
    s.tap(s.width-37,26)
    update(53)
    assert any('54 checks' in line for line in lines) and '48%' in lines
    assert not any('each' in line or '/54' in line for line in lines)
    s.tap(48,88)
    assert '26 of 54 checks active' in lines
    s.tap(s.width-37,26)
    update(53,254)
    assert any('Checks vary' in line for line in lines) and '49%' in lines
    update(4221)
    assert any('4222 checks' in line for line in lines)
    lines.clear()
    s.tap(s.width-116,s.height-27)
    assert any('4222 checks' in line for line in lines) and '50%' in lines


def check_history(path,portrait,night):
    import struct
    s=Display(path,portrait,night)
    s.watch_demo()
    def row(i):
        return struct.unpack('<IIIhxxfIII20s',s.cpu.mem_read(s.sym['watched']+52*i,52))
    for _ in range(20):
        assert s.advance()
    assert row(0)[:4]==(18,9,190000,-50)
    assert row(0)[5:8]==(200000,20000,10000)
    assert list(row(0)[8])==[0 if sec%7==0 else 81 if sec%2 else 32 for sec in range(1,21)]
    assert row(6)[0:2]==(18,0) and set(row(6)[8])=={0,32}
    assert row(7)[0]==0 and not any(row(7)[8])
    # Toggle views without restarting, resetting samples, or stopping the log.
    live=Display(path,portrait,night)
    events={}
    mount_card(live,events)
    live.watch_demo()
    w,h=live.width,live.height
    def channels():
        return bytes(live.cpu.mem_read(live.sym['watched'],8*52))
    for _ in range(20): live.advance()
    totals=channels()
    meters=live.image.tobytes()
    live.tap(116,h-27)
    assert live.get('watch_graph') and channels()==totals
    graph=live.image.tobytes()
    assert meters!=graph and live.get('sigint_ev_on')
    live.advance()
    assert channels()!=totals and graph!=live.image.tobytes()
    live.tap(48,88)
    assert live.get('field_help_open')==2
    live.advance()
    live.tap(w-36,26)
    assert live.get('watch_graph') and not live.get('field_help_open')
    live.tap(w-36,h-27)
    assert live.get('field_help_open')==1
    live.tap(w-36,26)
    assert live.get('watch_graph')
    totals=channels()
    live.tap(116,h-27)
    assert not live.get('watch_graph') and channels()==totals
    live.tap(116,h-27)
    live.tap(w-116,h-27)
    assert not live.get('sigint_watch_scanning') and channels()==totals
    log=events[b'RRSA/LOGS/EV20261212.CSV']
    assert log.count(b',log,on')==log.count(b',log,off')==1
    live.tap(w-36,26)
    live.tap(44,94)
    assert live.get('sigint_watch_scanning') and not live.get('watch_graph')
    # Save a deterministic run through the real serializer on a fresh card.
    export=Display(path,portrait,night)
    card={}
    mount_card(export,card)
    export.watch_demo()
    for _ in range(20):
        export.advance()
    export.tap(export.width-116,export.height-27)
    log=b'RRSA/LOGS/EV20261212.CSV'
    events=bytes(card[log])
    assert b',log,on' in events and events.splitlines()[-1].endswith(b',log,off')
    assert not export.get('sigint_watch_scanning') and not export.get('sigint_ev_enabled')
    for x in (export.width-116,116,export.width//2):
        export.tap(x,export.height-27)
        assert card=={log:events} and export.get('menu_current_level')==2
    wait_after_stop(export)
    export.tap(116,export.height-27)
    lines=card[b'SUMMARY.CSV'].splitlines()
    assert len(lines)==9 and lines[0]==b'UTC,Hz,level_dBm,hits,checks,peak_dBm,last_seen_s,elapsed_s,coarse'
    assert lines[1].endswith(b'Z,146520000,-80,9,18,-50,19,20,0')
    assert lines[7].endswith(b'Z,146670000,-80,0,18,-99,,20,0')
    assert lines[8].endswith(b'Z,146695000,-80,0,0,,,20,0')
    # Back and Cancel preserve the entire run. Discard affects RAM only.
    w,h=export.width,export.height
    def results():
        return bytes(export.cpu.mem_read(export.sym['watched'],8*52))
    saved=bytes(card[b'SUMMARY.CSV'])
    channels=bytes(export.cpu.mem_read(export.sym['sigint_watch_f'],64))
    run=results()
    drop=(w-116,h-27)
    for cancel in [(w-37,26),(w*3//4,h//2+55)]:
        export.tap(*drop)
        assert export.get('menu_current_level')==3
        export.tap(*cancel)
        assert results()==run and export.get('menu_current_level')==2
    export.tap(*drop)
    export.tap(60,95)
    assert export.get('menu_current_level')==1 and not any(results())
    assert export.get('sigint_watch_n')==8
    assert bytes(export.cpu.mem_read(export.sym['sigint_watch_f'],64))==channels
    assert card=={log:events,b'SUMMARY.CSV':saved}
    export.tap(50,h*2//3)  # Watch results
    addr=export.sym['menu_stack']+8
    assert int.from_bytes(export.cpu.mem_read(addr,4),'little')==export.sym['watch_empty']
    # Reopen from Watch. Discard returns to Watch without touching saved data.
    export.tap(w-37,26)
    export.tap(44,94)
    assert export.advance() and export.advance()
    export.tap(w-116,h-27)
    wait_after_stop(export)
    events=bytes(card[log])
    assert events.count(b',log,on')==2 and events.count(b',log,off')==2
    export.tap(33,h-27)
    tap_home(export,1)
    export.tap(50,h-100)
    export.tap(*drop)
    assert any(results()) and export.get('menu_current_level')==3
    export.tap(60,95)
    assert not any(results()) and export.get('menu_current_level')==1 and int.from_bytes(export.cpu.mem_read(export.sym['menu_stack']+4,4),'little')==export.sym['menu_sigint_watch']
    assert card=={log:events,b'SUMMARY.CSV':saved}
    # Reopening a tile must produce exactly the same history as live refresh.
    # First tap adds a focus ring. Compare the interior of the tile.
    inside=(15,64,147,133) if portrait else (16,64,148,111)
    original=s.image.copy()
    s.tap(35,35)  # elapsed time and threshold form a passive header
    assert s.image.tobytes()==original.tobytes() and not s.get('field_help_open')
    s.tap(51,88)
    assert s.get('field_help_open')
    s.tap(22,30)
    assert s.get("field_help_open")
    s.tap(s.width-37,26)
    assert s.image.crop(inside).tobytes()==original.crop(inside).tobytes()
    s.tap(51,88)
    details=s.image.tobytes()
    assert details!=original.tobytes() and s.advance() and s.image.tobytes()!=details
    s.tap(s.width-37,26)
    assert not s.get('field_help_open')
    # Two checks in one second retain activity. A long pause clears old cells.
    s.advance()
    s.advance()
    assert row(0)[8][-1]==81
    s.cpu.mem_write(s.sym['watched']+16,struct.pack('<f',-103))
    s.call('watch_commit')
    assert row(0)[8][-1]==81
    s.ticks+=400000
    s.advance()
    assert row(0)[8]==bytes(19)+bytes([32])
    s.tap(s.width-116,s.height-27)
    assert not s.get('sigint_watch_scanning')
    s.tap(51,88)
    assert s.get('field_help_open') and not s.advance()
    # A Watch check has no survey row. Spectrum must use its channel
    # frequency, and two Back taps must restore the same stopped channel.
    detail=s.image.tobytes()
    s.tap(s.width-45,s.height-27)
    assert s.call_active()
    s.ticks+=60000
    s.cpu.mem_write(0x40000024,s.ticks.to_bytes(4,'little'))
    s.call('survey_tick')
    failed=s.image.tobytes()
    s.tap(130,s.height-28)
    assert not s.call_active() and s.get('field_return')
    from unicorn.arm_const import UC_ARM_REG_R0
    s.call('get_sweep_frequency',2)
    assert s.cpu.reg_read(UC_ARM_REG_R0)==146520000
    s.tap(40,s.height-28)
    assert s.call_active() and s.image.tobytes()==failed
    s.tap(s.width-38,26)
    assert s.image.tobytes()==detail
    s.tap(s.width-38,26)
    assert not s.get('field_help_open') and s.get('menu_current_level')==2
    assert int.from_bytes(s.cpu.mem_read(s.sym['menu_stack']+8,4),'little')==s.sym['menu_summary']


def check_weak_readings(path,portrait,night):
    """Compare fresh and reopened rows, details, flags and raw counts."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    class Weak(Display):
        def sample(self):
            super().sample()
            point=self.cpu.reg_read(UC_ARM_REG_R1)
            return {28:-86,29:-85,122:-81}.get(point,-116)*32
    card,lines={},[]
    def boot():
        s=Weak(path,portrait,night)
        mount_card(s,card)
        def trace(cpu,addr,size,data):
            ptr=cpu.reg_read(UC_ARM_REG_R1)
            lines.append(lcd_string(cpu,ptr))
        addr=s.sym['ui_text_clip']&~1
        s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
        return s
    s=boot()
    w,h=s.width,s.height
    s.tap(46,90)
    s.tap(w*3//4,90)
    s.tap(44,54+(h-116)*5//6)
    s.tap(35,132)
    for _ in range(4):
        assert s.advance()
    lines.clear()
    s.tap(w-33,h-28)
    assert lines.count('Worth checking')==2 and '-81 dBm' in lines and '-85 dBm' in lines
    assert 'No reading reached -80 dBm' in lines
    rows=s.image.crop((0,55,w,h-62)).tobytes()
    lines.clear()
    s.tap(56,112)
    assert 'Below -80 dBm' in lines and 'Seen on 3+ checks  /  partial' in lines
    s.tap(*next_page(w,h))
    assert '-85 dBm   /   strongest reading' in lines
    s.tap(w-36,24)
    s.tap(195 if portrait else 320,h-28)
    s.tap(53,88)
    assert len(card)==2
    csv=next(data for name,data in card.items() if name.endswith(b'.CSV'))
    samples=csv.splitlines()[-301:]
    assert len(samples)==301 and all(line.split(b',')[3:5]==[b'0',b'4'] for line in samples)
    assert csv.splitlines()[-302].endswith(b',repeated_below_cutoff')
    assert [i for i,row in enumerate(samples) if row.endswith(b',1')]==[28,29,122]
    rrs=next(data for name,data in card.items() if name.endswith(b'.RRS'))
    assert len(rrs)==1636 and rrs[:4]==b'RRS2'
    s=boot()
    s.tap(46,85)
    s.tap(w-113,h-28)
    lines.clear()
    s.tap(65,90)
    assert s.image.crop((0,55,w,h-62)).tobytes()==rows
    assert lines.count('Worth checking')==2 and lines.count('Repeated')==2
    assert 'No reading reached -80 dBm' in lines
    lines.clear()
    s.tap(56,112)
    assert 'Below -80 dBm' in lines and 'Seen on 3+ checks  /  partial' in lines
    s.tap(*next_page(w,h))
    assert '-85 dBm   /   strongest reading' in lines


def check_compare(path,portrait,night):
    """Repeat on the same grid and inspect both directions of a change."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    class Pair(Display):
        now=0x0b1438
        day=0x1a0c0c
        def stub(self,cpu,addr,size,value):
            if addr==(self.sym['rtc_get_tr_bin']&~1):
                value=self.now
            if addr==(self.sym['rtc_get_dr_bin']&~1):
                value=self.day
            super().stub(cpu,addr,size,value)
        samples={12:-56,45:-86,150:-70,300:-85}
        def sample(self):
            super().sample()
            return self.samples.get(self.cpu.reg_read(UC_ARM_REG_R1),-116)*32
    s=Pair(path,portrait,night)
    s.put('actual_rbw_x10',300,2)
    w,h=s.width,s.height
    lines=[]
    def trace(cpu,addr,size,data):
        ptr=cpu.reg_read(UC_ARM_REG_R1)
        lines.append(lcd_string(cpu,ptr))
    addr=s.sym['ui_text_clip']&~1
    s.cpu.hook_add(UC_HOOK_CODE,trace,None,addr,addr)
    def tap(x,y):
        lines.clear()
        s.tap(x,y)
    def compare():
        tap(141,h-90) if portrait else tap(220,h-28)
    def finish():
        for _ in range(4):
            assert s.advance()
        tap(w-30,h-28)
    tap(44,90)
    tap(w*3//4,90)
    tap(43,54+(h-116)*5//6)
    tap(46,130)
    finish()
    original=s.image.tobytes()
    # Both directions stay visible at the ends but only valid taps navigate.
    def position(index,total):
        assert {'Prev','Next','Back',f'{index} of {total}'}<=set(lines),lines
    def inactive(button):
        before=s.image.tobytes()
        tap(*button(w,h))
        assert not lines and s.image.tobytes()==before,lines
    tap(42,130 if portrait else 96)
    position(1,4)
    inactive(prev_page)
    for index in (2,3,4):
        tap(*next_page(w,h))
        position(index,4)
    tap(195 if portrait else 322,h-28)
    position(4,4)
    inactive(next_page)
    tap(*prev_page(w,h))
    position(3,4)
    tap(195 if portrait else 322,h-28)
    tap(w-36,25)
    assert s.image.tobytes()==original
    compare()
    assert 'Tap a time to run and compare.' in lines
    tap(w-36,25)
    assert s.image.tobytes()==original
    compare()
    tap(45,135)
    assert 'Run comparison?' in lines and 'Start keeps a comparison in memory.' in lines,lines
    tap(w-40,h-28)
    assert 'Tap a time to run and compare.' in lines
    # Canceling a run does not install a new Previous.
    tap(35,h-27)
    tap_home(s,3)
    assert 'Compare this survey or open one.' in lines
    entry=s.image.tobytes()
    tap(105,h-28)
    assert 'Saved surveys' in lines and 'Back' in lines and 'Help' in lines,lines
    tap(w-35,25)
    assert s.image.tobytes()==entry
    tap(w-110,h-27)
    plan=s.image.tobytes()
    tap(w-35,h-28)
    assert 'Back' in lines and 'Home' in lines and 'Help' not in lines
    assert 'full sweep' in ' '.join(lines),lines
    tap(w-35,25)
    assert s.image.tobytes()==plan
    tap(w-35,25)
    assert s.image.tobytes()==entry
    tap(w-110,h-27)
    tap(45,135)
    s.now=0x0c0a1e
    s.samples={45:-86,150:-65,170:-70,250:-87}
    tap(110,h-27)
    finish()
    assert 'What changed?' in lines and 'Survey\nresults' in lines,lines
    def dates(detail=False):
        if portrait or detail:
            assert 'Previous 2026-12-12 11:20:56 UTC' in lines,lines
            assert 'Current  2026-12-12 12:10:30 UTC' in lines,lines
        else:
            assert '2026-12-12 UTC' in lines and 'Previous 11:20:56' in lines,lines
            assert 'Current  12:10:30' in lines,lines
    dates()
    assert 'Compare\nagain' in lines and 'Save\ncurrent' in lines and 'Help' in lines
    assert {'2 Current only','2 Previous only','2 Both'}.issubset(lines),lines
    assert 'Most active first' not in lines and 'Tap for changes' not in lines
    assert lines.index('Current Repeated') < lines.index('Previous 100%')
    assert '46 dB stronger' in lines and '60 dB weaker' in lines,lines
    first=s.image.tobytes()
    tap(w-30,h-28)
    assert any('Most active first' in text for text in lines)
    help_page=s.image.tobytes()
    tap(w-30,h-28)
    assert s.image.tobytes()==help_page
    tap(w-36,25)
    assert s.image.tobytes()==first
    tap(*next_page(w,h))
    assert 'Previous Repeated' in lines and 'Current Repeated' in lines
    assert 'Same peak' in lines and '5 dB stronger' in lines,lines
    second=s.image.tobytes()
    tap(42,134 if portrait else 96)
    position(4,6)
    dates(detail=True)
    assert 'Previous peak   -85 dBm' in lines and 'Current peak   -116 dBm' in lines,lines
    assert 'Peak change   -31 dB' in lines and 'Partial survey' in lines
    reading=s.image.tobytes()
    tap(195 if portrait else 322,h-28)
    position(4,6)
    for index in (5,6):
        tap(*next_page(w,h))
        position(index,6)
    inactive(next_page)
    for index in (5,4):
        tap(*prev_page(w,h))
        position(index,6)
    dates(detail=True)
    assert 'Add to\nWatch' in lines and 'Inspect' not in lines
    assert 'Summary' in lines and 'Current peak   -116 dBm' in lines
    assert 'Typical background   -116 dBm' in lines and 'Peak at background level' in lines
    assert 'Resolution bandwidth   30 kHz' in lines,lines
    tap(195 if portrait else 322,h-28)
    assert s.image.tobytes()==reading
    tap(172 if portrait else 221,h-(94 if portrait else 28))
    assert s.get('field_return') and not s.call_active()
    # Visiting Spectrum tools must keep the original reading.
    tap(w//2,h-(130 if portrait else 66))
    assert s.get('menu_current_level')==1 and s.get('field_return')
    tap(w-38,26)
    assert not s.get('ui_mode') and s.get('field_return')
    # Hide the bar from a comparison. The first tap must only wake it.
    tap(w//2,h-(130 if portrait else 66))
    tap(w*3//4,90)
    assert s.get('sigint_bar_hidden')
    tap(40,h-28)
    assert not s.get('sigint_bar_hidden') and not s.call_active()
    tap(40,h-28)
    assert s.image.tobytes()==reading and s.call_active()
    tap(w-36,24)
    assert s.image.tobytes()==second
    tap(*prev_page(w,h))
    assert s.image.tobytes()==first
    compare()
    assert 'Survey results' in lines and 'Worth checking' in lines and 'Current only' not in lines
    compare()
    assert s.image.tobytes()==first
    tap(42,134 if portrait else 96)
    assert 'Peak change   +46 dB' in lines and 'Current peak   -70 dBm' in lines
    graph=s.image.tobytes()
    tap(195 if portrait else 322,h-28)
    assert '463.466667 MHz' in lines and 'Above background   +46 dB' in lines,lines
    tap(195 if portrait else 322,h-28)
    assert s.image.tobytes()==graph
    s.put('watch_loaded',1)
    from test_receiver import hook
    hook(s,'sigint_watch_save',0)
    frames=[]
    for name in ('redraw_frame','draw_frequencies'):
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,lambda cpu,a,size,data: frames.append(data),name,addr,addr)
    tap(w-35,h-28)
    assert not frames,frames
    assert s.get('sigint_watch_n')==1 and not s.get('sigint_watch_scanning')
    assert s.get('sigint_watch_f',8)==463466667  # UHF WIDE point 170, rounded to Hz
    assert any(t.startswith("463.467") for t in lines),lines
    tap(w-37,26)
    assert s.call_active() and s.image.tobytes()==graph and not s.get('field_return')
    tap(35,h-28)
    mount_card(s,{b'EXAMPLE.CSV':b'example'})
    tap_home(s,3)
    assert 'View changes' in lines and 'Watch results' not in lines,lines
    entry=s.image.tobytes()
    tap(w//2,h-92)
    assert not s.advance()
    tap(w-36,24)
    assert s.image.tobytes()==entry
    tap(w//2,h-92)
    assert 'What changed?' in lines
    dates()
    changes=s.image.tobytes()
    tap(110,h-28)
    assert 'Previous  2026-12-12 11:20:56 UTC' in lines and 'Tap a time to run and compare.' in lines
    tap(w-36,25)
    assert s.image.tobytes()==changes
    tap(110,h-28)
    tap(44,132)
    assert 'Run comparison?' in lines and 'Previous stays in memory.' in lines
    tap(w-40,h-28)
    assert s.image.tobytes()==changes
    tap(110,h-28)
    tap(44,132)
    s.now=0x0d050a
    s.day=0x1a0c0d
    tap(110,h-28)
    finish()
    assert 'What changed?' in lines
    assert 'Previous 2026-12-12 11:20:56 UTC' in lines,lines
    assert 'Current  2026-12-13 13:05:10 UTC' in lines,lines


def check_level_menu(path, portrait, night):
    """Exercise the Calibration tiles without starting calibration or erasing settings."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R1
    s=Display(path,portrait,night)
    s.put('ULTRA_MAX_FREQ',5340000000,8)
    def page(name):
        addr=s.sym['menu_stack']+4*s.get('menu_current_level')
        assert int.from_bytes(s.cpu.mem_read(addr,4),'little')==s.sym[name]
        assert not s.cpu.mem_read(s.sym[name],1)[0] & 0x80  # no form menus
    s.tap(s.width*5//6,s.height-56)  # Setup
    s.tap(s.width*5//6,370 if portrait else 214)  # RF calibration
    page('menu_sigint_expert')
    level_button=(245,110) if portrait else (232,100)
    s.tap(*level_button)
    if portrait:
        page('menu_sigint_expert')
        return
    page('menu_calibrate')
    # Trap the dispatch itself. No RF or calibration code runs in this test.
    actions=[]
    addr=s.sym['menu_calibrate_cb'] & ~1
    s.cpu.hook_add(UC_HOOK_CODE,s.stub,
                   lambda: actions.append(s.cpu.reg_read(UC_ARM_REG_R1)) or 0,addr,addr)
    for point,submenu,confirm,action in (
        ((45,105),'normal',(395,120),1),
        ((240,105),'harmonic',(395,120),3),
        ((410,105),'reset_confirm',(235,120),2)):
        s.tap(*point)
        page('menu_calibrate_'+submenu)
        s.tap(*point)  # a second tap in place cannot confirm
        if submenu!="reset_confirm": s.tap(445,25)  # Back
        page('menu_calibrate')
        assert not actions
        s.tap(*point)
        s.tap(*confirm)
        assert actions==[action]
        actions.clear()
        s.tap(445,25)
    s.tap(445,25)
    page('menu_sigint_expert')


def record_button(s):
    s.tap(s.width-42,s.height-(86 if s.width==320 else 28))


def check_record_tap(path):
    """USB press and release may both arrive before the SD write finishes."""
    from unicorn.arm_const import UC_ARM_REG_R0
    s=Display(path,real_touch=True)
    args=0x2000b000
    s.cpu.mem_write(args,struct.pack('<II',args+8,args+12)+b'435\0' + b'288\0')
    def poll():
        s.call('touch_check')
        return s.cpu.reg_read(UC_ARM_REG_R0)
    s.put('sigint_rec',1)
    s.call('cmd_touch',2,args)
    s.call('cmd_release',0,0)
    assert [poll(),poll(),poll()]==[2,3,0]  # press, release, idle
    s.call('cmd_release',0,0)
    assert poll()==0
    s.call('cmd_touch',2,args)
    assert [poll(),poll()]==[2,1]  # press, held
    s.call('cmd_release',0,0)
    assert [poll(),poll()]==[3,0]


def check_record_rate(path):
    """A stored one-second interval still writes the first completed pass."""
    from test_receiver import checksum,hook
    s=Display(path)
    saved=[]
    def save():
        cfg=bytearray(s.cpu.mem_read(s.sym['config'],3176))
        checksum(cfg)
        saved.append(bytes(cfg))
        return 0
    hook(s,'config_save',save)
    s.tap(390,270)
    s.tap(60,200)
    s.tap(75,208)
    assert len(saved)==1
    s=Display(path)
    s.cpu.mem_write(0x803c000,saved[0])
    s.call('config_recall')
    s.cpu.mem_map(0x40002000,4096)
    s.cpu.mem_write(0x40002800,struct.pack('<II',0x112056,0x261212))
    card={}
    mount_card(s,card)
    s.call('set_sweep_points',450)
    tap_home(s,4)
    record_button(s)
    for ticks in (0,9999,10000):
        s.cpu.mem_write(0x40000024,struct.pack('<I',ticks))
        s.call('sigint_rec_update')
    s.tap(50,288)
    assert s.get('sigint_rec')
    s.tap(231,270)
    record_button(s)
    data=next(iter(card.values()))
    assert b',interval_ms,1000' in data and data.count(b'\nS,')==2 and b',stop' in data
    assert not s.get('sigint_ev_on')


def check_record_errors(path,portrait,night):
    for fault in ('missing','write','removed','replaced','close','home'):
        s=Display(path,portrait,night)
        s.cpu.mem_map(0x40002000,4096)
        s.cpu.mem_write(0x40002800,struct.pack('<II',0x112056,0x261212))
        card={}
        opened=mount_card(s,card,fail_write=fault=='write')
        s.card=fault!='missing'
        s.call('set_sweep_points',450)
        tap_home(s,4)
        record_button(s)
        if fault=='home':
            s.tap(30,s.height-28)
            before=s.image.tobytes()
            s.card=False
            s.call('sigint_rec_update')
            assert s.get('ui_mode')==1 and not s.get('sigint_rec')
            assert s.get('sigint_rec_error') and s.image.tobytes()!=before
            continue
        if fault=='missing': assert not opened
        if fault=='replaced':
            card.clear()
            s.call('sigint_rec_update')
            assert not card
        if fault in ('removed','close'):
            assert s.get('sigint_rec')
            s.card=False
            if fault=='close': record_button(s)
            else: s.call('sigint_rec_update')
        assert s.popup and not s.get('sigint_rec') and s.get('sigint_rec_error'),fault


def check_ultra_range(path, portrait, night):
    from unicorn import UC_HOOK_CODE
    for plus, zs407 in ((False, False), (True, False), (True, True)):
        s = Display(path, portrait, night)
        low = 900000000 if plus else 800000000
        high = 7300000000 if zs407 else 6000000000
        s.put('hw_if', plus)
        s.put('max2871', zs407)
        s.put('NORMAL_MAX_FREQ', low, 8)
        s.put('maxFreq', low, 8)
        s.put('ULTRA_MAX_FREQ', high, 8)
        calls = []
        for name in ('config_save', 'ui_mode_normal'):
            addr = s.sym[name] & ~1
            s.cpu.hook_add(UC_HOOK_CODE, s.stub, lambda n=name: calls.append(n) or 0, addr, addr)
        def limits():
            return struct.unpack('<QQ', s.cpu.mem_read(s.sym['setting'] + 568, 16))
        s.put('sweep_mode', 0)
        original = limits()
        s.call('menu_push_submenu', s.sym['menu_sigint_bands'])
        x = 220 if portrait else 180
        s.tap(x, 90)
        s.tap(235 if portrait else 350, 310 if portrait else 200)
        assert not s.get('sweep_mode')
        assert not calls and limits() == original and s.get('maxFreq', 8) == low
        s.tap(x, 90)
        s.tap(70, 310 if portrait else 200)
        assert s.get('sweep_mode') & 1
        assert calls == ['config_save', 'ui_mode_normal'] and limits() == (low, high)
        calls.clear()
        s.call('sigint_band_button', 0, 0)
        assert limits() == (100000, low)
        s.call('sigint_band_button', 1, 0)
        assert calls == ['ui_mode_normal'] * 2 and limits() == (low, high)


def check_record_and_alarm(path,portrait,night):
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_S0
    s=Display(path,portrait,night)
    s.cpu.mem_map(0x40002000,4096)
    s.cpu.mem_write(0x40002800,struct.pack('<II',0x112056,0x261212))
    card={}
    mount_card(s,card)
    s.call('set_sweep_points',450)
    tap_home(s,4)
    record_button(s)
    assert s.get('sigint_rec') and not s.get('ui_mode')
    s.call('sigint_rec_update')
    s.call('sigint_rec_update')
    s.tap(235 if portrait else 145,s.height-28)
    s.tap(235 if portrait else 145,s.height-28)
    s.call('set_sweep_points',200)
    s.put('rec_host_gap',1)
    s.cpu.mem_write(0x40000024,struct.pack('<I',20000))
    s.call('sigint_rec_update')
    record_button(s)
    data=bytes(card[b'REC_261212_112056.csv'])
    assert not s.get('sigint_rec') and b',start' in data and b',stop' in data
    assert b',gap,2s,USB' in data and b'\nS,' in data and b'\nF,' in data
    assert b',pause' in data and b',resume' in data
    assert [len(row.split(b','))-3 for row in data.splitlines() if row.startswith(b'S,')]==[450,450,200]
    assert data.count(b'\nF,')==2
    record_button(s)  # same timestamp, must not overwrite
    assert not s.get('sigint_rec') and s.get('sigint_rec_error')
    assert data==card[b'REC_261212_112056.csv']
    sounds=[]
    for name in ('pwm_start','pwm_stop'):
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,s.stub,lambda name=name:sounds.append(name) or 0,addr,addr)
    s.cpu.reg_write(UC_ARM_REG_S0,0xc2a00000)  # -80 dBm
    s.call('set_trigger_level')
    s.put('sigint_alarm_enabled',1)
    s.put('sigint_raw_peak_idx',100,2)
    def reading(level):
        s.cpu.mem_write(s.sym['sigint_raw_peak'],struct.pack('<f',level))
        s.call('sigint_alarm_update')
    reading(-81)
    assert not sounds and not s.get('sigint_alarm_active')
    reading(-80)
    assert sounds==['pwm_start','pwm_stop'] and s.get('sigint_alarm_active')
    reading(-71)
    assert len(sounds)==2 and card[b'ALARMS.CSV'].count(b',alarm,')==1
    s.cpu.mem_write(0x40000024,struct.pack('<I',50000))
    reading(-70)
    assert len(sounds)==4 and card[b'ALARMS.CSV'].count(b',alarm,')==2
    reading(-90)
    assert not s.get('sigint_alarm_active')

def check_field_files(path):
    """Check the linked field menus and reject retired exports before file creation."""
    s=Display(path)
    card={}
    opened=mount_card(s,card)
    # Packed menu entries are type, format, label pointer, callback pointer.
    for menu,index,fmt in [('menu_tools',3,10),('menu_sigint_setup',3,1),
                           ('menu_sigint_sd',1,3),('menu_backup',1,6),
                           ('data_files',0,10),('data_files',1,3),('data_files',2,2),
                           ('menu_backup',0,6)]:
        entry=s.cpu.mem_read(s.sym[menu]+10*index,10)
        callback='menu_sdcard_cb' if menu=='menu_backup' and index==0 else 'menu_sdcard_browse_cb'
        assert entry[1]==fmt and struct.unpack_from('<I',entry,6)[0]==(s.sym[callback]|1),menu
    before=s.image.tobytes()
    for fmt in (1,2,3,4,5,7,8,9,10,255):
        s.call('sa_save_file',fmt)
        assert not opened and not card and not s.popup and s.image.tobytes()==before,fmt
    assert 'sd_preset_path' not in s.sym
    assert not any(name.startswith('cmd_buffer.') for name in s.sym)
    s.cpu.mem_write(s.sym['config']+3139,b'\x10')  # config._mode, automatic filenames
    s.cpu.mem_map(0x40002000,4096)
    s.cpu.mem_write(0x40002800,struct.pack('<II',0x112056,0x261212))
    s.call('set_sweep_points',450)
    s.call('sa_save_file',0)
    s.call('sa_save_file',6)
    assert len(opened)==2
    csv,backup=(name for name,mode in opened)
    assert csv.endswith(b'.csv') and card[csv].count(b'\n')==450
    assert backup.endswith(b'.cfg') and len(card[backup])==3176

def check_recent_files(path,portrait,night):
    s=Display(path,portrait,night)
    names=[('REC_%02d.csv'%i).encode() for i in range(47)]
    card=dict.fromkeys([b'WATCH.CSV',b'SV_1.csv']+names,b'')
    card[b'RRSA/LOGS/EV20261212.CSV']=b'log'
    # Different dates interleaved in directory order, including equal dates.
    dates={name:1+(i*13)%23 for i,name in enumerate(names)}
    ordered=sorted(names,key=lambda n:-dates[n])
    mount_card(s,card,dates=dates)
    w,h=s.width,s.height
    tap_home(s,4)
    s.tap(35,20)  # Spectrum frequency actions
    s.tap(3*w//8 if portrait else 9*w//14,h-(86 if portrait else 28))  # Tools
    assert s.get('menu_current_level')==1
    tools=s.image.tobytes()
    s.tap(w*3//4,h-105)
    assert s.get('browse_only') and s.get('file_count',2)==len(names)
    per=10 if portrait else 9
    def visible(start):
        return [bytes(s.cpu.mem_read(s.sym['field_scratch']+40*i+6,33)).split(b'\0')[0]
                for i in range(min(per,len(names)-start))]
    for start in range(0,len(names),per):
        assert visible(start)==ordered[start:start+per],start
        s.call('browser_key_press',1)
    s.call('browser_key_press',0)
    assert visible(start-per)==ordered[start-per:start]
    s.call('browser_key_press',6)
    assert s.get('field_help_open')
    s.call('browser_key_press',2)
    assert not s.get('field_help_open') and visible(start-per)==ordered[start-per:start]
    s.call('browser_key_press',3)
    assert not s.get('sel_mode',2)
    s.call('browser_key_press',7)
    assert s.popup and len(card)==50
    s.call('browser_key_press',2)
    assert s.image.tobytes()==tools
    s.tap(w-35,25)
    assert not s.get('ui_mode')
    s.tap(30,h-28)
    s.tap(w-60,h-60)   # Settings > Storage > Data files
    s.tap(w-60 if portrait else 50,h//2 if portrait else h-105)
    s.tap(w-60,h-106)
    assert s.get('menu_current_level')==3
    files=s.image.tobytes()
    for i,count in enumerate((len(names),49,1)):
        s.call('menu_invoke',i)
        assert s.get('browse_only') and s.get('file_count',2)==count,(i,s.get('file_count',2))
        for key in (3,4):  # no delete or rename
            s.call('browser_key_press',key)
            assert not s.get('sel_mode',2)
        s.call('browser_key_press',2)
        assert s.image.tobytes()==files
    s.card=False
    s.call('menu_invoke',0)
    assert s.get('ui_mode')==1 and s.popup

def check_hunt(path,portrait,night):
    s=Display(path,portrait,night)
    w,h=s.width,s.height
    s.call('set_sweep_points',450)
    def limits():
        return struct.unpack('<QQ',s.cpu.mem_read(s.sym['setting']+568,16))
    def rbw():
        return struct.unpack('<I',s.cpu.mem_read(s.sym['setting']+496,4))[0]
    before=limits()
    # The survey shortcut should not spend seconds per sweep at 200 Hz.
    # Preserve a deliberately narrow manual filter, even on an early exit.
    for original in (10,0):
        s.call('set_RBW',original)
        s.call('walk_start',1,0,152000000,0)
        assert limits()==(151975000,152025000)
        assert rbw()==(original or 30)
        s.call('walk_stop')
        assert limits()==before and rbw()==original
    s.put('sigint_raw_peak_idx',200,2)
    tap_home(s,2)
    offered=s.get('wd_center',8)
    assert before[0]<=offered<=before[1]
    s.put('sigint_raw_peak_idx',220,2)  # live peak changed behind the tile
    s.tap(w//2,h//2)
    assert sum(limits())//2==offered
    assert s.get('wd_state')==1 and limits()[1]-limits()[0]==1000000
    assert rbw()==0
    s.call('sigint_walk_update')
    assert s.get('wd_state')==2
    def sample(index,db):
        s.put('sigint_raw_peak_idx',index,2)
        s.cpu.mem_write(s.sym['sigint_raw_peak'],struct.pack('<f',db))
        s.call('sigint_walk_update')
        s.call('sigint_draw_readout')
        s.call('sigint_walk_panel')
    def best():
        return struct.unpack('<f',s.cpu.mem_read(s.sym['wd_best'],4))[0]
    sample(203,-60)
    sample(202,-79)
    assert best()==-60
    sample(65535,-42)
    assert best()==-60
    s.tap(w//2,23)
    s.tap(w//2,h//2)
    assert s.get('wd_state')==2 and not s.get('ui_mode')
    s.tap(w-42 if portrait else 185,h-28)
    assert not s.get('sigint_hunt_tone')
    s.tap(52 if portrait else 285,h-(86 if portrait else 28))
    sample(214,-84)
    assert best()==-84
    s.tap(31,h-28)
    assert s.get('ui_mode')==1 and s.get('wd_state')
    tap_home(s,2)
    assert not s.get('ui_mode') and s.get('wd_state') and best()==-84
    s.tap(w-41,h-(86 if portrait else 28))
    assert s.get('ui_mode')==1 and not s.get('wd_state') and limits()==before
    assert not s.get('sigint_hunt_tone')
    s.tap(w-34,22)
    assert not s.get('menu_current_level')

def check_home_return(path,portrait,night):
    """The jog wheel and direct taps use the same six tasks in each orientation."""
    s=Display(path,portrait,night)
    jog=simulated_jog(s)
    for i in [0,1,2,3,4,5,0]:
        jog(0x10)
        assert s.get('selection')==i
    jog(1)
    assert s.call_active()
    s.tap(s.width*3//4,94)
    s.tap(44,(s.height-116)*5//6+54)
    s.tap(35,132)
    assert s.advance()
    s.tap(30,s.height-28)
    assert s.get('field_shelved') and not s.advance()
    jog(0x10)
    jog(1)
    assert not s.get('field_shelved') and s.advance()

    s=Display(path,portrait,night)
    mount_card(s,{})
    s.watch_demo()
    jog=simulated_jog(s)
    s.advance()
    s.tap(30,s.height-28)
    count=s.get('watched',4)
    s.advance()
    assert s.get('watched',4)>count
    jog(0x10)
    jog(0x10)
    assert s.get('selection')==1
    jog(1)
    assert s.get('menu_current_level')==2 and s.get('sigint_watch_scanning')
    assert int.from_bytes(s.cpu.mem_read(s.sym['menu_stack']+8,4),'little')==s.sym['menu_summary']
    jog(1,long=True)
    assert s.get('menu_current_level')==1 and s.get('sigint_watch_scanning')
    assert int.from_bytes(s.cpu.mem_read(s.sym['menu_stack']+4,4),'little')==s.sym['menu_sigint_watch']
    s.tap(32,s.height-28)
    tap_home(s,0)
    assert s.get('menu_current_level')==1 and s.get('sigint_watch_scanning')
    s.call('menu_invoke',1)  # Receiver busy > Resume
    assert s.get('menu_current_level')==2 and s.get('sigint_watch_scanning')
    assert int.from_bytes(s.cpu.mem_read(s.sym['menu_stack']+8,4),'little')==s.sym['menu_summary']


def check(path, portrait, night):
    check_home_return(path,portrait,night)
    check_hunt(path,portrait,night)
    check_record_and_alarm(path,portrait,night)
    check_recent_files(path,portrait,night)
    check_ultra_range(path, portrait, night)
    check_record_errors(path,portrait,night)
    check_frequency_text(Display(path,portrait,night))
    check_level_menu(path,portrait,night)
    check_weak_readings(path,portrait,night)
    check_compare(path,portrait,night)
    check_startup(path,portrait,night)
    check_live_actions(path,portrait,night)
    check_coverage(path,portrait,night)
    check_library(path,portrait,night)
    check_paging(path,portrait,night)
    check_field_controls(path,portrait,night)
    check_spectrum(path,portrait,night)
    check_history_jog(path,portrait,night)
    check_simple_header(path,portrait,night)
    check_spectrum_menus(path,portrait,night)
    check_watch_routes(path,portrait,night)
    if not night:
        check_guide_wrap(path,portrait)
    check_watch_meters(path,portrait,night)
    check_watch_totals(path,portrait,night)
    check_history(path,portrait,night)
    s=Display(path, portrait, night)
    w,h=s.width,s.height
    dx,dy=(w-6)//(2 if portrait else 3),(h-56)//(3 if portrait else 2)
    def home():
        s.call('survey_home')
        s.popup=None
    def choose(i):
        tap_home(s,i)
    baseline=s.image.tobytes()
    from pathlib import Path
    boot=Display(path,portrait,night)
    runs=Path(path).parent/'RRSA'/'LOGO.RLE'
    mount_card(boot,{b'RRSA/LOGO.RLE':runs.read_bytes()})
    boot.show_logo(True)
    logo=boot.popup
    assert boot.image.tobytes()==baseline
    s.show_logo(False)
    assert s.popup.tobytes()!=logo.tobytes()
    s.popup=None
    assert s.image.tobytes()==baseline
    bg=logo.getpixel((0,0))
    x,y=(w-288)//2,(h-61)//2
    assert logo.getpixel((x,y))==logo.getpixel((x+287,y+60))==bg
    assert logo.getpixel((x+63,y+30))==bg  # between mark and name
    if night:
        assert not logo.getchannel('G').getbbox() and not logo.getchannel('B').getbbox()
    else:
        assert bg!=(0,0,0)
        assert all(c!=(0,0,0) for _,c in logo.getcolors())
    # The tagline sits under the lettering alongside the emblem, not below it.
    from PIL import Image, ImageChops
    mask=ImageChops.difference(logo,Image.new('RGB',(w,h),bg))
    assert not mask.crop((0,0,w,y)).getbbox()
    assert not mask.crop((0,y+61,w,h)).getbbox()
    assert mask.crop((x,y,x+61,y+61)).getbbox()
    name=mask.crop((x+72,y,x+288,y+38)).getbbox()
    tag=mask.crop((x+72,y+39,x+288,y+55)).getbbox()
    assert tag[0]==name[0] and tag[2]-tag[0]>140 and tag[3]<=16
    if night:
        assert not s.image.getchannel('G').getbbox()
        assert not s.image.getchannel('B').getbbox()
    for x,y in [(1,80),(dx+2,60),(8,56+dy-1),(w-1,h-1)]:
        s.tap(x,y)
        assert s.image.tobytes()==baseline
    for tile in range(6):
        home()
        choose(tile)
        if tile!=4:
            # The main task headers reserve the same left column for both icons.
            assert s.image.crop((6,0,66,54)).getcolors() and len(s.image.crop((6,0,66,54)).getcolors())>=2
        if tile==3:
            task=s.image.tobytes()
            s.tap(w-35,h-30)
            assert task!=s.image.tobytes()
            s.tap(w-35,24)
            assert s.image.tobytes()==task
        if tile in [0,3]:
            assert s.call_active()
            s.tap(25,h-28)
        elif tile==4:
            assert s.get('ui_mode')==0
            s.tap(28,h-28)
        else:
            assert s.get('menu_current_level')==1
            s.tap(40,h-28)
        assert s.get('ui_mode')==1 and not s.get('menu_current_level'), tile
    if not portrait and not night:
        check_fonts(s)
        check_band_names(Display(path))
        check_watch_default(path)
        check_watch_logging(path)
        check_field_files(path)
        check_record_rate(path)
        check_record_tap(path)
        check_factory(Display(path))
    # Two different ways to use the live receiver limits. Neither starts a
    # survey before the duration choice. Back preserves the editor or picker.
    choose(0)
    survey=s.image.tobytes()
    s.tap(w-32,h-28)
    help_page=s.image.tobytes()
    assert help_page!=survey
    s.tap(w-32,h-28)
    assert s.image.tobytes()==help_page
    s.tap(w-36,25)
    assert s.image.tobytes()==survey
    s.tap(w*3//4,h*2//3)
    live=s.image.tobytes()
    assert live!=survey and s.call_active()
    s.tap(w-36,25)
    assert s.image.tobytes()==survey
    s.tap(w//4,h*2//3)
    editor=s.image.tobytes()
    assert not s.call_active() and s.get('menu_current_level')==1
    s.tap(w-32,h-28)
    assert s.get('field_help_open')
    s.tap(30,35)
    assert s.get('field_help_open')
    s.tap(w-35,25)
    assert s.image.tobytes()==editor
    s.tap(w//2 if portrait else 400,325 if portrait else 150)
    assert s.call_active() and s.image.tobytes()!=live
    s.tap(w-36,25)
    assert s.image.tobytes()==editor
    s.tap(w-35,25)
    assert s.call_active() and s.image.tobytes()==survey
    s.tap(w-32,h-28)
    s.tap(25,h-28)
    assert s.image.tobytes()==baseline
    # Help must stay readable and dismiss without activating the underlying tile.
    for tile in (1,2):
        choose(tile)
        page=s.image.tobytes()
        s.tap(w-32,h-28)
        assert s.get('field_help_open') and page!=s.image.tobytes()
        s.tap(40,20)
        assert s.get('field_help_open')
        s.tap(w-35,25)
        assert not s.get('field_help_open') and page==s.image.tobytes()
        s.tap(32,h-28)
        assert not s.get('menu_current_level')
    # No channels yet, then one synthetic channel with 3 active checks of 10.
    choose(1)
    s.tap(54,h*2//3)
    assert s.get('menu_current_level')==2
    empty=s.image.tobytes()
    s.tap(32,h-28)
    s.put('watch_loaded',1)
    s.put('sigint_watch_f',146520000,8)
    s.put('sigint_watch_n',1)
    choose(1)
    s.tap(50,92)
    assert s.get('sigint_watch_scanning')
    assert s.get('ui_mode')==1 and s.get('menu_current_level')==2
    # A completed check refreshes counts, but an open guide must stay untouched.
    s.cpu.mem_write(0x40000024,(100000).to_bytes(4,'little'))
    s.put('watch_seen',1)
    before=s.image.tobytes()
    s.call('watch_commit')
    assert s.get('watched',4)==1 and s.image.tobytes()!=before
    s.tap(w-40,h-28)
    guide=s.image.tobytes()
    s.cpu.mem_write(0x40000024,(200000).to_bytes(4,'little'))
    s.call('watch_commit')
    assert s.get('watched',4)==2 and s.image.tobytes()==guide
    s.tap(25,50)
    s.put('watched',10+(3<<32),8)
    s.tap(32,h-28)
    assert s.get('sigint_watch_scanning') and not s.get('menu_current_level')
    choose(1)
    assert s.get('menu_current_level')==2 and s.get('sigint_watch_scanning')
    s.tap(w-116,h-27)
    assert not s.get('sigint_watch_scanning') and s.get('menu_current_level')==2
    assert s.image.tobytes()!=empty
    s.tap(w-40,h-28)
    assert s.get('field_help_open')
    s.tap(20,20)
    s.tap(32,h-28)
    assert not s.get('menu_current_level')
    home()
    choose(4)
    s.tap(w//2,h-(130 if portrait else 66))
    assert s.get('menu_current_level')==1
    s.tap(w-40,h-28)
    assert s.get("field_help_open")
    s.tap(40,20)
    s.tap(40,h-28)
    choose(0)
    s.tap(64,82)
    s.tap(48,116)
    assert s.advance()
    s.tap(33,h-28)
    assert not s.advance()
    choose(4)
    s.tap(28,h-28)
    choose(0)
    assert s.advance()
    s.tap(108,h-28)
    assert not s.advance()
    s.tap(w-32,h-28)
    assert s.call_active()
    s.tap(33,h-28)
    assert s.get('ui_mode')==1
    home()
    choose(5)
    s.tap(35,86)
    assert s.get('menu_current_level')==2
    s.tap(30,h-28)
    assert not s.get('menu_current_level')
    home()
    choose(5)
    s.tap(40,76+(h-112)//(4 if portrait else 3))
    assert s.get('menu_current_level')==2
    s.tap(32,h-28)
    home()
    choose(5)
    # Settings > Watch & alerts. Arming the alarm must not silently stop a task.
    s.tap(54 if portrait else 390, h//2 if portrait else 93)
    assert s.get('menu_current_level')==2
    s.tap(w-38,h-24)
    assert s.get('field_help_open')
    s.tap(w-38,24)
    s.tap(w*3//4,95)  # Reset level
    s.call('watch_clear')
    assert struct.unpack('<f',s.cpu.mem_read(s.sym['watch_level'],4))[0]==-80
    s.tap(51,h*2//3)  # Alarm beep
    assert s.get("sigint_alarm_enabled")
    s.tap(33,h-28)
    choose(0)
    assert not s.call_active() and s.get('menu_current_level')==1
    s.tap(w-40,24)  # Receiver busy > Back keeps the alarm armed
    assert not s.get("menu_current_level") and s.get("sigint_alarm_enabled")
    choose(0)
    s.tap(w-60,h-105)  # End all tasks and switch
    assert s.call_active() and not s.get("sigint_alarm_enabled")
    # End a MURS survey early. Repeat must offer MURS again and the
    # Spectrum shortcut must still point to the original FM window.
    s=Display(path,portrait,night)
    choose(0)
    s.tap(w*3//4,95)
    s.tap(w*3//4,(h-8)//2)
    murs=s.image.tobytes()
    assert murs!=live
    s.tap(52,133)
    assert s.advance()
    assert s.advance()
    s.tap(w//2,115)  # inspect a live row
    assert not s.advance()
    s.tap(w-36,24)   # Back resumes
    assert s.advance()
    s.tap(107,h-28)   # pause first
    assert not s.advance()
    s.tap(w//2,115)
    assert not s.advance()
    s.tap(w-36,24)   # Back stays paused
    assert not s.advance()
    s.tap(107,h-28)
    assert s.advance()
    s.tap(w-32,h-28)
    s.tap(110,h-28)
    # Repeat adds a plain-language reminder, leaving the range, duration
    # choices, and controls identical. On Cancel restore the entire repeat view.
    repeat=s.image.tobytes()
    lo,hi=(h-91)*w*3,(h-75)*w*3
    assert repeat[:lo]==murs[:lo] and repeat[hi:]==murs[hi:]
    assert repeat[lo:hi]!=murs[lo:hi]
    s.tap(45,130)
    prompt=s.image.tobytes()
    s.tap(w//2+12,h-28)  # no card
    assert not s.advance() and s.image.tobytes()!=prompt
    s.tap(w-40,h-28)      # Cancel returns directly to results
    s.tap(110,h-28)
    assert s.image.tobytes()==repeat
    s.tap(45,130)
    assert s.image.tobytes()==prompt
    # Exercise the release image with an in-memory SD card. Leave the
    # survey writers and close/error checks running on the emulated CPU.
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1
    writes=[]
    def write():
        ptr=s.cpu.reg_read(UC_ARM_REG_R0)
        size=s.cpu.reg_read(UC_ARM_REG_R1)
        writes.append(bytes(s.cpu.mem_read(ptr,size)))
        return 0
    closes=[]
    def close():
        closes.append(True)
        return 1 if len(closes)==2 else 0  # final close fails on first RRS
    for name,value in [('f_open',0),('write_checked',write),('f_close',close)]:
        addr=s.sym[name]&~1
        s.cpu.hook_add(UC_HOOK_CODE,s.stub,value,addr,addr)
    s.card=True
    s.tap(w//2+12,h-28)
    assert len(closes)==2 and not s.advance()
    previous=writes[:]
    writes.clear()
    s.tap(w//2+12,h-28)
    assert len(closes)==4 and writes==previous
    assert s.advance()
    assert len(writes)>1 and b'sample_Hz' in b''.join(writes[:-1])
    assert writes[-1][:4]==b'RRS2'
    assert b'151800000,154620000' in b''.join(writes[:-1])
    s.card=False  # Compare against the original no-card Home status.
    s.tap(w-32,h-28)
    s.tap(25,h-28)
    choose(0)
    # Recent now sits next to Saved. The four survey choices stay put.
    updated=s.image.tobytes()
    assert updated[:w*(h-56)*3]==survey[:w*(h-56)*3] and updated!=survey
    s.tap(110,h-28)
    assert s.image.tobytes()!=updated
    s.tap(w-36,25)
    assert s.image.tobytes()==updated
    s.tap(w*3//4,h*2//3)
    assert s.image.tobytes()==live
    # Select the same MURS preset in both tasks, then follow the reading.
    for task in (1,2):
        s=Display(path,portrait,night)
        s.put('watch_loaded',1)
        from test_receiver import hook
        hook(s,'sigint_watch_save',0)
        choose(task)
        if task==1:
            s.tap(w*3//4,h*2//3)
        else:
            s.tap(34,92)
        assert s.call_active()
        s.tap(w*3//4,(h-8)//2)
        s.tap(52,133)
        for _ in range(80):
            if not s.advance():
                break
        assert s.call_active()
        s.tap(75,90)
        reading=s.image.tobytes()
        s.tap(w-40,h-28)
        assert not s.call_active()
        if task==1:
            assert s.get('sigint_watch_n')==1 and not s.get('sigint_watch_scanning')
            assert 151800000<=s.get('sigint_watch_f',8)<=154620000
            s.tap(w-37,26)
        else:
            assert s.get('wd_state')==1
            s.tap(w-50,h-(86 if portrait else 28))
            assert not s.get('wd_state')
        assert s.call_active() and s.image.tobytes()==reading
    print(f'{w}x{h} {"night" if night else "day"} passed')


if __name__=='__main__':
    check_reset(sys.argv[1])
    for portrait in (False,True):
        for night in (False,True):
            check(sys.argv[1],portrait,night)
