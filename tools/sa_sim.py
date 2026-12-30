"""Radio Recce SA UI simulator. Run the linked ARM code without a USB device.
Dependencies: unicorn, pyelftools and Pillow. Test inputs and storage are simulated.
"""
import argparse
import struct
from pathlib import Path
from functools import lru_cache

from elftools.elf.elffile import ELFFile
from PIL import Image
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_SP,
                               UC_ARM_REG_LR, UC_CPU_ARM_CORTEX_M4)


@lru_cache(65536)
def rgb(n):
    return bytes((n >> 8 & 248, n >> 3 & 252, n << 3 & 248))


class Display:
    def __init__(self, path, portrait=False, night=False, *, real_touch=False, sunlight=False):
        self.cpu = cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        for addr, size in [(0x8000000, 0x40000), (0x20000000, 0x10000),
                           (0x10000000, 8192), (0x40000000,4096), (0xe000e000, 4096)]:
            cpu.mem_map(addr, size)
        cpu.mem_write(0xe000ed88, (0xf00000).to_bytes(4, 'little'))
        with open(path, 'rb') as f:
            elf = ELFFile(f)
            self.sym = {s.name: s['st_value'] for s in elf.get_section_by_name('.symtab').iter_symbols()}
            if "sat_calendar" in self.sym:
                cpu.mem_map(0x40021000, 4096)  # RCC, default to unavailable LSE
            for key, value in tuple(self.sym.items()):
                self.sym.setdefault(key.split('.lto_priv.')[0].split('.constprop.')[0],value)
            for seg in elf.iter_segments():
                if seg['p_type'] == 'PT_LOAD' and seg['p_filesz']:
                    cpu.mem_write(seg['p_vaddr'], seg.data())
        if 'factory_defaults' in self.sym:
            self.call('factory_defaults')
        self.width, self.height = (320, 480) if portrait else (480, 320)
        self.image = Image.new('RGB', (self.width, self.height))
        self.popup = None
        self.card = False
        self.in_sweep = False
        for name, value in [('adc_vbat_read', 3950), ('SD_Inserted', lambda: self.card),
                            ('rtc_get_dr_bin', 0x1a0c0c), ('rtc_get_tr_bin', 0x0b1438),
                            ('touch_wait_release', 0), ('touch_check', 0),
                            ('chThdSleep', self.sleep), ('ili9341_bulk_finish', 0),
                            ('send_command', self.lcd_command),
                            ('ili9341_fill', lambda: self.blit(False)),
                            ('ili9341_bulk', lambda: self.blit(True)),
                            ('redraw_frame', 0), ('request_to_redraw_grid', 0),
                            ('f_mount', lambda: 0 if self.card else 3), ('f_getfree', 1), ('perform', self.sample),
                            ('PE4302_Write_Byte', 0), ('enable_extra_lna', 0),
                            ('dmaChannelWaitCompletionRxTx', 0), ('adc_single_read', 0),
                            ('set_audio_mode', 0), ('get_attenuation', 0), ('update_rbw', 0)]:
            if name=='touch_check' and real_touch:
                continue
            if name in self.sym:
                addr = self.sym[name] & ~1
                cpu.hook_add(UC_HOOK_CODE, self.stub, value, addr, addr)
        for name, val, size in [('lcd_width', self.width, 2), ('lcd_height', self.height, 2),
                                ('sigint_portrait', portrait, 1), ('sigint_bar_h', 120 if portrait else 56, 1),
                                ('minFreq', 100000, 8), ('maxFreq', 6000000000, 8)]:
            self.put(name, val, size)
        self.ticks=0
        # F303 setting_t. Seed a single FM window so Spectrum range can
        # run in the simulator without touching a physical receiver.
        for offset,value in ((568,88000000),(576,108000000)):
            self.cpu.mem_write(self.sym['setting']+offset,value.to_bytes(8,'little'))
        self.cpu.mem_write(self.sym['setting']+600,(100000000).to_bytes(8,'little'))
        self.put('_f_count', 449, 2)
        if sunlight and (night or 'sigint_sunlight' not in self.sym):
            raise ValueError("Sunlight needs RR573 or later and cannot be combined with Night")
        if 'sigint_sunlight' in self.sym:
            self.put('sigint_sunlight', sunlight)
            self.cpu.mem_write(self.sym['config']+3164, bytes([64*sunlight + 2*portrait + night]))
        self.put('sigint_night', night)
        self.call('ui_theme', night)
        self.call('survey_home')

    def lcd_command(self):
        # Memory access control sets rotation. Firmware draws in logical coordinates.
        if self.cpu.reg_read(UC_ARM_REG_R0) == 0x36:
            self.rotation = self.cpu.mem_read(self.cpu.reg_read(UC_ARM_REG_R0+2), 1)[0]
            self.width, self.height = self.get('lcd_width', 2), self.get('lcd_height', 2)
            if self.image.size != (self.width, self.height):
                self.image = Image.new('RGB', (self.width, self.height))
        return 0

    def sample(self):
        self.ticks=(self.ticks+40)&0xffffffff
        self.cpu.mem_write(0x40000024,self.ticks.to_bytes(4,'little'))
        point=self.cpu.reg_read(UC_ARM_REG_R0+1)
        return (-51 if point==123 else -102)*32

    def watch_demo(self):
        """Seed eight synthetic channels on a fresh simulator, then use Start watch."""
        self.put('watch_loaded',1)
        self.cpu.mem_write(self.sym['sigint_watch_f'],
                           struct.pack('<8Q',*[146520000+i*25000 for i in range(8)]))
        self.put('sigint_watch_n',8)
        self.tap(3*self.width//4 if self.width==320 else self.width//2,96)
        self.tap(55,96)  # Watch > Start watch
        assert self.get('sigint_watch_scanning')
        self.cpu.mem_write(self.sym['watch_level'],struct.pack('<f',-80))

    def advance(self):
        if self.get('sigint_watch_scanning'):
            # One synthetic second per step. The receiver's real commit
            # function owns the counters, history, and display refresh.
            self.ticks=(self.ticks+10000)&0xffffffff
            self.cpu.mem_write(0x40000024,self.ticks.to_bytes(4,'little'))
            second=self.ticks//10000
            self.put('watch_seen',0 if second%7==0 else 0x7f)
            for i in range(self.get('sigint_watch_n')):
                db=-50-i if second%(i+2)==1 and i!=6 else -99
                self.cpu.mem_write(self.sym['watched']+52*i+16,struct.pack('<f',db))
            self.call('watch_commit')
            return True
        before = self.ticks
        if self.call_active():
            self.in_sweep = True
            try:
                for _ in range(20):
                    prev = self.ticks
                    self.call('survey_tick')
                    if prev == self.ticks:
                        break
            finally:
                self.in_sweep = False
        return before != self.ticks

    def sleep(self):
        if not self.in_sweep:
            self.popup = self.image.copy()
        return 0

    def put(self, name, value, size=1):
        self.cpu.mem_write(self.sym[name], int(value).to_bytes(size, 'little'))

    def get(self, name, size=1):
        return int.from_bytes(self.cpu.mem_read(self.sym[name], size), 'little')

    def blit(self, bulk):
        x, y, w, h = [self.cpu.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
        assert x+w <= self.width and y+h <= self.height, (x,y,w,h)
        if bulk:
            assert w*h <= 2048
            pixels = self.cpu.mem_read(self.sym['spi_buffer'], w*h*2)
            data = b''.join(rgb(a*256+b) for a,b in zip(pixels[::2], pixels[1::2]))
            self.image.paste(Image.frombytes('RGB', (w,h), data), (x,y))
        else:
            pixel = self.cpu.mem_read(self.sym['background_color'], 2)
            self.image.paste(tuple(rgb(pixel[0]*256+pixel[1])), (x,y,x+w,y+h))
        return 0

    def stub(self, cpu, addr, size, value):
        result = value() if callable(value) else value
        cpu.reg_write(UC_ARM_REG_R0, int(result)&0xffffffff)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    def call(self, name, *args):
        cpu = self.cpu
        end = 0x803ff00
        cpu.reg_write(UC_ARM_REG_SP, 0x2000fff0)
        cpu.reg_write(UC_ARM_REG_LR, end+1)
        for i, v in enumerate(args):
            cpu.reg_write(UC_ARM_REG_R0+i, int(v)&0xffffffff)
        try:
            cpu.emu_start(self.sym[name]|1, end, count=12000000)
            if cpu.reg_read(UC_ARM_REG_PC) != end:
                raise RuntimeError('Instruction limit')
        except (UcError, RuntimeError) as e:
            pc=cpu.reg_read(UC_ARM_REG_PC)
            near=max((a,n) for n,a in self.sym.items() if a<=pc and n and not n.startswith('$'))
            raise RuntimeError(f'{name} stopped at {pc:x} near {near[1]} ({e})') from e

    def tap(self, x, y):
        self.popup = None
        if self.call_active():
            self.call('survey_press', x, y, 0)
        elif self.get('ui_mode')==1:
            self.call('menu_apply_touch_tiles', x, y)
        elif self.get('ui_mode')==0:
            self.call('sigint_bar_touch', x, y)
        if self.get('ui_mode')==0:
            self.image.paste((0,0,0), (0,0,self.width,self.height))
            from PIL import ImageDraw
            ImageDraw.Draw(self.image).text((20,52), 'Simulator | Live RF unavailable', fill=(206,61,42))
            self.call('draw_sigint_bar')

    def show_logo(self, boot=False):
        # Draw with the linked firmware without disturbing the current task.
        page = self.image
        self.image = page.copy()
        try:
            self.call('draw_startup', boot)
            self.popup = self.image
        finally:
            self.image = page

    def call_active(self):
        self.call('survey_active')
        return self.cpu.reg_read(UC_ARM_REG_R0)


def main():
    arg=argparse.ArgumentParser(description=__doc__)
    arg.add_argument('elf',type=Path)
    arg.add_argument('--portrait',action='store_true')
    mode=arg.add_mutually_exclusive_group()
    mode.add_argument('--night',action='store_true')
    mode.add_argument('--sunlight',action='store_true')
    arg.add_argument('--tap',nargs=2,action='append',type=int,default=[])
    arg.add_argument('--logo',action='store_true')
    arg.add_argument('--watch-demo',action='store_true')
    arg.add_argument('--out',type=Path)
    arg.add_argument('--sweeps',default=0,type=int)
    a=arg.parse_args()
    def start(portrait, mode):
        s=Display(a.elf,portrait,mode=='Night',sunlight=mode=='Sunlight')
        if 'sigint_sunlight' in s.sym:
            s.cpu.mem_map(0x40007000,4096)  # Simulated backlight DAC
            addr=s.sym['config_save'] & ~1
            s.cpu.hook_add(UC_HOOK_CODE,s.stub,0,addr,addr)
            s.call('sigint_apply_theme')
        return s

    initial='Sunlight' if a.sunlight else 'Night' if a.night else 'Normal'
    sim=start(a.portrait,initial)
    if a.watch_demo:
        sim.watch_demo()
    for xy in a.tap:
        sim.tap(*xy)
    for _ in range(a.sweeps):
        sim.advance()
    if a.logo:
        sim.show_logo()
    if a.out:
        (sim.popup or sim.image).save(a.out)
        return
    import tkinter as tk
    from PIL import ImageTk
    root=tk.Tk()
    root.title('Radio Recce SA | Local simulator')
    root.configure(bg="#111111")
    panel=tk.Label(root,borderwidth=0,highlightthickness=0)
    panel.pack()
    caption='Simulated Survey and Watch. No USB, radio or card access.'
    status=tk.StringVar(value=caption)
    tk.Label(root,textvariable=status,fg="#ffd345",bg="#111111",wraplength=440).pack()
    auto=tk.BooleanVar(value=True)
    portrait=tk.BooleanVar(value=a.portrait)
    theme=tk.StringVar(value=initial)
    scale=1
    def repaint():
        nonlocal scale
        scale=min(2.0,(root.winfo_screenheight()-165)/sim.height,
                  (root.winfo_screenwidth()-50)/sim.width)
        panel.photo=ImageTk.PhotoImage((sim.popup or sim.image).resize(
            (int(sim.width*scale),int(sim.height*scale)),Image.Resampling.NEAREST))
        panel.configure(image=panel.photo)
    def unsupported():
        status.set("Hardware-only control. Choose Reset to return Home.")
        auto.set(False)
    def click(e):
        try:
            if sim.popup:
                sim.popup=None
            else:
                sim.tap(int(e.x/scale),int(e.y/scale))
                portrait.set(sim.width == 320)
                if 'sigint_sunlight' in sim.sym:
                    theme.set('Sunlight' if sim.get('sigint_sunlight') else 'Night' if sim.get('sigint_night') else 'Normal')
                if sim.get('ui_mode') not in (0,1) and not sim.call_active():
                    unsupported()
            repaint()
        except (RuntimeError,KeyError,AssertionError,UcError):
            unsupported()
    def logo():
        sim.show_logo()
        repaint()
    def reset():
        nonlocal sim
        sim=start(portrait.get(),theme.get())
        status.set(caption)
        auto.set(True)
        repaint()
    def demo():
        reset()
        sim.watch_demo()
        repaint()
    def next_sweep():
        try:
            if not sim.popup and sim.advance():
                repaint()
        except (RuntimeError,KeyError,AssertionError,UcError):
            unsupported()
    def tick():
        if auto.get():
            next_sweep()
        root.after(125,tick)
    bar=tk.Frame(root,bg="#111111")
    bar.pack(pady=5)
    modes=['Normal','Night']
    if 'sigint_sunlight' in sim.sym:
        modes.insert(1,'Sunlight')
    tk.OptionMenu(bar,theme,*modes,command=lambda _: reset()).pack(side="left")
    for label,var,command in [('Portrait',portrait,reset),('Run',auto,None)]:
        tk.Checkbutton(bar,text=label,variable=var,command=command,bg="#111111",
                       fg="white",selectcolor="#333333").pack(side="left")
    tk.Button(bar,text="Watch demo",command=demo).pack(side="left")
    tk.Button(bar,text="Logo",command=logo).pack(side="left")
    tk.Button(bar,text="Step",command=next_sweep).pack(side="left",padx=4)
    tk.Button(bar,text="Reset",command=reset).pack(side="left")
    panel.bind('<Button-1>',click)
    root.bind('<Escape>',lambda _: reset())
    repaint()
    tick()
    root.mainloop()


if __name__=='__main__':
    main()
