/*
 *
 * This is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3, or (at your option)
 * any later version.
 *
 * The software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with GNU Radio; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */
#include "ch.h"
#include "hal.h"

#include "usbcfg.h"
#include "nanovna.h"

#include <chprintf.h>
#include <string.h>
#include <math.h>

freq_t frequencyStart;
freq_t frequencyStop;
int32_t frequencyExtra;

/*
 *  Shell settings
 */
// If need run shell as thread (use more amount of memory fore stack), after
// enable this need reduce spi_buffer size, by default shell run in main thread
#ifdef TINYSA4
#define VNA_SHELL_THREAD
#endif

static BaseSequentialStream *shell_stream;
// A stopped USB client must not own the LCD or the sweep thread indefinitely.
// ChibiOS here omits timed channel methods. Use the USB output queue directly.
static volatile bool bulk_failed;
#ifdef __SIGINT__
// USB interrupts only post cancellation. The sweep thread owns the RF bus.
static volatile bool host_rf_lost;
static volatile bool host_lna, host_cal;
#endif
#ifdef RRSA_CLOCK_LAB
static volatile uint32_t sa_epoch;
extern volatile uint32_t rrh_clock_tag;
#endif
#ifdef __UI_OFF__
static volatile bool usb_restore_ui;
#endif

// Also called from the USB interrupt. Leave drawing to the sweep thread.
void shell_usb_lost(void)
{
#ifdef RRSA_CLOCK_LAB
  sa_epoch=0;
#endif
#ifdef __USE_SERIAL_CONSOLE__
  if (config._mode & _MODE_SERIAL) return;
#endif
  bulk_failed = true;
  // Listen and trigger waits can run indefinitely with the local UI on.
  // Release USB-owned controls in the sweep thread, never in the ISR.
  bool wake = false;
#ifdef __SIGINT__
  host_rf_lost = true;
  wake = host_lna || host_cal;
#endif
#ifdef __REMOTE_DESKTOP__
  auto_capture = false;
  if (remote_mouse_down == REMOTE_PRESS || remote_mouse_down == REMOTE_TAP)
    remote_mouse_down = REMOTE_CANCEL;
#endif
#ifdef __UI_OFF__
  // A fast reconnect can hide the inactive state, even while drawing "ui off".
  usb_restore_ui = true;
  wake = wake || ui_off;
#endif
  if (wake) operation_requested |= OP_CONSOLE;
}

static bool shell_write(const void *data, size_t len)
{
  if (shell_stream == (BaseSequentialStream *)&SDU1) {
    if (SDU1.config->usbp->state != USB_ACTIVE ||
        obqWriteTimeout(&SDU1.obqueue,data,len,MS2ST(2000)) != len) {
      chSysLock();
      shell_usb_lost();
      chSysUnlock();
      return false;
    }
    return true;
  }
  return streamWrite(shell_stream,(const uint8_t *)data,len)==len;
}

// A reset invalidates the rest of a binary reply even if USB is active again.
static bool shell_bulk_write(const void *data, size_t len)
{
  return !bulk_failed && shell_write(data,len);
}
threads_queue_t shell_thread;
#ifdef __USE_USB_MSC__
volatile bool shell_direct_cmd = false;  // Shell thread executes a command itself (not in the sweep thread)
#endif

// Shell new line
#define VNA_SHELL_NEWLINE_STR    "\r\n"
// Shell command promt
#define VNA_SHELL_PROMPT_STR     "ch> "
// Shell max arguments
#define VNA_SHELL_MAX_ARGUMENTS   4
// Shell max command line size
#define VNA_SHELL_MAX_LENGTH     48

// Shell command functions prototypes
typedef void (*vna_shellcmd_t)(int argc, char *argv[]);
#define VNA_SHELL_FUNCTION(command_name) \
      static void command_name(int argc, char *argv[])

// Shell command line buffer, args, nargs, and function ptr
char shell_line[VNA_SHELL_MAX_LENGTH];
char *shell_args[VNA_SHELL_MAX_ARGUMENTS + 1];
uint16_t shell_nargs;
static volatile vna_shellcmd_t  shell_function = 0;
static volatile uint8_t shell_function_flags; // CMD_xxx of shell_function: CMD_RUN_IN_UI also runs it in a UI wait loop

// Some commands can executed only in sweep thread, not in main cycle
#define CMD_WAIT_MUTEX  1
#define CMD_RUN_IN_LOAD 2
#define CMD_RUN_IN_UI   4
#ifdef __USE_USB_MSC__
#define CMD_DISK_OK     8     // allowed in USB DISK mode, does not use SPI1 or spi_buffer
#else
#define CMD_DISK_OK     0
#endif
#ifdef __UI_OFF__
#define CMD_UI_ON       16    // needs the user at the tinySA: ui on before it runs (with CMD_WAIT_MUTEX)
#define CMD_BINARY      32    // binary reply: no "ui on" notice in front of it
#else
#define CMD_UI_ON       0
#define CMD_BINARY      0
#endif

//#define ENABLED_DUMP
// Allow get threads debug info
#ifndef __SIGINT_NO_LAB__
#define ENABLE_THREADS_COMMAND
#endif
// Enable vbat_offset command, allow change battery voltage correction in config
#define ENABLE_VBAT_OFFSET_COMMAND
// Info about NanoVNA, need fore soft
#define ENABLE_INFO_COMMAND
// Enable color command, allow change config color for traces, grid, menu
#ifndef __SIGINT_NO_LAB__                 // SIGINT: night mode owns the palette
#define ENABLE_COLOR_COMMAND
#endif
#ifdef __USE_SERIAL_CONSOLE__
#define ENABLE_USART_COMMAND
#endif

#ifdef __USE_SD_CARD__
#ifdef __DISABLE_HOT_INSERT__
uint16_t sd_card_inserted_at_boot = false;
#endif
// Enable SD card console command
#define ENABLE_SD_CARD_CMD
#endif

void update_frequencies(void);
static void set_frequencies(freq_t start, freq_t stop, uint16_t points);
static bool sweep(bool break_on_operation);
static long_t my_atoi(const char *p);
static bool shell_check_connect(void);

uint8_t sweep_mode = SWEEP_ENABLE;
uint16_t sweep_once_count = 1;
uint16_t redraw_request = 0; // contains REDRAW_XXX flags
// Version text, displayed in Config->Version menu, also send by info command
const char * const info_about[]={
  BOARD_NAME,
  "2019-2026 Copyright @Erik Kaashoek",
  "2016-2020 Copyright @edy555",
  "SW licensed under GPL. See: https://github.com/erikkaashoek/tinySA",
  "Version: " VERSION,
  "Build Time: " __DATE__ " - " __TIME__,
  "Kernel: " CH_KERNEL_VERSION,
  "Compiler: " PORT_COMPILER_NAME,
  "Architecture: " PORT_ARCHITECTURE_NAME " Core Variant: " PORT_CORE_VARIANT_NAME,
  "Port Info: " PORT_INFO,
  "Platform: " PLATFORM_NAME,
  0 // sentinel
};

bool dirty = true;
int32_t scan_after_dirty = 0;
uint8_t completed = false;
uint8_t enable_after_complete = 0;

#ifdef TINYSA4
freq_t ULTRA_MAX_FREQ;           // Start of harmonic mode
freq_t MAX_LO_FREQ;
freq_t MAX_ABOVE_IF_FREQ;           // Range to use for below IF
freq_t MIN_BELOW_IF_FREQ;          // Range to use for below IF
freq_t ULTRA_THRESHOLD;
freq_t NORMAL_MAX_FREQ;
int max2871;
#endif

void clear_backup(void) {
  uint32_t *f = &backup;     // Clear backup when no valid config data
  int i = USED_BACKUP_SIZE;
  while (i--)
    *f++ = 0;
}

#ifdef __USE_SD_CARD__
systime_t last_auto_save = 0;
#endif

#ifdef TINYSA4
static THD_WORKING_AREA(waThread1, 1224);
#ifndef __SIGINT_NO_LAB__
systime_t restart_set_time = 0;
systime_t restart_interval = 0;
#endif
#else
static THD_WORKING_AREA(waThread1, 768);
bool has_esd = false;
#endif
#ifdef __SIGINT__
static void release_host_rf(void)
{
  if (!host_rf_lost) return;
  host_rf_lost = false;
  if (host_lna) field_input(true);
  if (host_cal) set_refer_output(-1);
}
#endif

// Run the console command the shell thread handed over. Always in the sweep thread, so a command
// never uses the LCD at the same time as the screen (two threads on the SPI DMA hang the tinySA).
// ui_wait: called from a loop that waits for the user (keypad, version screen, "touch to continue"),
// there only a CMD_RUN_IN_UI command (capture) runs, the others wait for the sweep loop.
void shell_run_pending(bool ui_wait)
{
  chSysLock();
  vna_shellcmd_t local_func = shell_function;
  uint8_t local_flags = shell_function_flags;
  if (ui_wait && !(local_flags & CMD_RUN_IN_UI))
    local_func = 0;
  else {
    shell_function = 0;
    shell_function_flags = 0;
    // A queued request from the old host must not take control after a reset.
    if (local_func && bulk_failed) {
      local_func = 0;
      if (!abort_enabled) osalThreadDequeueNextI(&shell_thread, MSG_OK);
    }
    // The shell sets OP_CONSOLE together with shell_function, a request without a
    // command (direct command, timed out command) has done its job: the sweep stopped
    operation_requested &= ~OP_CONSOLE;
  }
  chSysUnlock();
#ifdef __SIGINT__
  // Check after consuming OP_CONSOLE. A loss before the lock is now
  // handled here, and a later interrupt can still wake the next sweep.
  release_host_rf();
#endif

  if (local_func) {
    if (!ui_wait)                  // a UI wait loop keeps a pending touch or lever event
      operation_requested = OP_NONE; // otherwise commands will be aborted
#ifdef __UI_OFF__
    if (local_flags & CMD_UI_ON)   // the command needs the user at the tinySA
      set_ui(true);
#endif
#ifdef __SIGINT__
    if (survey_active() && !(local_flags & CMD_RUN_IN_UI))
      survey_leave();  // restore the analyzer before the host borrows it
#endif
    local_func(shell_nargs - 1, &shell_args[1]);
#ifdef __SIGINT__
    release_host_rf();  // The host can go away during the command itself.
#endif

    if (!bulk_failed && (ui_wait || operation_requested == OP_NONE))
      shell_printf(VNA_SHELL_PROMPT_STR);

    // Resume shell thread
    if (!abort_enabled) {
      chSysLock();
      osalThreadDequeueNextI(&shell_thread, MSG_OK);
      chSysUnlock();
    }

    if (dirty && !ui_wait) {      // not over the screen that waits
      if (MODE_OUTPUT(setting.mode))
        draw_menu();    // update screen if in output mode and dirty
      else
        redraw_request |= REDRAW_CAL_STATUS | REDRAW_AREA | REDRAW_FREQUENCY;
    }
  }
#ifdef __UI_OFF__
  if (!ui_wait && ui_off && (usb_restore_ui || !shell_check_connect())) {
    set_ui(true);
    ui_on_notice = false;  // No unsolicited text in the next connection.
  }
#endif
}

static THD_FUNCTION(Thread1, arg)
{
  (void)arg;
  chRegSetThreadName("sweep");
  // Init UI and plot grid
  area_height = AREA_HEIGHT_NORMAL;
  ui_init();
#ifndef __SIGINT__
  plot_init();
#endif

#ifdef __SD_CARD_LOAD__
  sd_card_load_config("autoload.ini");
#endif

//#ifndef TINYSA4
//  ui_process();
//#endif

#ifdef __SIGINT__
  survey_startup();
#endif
  while (1) {
#ifdef __SIGINT__
    if (survey_active()) {
      shell_run_pending(false);
      if (survey_active()) ui_process();
      if (survey_active()) survey_tick();
#ifdef __WATCHDOG__
      wdgReset(&WDGD1);
#endif
      continue;
    }
#endif
//  START_PROFILE
    if (sweep_mode&(SWEEP_ENABLE|SWEEP_ONCE)) {
      /* Initialize the reserved byte covered by the checksum too. */
      backup_t b = {0};
      b.data.frequency0 = setting.frequency0;
      b.data.frequency1 = setting.frequency1;
      if (setting.auto_attenuation)
        b.data.attenuation = 0;
      else
        b.data.attenuation = setting.attenuate_x2+1;
      b.data.external_gain = setting.external_gain*2;
      if (setting.auto_reflevel || setting.unit != U_DBM)
        b.data.reflevel = 0;
      else
      b.data.reflevel = setting.reflevel + 140;
      if (setting.rbw_x10 == 0)
        b.data.RBW = 0;
      else {
#ifdef TINYSA4
        b.data.RBW = SI4463_rbw_selected+1;
#else
        b.data.RBW = SI4432_rbw_selected+1;
#endif
      }
#ifdef TINYSA4
        b.data.harmonic = setting.harmonic;
#endif
      b.data.mode = setting.mode;
      b.data.checksum = 0;
      uint8_t *c = (uint8_t *)&b;
      int ci = sizeof(backup_t)-1;  // Exclude checksum
      uint8_t checksum = 0x55;
      while (ci--) {
        checksum ^= *c++;
      }
      b.data.checksum = checksum;
      uint32_t *f = (uint32_t *)&b;
      uint32_t *t = &backup;
      int i = USED_BACKUP_SIZE;
      while (i--)
        *t++ = *f++;

#ifdef __SIGINT__
      // Receive-only, whatever set it (a preset, the console, a restored state).
      // Self test and level calibration run in their own branches below and are unaffected.
      if (MODE_OUTPUT(setting.mode))
        set_mode(M_LOW);
      if (setting.tracking_output || setting.pulse) {
        setting.tracking_output = false;
        setting.pulse = false;
        dirty = true;
      }
      // Before the LISTEN branch, so the tone also stops when LISTEN takes the speaker
      sigint_hunt_tone_update();
#endif
#ifdef __LISTEN__
      if (setting.listen && (unsigned)active_marker < MARKERS_MAX && markers[active_marker].enabled == M_ENABLED) {
        perform(false, 0, getFrequency(markers[active_marker].index), false);
        SI4432_Listen(MODE_SELECT(setting.mode));
      } else
#endif
      {
        completed = sweep(true);
#ifdef __SIGINT__
        if (completed) {
          watch_commit();
          sigint_alarm_update();
          sigint_walk_update();
          sigint_events_update();
          sigint_rec_update();
        }
#endif
#ifdef __USE_SD_CARD__
        if (setting.trigger_auto_save && (last_auto_save == 0 ||  chVTGetSystemTimeX() - last_auto_save > S2ST(30)) ) { // once every 30 seconds max
          uint16_t old_mode = config._mode;
          config._mode |= _MODE_AUTO_FILENAME;
          save_csv(1+(2<<0));      // frequencies + trace 1
          last_auto_save = chVTGetSystemTimeX();
          config._mode = old_mode;
        }
#endif
#if defined(__USE_RTC__) && !defined(__SIGINT_NO_LAB__)
        if (restart_set_time) {
          if ( chVTGetSystemTimeX() - restart_set_time > restart_interval) {
               chThdSleepMilliseconds(200);
               NVIC_SystemReset();
          }
        }
#endif


        if (sweep_once_count>1) {
          sweep_once_count--;
        } else
          sweep_mode&=~SWEEP_ONCE;
      }
    } else if (sweep_mode & SWEEP_SELFTEST) {
      // call from lowest level to save stack space
      selftest(setting.test);
      completed = true;
//      sweep_mode = SWEEP_ENABLE;
#ifdef __SINGLE_LETTER__
      } else if (sweep_mode & SWEEP_REMOTE) {
      sweep_remote();
#endif
#ifdef __CALIBRATE__
      } else if (sweep_mode & SWEEP_CALIBRATE) {
      // call from lowest level to save stack space
        calibrate();
        sweep_mode = SWEEP_ENABLE;
#endif
#ifdef TINYSA4
      } else if (sweep_mode & SWEEP_CALIBRATE_HARMONIC) {
      // call from lowest level to save stack space
        calibrate_harmonic();
        sweep_mode = SWEEP_ENABLE;
#endif
      } else {
//      if (setting.mode != -1)
        __WFI();
    }
//  STOP_PROFILE
    shell_run_pending(false);
#ifdef __USE_USB_MSC__
    // "usbdisk on" from the shell
    if (msc_enter_request) {
      msc_enter_request = false;
      operation_requested = OP_NONE;
      usb_disk_mode();
    }
#endif
//    START_PROFILE
    // Process UI inputs
    if (!(sweep_mode & SWEEP_SELFTEST))
      ui_process();
#ifdef __SIGINT__
    if (survey_active()) {
      completed = false;
      continue;
    }
#endif
    // Process collected data, calculate trace coordinates and plot only if scan
    // completed
    if (completed) {
      // Enable traces at sweep complete for redraw
      if (enable_after_complete){
        TRACE_ENABLE(enable_after_complete);
        enable_after_complete = 0;
      }
//      START_PROFILE;
      // Prepare draw graphics, cache all lines, mark screen cells for redraw
      plot_into_index(measured);
      redraw_request |= REDRAW_CELLS | REDRAW_BATTERY;
//      STOP_PROFILE;
      if (uistat.marker_tracking) {
        int i = marker_search_max(active_marker);
        if (i != -1 && active_marker != MARKER_INVALID) {
          set_marker_index(active_marker, i);
          redraw_request |= REDRAW_MARKER;
        }
      }
    }

#ifdef __USE_RTC__
    static uint32_t minutes;
    const uint32_t tr = rtc_get_tr_bin();
    const uint32_t now = RTC_TR_MIN(tr);

    if (minutes != now) {
      minutes = now;
      redraw_request |= REDRAW_CAL_STATUS;
    }
#endif // __USE_RTC__

    // plot trace and other indications as raster
#ifdef __SIGINT__
    // The diagnostic page owns the display while the sweep thread services USB.
    if (!(sweep_mode & SWEEP_SELFTEST))
#endif
      draw_all(completed);  // flush the markmap only for completed scans
#ifdef __WATCHDOG__
    wdgReset(&WDGD1);
#endif
//    STOP_PROFILE
  }

}

#pragma GCC push_options
#pragma GCC optimize ("Os")

void enableTracesAtComplete(uint8_t mask){
  // Disable this traces
  TRACE_DISABLE(mask);
  enable_after_complete|=mask;
  redraw_request|=REDRAW_AREA;
}

int
is_paused(void)
{
  return !(sweep_mode & (SWEEP_ENABLE|SWEEP_ONCE));
}

static inline void
pause_sweep(void)
{
  sweep_mode &= ~SWEEP_ENABLE;
}

static inline void
resume_sweep(void)
{
  sweep_mode |= SWEEP_ENABLE;
}

void
resume_once(uint16_t c)
{
  sweep_once_count = c;
  sweep_mode |= SWEEP_ONCE;
}

void
toggle_sweep(void)
{
  sweep_mode ^= SWEEP_ENABLE;
}

// Shell commands output
int shell_printf(const char *fmt, ...)
{
  if (shell_stream == NULL) return 0;
  va_list ap;
  int formatted_bytes = 0;
  va_start(ap, fmt);
  formatted_bytes = chvprintf(shell_stream, fmt, ap);
  va_end(ap);
  return formatted_bytes;
}

// Shell commands output
int usage_printf(const char *fmt, ...)
{
  if (shell_stream == NULL) return 0;
  va_list ap;
  int formatted_bytes = 0;
  va_start(ap, fmt);
  shell_printf("usage: ");
  formatted_bytes += chvprintf(shell_stream, fmt, ap);
  va_end(ap);
  return formatted_bytes;
}

#ifdef __USE_SERIAL_CONSOLE__
// Serial Shell commands output
int shell_serial_printf(const char *fmt, ...)
{
  va_list ap;
  int formatted_bytes;
  va_start(ap, fmt);
  formatted_bytes = chvprintf((BaseSequentialStream *)&SD1, fmt, ap);
  va_end(ap);
  return formatted_bytes;
}
#endif

//
// Function used for search substring v in list
// Example need search parameter "center" in "start|stop|center|span|cw" getStringIndex return 2
// If not found return -1
// Used for easy parse command arguments
static int get_str_index(const char *v, const char *list)
{
  int i = 0;
  while (1) {
    const char *p = v;
    while (1) {
      char c = *list;
      if (c == '|') c = 0;
      if (c == *p++) {
        // Found, return index
        if (c == 0) return i;
        list++;    // Compare next symbol
        continue;
      }
      break;  // Not equal, break
    }
    // Set new substring ptr
    while (1) {
      // End of string, not found
      if (*list == 0) return -1;
      if (*list++ == '|') break;
    }
    i++;
  }
  return -1;
}

#if defined(__USE_RTC__) && !defined(__SIGINT_NO_LAB__)
VNA_SHELL_FUNCTION(cmd_restart)
{
  (void)argc;
  (void)argv;
  if (argc == 1) {
    restart_interval = S2ST(my_atoi(argv[0]));
    if (restart_interval) {
      restart_set_time =  chVTGetSystemTimeX();
      if (restart_set_time == 0)
        restart_set_time = 1;
    } else
      restart_set_time = 0;
  }
}
#endif


VNA_SHELL_FUNCTION(cmd_pause)
{
  (void)argc;
  (void)argv;
  pause_sweep();
  draw_cal_status();
}

VNA_SHELL_FUNCTION(cmd_status)
{
  (void)argc;
  (void)argv;
  if (is_paused())
    shell_printf("Paused\r\n");
  else
    shell_printf("Resumed\r\n");
}

VNA_SHELL_FUNCTION(cmd_resume)
{
  (void)argc;
  (void)argv;
  uint16_t c = 0;
  // restore frequencies array and cal
  // if (dirty)
    update_frequencies();
  if (argc == 1) {
    c = my_atoi(argv[0]);
    resume_once(c) ;
  } else
    resume_sweep();
}

VNA_SHELL_FUNCTION(cmd_wait)
{
  (void)argc;
  (void)argv;
  if (argc == 1 && argv[0][0] == '?') {
    usage_printf("wait {seconds}\r\n");
    return;
  }
  break_execute = false;
//  drawMessageBox("Info", "Waiting", 0) ;
  if (argc == 1) {
    uint32_t t = my_atoi(argv[0]);
    while (t > 0 && !break_execute) {
      chThdSleepMilliseconds(1000);
      t -= 1;
    }
  } else {
    pause_sweep();
    resume_once(1) ;
    while (!is_paused() && !break_execute) {
      chThdSleepMilliseconds(100);
    }
  }
  redraw_request|= REDRAW_AREA|REDRAW_FREQUENCY;
//  draw_all(true);  // causes stack overflow
}

VNA_SHELL_FUNCTION(cmd_waitscan)
{
  (void)argc;
  (void)argv;
  uint32_t count = 1;
  if (argc == 1 && argv[0][0] == '?') {
    usage_printf("waitscan [{scans}]\r\n");
    return;
  }
  break_execute = false;
  pause_sweep();
//  drawMessageBox("Info", "Waiting", 0) ;
  if (argc == 1) {
    count = my_atoi(argv[0]);
  }
  resume_once(count) ;
  while (!is_paused() && !break_execute) {
    chThdSleepMilliseconds(100);
  }
  redraw_request|= REDRAW_AREA|REDRAW_FREQUENCY;
//  draw_all(true);  // causes stack overflow
}

VNA_SHELL_FUNCTION(cmd_repeat)
{
  (void)argc;
  (void)argv;
  uint16_t c = 0;
  if (argc == 1) {
    c = my_atoi(argv[0]);
    set_repeat(c);
  } else
    set_repeat(1);
}

VNA_SHELL_FUNCTION(cmd_reset)
{
  (void)argc;
  (void)argv;
  if (argc == 1) {
    if (get_str_index(argv[0], "dfu") == 0) {
      shell_printf("Performing reset to DFU mode\r\n");
      chThdSleepMilliseconds(100);        // let USB send the text
      enter_dfu();
      return;
    }
  }
  shell_printf("Performing reset\r\n");
  rccEnableWWDG(FALSE);
  WWDG->CFR = 0x60;
  WWDG->CR = 0xff;

  /* wait forever */
  while (1)
    ;
}

// Use macro, std isdigit more big
#define _isdigit(c) (c >= '0' && c <= '9')
// Rewrite universal standart str to value functions to more compact
//
// Convert string to int32
static long_t my_atoi(const char *p)
{
  long_t value = 0;
  uint32_t c;
  bool neg = false;

  if (*p == '-') {neg = true; p++;}
  if (*p == '+') p++;
  while ((c = *p++ - '0') < 10)
    value = value * 10 + c;
  switch (*(--p)) {
  case 'k': value *= 1000; break;
  case 'M': value *= 1000000; break;
  case 'G': value *= 1000000000; break;
  }
  return neg ? -value : value;
}

// Convert string to uint32
//  0x - for hex radix
//  0o - for oct radix
//  0b - for bin radix
//  default dec radix
freq_t my_atoui(const char *p)
{
  int d = 1;
  freq_t value = 0, radix = 10, c;
  if (*p == '+') p++;
  if (*p == '0') {
    switch (p[1]) {
      case 'x': radix = 16; break;
      case 'o': radix =  8; break;
      case 'b': radix =  2; break;
      default:  goto calculate;
    }
    p+=2;
  }
calculate:
  while (1) {
    c = *p++;
    if (c == '.') { d = 0; continue; }
    c = c - '0';
    if (c >= 'A' - '0') c = (c&(~0x20)) - ('A' - '0') + 10;
    if (c >= radix) break;
    if (value < (~(freq_t)0)/radix) {
      if (d<=0) d--;
      value = value * radix + c;
    }
  }
  if (d == 1)
    d = 0;
  switch (*(--p)) {
  case 'k': d += 3; break;
  case 'M': d += 6; break;
  case 'G': d += 9; break;
  }
  while (d < 0) {
    value /= radix;
    d++;
  }
  while (d-->0)
    value *= radix;
  return value;
}

float
my_atof(const char *p)
{
  int neg = FALSE;
  if (*p == '-')
    neg = TRUE;
  if (*p == '-' || *p == '+')
    p++;
  float x = my_atoi(p);
  while (_isdigit((int)*p))
    p++;
  if (*p == 'k' || *p == 'M' || *p == 'G')
    p++;
  if (*p == '.' || *p == ',') {
    float d = 1.0;
    p++;
    while (_isdigit((int)*p)) {
      d /= 10;
      x += d * (*p - '0');
      p++;
    }
  }
  if (*p == 'e' || *p == 'E') {
    p++;
    int exp = my_atoi(p);
    while (exp > 0) {
      x *= 10;
      exp--;
    }
    while (exp < 0) {
      x /= 10;
      exp++;
    }
  }
  switch (*p) {
  case 'k': x *= 1e+3; break;
  case 'M': x *= 1e+6; break;
  case 'G': x *= 1e+9; break;
  case 'm': x /= 1e+3; break;
  case 'u': x /= 1e+6; break;
  case 'n': x /= 1e+9; break;
  case 'p': x /= 1e+12; break;
  }

  if (neg)
    x = -x;
  return x;
}

VNA_SHELL_FUNCTION(cmd_freq)
{
  if (argc != 1 || argv[0][0] == '?') {
    usage_printf("freq {frequency(Hz)}\r\n");
    return;
  }
  set_sweep_frequency(ST_CW, my_atoui(argv[0]));   // same as sweep cw
}

#ifdef __USE_RTC__
VNA_SHELL_FUNCTION(cmd_time)
{
  (void)argc;
  (void)argv;
  uint32_t  dt_buf[2];
  dt_buf[0] = rtc_get_tr_bcd(); // TR should be read first for sync
  dt_buf[1] = rtc_get_dr_bcd(); // DR should be read second
  static const uint8_t idx_to_time[] = {6,5,4,2,  1,  0};
  static const char       time_cmd[] = "y|m|d|h|min|sec";
  //            0    1   2       4      5     6
  // time[] ={sec, min, hr, 0, day, month, year, 0}
  uint8_t   *time = (uint8_t*)dt_buf;
  if (argc == 3 &&  get_str_index(argv[0], "b") == 0){
    rtc_set_time(my_atoui(argv[1]), my_atoui(argv[2]));
    return;
  }
  if (argc!=2 || argv[0][0] == '?') goto usage;
  int idx = get_str_index(argv[0], time_cmd);
  uint32_t val = my_atoui(argv[1]);
  if (idx < 0 || val > 99)
    goto usage;
  // Write byte value in struct
  time[idx_to_time[idx]] = ((val/10)<<4)|(val%10); // value in bcd format
  rtc_set_time(dt_buf[1], dt_buf[0]);
  return;
usage:
  usage_printf("time {[%s] 0-99} or {b 0xYYMMDD 0xHHMMSS}\r\n"\
               "20%02x/%02x/%02x %02x:%02x:%02x\r\n", time_cmd, time[6], time[5], time[4], time[2], time[1], time[0]);
}
#endif

#ifndef __SIGINT_NO_LAB__
VNA_SHELL_FUNCTION(cmd_dac)
{
  uint32_t value;
  if (argc != 1 || argv[0][0] == '?') {
    usage_printf("dac {value(0-4095)}\r\n"\
                 "current value: %d\r\n", config.dac_value);
    return;
  }
  value = my_atoui(argv[0]) & 0xFFF;
  config.dac_value = value;
  DAC->DHR12R2 = value;
}
#endif

VNA_SHELL_FUNCTION(cmd_saveconfig)
{
  (void)argc;
  (void)argv;
  config_save();
  shell_printf("Config saved.\r\n");
}

VNA_SHELL_FUNCTION(cmd_clearconfig)
{
  if (argc != 1 || argv[0][0] == '?') {
    usage_printf("clearconfig {protection key}\r\n");
    return;
  }

  if (get_str_index(argv[0], "1234") != 0) {
    shell_printf("Key unmatched.\r\n");
    return;
  }

  clear_all_config_prop_data();
  shell_printf("Config and all cal data cleared.\r\n"\
               "Do reset manually to take effect. Then do touch cal and save.\r\n");
}

#ifdef __AUDIO__
static struct {
  int16_t rms[2];
  int16_t ave[2];
  int callback_count;

#if 1
  int32_t last_counter_value;
  int32_t interval_cycles;
  int32_t busy_cycles;
#endif
} stat;
int16_t rx_buffer[AUDIO_BUFFER_LEN * 2];

#ifdef ENABLED_DUMP
int16_t dump_buffer[AUDIO_BUFFER_LEN];
int16_t dump_selection = 0;
#endif
volatile uint8_t wait_count = 0;
volatile uint8_t accumerate_count = 0;
#endif

#ifdef __VNA__
const int8_t bandwidth_accumerate_count[] = {
  1, // 1kHz
  3, // 300Hz
  10, // 100Hz
  33, // 30Hz
  100 // 10Hz
};

float measured[2][POINTS_COUNT][2];
#endif
measurement_t measured;
#ifdef __AUDIO__
#ifdef ENABLED_DUMP
static void
duplicate_buffer_to_dump(int16_t *p)
{
  if (dump_selection == 1)
    p = samp_buf;
  else if (dump_selection == 2)
    p = ref_buf;
  memcpy(dump_buffer, p, sizeof dump_buffer);
}
#endif
#ifdef __AUDIO__
void i2s_end_callback(I2SDriver *i2sp, size_t offset, size_t n)
{
#if PORT_SUPPORTS_RT
  int32_t cnt_s = port_rt_get_counter_value();
  int32_t cnt_e;
#endif
  int16_t *p = &rx_buffer[offset];
  (void)i2sp;
  (void)n;

  if (wait_count > 1) {
    --wait_count;
  } else if (wait_count > 0) {
    if (accumerate_count > 0) {
#ifndef TINYSA4
	//     dsp_process(p, n);
#endif
      accumerate_count--;
    }
#ifdef ENABLED_DUMP
    duplicate_buffer_to_dump(p);
#endif
  }

#if PORT_SUPPORTS_RT
  cnt_e = port_rt_get_counter_value();
  stat.interval_cycles = cnt_s - stat.last_counter_value;
  stat.busy_cycles = cnt_e - cnt_s;
  stat.last_counter_value = cnt_s;
#endif
  stat.callback_count++;
}

static const I2SConfig i2sconfig = {
  NULL, // TX Buffer
  rx_buffer, // RX Buffer
  AUDIO_BUFFER_LEN * 2,
  NULL, // tx callback
  i2s_end_callback, // rx callback
  0, // i2scfgr
  2 // i2spr
};
#endif
#endif

#define MAX_DATA    2
VNA_SHELL_FUNCTION(cmd_data)
{
  int i;
  int sel = 0;
  if (argc != 1 || argv[0][0] == '?')
    goto usage;
  sel = my_atoi(argv[0]);

  if (sel >= 0 && sel <= MAX_DATA) {
    static const uint8_t sel_conv[]={TRACE_TEMP, TRACE_STORED, TRACE_ACTUAL};
    float *data = measured[sel_conv[sel]];
    for (i = 0; i < sweep_points; i++)
      shell_printf("%e\r\n", value(data[i]));
    return;
  }
usage:
  usage_printf("data [0-2]\r\n");
}

#ifdef ENABLED_DUMP
VNA_SHELL_FUNCTION(cmd_dump)
{
  int i, j;
  int len;

  if (argc == 1)
    dump_selection = my_atoi(argv[0]);

  wait_dsp(3);

  len = AUDIO_BUFFER_LEN;
  if (dump_selection == 1 || dump_selection == 2)
    len /= 2;
  for (i = 0; i < len; ) {
    for (j = 0; j < 16; j++, i++) {
      shell_printf("%04x ", 0xffff & (int)dump_buffer[i]);
    }
    shell_printf("\r\n");
  }
}
#endif

uint8_t in_menu_command;

VNA_SHELL_FUNCTION(cmd_menu)
{
  ui_mode_normal();
  menu_current_level = 0;
  if (argc == 0) {
    return;
  }
  in_menu_command = true;
  if (argc >= 1)
    menu_invoke(my_atoi(argv[0])-1);
  if (argc >= 2)
    menu_invoke(my_atoi(argv[1])-1);
  if (argc >= 3)
    menu_invoke(my_atoi(argv[2])-1);
  if (argc >= 4)
    menu_invoke(my_atoi(argv[3])-1);
  in_menu_command = false;
}

uint8_t remote_text = false;
uint8_t keypad_open = false;        // set by ui.c while the sweep thread waits for keypad input
VNA_SHELL_FUNCTION(cmd_text)
{
  if (argc!= 1)
    return;
  ui_set_keypad_text(argv[0]);
  uistat.value = my_atof(kp_buf);
  uistat.freq_value = my_atoui(kp_buf);
  set_numeric_value();
  remote_text = true;
  ui_mode_normal();
}

VNA_SHELL_FUNCTION(cmd_remark)
{
  (void) argc;
  (void) argv;
}

#ifdef __REMOTE_DESKTOP__
volatile uint8_t remote_mouse_down = REMOTE_IDLE;
volatile uint8_t auto_capture = false;

// A partial region has no valid trailer. Only a new refresh request may
// restart mirroring. Never retry a partial compressed region as raw pixels.
static bool mirror_write(const void *data, size_t len)
{
  if (auto_capture && shell_stream && shell_write(data,len)) return true;
  auto_capture = false;
  return false;
}
#ifdef __REFRESH_RLE__
uint8_t remote_hold = false;
static bool send_region_rle8(remote_region_t *rd, const pixel_t *px);
#endif

void send_region(remote_region_t *rd, uint8_t * buf, uint16_t size)
{
#ifdef __REFRESH_RLE__
  if (remote_hold) return;
#endif
  if (auto_capture && SDU1.config->usbp->state == USB_ACTIVE) {
#ifdef __REFRESH_RLE__
    if (auto_capture == 2 && rd->new_str[0] == 'b' && send_region_rle8(rd, (const pixel_t *)buf))
      return;
#endif
    if (mirror_write(rd, sizeof(*rd)) && mirror_write(buf, size))
      mirror_write(VNA_SHELL_PROMPT_STR, 4);
  }
  else
    auto_capture = false;
}

VNA_SHELL_FUNCTION(cmd_refresh)
{
// read pixel count at one time (PART*2 bytes required for read buffer)
#ifdef __REFRESH_RLE__
  int m = generic_option_cmd("refresh", "off|on|rle", argc, argv[0]);
#else
  int m = generic_option_cmd("refresh", "off|on", argc, argv[0]);
#endif
  if (m>=0) {
    auto_capture = m;
  }
}
VNA_SHELL_FUNCTION(cmd_touch)
{
  if (argc != 2) return;
  touch_set(my_atoi(argv[0]), my_atoi(argv[1]));
  remote_mouse_down = REMOTE_PRESS;
  handle_touch_interrupt();
}

VNA_SHELL_FUNCTION(cmd_release)
{
  if (argc == 2)
    touch_set(my_atoi(argv[0]), my_atoi(argv[1]));
#ifdef __SIGINT__
  // An SD write can outlast an entire USB tap. Retain one press until
  // the sweep thread polls it. A release by itself never creates a tap.
  if (sigint_rec && remote_mouse_down==REMOTE_PRESS)
    remote_mouse_down=REMOTE_TAP;
  else
#endif
    remote_mouse_down=REMOTE_RELEASE;
  handle_touch_interrupt();
}

#endif

#ifdef __UI_OFF__
VNA_SHELL_FUNCTION(cmd_ui)
{
  if (argc == 0) {
    shell_printf("ui %s" VNA_SHELL_NEWLINE_STR, ui_off ? "off" : "on");
    return;
  }
  int m = get_str_index(argv[0], "off|on");
  if (m < 0 || argc > 2 || (argc == 2 && m)) {
    usage_printf("ui [off [\"text\"]|on]" VNA_SHELL_NEWLINE_STR);
    return;
  }
  chSysLock();
  if (!bulk_failed) usb_restore_ui = false;
  chSysUnlock();
  if (bulk_failed) return;
  if (argc == 2)
    set_ui_text(argv[1]);           // a line under the message, e.g. "Tracking generator"
  else
    set_ui(m);
  ui_on_notice = false;             // the PC asked for it
}
#endif

#ifdef TINYSA4
// Row y of the screen for a capture, y counting up from 0: the screen is read as one DMA stream,
// the next row into the other half of buf (2 * LCD_WIDTH pixels) while the caller uses row y.
// A caller leaving before the last row ends the stream with ili9341_read_memory_end().
static uint16_t *capture_read_row(uint16_t *buf, int y)
{
  if (y == 0) {
    ili9341_read_memory_start(0, 0, LCD_WIDTH, LCD_HEIGHT);
    ili9341_read_memory_next(buf, LCD_WIDTH);
  }
  if (y + 1 < LCD_HEIGHT)
    ili9341_read_memory_next(&buf[((y + 1) & 1) * LCD_WIDTH], LCD_WIDTH);
  else
    ili9341_read_memory_end();
  return &buf[(y & 1) * LCD_WIDTH];
}
#endif

#ifdef __CAPTURE_RLE8__
/*
 * Screen capture in the NanoVNA-D (DiSlord) RLE8 format, sent by "capture" with any argument:
 *   "BM", u16 width, u16 height, u8 8 (bits per pixel), u8 1 (compression),
 *   u16 palette size in bytes, palette (pixels as read from the LCD),
 *   then for every row u16 size + the PackBits packed palette indices of the row
 * The palette holds all colours the tinySA draws (see plot_capture_colors()), so the screen is read once.
 * Other content (image viewer, display test) sets capture_verify: the screen is read twice to add its colours.
 */
#define CAPTURE_PALETTE_SIZE  256
bool capture_verify = false;
static uint16_t capture_palette[CAPTURE_PALETTE_SIZE];    // sorted
static uint16_t capture_colors;

// Position of colour c in the sorted palette, or where it has to be inserted
static int capture_palette_find(uint16_t c)
{
  int lo = 0, hi = capture_colors;
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    if (capture_palette[mid] < c) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

// Returns false if the palette is full
bool capture_palette_add(uint16_t c)
{
  int i = capture_palette_find(c);
  if (i < capture_colors && capture_palette[i] == c)
    return true;
  if (capture_colors >= CAPTURE_PALETTE_SIZE)
    return false;
  memmove(&capture_palette[i + 1], &capture_palette[i], (capture_colors - i) * sizeof(uint16_t));
  capture_palette[i] = c;
  capture_colors++;
  return true;
}

// PackBits (DiSlord, NanoVNA-D common.c), returns the packed size, at most size + size / 128 + 1
static int packbits(const uint8_t *source, uint8_t *dest, int size)
{
  int i = 0, rle, l, pk = 0, sz = -1;
  while (i < size) {
    l = size - i;
    if (l > 128) l = 128;                               // limit a run to 128 bytes
    uint8_t c = source[i++];
    for (rle = 0; --l && c == source[i + rle];) rle++;  // run of rle + 1 bytes
    if (sz >= 0 && rle < 2) rle = 0;                    // keep runs shorter than 3 in the literal block
    else if (sz < 0 || rle > 0) sz = pk++;              // start a new block
    dest[pk++] = c;
    if (rle > 0) {i += rle; dest[sz] = -rle;}           // run block done
    else if ((dest[sz] = pk - sz - 2) < 127)            // extend the literal block up to 128 bytes
      continue;
    sz = -1;
  }
  return pk;
}

// Returns false, with nothing sent, if the screen has too many colours
static bool capture_rle8(void)
{
#if SPI_BUFFER_SIZE < (256 + 2*LCD_WIDTH_MAX)
#error "Low size of spi_buffer for capture_rle8"
#endif
#ifdef __USE_SD_CARD__
  _Static_assert((256 + 2*LCD_WIDTH_MAX) * sizeof(pixel_t) <= SPI_BUFFER_SIZE * sizeof(pixel_t) - sizeof(FATFS) - sizeof(FIL),
                 "capture_rle8 buffers overlap the FatFs objects at the end of spi_buffer");
#endif
  const struct {uint16_t header, width, height; uint8_t bit_per_pixel, compression;}
    rle8_header = {0x4D42, LCD_WIDTH, LCD_HEIGHT, 8, 1};          // the size follows the orientation
  // spi_buffer: u16 size + packed row (at most 2 + LCD_WIDTH + LCD_WIDTH/128 + 1 bytes), then the
  // two row buffers of capture_read_row(). A row is replaced by its indices in place.
  uint16_t *packed = spi_buffer;
  uint16_t *rows   = &spi_buffer[256];
  capture_colors = 0;
  for (int i = 0; i < MAX_PALETTE; i++)
    capture_palette_add(GET_PALTETTE_COLOR(i));
  plot_capture_colors();
  // With other content on the screen first add the colours on it (pass 0), then send (pass 1)
  for (int pass = capture_verify ? 0 : 1; pass < 2; pass++) {
    uint16_t colors = capture_colors, c = capture_palette[0];
    int i = 0;
    if (pass == 1) {
      uint16_t size = capture_colors * sizeof(uint16_t);
      if (!shell_bulk_write(&rle8_header,sizeof rle8_header) ||
          !shell_bulk_write(&size,sizeof size) ||
          !shell_bulk_write(capture_palette,size)) return true;
    }
    for (int y = 0; y < LCD_HEIGHT; y++) {
      uint16_t *row = capture_read_row(rows, y);
      if (pass == 0) {
        for (int x = 0; x < LCD_WIDTH; x++)
          if (row[x] != c && !capture_palette_add(c = row[x])) {
            if (y + 1 < LCD_HEIGHT)
              ili9341_read_memory_end();
            return false;
          }
        continue;
      }
      uint8_t *index = (uint8_t *)row;
      for (int x = 0; x < LCD_WIDTH; x++) {
        if (row[x] != c) {
          c = row[x];
          i = capture_palette_find(c);
          if (i >= capture_colors || capture_palette[i] != c) {
            i = 0;                      // not in the palette: the next capture reads the screen twice
            capture_verify = true;
          }
        }
        index[x] = i;
      }
      packed[0] = packbits(index, (uint8_t *)&packed[1], LCD_WIDTH);
      if (!shell_bulk_write(packed,packed[0]+sizeof(uint16_t))) {
        if (y+1<LCD_HEIGHT) ili9341_read_memory_end();
        return true; // a partial encoded capture must not fall back to raw
      }
    }
    if (pass == 0 && capture_colors == colors)  // nothing new, the other content is gone
      capture_verify = false;
  }
  return true;
}

#ifdef __REFRESH_RLE__
/*
 * "refresh rle": a bulk push of 256 pixels or more is sent RLE8 packed with its own palette:
 *   "rle8\r\n", x, y, w, h, u16 palette size in bytes, palette, then the palette indices of all
 *   w * h pixels as one PackBits stream without lengths (the receiver unpacks until it has w * h),
 *   so runs of background continue over the rows. Smaller pushes fit the USB queue and stay "bulk",
 *   as do regions with too many colours to get smaller.
 */
static uint16_t rle8_buf[32 + LCD_WIDTH_MAX / 2];          // packed part, its indices from byte 64
static bool send_region_rle8(remote_region_t *rd, const pixel_t *px)
{
  int n = rd->w * rd->h, i = 0, k, m, x;
  pixel_t c = ~px[0];
  if (n < 256)
    return false;
  capture_colors = 0;
  for (x = 0; x < n; x++)                              // the palette of the region
    if (px[x] != c && !capture_palette_add(c = px[x]))
      return false;
  if (2 * capture_colors + n / 64 + 2 > n)             // packed it could be larger than raw
    return false;
  uint16_t size = capture_colors * sizeof(pixel_t);
  memcpy(rd->new_str, "rle8\r\n", sizeof(rd->new_str));
  if (!mirror_write(rd, sizeof(*rd)) || !mirror_write(&size, sizeof(size)) ||
      !mirror_write(capture_palette, size)) return true;
  uint8_t *index = (uint8_t *)&rle8_buf[32];
  for (k = 0, c = ~px[0]; k < n; k += m) {             // LCD_WIDTH indices at a time, packed in place
    m = n - k < LCD_WIDTH ? n - k : LCD_WIDTH;
    for (x = 0; x < m; x++, px++) {
      if (*px != c)
        i = capture_palette_find(c = *px);
      index[x] = i;
    }
    if (!mirror_write(rle8_buf, packbits(index, (uint8_t *)rle8_buf, m))) return true;
  }
  mirror_write(VNA_SHELL_PROMPT_STR, 4);
  return true;
}
#endif
#endif

#ifdef __SIGINT__
// "orient [landscape|portrait]": prints (or sets) the screen orientation and size, so a
// raw capture (width x height pixels, row by row) can be decoded.
VNA_SHELL_FUNCTION(cmd_orient)
{
  if (argc == 1 && !sigint_set_portrait(argv[0][0] == 'p'))
    shell_printf("busy: a keypad or page is open\r\n");
  shell_printf("%s %dx%d\r\n", sigint_portrait ? "portrait" : "landscape", LCD_WIDTH, LCD_HEIGHT);
}

// "logo": shows the boot screen again (for screenshots: pause, logo, capture, resume, menu)
VNA_SHELL_FUNCTION(cmd_logo)
{
  (void)argc; (void)argv;
  sigint_boot_logo(false);               // stays until the next full redraw (e.g. open and close the menu)
}
#ifdef __SIGINT_UIDEMO__
// "uidemo [info|warn]": the UI component sheet or a pop-up (development check, like logo)
VNA_SHELL_FUNCTION(cmd_uidemo)
{
  void sigint_kbd_demo(void);
  if (argc == 1 && argv[0][0] == 't') sigint_kbd_demo();
  else if (argc == 1) sigint_ui_demo_popup(argv[0][0] == 'w');
  else           sigint_ui_demo();
}
#endif
#endif

VNA_SHELL_FUNCTION(cmd_capture)
{
  // read pixel count at one time (PART*2 bytes required for read buffer)
  (void)argc;
  (void)argv;
#ifdef __CAPTURE_RLE8__
  if (argc > 0 && capture_rle8())       // any argument as in NanoVNA-D, raw if the screen has too many colours
    return;
#endif
  int y;
#ifdef TINYSA4
#if SPI_BUFFER_SIZE < (2*LCD_WIDTH_MAX)
#error "Low size of spi_buffer for cmd_capture"
#endif
  // DMA reads the next row while USB sends this one
  for (y = 0; y < LCD_HEIGHT; y++)
    if (!shell_bulk_write(capture_read_row(spi_buffer,y),LCD_WIDTH*sizeof(uint16_t))) {
      if (y+1<LCD_HEIGHT) ili9341_read_memory_end();
      break;
    }
#else
#if SPI_BUFFER_SIZE < (3*LCD_WIDTH_MAX + 1)
#error "Low size of spi_buffer for cmd_capture"
#endif
  // read 2 row pixel time (read buffer limit by 2/3 + 1 from spi_buffer size)
  for (y = 0; y < LCD_HEIGHT; y += 2) {
    // use uint16_t spi_buffer[2048] (defined in ili9341) for read buffer
    uint8_t *buf = (uint8_t *)spi_buffer;
    ili9341_read_memory(0, y, LCD_WIDTH, 2, spi_buffer);
    streamWrite(shell_stream, (void*)buf, 2 * LCD_WIDTH * sizeof(uint16_t));
  }
#endif
}

#ifdef ENABLE_SD_CARD_CMD
#ifndef __USE_SD_CARD__
#error "Need enable SD card support __USE_SD_CARD__ in nanovna.h, for use ENABLE_SD_CARD_CMD"
#endif

static FRESULT cmd_sd_card_mount(void){
  const FRESULT res = f_mount(fs_volume, "", 1);
  if (res != FR_OK)
    shell_printf("err: (%d) no card\r\n",res);
  return res;
}

// "RRSA/LOGS/EV*.CSV" -> directory "RRSA/LOGS" and pattern "EV*.CSV" (no slash: the root)
static const char *sd_split_path(char *arg, char **pattern)
{
  char *s = strrchr(arg, '/');
  if (!s) { *pattern = arg; return ""; }
  *s = 0;
  *pattern = s + 1;
  return arg;
}

VNA_SHELL_FUNCTION(cmd_sd_list)
{
  (void)argc;
  (void)argv;

  DIR dj;
  FILINFO fno;
  FRESULT res;
  if (cmd_sd_card_mount() != FR_OK)
    return;
  char *search;
  switch (argc){
    case 0: search =   "*.*";break;
    case 1: search = argv[0];break;
    default: usage_printf("sd_list {pattern}\r\n"); return;
  }
//  shell_printf("sd_list:\r\n");
  const char *dir = sd_split_path(search, &search);
  res = f_findfirst(&dj, &fno, dir, search);
  while (res == FR_OK && fno.fname[0])
  {
    shell_printf("%s%s%s %u\r\n", dir, dir[0] ? "/" : "", fno.fname, fno.fsize);
    res = f_findnext(&dj, &fno);
  }
  if (res != FR_OK)
    shell_printf("err: (%d)\r\n",res);
  f_closedir(&dj);
}

VNA_SHELL_FUNCTION(cmd_sd_read)
{
//  DIR dj;
//  FILINFO fno;
  FRESULT res;
  char *buf = (char *)spi_buffer;
  if (argc != 1 || argv[0][0] == '?')
  {
     usage_printf("sd_read {filename}\r\n");
     return;
  }
  const char *filename = argv[0];
  if (cmd_sd_card_mount() != FR_OK)
    return;

 // res = f_findfirst(&dj, &fno, "", filename);
 // if (res != FR_OK || fno.fname[0] == 0)
 //   goto error;

  if ((res = f_open(fs_file, filename, FA_OPEN_EXISTING | FA_READ)) != FR_OK){
//error:
    shell_printf("err: (%d) no file\r\n", res);
    return;
  }
  // number of bytes to follow (file size)
  uint32_t filesize = f_size(fs_file);
  bool sending=shell_bulk_write(&filesize,sizeof filesize);
  UINT size = 0;
  // file data (send all data from file)
  while (sending && (res=f_read(fs_file, buf, 512, &size)) == FR_OK && size > 0)
    sending=shell_bulk_write(buf,size);
//  if (res != FR_OK)
//    goto error;
  f_close(fs_file);
  return;
}

VNA_SHELL_FUNCTION(cmd_sd_delete)
{
  DIR dj;
  FILINFO fno;
  FRESULT res;
  if (argc != 1 || argv[0][0] == '?') {
     usage_printf("sd_delete {filename}\r\n");
     return;
  }
  if (cmd_sd_card_mount() != FR_OK)
    return;
  char *pattern;
  const char *dir = sd_split_path(argv[0], &pattern);
  res = f_findfirst(&dj, &fno, dir, pattern);
  while (res == FR_OK && fno.fname[0])
  {
    char path[48];
    plot_printf(path, sizeof path, "%s%s%s", dir, dir[0] ? "/" : "", fno.fname);
    res = f_unlink(path);
    shell_printf("delete: %s %s\r\n", path, res == FR_OK ? "OK" : "err");
    res = f_findnext(&dj, &fno);
  }

  return;
}
#endif

#ifdef __USE_USB_MSC__
// USB DISK mode: SD card as USB mass storage, runs in the sweep thread until "usbdisk off"
VNA_SHELL_FUNCTION(cmd_usbdisk)
{
  if (argc == 0) {
    shell_printf("%s\r\n", msc_disk_mode ? "on" : "off");
    return;
  }
  int m = generic_option_cmd("usbdisk", "off|on", argc, argv[0]);
  if (m == 1 && !msc_disk_mode) {
    chSysLock();
    msc_enter_request = true;
    operation_requested|=OP_CONSOLE;      // abort the current sweep
    chSysUnlock();
  } else if (m == 0 && msc_disk_mode)
    msc_exit_request = true;
}
#endif

#ifdef __SD_FIRMWARE_UPDATE__
// Firmware update from the SD card (fw_update.c), runs in the sweep thread
//   fwupdate                   version, size and CRC32 of the running firmware
//   fwupdate {file}            check the file and read it as the update would, nothing is changed
//   fwupdate {file} flash      install the file and restart
VNA_SHELL_FUNCTION(cmd_fwupdate)
{
  if (argc == 0) {
    shell_printf("%s size %u crc32 %08x" VNA_SHELL_NEWLINE_STR,
                 fw_header.version, fw_header.image_size, fwu_running_crc());
    return;
  }
  if (argc > 2 || argv[0][0] == '?' || (argc == 2 && strcmp(argv[1], "flash") != 0)) {
    usage_printf("fwupdate [{file} [flash]]" VNA_SHELL_NEWLINE_STR);
    return;
  }
  fw_header_t hdr;
  int err = fwu_begin();
  if (err == FWU_OK)
    err = fwu_read_header(argv[0], &hdr);
  if (err == FWU_OK) {
    shell_printf("file %s size %u" VNA_SHELL_NEWLINE_STR, hdr.version, hdr.image_size);
    err = fwu_prepare(argv[0], &hdr);
  }
  if (err == FWU_OK) {
    shell_printf("crc32 %08x, %u sector run(s), %s card: OK" VNA_SHELL_NEWLINE_STR,
                 fwu_image_crc(), fwu_extent_count(), fwu_card_byte_addressing() ? "SDSC" : "SDHC/SDXC");
    if (argc == 2) {
      shell_printf("updating, the tinySA restarts when done" VNA_SHELL_NEWLINE_STR);
      chThdSleepMilliseconds(100);      // let USB send the text
      fwu_draw_screen(&hdr);
      fwu_start();
    }
  } else
    shell_printf("error: %s" VNA_SHELL_NEWLINE_STR, fwu_error_text(err));
  fwu_end();
}
#endif

#ifdef TINYSA4
// Only the flash representation is packed. The RAM and SD/flash settings
// keep full Hz and float precision, including sub-centidB factory offsets.
// Below 1 MHz use kHz. Other whole MHz values use GRID_MHZ. The original
// harmonic grids also include irregular breakpoints stored in exact Hz.
_Static_assert(CORRECTION_SIZE==12 && CORRECTION_POINTS==20, "Review factory grids");
static const freq_t exact_hz[] = {
  4601336303ULL, 5095768374ULL, 5296213808ULL, 5496659243ULL,
  5804008909ULL, 6298440980ULL, 6806236080ULL, 7193763920ULL,
  7501113586ULL, 7701559020ULL, 7995545657ULL, 8302895323ULL,
  8797327394ULL, 9104677060ULL, 9305122494ULL, 9505567929ULL,
  9799554566ULL, 4093541203ULL, 4200445434ULL, 4293986637ULL,
  4400890869ULL, 5897550111ULL, 6405345212ULL, 6498886414ULL,
  7100222717ULL, 7594654788ULL, 7795100223ULL, 8102449889ULL,
  8503340757ULL, 8997772829ULL, 9599109131ULL,
};
#define GRID_MHZ(m) (1000u+(m)+0u*sizeof(char[(m)>0 && (m)<31768 ? 1 : -1]))
#define EXACT(i) (32768u+(i)+0u*sizeof(char[(i)<sizeof exact_hz/sizeof *exact_hz ? 1 : -1]))
static const uint16_t base_frequency[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 10, 50, 200, 400, 900, GRID_MHZ(20), GRID_MHZ(30), GRID_MHZ(100), GRID_MHZ(160), GRID_MHZ(230), GRID_MHZ(290), GRID_MHZ(400), GRID_MHZ(520), GRID_MHZ(600), GRID_MHZ(660), GRID_MHZ(740), GRID_MHZ(790), GRID_MHZ(810), GRID_MHZ(820), GRID_MHZ(830) },
  /* low lna    */ { 10, 30, 80, 300, 400, 800, GRID_MHZ(1), GRID_MHZ(10), GRID_MHZ(60), GRID_MHZ(120), GRID_MHZ(270), GRID_MHZ(420), GRID_MHZ(550), GRID_MHZ(600), GRID_MHZ(680), GRID_MHZ(750), GRID_MHZ(770), GRID_MHZ(800), GRID_MHZ(820), GRID_MHZ(830) },
  /* ultra      */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(980), GRID_MHZ(1440), GRID_MHZ(1590), GRID_MHZ(1900), GRID_MHZ(2810), GRID_MHZ(3340), GRID_MHZ(3390), GRID_MHZ(3930), GRID_MHZ(4230), GRID_MHZ(4300), GRID_MHZ(4340), GRID_MHZ(4810), GRID_MHZ(5070), GRID_MHZ(5110), GRID_MHZ(5300), GRID_MHZ(5510), GRID_MHZ(5850), GRID_MHZ(6000) },
  /* ultra lna  */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(770), GRID_MHZ(990), GRID_MHZ(1230), GRID_MHZ(2390), GRID_MHZ(2800), GRID_MHZ(2810), GRID_MHZ(3150), GRID_MHZ(3210), GRID_MHZ(3810), GRID_MHZ(4060), GRID_MHZ(4180), GRID_MHZ(4230), GRID_MHZ(4300), GRID_MHZ(4400), GRID_MHZ(4490), GRID_MHZ(4960), GRID_MHZ(5070), GRID_MHZ(6000) },
  /* direct     */ { GRID_MHZ(140), GRID_MHZ(150), GRID_MHZ(160), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(300), GRID_MHZ(380), GRID_MHZ(390), GRID_MHZ(410), GRID_MHZ(430), GRID_MHZ(490), GRID_MHZ(520), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(860), GRID_MHZ(870), GRID_MHZ(960), GRID_MHZ(1040), GRID_MHZ(1130) },
  /* direct lna */ { GRID_MHZ(140), GRID_MHZ(150), GRID_MHZ(170), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(300), GRID_MHZ(340), GRID_MHZ(360), GRID_MHZ(500), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(860), GRID_MHZ(870), GRID_MHZ(950), GRID_MHZ(1010), GRID_MHZ(1030), GRID_MHZ(1040), GRID_MHZ(1050), GRID_MHZ(1130) },
  /* harm       */ { GRID_MHZ(30), GRID_MHZ(4000), EXACT(0), EXACT(1), EXACT(2), EXACT(3), EXACT(4), EXACT(5), EXACT(6), EXACT(7), EXACT(8), EXACT(9), EXACT(10), EXACT(11), EXACT(12), EXACT(13), EXACT(14), EXACT(15), EXACT(16), GRID_MHZ(10000) },
  /* harm lna   */ { GRID_MHZ(30), GRID_MHZ(4000), EXACT(17), EXACT(18), EXACT(19), EXACT(20), EXACT(0), EXACT(2), EXACT(21), EXACT(22), EXACT(23), EXACT(6), EXACT(24), EXACT(25), EXACT(26), EXACT(27), EXACT(28), EXACT(29), EXACT(30), GRID_MHZ(10000) },
  /* out        */ { 30, 100, 200, 600, GRID_MHZ(5), GRID_MHZ(10), GRID_MHZ(110), GRID_MHZ(120), GRID_MHZ(240), GRID_MHZ(300), GRID_MHZ(400), GRID_MHZ(490), GRID_MHZ(650), GRID_MHZ(690), GRID_MHZ(750), GRID_MHZ(780), GRID_MHZ(800), GRID_MHZ(810), GRID_MHZ(823), GRID_MHZ(830) },
  /* direct     */ { GRID_MHZ(500), GRID_MHZ(823), GRID_MHZ(830), GRID_MHZ(850), GRID_MHZ(860), GRID_MHZ(870), GRID_MHZ(880), GRID_MHZ(890), GRID_MHZ(900), GRID_MHZ(910), GRID_MHZ(920), GRID_MHZ(930), GRID_MHZ(1030), GRID_MHZ(1040), GRID_MHZ(1050), GRID_MHZ(1060), GRID_MHZ(1080), GRID_MHZ(1100), GRID_MHZ(1120), GRID_MHZ(1130) },
  /* adf        */ { GRID_MHZ(500), GRID_MHZ(1130), GRID_MHZ(1240), GRID_MHZ(1400), GRID_MHZ(1500), GRID_MHZ(1560), GRID_MHZ(1610), GRID_MHZ(1850), GRID_MHZ(1970), GRID_MHZ(2210), GRID_MHZ(2350), GRID_MHZ(2600), GRID_MHZ(2800), GRID_MHZ(2810), GRID_MHZ(2940), GRID_MHZ(3000), GRID_MHZ(3250), GRID_MHZ(3480), GRID_MHZ(3830), GRID_MHZ(4400) },
  /* ultra      */ { GRID_MHZ(823), GRID_MHZ(1130), GRID_MHZ(1390), GRID_MHZ(1580), GRID_MHZ(1950), GRID_MHZ(2210), GRID_MHZ(2800), GRID_MHZ(2810), GRID_MHZ(2980), GRID_MHZ(3100), GRID_MHZ(3200), GRID_MHZ(3360), GRID_MHZ(3380), GRID_MHZ(3600), GRID_MHZ(3720), GRID_MHZ(3820), GRID_MHZ(3990), GRID_MHZ(4220), GRID_MHZ(5010), GRID_MHZ(5400) },
};
#undef EXACT

// Signed hundredths of a dB, with the three original near-zero values
// encoded separately so that they never round down to zero.
enum { DB_1E_MINUS_6=32765, DB_1E_MINUS_5, DB_1E_MINUS_4 };
static const float tiny_db[] = { 1e-6f, 1e-5f, 1e-4f };
static const int16_t base_db[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 1220, 757, 446, 217, 36, -36, 0, -84, -39, 50, 25, 100, 8, 48, 37, 153, 298, 474, 625, 873 },
  /* low lna    */ { 1100, 854, 632, 446, 318, 102, 69, 20, -43, -41, 58, 66, -8, 58, 77, 170, 177, 355, 551, 799 },
  /* ultra      */ { 0, 58, 170, 453, 446, 323, 464, 629, 567, 703, 878, 704, 825, 1142, 1163, 1329, 1238, 1258, 1575, 1593 },
  /* ultra lna  */ { 0, 49, 52, 126, 313, 268, 268, 345, 470, 620, 849, 1154, 1351, 1582, 1582, 1866, 1941, 2260, 2280, 2810 },
  /* direct     */ { 3512, 3422, 3241, 3000, 2170, 2041, 1645, 1591, 1486, 1434, 1163, 1071, 888, 125, 63, 145, 59, 220, 379, 628 },
  /* direct lna */ { 3430, 3331, 3169, 3000, 1985, 1830, 1613, 1516, 905, 672, -70, -97, -80, -132, -35, 75, 181, 161, 198, 415 },
  /* harm       */ { 200, 1869, 2169, 2169, 2069, 2069, 2310, 2519, 2970, 2669, 2619, 2769, 3369, 3719, 4069, 4569, 4819, 4948, 4770, 4870 },
  /* harm lna   */ { 280, 2225, 2325, 2575, 2975, 3225, 3425, 3325, 3625, 4275, 4375, 4470, 4270, 4225, 4375, 5025, 5575, 6125, 6525, 7275 },
  /* out        */ { 467, 106, -80, -253, -401, -416, -457, -467, -357, -342, -295, -352, -340, -296, -211, -110, 2, 96, 286, 487 },
  /* direct     */ { -740, -363, -352, -335, -322, -310, -299, -290, -279, -262, -251, -247, -114, -102, -87, -77, -38, -22, 4, 22 },
  /* adf        */ { -105, -30, 228, 672, 844, 897, 896, 850, 802, 774, 848, 773, 622, 533, 338, 311, 312, 515, 950, 1112 },
  /* ultra      */ { -349, -182, 74, 69, -216, -223, 81, 6, -10, 82, 65, 189, 164, 224, 132, 162, 76, 177, 757, 735 },
};

static const uint16_t v5_2_correction_frequency[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 10, 20, 60, 200, 400, 600, 700, GRID_MHZ(1), GRID_MHZ(3), GRID_MHZ(30), GRID_MHZ(80), GRID_MHZ(190), GRID_MHZ(240), GRID_MHZ(440), GRID_MHZ(610), GRID_MHZ(640), GRID_MHZ(770), GRID_MHZ(850), GRID_MHZ(880), GRID_MHZ(900) },
  /* low lna    */ { 10, 20, 40, 100, 200, 400, 600, 700, GRID_MHZ(1), GRID_MHZ(4), GRID_MHZ(10), GRID_MHZ(30), GRID_MHZ(90), GRID_MHZ(130), GRID_MHZ(220), GRID_MHZ(310), GRID_MHZ(590), GRID_MHZ(700), GRID_MHZ(840), GRID_MHZ(900) },
  /* ultra      */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(1030), GRID_MHZ(1560), GRID_MHZ(2250), GRID_MHZ(3590), GRID_MHZ(4070), GRID_MHZ(4340), GRID_MHZ(4630), GRID_MHZ(4830), GRID_MHZ(4870), GRID_MHZ(5370), GRID_MHZ(5670), GRID_MHZ(6220), GRID_MHZ(6430), GRID_MHZ(6550), GRID_MHZ(6600), GRID_MHZ(6800), GRID_MHZ(7200), GRID_MHZ(7350) },
  /* ultra lna  */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(1090), GRID_MHZ(1540), GRID_MHZ(1870), GRID_MHZ(2690), GRID_MHZ(3110), GRID_MHZ(3520), GRID_MHZ(4000), GRID_MHZ(4170), GRID_MHZ(4360), GRID_MHZ(4810), GRID_MHZ(5360), GRID_MHZ(5620), GRID_MHZ(5970), GRID_MHZ(6220), GRID_MHZ(6440), GRID_MHZ(6710), GRID_MHZ(7010), GRID_MHZ(7350) },
  /* direct     */ { GRID_MHZ(140), GRID_MHZ(150), GRID_MHZ(160), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(330), GRID_MHZ(410), GRID_MHZ(500), GRID_MHZ(540), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(880), GRID_MHZ(910), GRID_MHZ(950), GRID_MHZ(970), GRID_MHZ(990), GRID_MHZ(1050), GRID_MHZ(1110), GRID_MHZ(1130) },
  /* direct lna */ { GRID_MHZ(140), GRID_MHZ(160), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(370), GRID_MHZ(390), GRID_MHZ(430), GRID_MHZ(460), GRID_MHZ(510), GRID_MHZ(530), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(860), GRID_MHZ(900), GRID_MHZ(940), GRID_MHZ(1000), GRID_MHZ(1050), GRID_MHZ(1070), GRID_MHZ(1130) },
  /* harm       */ { GRID_MHZ(30), GRID_MHZ(5000), GRID_MHZ(5200), GRID_MHZ(5540), GRID_MHZ(6570), GRID_MHZ(7200), GRID_MHZ(7740), GRID_MHZ(8110), GRID_MHZ(8350), GRID_MHZ(8460), GRID_MHZ(8590), GRID_MHZ(8910), GRID_MHZ(9010), GRID_MHZ(9300), GRID_MHZ(9740), GRID_MHZ(9800), GRID_MHZ(9970), GRID_MHZ(10560), GRID_MHZ(10910), GRID_MHZ(11000) },
  /* harm lna   */ { GRID_MHZ(30), GRID_MHZ(5000), GRID_MHZ(5200), GRID_MHZ(5360), GRID_MHZ(5560), GRID_MHZ(5800), GRID_MHZ(6190), GRID_MHZ(6460), GRID_MHZ(6720), GRID_MHZ(7440), GRID_MHZ(7880), GRID_MHZ(8490), GRID_MHZ(8750), GRID_MHZ(9150), GRID_MHZ(9240), GRID_MHZ(10110), GRID_MHZ(10210), GRID_MHZ(10510), GRID_MHZ(10910), GRID_MHZ(11000) },
  /* out        */ { 10, 20, 60, 200, 400, 600, GRID_MHZ(2), GRID_MHZ(5), GRID_MHZ(30), GRID_MHZ(120), GRID_MHZ(200), GRID_MHZ(320), GRID_MHZ(400), GRID_MHZ(450), GRID_MHZ(500), GRID_MHZ(570), GRID_MHZ(700), GRID_MHZ(780), GRID_MHZ(870), GRID_MHZ(900) },
  /* direct     */ { GRID_MHZ(823), GRID_MHZ(930), GRID_MHZ(940), GRID_MHZ(950), GRID_MHZ(1070), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140), GRID_MHZ(1140) },
  /* adf        */ { GRID_MHZ(740), GRID_MHZ(770), GRID_MHZ(820), GRID_MHZ(880), GRID_MHZ(940), GRID_MHZ(1020), GRID_MHZ(1070), GRID_MHZ(1100), GRID_MHZ(1140), GRID_MHZ(1210), GRID_MHZ(1230), GRID_MHZ(1310), GRID_MHZ(1340), GRID_MHZ(1460), GRID_MHZ(1620), GRID_MHZ(1660), GRID_MHZ(1700), GRID_MHZ(1750), GRID_MHZ(1780), GRID_MHZ(2000) },
  /* ultra      */ { 10, 30, 80, 200, 400, GRID_MHZ(2), GRID_MHZ(5), GRID_MHZ(260), GRID_MHZ(700), GRID_MHZ(1050), GRID_MHZ(1580), GRID_MHZ(2800), GRID_MHZ(2810), GRID_MHZ(3880), GRID_MHZ(4980), GRID_MHZ(5630), GRID_MHZ(6480), GRID_MHZ(6750), GRID_MHZ(7000), GRID_MHZ(7500) },
};
static const int16_t v5_2_db[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 1961, 1655, 1296, 1022, 1086, 767, 313, 163, 44, DB_1E_MINUS_5, 6, 146, 176, 66, 20, 64, 87, 195, 246, 363 },
  /* low lna    */ { 2382, 1613, 1304, 1060, 961, 1061, 750, 357, 209, 38, 12, DB_1E_MINUS_5, 73, 195, 168, 208, 112, 111, 197, 408 },
  /* ultra      */ { DB_1E_MINUS_5, 13, 141, 131, 252, 604, 636, 721, 903, 957, 1008, 918, 919, 1230, 1231, 1288, 1329, 1567, 2299, 2423 },
  /* ultra lna  */ { DB_1E_MINUS_6, 139, 122, 163, 285, 349, 574, 607, 787, 731, 322, 1226, 1270, 1124, 1281, 1181, 1331, 1777, 2025, 2637 },
  /* direct     */ { 5530, 5208, 5143, 4773, 3553, 3088, 2463, 1821, 1587, 1565, 263, 263, 142, 77, 79, 33, 26, DB_1E_MINUS_5, 30, 66 },
  /* direct lna */ { 5546, 5153, 4825, 3596, 2769, 2658, 2327, 2152, 1761, 1630, 1538, 261, 261, 170, 125, 27, 2, DB_1E_MINUS_5, 40, 74 },
  /* harm       */ { DB_1E_MINUS_5, 1437, 1324, 1260, 1602, 2387, 2367, 2652, 2825, 2967, 3111, 3842, 3913, 3782, 3974, 4043, 4230, 5501, 5196, 5242 },
  /* harm lna   */ { DB_1E_MINUS_5, 2118, 2120, 2068, 1777, 1650, 1535, 1834, 2330, 2941, 2882, 3425, 3763, 4703, 4812, 5268, 5427, 6374, 5734, 5758 },
  /* out        */ { 837, 553, 230, -137, -314, -343, -506, -559, -595, -559, -455, -506, -506, -559, -535, -578, -512, -517, -381, -237 },
  /* direct     */ { -390, -273, -255, -250, -104, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3, -3 },
  /* adf        */ { -325, -251, -177, -134, -16, 280, 537, 523, 376, -93, -198, -471, -541, -741, -863, -853, -828, -766, -756, -578 },
  /* ultra      */ { 824, 414, 131, -156, -329, -509, -559, -486, -578, -461, -467, -202, -293, -36, 278, 184, 497, 807, 1080, 2247 },
};

static const uint16_t v4_6_correction_frequency[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 10, 20, 90, 200, 800, GRID_MHZ(4), GRID_MHZ(30), GRID_MHZ(100), GRID_MHZ(180), GRID_MHZ(300), GRID_MHZ(400), GRID_MHZ(550), GRID_MHZ(680), GRID_MHZ(700), GRID_MHZ(720), GRID_MHZ(730), GRID_MHZ(740), GRID_MHZ(790), GRID_MHZ(860), GRID_MHZ(900) },
  /* low lna    */ { 10, 30, 80, 500, 800, GRID_MHZ(3), GRID_MHZ(15), GRID_MHZ(30), GRID_MHZ(80), GRID_MHZ(120), GRID_MHZ(310), GRID_MHZ(600), GRID_MHZ(650), GRID_MHZ(690), GRID_MHZ(700), GRID_MHZ(720), GRID_MHZ(800), GRID_MHZ(840), GRID_MHZ(880), GRID_MHZ(900) },
  /* ultra      */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(890), GRID_MHZ(930), GRID_MHZ(980), GRID_MHZ(1580), GRID_MHZ(1710), GRID_MHZ(2000), GRID_MHZ(2400), GRID_MHZ(2410), GRID_MHZ(2440), GRID_MHZ(2760), GRID_MHZ(2960), GRID_MHZ(3090), GRID_MHZ(4010), GRID_MHZ(4380), GRID_MHZ(4900), GRID_MHZ(5010), GRID_MHZ(5160), GRID_MHZ(5400) },
  /* ultra lna  */ { GRID_MHZ(30), GRID_MHZ(700), GRID_MHZ(1300), GRID_MHZ(1820), GRID_MHZ(1980), GRID_MHZ(2160), GRID_MHZ(2420), GRID_MHZ(2430), GRID_MHZ(2790), GRID_MHZ(2820), GRID_MHZ(3010), GRID_MHZ(3060), GRID_MHZ(3530), GRID_MHZ(3880), GRID_MHZ(3980), GRID_MHZ(4310), GRID_MHZ(4480), GRID_MHZ(5010), GRID_MHZ(5350), GRID_MHZ(5400) },
  /* direct     */ { GRID_MHZ(140), GRID_MHZ(160), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(340), GRID_MHZ(380), GRID_MHZ(520), GRID_MHZ(540), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(850), GRID_MHZ(860), GRID_MHZ(910), GRID_MHZ(980), GRID_MHZ(1000), GRID_MHZ(1040), GRID_MHZ(1060), GRID_MHZ(1100), GRID_MHZ(1130) },
  /* direct lna */ { GRID_MHZ(140), GRID_MHZ(160), GRID_MHZ(180), GRID_MHZ(280), GRID_MHZ(350), GRID_MHZ(440), GRID_MHZ(500), GRID_MHZ(560), GRID_MHZ(830), GRID_MHZ(840), GRID_MHZ(850), GRID_MHZ(860), GRID_MHZ(870), GRID_MHZ(900), GRID_MHZ(980), GRID_MHZ(990), GRID_MHZ(1020), GRID_MHZ(1060), GRID_MHZ(1080), GRID_MHZ(1130) },
  /* harm       */ { GRID_MHZ(30), GRID_MHZ(5000), GRID_MHZ(5400), GRID_MHZ(5770), GRID_MHZ(6020), GRID_MHZ(6230), GRID_MHZ(6380), GRID_MHZ(6770), GRID_MHZ(7220), GRID_MHZ(7470), GRID_MHZ(7910), GRID_MHZ(8070), GRID_MHZ(8300), GRID_MHZ(8450), GRID_MHZ(8710), GRID_MHZ(9200), GRID_MHZ(9380), GRID_MHZ(10350), GRID_MHZ(10800), GRID_MHZ(11000) },
  /* harm lna   */ { GRID_MHZ(30), GRID_MHZ(5000), GRID_MHZ(5390), GRID_MHZ(5680), GRID_MHZ(6020), GRID_MHZ(6630), GRID_MHZ(7260), GRID_MHZ(7620), GRID_MHZ(7940), GRID_MHZ(8100), GRID_MHZ(8290), GRID_MHZ(8480), GRID_MHZ(8660), GRID_MHZ(9000), GRID_MHZ(9400), GRID_MHZ(9540), GRID_MHZ(10000), GRID_MHZ(10410), GRID_MHZ(10790), GRID_MHZ(11000) },
  /* out        */ { 10, 20, 40, 100, 200, 300, 500, GRID_MHZ(2), GRID_MHZ(5), GRID_MHZ(50), GRID_MHZ(120), GRID_MHZ(190), GRID_MHZ(400), GRID_MHZ(480), GRID_MHZ(550), GRID_MHZ(650), GRID_MHZ(760), GRID_MHZ(840), GRID_MHZ(870), GRID_MHZ(900) },
  /* direct     */ { GRID_MHZ(823), GRID_MHZ(850), GRID_MHZ(860), GRID_MHZ(880), GRID_MHZ(890), GRID_MHZ(910), GRID_MHZ(920), GRID_MHZ(950), GRID_MHZ(980), GRID_MHZ(990), GRID_MHZ(1000), GRID_MHZ(1030), GRID_MHZ(1050), GRID_MHZ(1060), GRID_MHZ(1070), GRID_MHZ(1080), GRID_MHZ(1100), GRID_MHZ(1120), GRID_MHZ(1130), GRID_MHZ(1140) },
  /* adf        */ { GRID_MHZ(740), GRID_MHZ(900), GRID_MHZ(920), GRID_MHZ(1090), GRID_MHZ(1120), GRID_MHZ(1400), GRID_MHZ(1420), GRID_MHZ(1530), GRID_MHZ(1660), GRID_MHZ(2000), GRID_MHZ(2200), GRID_MHZ(2210), GRID_MHZ(2420), GRID_MHZ(2800), GRID_MHZ(2830), GRID_MHZ(3080), GRID_MHZ(3610), GRID_MHZ(3790), GRID_MHZ(4250), GRID_MHZ(4450) },
  /* ultra      */ { 10, 20, 50, 100, 200, 300, GRID_MHZ(1), GRID_MHZ(2), GRID_MHZ(4), GRID_MHZ(30), GRID_MHZ(170), GRID_MHZ(690), GRID_MHZ(1060), GRID_MHZ(1670), GRID_MHZ(2200), GRID_MHZ(2800), GRID_MHZ(2810), GRID_MHZ(4370), GRID_MHZ(4940), GRID_MHZ(5480) },
};
static const int16_t v4_6_db[CORRECTION_SIZE][CORRECTION_POINTS] = {
  /* low        */ { 1410, 1214, 812, 601, 264, 11, 0, -9, 158, 153, 143, 26, 108, 163, 104, 171, 105, 104, 226, 455 },
  /* low lna    */ { 1219, 919, 674, 343, 218, 11, -37, 0, 3, 61, 163, 20, 64, 67, 163, 113, 103, 153, 229, 363 },
  /* ultra      */ { 0, 54, 68, 123, 136, 141, 201, 213, 293, 290, 389, 411, 543, 467, 673, 645, 950, 907, 945, 831 },
  /* ultra lna  */ { 0, 64, 129, 114, 168, 118, 107, 235, 321, 404, 530, 458, 822, 901, 1017, 1578, 1771, 1809, 2104, 2091 },
  /* direct     */ { 5466, 5054, 4716, 3475, 2922, 2608, 1578, 1478, 1433, 137, 112, 111, 52, 23, 20, 0, 11, 46, 48, 75 },
  /* direct lna */ { 5436, 5070, 4747, 3491, 2842, 2143, 1733, 1401, 135, 135, 84, 71, 25, -4, 0, -19, 24, 21, 67, 99 },
  /* harm       */ { 0, 1479, 1245, 1587, 1504, 1534, 1590, 1894, 1722, 1741, 2264, 2572, 3144, 3172, 3308, 3304, 3374, 4339, 4922, 5129 },
  /* harm lna   */ { DB_1E_MINUS_4, 2848, 2912, 3211, 3165, 3660, 3362, 3550, 3858, 4176, 4700, 4914, 5204, 5212, 5502, 5614, 6484, 6708, 7158, 7225 },
  /* out        */ { 601, 381, 210, -39, -239, -330, -369, -556, -605, -635, -595, -484, -521, -591, -605, -557, -549, -459, -374, -196 },
  /* direct     */ { -379, -351, -338, -318, -303, -290, -269, -238, -200, -191, -174, -141, -116, -106, -81, -81, -47, -29, -10, 4 },
  /* adf        */ { 224, 232, 293, 153, 82, -68, -25, 40, -21, -7, 158, 230, 236, 124, 3, 28, -255, -272, -128, 73 },
  /* ultra      */ { 586, 366, 130, -79, -265, -354, -479, -566, -605, -633, -531, -596, -487, -476, -417, -198, -279, -66, 209, 184 },
};
#undef GRID_MHZ

static void load_factory_grid(const uint16_t grid[][CORRECTION_POINTS],
                              const int16_t levels[][CORRECTION_POINTS])
{
  for (unsigned i=0;i<CORRECTION_SIZE;i++)
    for (unsigned j=0;j<CORRECTION_POINTS;j++) {
      unsigned n=grid[i][j];
      int v=levels[i][j];
      config.correction_frequency[i][j]=n>=32768 ? exact_hz[n-32768] :
          n<1000 ? n*1000u : (n-1000)*1000000ULL;
      config.correction_value[i][j]=v>=DB_1E_MINUS_6 ? tiny_db[v-DB_1E_MINUS_6] : v/100.0f;
    }
}

config_t config;

// Run before any driver reads config. Never write a factory image to the
// settings page here. A valid saved configuration still wins on recall.
__attribute__((noinline,used,externally_visible)) void factory_defaults(void)
{
  static const uint16_t palette[MAX_PALETTE]=LCD_DEFAULT_PALETTE;
  static const int16_t touch[]={444,715,3552,3499};
  memset(&config,0,sizeof config);
  config.magic=CONFIG_MAGIC;
  config.dac_value=1922;
  memcpy(config.touch_cal,touch,sizeof touch);
  config._mode=_MODE_USB | _MODE_MHZ_CSV;
  config._serial_speed=SERIAL_DEFAULT_BITRATE;
  memcpy(config.lcd_palette,palette,sizeof palette);
  config._brightness=DEFAULT_BRIGHTNESS;
  config.vbat_offset=300;
  config.frequency_IF1=DEFAULT_IF;
  config.ultra_start=ULTRA_AUTO;
  config.drive2_level_offset=-1.5f;
  config.drive3_level_offset=-0.5f;
  config.setting_frequency_30mhz=30000000ULL * FREQ_MULTIPLIER;
  config.gridlines=6;
#ifndef __NEW_SWITCHES__
  config.high_out_adf4350=true;
#endif
  config.ext_zero_level=174;
#if defined(__NOISE_FIGURE__) || defined(__SIGINT__)
  config.noise_figure=5.0f;
#endif
  config.sweep_voltage=3.3f;
  config.direct_start=965000000UL;
  config.direct_stop=985000000UL;
#ifdef __USE_SD_CARD__
  config.sd_icon_save=SDIS_DEFAULT;
#endif
  load_factory_grid(base_frequency,base_db);
}
#else
config_t config = {
  .magic =             CONFIG_MAGIC,
  .dac_value =         1922,
//  .touch_cal =         { 693, 605, 124, 171 },  // 2.4 inch LCD panel
#ifdef TINYSA3
  .touch_cal =          { 534, 741, 3458, 3434 }, // 2.8 inch LCD panel
#endif
  ._mode     = _MODE_USB | _MODE_MHZ_CSV,
  ._serial_speed = SERIAL_DEFAULT_BITRATE,
  .lcd_palette = LCD_DEFAULT_PALETTE,
#ifdef TINYSA3
  .vbat_offset = 500,
  .low_level_offset =       0,    // Uncalibrated
  .high_level_offset =      0,    // Uncalibrated
  .correction_frequency =
  {
   { 10000, 100000, 200000, 500000, 30000000, 140000000, 200000000, 300000000, 330000000, 349000000 },
   { 241000000, 280000000, 300000000, 400000000, 500000000, 600000000, 700000000, 800000000, 900000000, 958000000 },
   { 10000, 100000, 200000, 500000, 30000000, 140000000, 200000000, 300000000, 330000000, 349000000 },
//   { 241000000, 280000000, 300000000, 400000000, 500000000, 600000000, 700000000, 800000000, 900000000, 958000000 }
  },
#ifdef __ULTRA__
  .correction_value =
  {
   { +6.0, +2.8, +1.6, -0.4, 0.0, -0.4, +0.4, +0.4, +0.4, +0.4 },
   { 0, 0, 0, 0, 0.0, 0, 0, 0, 0, 0 },
   { +6.0, +2.8, +1.6, -0.4, 0.0, -0.4, +0.4, +0.4, +0.4, +0.4 }},
//   { 0, 0, 0, 0, 0.0, 0, 0, 0, 0, 0 } },
#else
  .correction_value =
  {
   { +6.0, +2.8, +1.6, -0.4, 0.0, -0.4, +0.4, +3.0, +4.0, +8.1 },
   { 0, 0, 0, 0, 0.0, 0, 0, 0, 0, 0 },
   { +6.0, +2.8, +1.6, -0.4, 0.0, -0.4, +0.4, +3.0, +4.0, +8.1 }},
//   { 0, 0, 0, 0, 0.0, 0, 0, 0, 0, 0 } },
#endif
  .setting_frequency_10mhz = 10000000,
  .cor_am = 0,// -10,
  .cor_wfm = 0, //-18,
  .cor_nfm = 0, //-18,
  .ext_zero_level = 128,
#ifdef __ULTRA
  .ultra_start = 350000000,
  .ultra = false,
#endif
#endif
  .sweep_voltage = 3.3,
  .switch_offset = 0.0,
#ifdef __USE_SD_CARD__
  .sd_icon_save = SDIS_DEFAULT,
#endif // __USE_SD_CARD__
};
#endif

static const marker_t def_markers[MARKERS_MAX] = {
    {M_TRACKING, M_ENABLED,               0, TRACE_ACTUAL, 30, 0 },
    {M_NORMAL,   M_DISABLED,              0, TRACE_ACTUAL, 40, 0 },
    {M_NORMAL,   M_DISABLED,              0, TRACE_ACTUAL, 60, 0 },
    {M_NORMAL,   M_DISABLED,              0, TRACE_ACTUAL, 80, 0 }
};

// Load propeties default settings
void load_LCD_properties(void)
{
//Magic add on caldata_save
//setting.magic = SETTING_MAGIC;
  setting._sweep_points = POINTS_COUNT;
  setting.trace_scale = 10.0;
  setting.trace_refpos = 0;
#ifdef __SIGINT__
  setting.waterfall = W_BIG;            // field build: spectrum on top, waterfall below
#else
  setting.waterfall = W_OFF;
#endif
  setting.level_meter = false;
  setting._traces = TRACE_ACTUAL_FLAG;
#ifdef __TRIGGER_TRACE__
  setting.trigger_trace = 255;
#endif
  memcpy(setting._markers, def_markers, sizeof(def_markers));
#ifdef __LIMITS__
  memset(setting.limits, 0, sizeof(setting.limits));
#endif
  setting._active_marker   = 0;
  reset_settings(M_LOW);
//Checksum add on caldata_save
//setting.checksum = 0;
}

#ifdef RRSA_PAIR_AUDIT
#include "pair_audit.h"
static pair_report pair_data;
static bool pair_collect, pair_command, pair_complete;
static systime_t pair_elapsed;
#endif
#include "sa_core.c"
#ifdef __AUDIO__
#define DSP_START(delay) wait_count = delay;
#define DSP_WAIT_READY   while (wait_count) __WFI();
#endif

void set_sweep_points(uint16_t points){
  if (points == sweep_points)
    return;
  if (points > POINTS_COUNT)
    points = POINTS_COUNT;
  if (points < 20)
    points = 20;

  sweep_points = points;
  update_frequencies();
}

VNA_SHELL_FUNCTION(cmd_scan)
{
  freq_t start, stop;
  uint32_t old_points = sweep_points;
  uint32_t i;
  int repeat = 1;
#ifdef __BANDS__
  uint8_t old_multi_band = setting.multi_band;
#endif
  if (argc == 0)
    goto do_scan;
  if (argc == 1) {
    repeat = my_atoi(argv[0]);
    goto do_scan;
  }
  if (argc < 2 || argc > 4) {
    usage_printf("scan {start(Hz)} {stop(Hz)} [points] [outmask]\r\n");
    return;
  }

  start = my_atoui(argv[0]);
  stop = my_atoui(argv[1]);
  if (start > stop) {
      shell_printf("frequency range is invalid\r\n");
      return;
  }
  if (argc >= 3) {
    int points = my_atoi(argv[2]);
    if (points < 2 || points > POINTS_COUNT) {
      shell_printf("sweep points exceeds range "define_to_STR(POINTS_COUNT)"\r\n");
      return;
    }
    sweep_points = points;
  }
#ifdef __BANDS__
  setting.multi_band = false;   // scan start..stop, not the bands
#endif
  set_frequencies(start, stop, sweep_points);
do_scan:
  pause_sweep();
  setting.sweep = true;         // prevent abort
#ifdef RRSA_PAIR_AUDIT
  systime_t begin = chVTGetSystemTimeX();
  pair_complete = sweep(true);
  pair_elapsed = chVTGetSystemTimeX() - begin;
#else
  sweep(true);
#endif
  setting.sweep = false;
  repeat -= 1;
  if (repeat > 0)
    goto do_scan;
  // Output data after if set (faster data recive)
  if (argc == 4 && !operation_requested) {
    uint16_t mask = my_atoui(argv[3]);
    if (mask) {
      for (i = 0; i < sweep_points; i++) {
        if (mask & 1) shell_printf("%U ", getFrequency(i));
        if (mask & 2) shell_printf("%e %f ", value(measured[TRACE_ACTUAL][i]), 0.0);
        if (mask & 4) shell_printf("%e %f ", value(measured[TRACE_STORED][i]), 0.0);
        if (mask & 8) shell_printf("%e %f ", value(measured[TRACE_TEMP][i]), 0.0);
#ifdef RRSA_PAIR_AUDIT
        if (pair_command) shell_printf("%u", pair_flags(&pair_data,i));
#endif
        shell_printf("\r\n");
      }
    }
  }
  if (argc >= 2) {              // back to the frequencies of the sweep
#ifdef __BANDS__
    setting.multi_band = old_multi_band;
#endif
    sweep_points = old_points;
    update_frequencies();
  }
}

#ifdef RRSA_PAIR_AUDIT
// Use the existing locked scan path. No persistent settings or additional reads.
VNA_SHELL_FUNCTION(cmd_pairs)
{
  if (argc != 4 || setting.mode != M_LOW || setting.unit != U_DBM)
    goto usage;
  for (int i=0;i<4;i++) {
    const char *p=argv[i];
    if (i==3 && strcmp(p,"off")==0) continue;
    if (i==3 && *p++!='-') goto usage;
    if (!*p || strlen(p)>(i<2 ? 10 : 3)) goto usage;
    for (; *p; p++) if (*p<'0' || *p>'9') goto usage;
  }
  freq_t lo = my_atoui(argv[0]), hi = my_atoui(argv[1]);
  int points = my_atoi(argv[2]);
  bool control = strcmp(argv[3], "off") == 0;
  int threshold = control ? -80 : my_atoi(argv[3]);
  if (lo < minFreq || lo >= hi || hi > maxFreq || points < 2 ||
      points > PAIR_POINTS || threshold < -127 || threshold >= 0)
    goto usage;
  memset(&pair_data, 0, sizeof pair_data);
  pair_data.cutoff = threshold * 32;
  pair_command = true;
  pair_collect = !control;
  pair_complete = false;
  char *args[] = {argv[0], argv[1], argv[2], "3"};
  cmd_scan(4, args);
  pair_collect = pair_command = false;
  if (!pair_complete || operation_requested) {
    shell_printf("incomplete\r\n");
    return;
  }
  shell_printf("pairs %u %u %u %u %u %u %u %u %U %d %d\r\n",
    pair_elapsed, CH_CFG_ST_FREQUENCY, pair_data.quiet, pair_data.first,
    pair_data.second, pair_data.both, pair_data.single, pair_data.direct,
    pair_data.peak_hz, pair_data.peak_first, pair_data.peak_second);
  return;
usage:
  usage_printf("pairs start stop points -dBm|off\r\n");
}
#endif

#ifdef TINYSA4
VNA_SHELL_FUNCTION(cmd_hop)
{
  if (argc < 1 || argc > 4) {
    usage_printf("hop {start(Hz)} {stop(Hz)} {step(Hz) | points} [outmask]\r\n");
    return;
  }
  freq_t start = my_atoui(argv[0]), stop = start, step = 1;
  // Output data after if set (faster data recive)
  uint16_t mask = 3;
  if (argc == 2)                // hop {frequency} {outmask}
    mask = my_atoui(argv[1]);
  if (argc >= 3) {
    stop = my_atoui(argv[1]);
    step = my_atoui(argv[2]);
  }
  if (argc == 4)
    mask = my_atoui(argv[3]);
  if (start > stop) {
      shell_printf("frequency range is invalid\r\n");
      return;
  }
  // point i of n is at start + mul * i / div
  freq_t mul = stop - start;
  uint32_t n = step, div = n > 1 ? n - 1 : 1;   // a number of points, the last one at stop
  if (step > POINTS_COUNT) {    // a step in Hz
    n = mul / step + 1;
    mul = step;
    div = 1;
  }
  int old_sweep = sweep_mode;
  if (old_sweep & SWEEP_ENABLE)
    pause_sweep();
  else
    dirty = true;
  freq_t old_frequency_step = setting.frequency_step;
  setting.frequency_step = setting.rbw_x10*100;
  if (mask) {
    int old_vbwSteps = vbwSteps;
//    vbwSteps = 1;
    for (uint32_t i = 0; i < n; i++) {
        freq_t f = start + mul * i / div;
        if (mask & 1) shell_printf("%U ", f);
        float v = PURE_TO_float(perform(false, 0, f, false));
        if (mask & 2) shell_printf("%f ", v);
        shell_printf("\r\n");
        if (operation_requested)
          break;
    }
    vbwSteps = old_vbwSteps;
  }
  setting.frequency_step = old_frequency_step;

  if (old_sweep & SWEEP_ENABLE)
    resume_sweep();
}
#endif

static void
update_markers_index(void)
{
  int m, idx;
  freq_t fstart = get_sweep_frequency(ST_START);
  freq_t fstop  = get_sweep_frequency(ST_STOP);
  for (m = 0; m < MARKERS_MAX; m++) {
    if (!markers[m].enabled)
      continue;
    if (markers[m].mtype & M_STORED)
      continue;
    freq_t f = markers[m].frequency;
    if (f == 0) idx = markers[m].index; // Not need update index in no freq
    else if (f < fstart) idx = 0;
    else if (f >= fstop) idx = sweep_points-1;
    else { // Search frequency index for marker frequency
#if 1
      for (idx = 1; idx < sweep_points; idx++) {
        if (getFrequency(idx) <= f) continue;
        if (f < (getFrequency(idx-1)/2 + getFrequency(idx)/2)) idx--; // Correct closest idx
        break;
      }
#else
      float r = ((float)(f - fstart))/(fstop - fstart);
      idx = r * (sweep_points-1);
#endif
    }
    set_marker_index(m, idx);
  }
}

void
set_marker_index(int m, int16_t idx)
{
  if ((uint32_t)m >= MARKERS_MAX || (uint16_t)idx >= sweep_points) return;
  markers[m].index = idx;
  markers[m].frequency = getFrequency(idx);
}

void set_marker_frequency(int m, freq_t f)
{
  if (m == MARKER_INVALID || !markers[m].enabled)
    return;
  int i = 1;
  markers[m].mtype &= ~M_TRACKING;
  freq_t s = (getFrequency(1) - getFrequency(0))/2;
  while (i< sweep_points - 2){
    if (getFrequency(i)-s  <= f && f < getFrequency(i+1)-s) {     // Avoid rounding error in s!!!!!!!
      markers[m].index = i;
      markers[m].frequency = f;
      return;
    }
    i++;
  }
}

void set_marker_time(int m, float f)
{
  if (m == MARKER_INVALID || !markers[m].enabled)
    return;
  markers[m].mtype &= ~M_TRACKING;
  int i = f * (float)(sweep_points-1)* ONE_SECOND_TIME / setting.actual_sweep_time_us;
  if (i >= sweep_points)
    return;
  markers[m].index = i;
  markers[m].frequency = 0;
}

/*
 * Frequency list functions
 */
#ifdef __USE_FREQ_TABLE__
freq_t frequencies[POINTS_COUNT];
static void
set_frequencies(freq_t start, freq_t stop, uint16_t points)
{
  uint32_t i;
  freq_t step = (points - 1);
  freq_t span = stop - start;
  freq_t delta = span / step;
  freq_t error = span % step;
  freq_t f = start, df = step>>1;
  for (i = 0; i <= step; i++, f+=delta) {
    frequencies[i] = f;
    if ((df+=error) >= step) {f++; df-= step;}
  }
  // disable at out of sweep range
  for (; i < POINTS_COUNT; i++)
    frequencies[i] = 0;
  setting.frequency_step = delta;
  dirty = true;
}
#ifndef getFrequency
freq_t getFrequency(uint16_t idx) {return frequencies[idx];}
#endif
#else
#ifdef __BANDS__
static uint8_t  _f_band_index[POINTS_COUNT];
#endif
static freq_t   _f_start;
static freq_t   _f_delta;
static freq_t   _f_error;
static uint16_t _f_count;


#ifdef __BANDS__
int getBand(uint16_t idx) {
  if (setting.multi_band && !setting.multi_trace)
    return _f_band_index[idx];
  return 0;
}

void update_bands(void)
{
  if (!setting.multi_band)
    return;
  freq_t span = 0;
  for (int i=0; i<BANDS_MAX; i++) {
    if (setting.bands[i].enabled) {
      span += setting.bands[i].end - setting.bands[i].start;
    }
  }
  if (!span || !sweep_points) return;
  float _f_delta_float = span/(float)sweep_points;
  setting.frequency_step = (freq_t)_f_delta_float;
  int b=0;
  int idx = 0;
  do {
    if (!setting.bands[b].enabled) { b++; continue; }
    setting.bands[b].start_index = idx;
    while (idx < sweep_points) {
      freq_t f = (idx - setting.bands[b].start_index)* _f_delta_float + setting.bands[b].start;
      if (f < setting.bands[b].end) {
        _f_band_index[idx] = b;
        setting.bands[b].stop_index = idx;
        idx++;
        if (idx >= sweep_points) {
          b = BANDS_MAX;  // exit both loops
          break;
        }
      }
      else {
        b++;
        break;
      }
    }
  } while (b < BANDS_MAX);
  update_rbw();
  dirty = true;
}
#endif


static void
set_frequencies(freq_t start, freq_t stop, uint16_t points)
{
#ifdef __BANDS__
  if (setting.multi_band && !setting.multi_trace) {
    update_bands();
    return;
   }
#endif
  freq_t span = stop - start;
  _f_start = start;
  _f_count = (points - 1);
  _f_delta = span / _f_count;
  _f_error = span % _f_count;
  setting.frequency_step = _f_delta;
  dirty = true;
}
freq_t getFrequency(uint16_t idx) {
#ifdef __BANDS__
  if (setting.multi_band && !setting.multi_trace) {
    if (idx >= POINTS_COUNT)
      idx = POINTS_COUNT-1;
    int b = _f_band_index[idx];
    band_t *bp = &setting.bands[b];
    if (bp->stop_index<=bp->start_index) return bp->start;
    volatile freq_t f = bp->start + ((bp->end- bp->start) * (idx - bp->start_index)) / (bp->stop_index - bp->start_index) ;
    return f;
  } else
#endif
    return _f_start + _f_delta * idx + (_f_count / 2 + _f_error * idx) / _f_count;}
#endif

void
update_frequencies(void)
{
#ifdef __SIGINT__
  spectrum_reset();
#endif
  freq_t start, stop;
  start = get_sweep_frequency(ST_START);
  stop  = get_sweep_frequency(ST_STOP);

  set_frequencies(start, stop, sweep_points);
  // operation_requested|= OP_FREQCHANGE;

  update_markers_index();

  // set grid layout
  update_grid();
}

void
set_sweep_frequency(int type, freq_t freq)
{
  // Check frequency for out of bounds (minimum SPAN can be any value)
  if (type != ST_SPAN && freq < START_MIN)
    freq = START_MIN;
  if (freq > STOP_MAX)
    freq = STOP_MAX;
  bool cw_mode = FREQ_IS_CW(); // remember old mode
  freq_t center, span=0;
  switch (type) {
    case ST_START:
      setting.freq_mode &= ~FREQ_MODE_CENTER_SPAN;
      setting.frequency0 = freq;
      // if start > stop then make start = stop
      if (setting.frequency1 < freq) setting.frequency1 = freq;
      span = (setting.frequency1 - setting.frequency0)/2;
      break;
    case ST_STOP:
      setting.freq_mode &= ~FREQ_MODE_CENTER_SPAN;
      setting.frequency1 = freq;
      // if start > stop then make start = stop
      if (setting.frequency0 > freq) setting.frequency0 = freq;
      span = (setting.frequency1 - setting.frequency0)/2;
      break;
    case ST_CENTER:
      setting.freq_mode |= FREQ_MODE_CENTER_SPAN;
      center = setting.frequency0/2 + setting.frequency1/2;
      span   = (setting.frequency1 - setting.frequency0)/2;
      if (freq < START_MIN + span)
        span = (freq - START_MIN);
      if (freq > STOP_MAX - span)
        span = (STOP_MAX - freq);
      setting.frequency0 = freq - span;
      setting.frequency1 = freq + span;
      break;
    case ST_SPAN:
      setting.freq_mode |= FREQ_MODE_CENTER_SPAN;
      center = setting.frequency0/2 + setting.frequency1/2;
      span = freq/2;
      if (center < START_MIN + span)
        center = START_MIN + span;
      if (center > STOP_MAX - span)
        center = STOP_MAX - span;
      setting.frequency0 = center - span;
      setting.frequency1 = center + span;
      break;
    case ST_CW:
    force_cw:
      setting.freq_mode |= FREQ_MODE_CENTER_SPAN;
      setting.frequency0 = freq;
      setting.frequency1 = freq;
      span = 0;
      break;
  }
  if (span !=0 && span < sweep_points/2) {
    freq = (setting.frequency1 + setting.frequency0)/2;
    if (freq & 0x0001)
      freq++;
    goto force_cw;
  }
  if (!cw_mode && FREQ_IS_CW()) // switch to CW mode
    setting.sweep_time_us = 0;  // use minimum as start
  update_frequencies();
}

freq_t
get_sweep_frequency(int type)
{
#ifdef __BANDS__
  if (setting.multi_band && !setting.multi_trace) {
    switch (type) {
      case ST_START:  return getFrequency(0);
      case ST_STOP:   return getFrequency(sweep_points);
      case ST_CENTER: return (getFrequency(sweep_points) + getFrequency(0))/2;
      case ST_SPAN:
        {
          freq_t span = 0;
          for (int i=0; i<BANDS_MAX; i++) {
            if (setting.bands[i].enabled) {
              span += setting.bands[i].end - setting.bands[i].start;
            }
          }
          return span;
        }
      case ST_CW:     return getFrequency(0);    // Should never happen
    }
  }
#endif
  // Obsolete, ensure correct start/stop, start always must be < stop
  if (setting.frequency0 > setting.frequency1) {
    freq_t t = setting.frequency0;
    setting.frequency0 = setting.frequency1;
    setting.frequency1 = t;
  }
  switch (type) {
    case ST_START:  return setting.frequency0;
    case ST_STOP:   return setting.frequency1;
    case ST_CENTER: return setting.frequency0/2 + setting.frequency1/2;
    case ST_SPAN:   return setting.frequency1 - setting.frequency0;
    case ST_CW:     return setting.frequency0;
  }
  return 0;
}

VNA_SHELL_FUNCTION(cmd_sweep)
{
  if (argc == 0) {
    shell_printf("%D %D %d\r\n", get_sweep_frequency(ST_START), get_sweep_frequency(ST_STOP), sweep_points);
    return;
  } else if (argc > 3) {
    goto usage;
  }
  if (argv[0][0] == '?')
    goto usage;
  freq_t value0 = 0;
  freq_t value1 = 0;
  freq_t value2 = 0;
  if (argc >= 1) value0 = my_atoui(argv[0]);
  if (argc >= 2) value1 = my_atoui(argv[1]);
  if (argc >= 3) value2 = my_atoui(argv[2]);
#if MAX_FREQ_TYPE != 5
#error "Sweep mode possibly changed, check cmd_sweep function"
#endif
  // Parse sweep {start|stop|center|span|cw} {freq(Hz)}
  // get enum ST_START, ST_STOP, ST_CENTER, ST_SPAN, ST_CW
  static const char sweep_cmd[] = "start|stop|center|span|cw";
  int type = get_str_index(argv[0], sweep_cmd);
  if (type >=0) {
    set_sweep_frequency(type, value1);
    dirty = true;
    return;
  }
  // Parse sweep {go|abort}
  static const char sweep_cmd2[] = "normal|precise|fast|noise|go|abort";
  int type2 = get_str_index(argv[0], sweep_cmd2);
  if (type2 >=0 && type2 <= 3) { set_step_delay(type2);return;}
  if (type2==4) { setting.sweep = true; return;}
  if (type2==5) { setting.sweep = false; return;}
  //  Parse sweep {start(Hz)} [stop(Hz)]
  set_sweep_frequency(ST_START, value0);
  if (value1)
    set_sweep_frequency(ST_STOP, value1);
  if (value2)
    set_sweep_points(value2);
  dirty = true;
  return;
usage:
  usage_printf("sweep {start(Hz)} [stop(Hz)] [points]\r\n"\
                    "\tsweep {%s}\r\n"\
                    "\tsweep {%s} {freq(Hz)}\r\n", sweep_cmd2, sweep_cmd);
}

VNA_SHELL_FUNCTION(cmd_save)
{
  if (argc != 1 || argv[0][0] == '?')
    goto usage;

  int id = my_atoi(argv[0]);
  if (id < 0 || id >= SAVEAREA_MAX)
    goto usage;
  caldata_save(id);
  redraw_request |= REDRAW_CAL_STATUS;
  return;

 usage:
  shell_printf("save {id}\r\n");
}

VNA_SHELL_FUNCTION(cmd_recall)
{
  if (argc != 1 || argv[0][0] == '?')
    goto usage;

  if (get_str_index(argv[0], "defaults") == 0) {
    reset_settings(M_LOW);      // as PRESET > LOAD DEFAULTS, but the startup preset stays
    set_refer_output(-1);
    menu_move_top();
    ui_mode_normal();
  } else {
    int id = my_atoi(argv[0]);
    if (id < 0 || id >= SAVEAREA_MAX)
      goto usage;
    // Check for success
    if (caldata_recall(id) == -1)
      shell_printf("Err, default load\r\n");
  }
#ifdef __SIGINT__
  rf_idle();
#endif
  update_frequencies();
  redraw_request |= REDRAW_CAL_STATUS;
  return;
 usage:
  shell_printf("recall {id}|defaults\r\n");
}

VNA_SHELL_FUNCTION(cmd_channel)
{
  if (argc == 0) {
    for (int c=0;c<3;c++){
      shell_printf("channel[%d] : %4.1f\r\n", c+1, channel_power[c]);
    }
    return;
  }
  if (argc != 1)
    goto usage;
  if (argv[0][0] == '?')
    goto usage;
  int id = my_atoi(argv[0]);
  if (id < 1 || id > 3)
    goto usage;
  id -= 1;
  shell_printf("%4.1f\r\n",channel_power[id]);
  return;
 usage:
  shell_printf("channel [1-3]\r\n");
}

const char * const trc_channel_name[TRACES_MAX] = {
  [TRACE_ACTUAL] = "MEASURED",
  [TRACE_STORED] = "STORED",
  [TRACE_TEMP]   = "RAW",
};

void set_trace_scale(float scale)
{
  if (setting.trace_scale == scale) return;
  setting.trace_scale = scale;
  redraw_request |= REDRAW_AREA | REDRAW_CAL_STATUS;
}

void set_trace_refpos(float refpos)
{
  if (setting.trace_refpos == refpos) return;
  setting.trace_refpos = refpos;
  redraw_request |= REDRAW_AREA | REDRAW_CAL_STATUS;
}

VNA_SHELL_FUNCTION(cmd_trace)
{
  int t = 0;
  bool do_one = false;
  if (argc==1 && argv[0][0] == '?')
    goto usage;
  if (argc == 0) {
    for (t = 0; t < TRACES_MAX; t++) {
show_one:
      if (IS_TRACE_ENABLE(t)) {
        const char *type = unit_string[setting.unit]; // get_trace_typename(t);
//        const char *channel = trc_channel_name[t];
        float scale = get_trace_scale();
        float refpos = get_trace_refpos();
        shell_printf("%d: %s %f %f \r\n", t+1, type, refpos, scale, (setting.stored[t]?", frozen":""));
      }
      if (do_one) break;
    }
    return;
  }
  int next_arg = 0;
  if ('0' <= argv[0][0] && argv[0][0] <= '9') {
    t = my_atoi(argv[0]) - 1;
    next_arg++;
    argc--;
    if (t < 0 || t >= TRACES_MAX)
      goto usage;
    if (argc >= 1)
      goto process;
    do_one = true;
    goto show_one;
  }
#if MAX_UNIT_TYPE != 8
#error "Unit type enum possibly changed, check cmd_trace function"
#endif
  static const char cmd_type_list[] = "dBm|dBmV|dBuV|RAW|V|Vpp|W|dBV";
  if (argc == 1) {
    int type = get_str_index(argv[0], cmd_type_list);
    if (type >= 0) {
      set_unit(type);
      goto update;
    }
//    goto usage;
  }
  //                                            0      1
  static const char cmd_scale_ref_list[] = "scale|reflevel";
  if (argc == 2) {
    switch (get_str_index(argv[0], cmd_scale_ref_list)) {
    case 0:
      if (get_str_index(argv[1],"auto") == 0) {
        set_auto_reflevel(true);
      } else {
        user_set_scale(my_atof(argv[1]));
      }
      goto update;
    case 1:
      //trace[t].refpos = my_atof(argv[2]);
      if (get_str_index(argv[1],"auto") == 0) {
        set_auto_reflevel(true);
      } else {
        user_set_reflevel(my_atof(argv[1]));
      }
      goto update;
    }
  }

  static const char cmd_value_list[] = "value";
  process:
  if (argc == 1) {
    int type = get_str_index(argv[next_arg], cmd_value_list);
    if (type >= 0) {
      switch(type) {
      case 0:
        for (int i=0;i<sweep_points;i++) {
          shell_printf("trace %d value %d %.2f\r\n", t+1, i, measured[t][i]);
        }
      }
    }
//    goto usage;
  }
  static const char cmd_load_list[] = "copy|freeze|subtract|view|value";
  if (argc >= 2) {
    switch (get_str_index(argv[next_arg++], cmd_load_list)) {
    case 0: {
      int destination = my_atoi(argv[next_arg++])-1; // copy {trace}
      if ((uint32_t)destination >= TRACES_MAX)
        goto usage;
      store_trace(t, destination);
      goto update;
      }
    case 1:
      setting.stored[t]= (get_str_index(argv[next_arg++], "off|on") == 1); // freeze {off|on}
      goto update;
    case 2: {
      int source = my_atoi(argv[next_arg++])-1;
      if ((uint32_t)source >= TRACES_MAX)
        goto usage;
      subtract_trace(t, source);
      goto update;
      }
    case 3:
      if (get_str_index(argv[next_arg++], "off|on") == 1)
        { TRACE_ENABLE(1<<t); }
      else
        { TRACE_DISABLE(1<<t);}
      goto update;
    case 4:
      {
      if (argc != 3)
        goto usage;
      int i = my_atoi(argv[next_arg++]);
      if ((uint32_t)i >= sweep_points)
        goto usage;
      float v = my_atof(argv[next_arg]);
      measured[t][i] = v;
      return;
      }
    }
    goto usage;
  }
update:
redraw_request |= REDRAW_CAL_STATUS;
  return;
usage:
  shell_printf("trace {%s}\r\n"\
               "trace {%s} auto|{value}\r\n"\
               "trace [{trace#}] value\r\n"\
               "trace [{trace#}] {%s} {trace#}|off|on|[{index} {value}]\r\n"\
               , cmd_type_list,cmd_scale_ref_list, cmd_load_list);
}

VNA_SHELL_FUNCTION(cmd_marker)
{
  int t;
  if (argc == 0) {
    for (t = 0; t < MARKERS_MAX; t++) {
      if (markers[t].enabled) {
        shell_printf("%d %d %D %.2e\r\n", t+1, markers[t].index, markers[t].frequency, marker_to_value(t));
      }
    }
    return;
  }
  if (argv[0][0] == '?')
    goto usage;
  redraw_request |= REDRAW_MARKER;
#ifdef __SIGINT__
  // Selecting a marker or changing tracking can also change the Lock button.
  // Let the sweep thread redraw the toolbar with the frequency strip.
  redraw_request |= REDRAW_FREQUENCY;
#endif
  if (get_str_index(argv[0], "off") == 0) {
    active_marker = MARKER_INVALID;
    for (t = 0; t < MARKERS_MAX; t++)
      markers[t].enabled = FALSE;
    return;
  }
  t = my_atoi(argv[0])-1;
  if (t < 0 || t >= MARKERS_MAX)
    goto usage;
  if (argc == 1) {
  display_marker:
    shell_printf("%d %d %D %.2e\r\n", t+1, markers[t].index, markers[t].frequency, marker_to_value(t));
    active_marker = t;
    // select active marker
    markers[t].enabled = TRUE;
    return;
  }
  int tr;
  static const char cmd_marker_list[] = "on|off|peak|delta|noise|tracking|trace|trace_aver";
  static const char cmd_marker_on_off[] = "off|on";
  int marker_mask = 0;
  switch (get_str_index(argv[1], cmd_marker_list)) {
    case 0: markers[t].enabled = TRUE; active_marker = t; return;
    case 1: markers[t].enabled =FALSE; if (active_marker == t) active_marker = MARKER_INVALID; return;
    case 2: markers[t].enabled = TRUE; active_marker = t;
      int i = marker_search_max(active_marker);
      if (i == -1) i = 0;
      set_marker_index(active_marker, i);
      goto display_marker;
    default:
      // select active marker and move to index or frequency
      markers[t].enabled = TRUE;
      if (argv[1][0] < '0' || argv[1][0] > '9' )
        goto usage;
      freq_t value = my_atoui(argv[1]);
      markers[t].mtype &= ~M_TRACKING;
      active_marker = t;
      if (value > sweep_points)
        set_marker_frequency(active_marker, value);
      else
        set_marker_index(t, value);
      return;
      //      M_NORMAL=0,M_REFERENCE=1, M_DELTA=2, M_NOISE=4, M_STORED=8, M_AVER=16, M_TRACKING=32, M_DELETE=64  // Tracking must be last.
    case 3:
      tr=0;
      if (argc != 3)
        goto usage;
      if (argv[2][0] >= '1' && argv[2][0] <= '9') {
        tr = my_atoui(argv[2])-1;
        if ((uint32_t)tr >= MARKERS_MAX)
          goto usage;
        markers[t].mtype |= M_DELTA;
        markers[t].ref= tr;
      } else if (get_str_index(argv[2],cmd_marker_on_off) == 0) {
        markers[t].mtype &= ~M_DELTA;
      }
      return;
    case 4:
      marker_mask = M_NOISE;
      goto set_mask;
    case 5:
      marker_mask = M_TRACKING;
      goto set_mask;
    case 6:
      if (argc != 3 || argv[2][0] < '1' || argv[2][0] > '9')
        goto usage;
      tr = my_atoui(argv[2])-1;
      if ((uint32_t)tr >= TRACES_MAX)
        goto usage;
      markers[t].trace= tr;
      return;
    case 7:
      marker_mask = M_AVER;
    set_mask:
      if (argc == 3) {
        switch (get_str_index(argv[2],cmd_marker_on_off)) {
        default: goto usage;
        case 0: markers[t].mtype &= ~marker_mask; return;
        case 1: markers[t].mtype |= marker_mask; return;
        }
      }
      return;
  }
usage:
  shell_printf("marker [n] [%s|{freq}|{index}] [{n}|%s]\r\n", cmd_marker_list, cmd_marker_on_off);
}



VNA_SHELL_FUNCTION(cmd_touchcal)
{
  (void)argc;
  (void)argv;
  //extern int16_t touch_cal[4];
  int i;

  shell_printf("first touch upper left, then lower right...");
  touch_cal_exec();
  shell_printf("done\r\n");

  shell_printf("touch cal params: ");
  for (i = 0; i < 4; i++) {
    shell_printf("%d ", config.touch_cal[i]);
  }
  shell_printf("\r\n");
}

#ifndef __SIGINT_NO_LAB__
VNA_SHELL_FUNCTION(cmd_touchtest)
{
  (void)argc;
  (void)argv;
  do {
    touch_draw_test();
  } while (argc);
}
#endif

VNA_SHELL_FUNCTION(cmd_frequencies)
{
  int i;
  (void)argc;
  (void)argv;
  for (i = 0; i < sweep_points; i++)
    shell_printf("%U\r\n", getFrequency(i));
}

#ifndef __SIGINT_NO_LAB__
VNA_SHELL_FUNCTION(cmd_test)
{
  (void)argc;
  (void)argv;

#if 0
  int i;
  for (i = 0; i < 100; i++) {
    palClearPad(GPIOB, GPIOB_LED);
    set_frequency(10000000);
    palSetPad(GPIOB, GPIOB_LED);
    chThdSleepMilliseconds(50);

    palClearPad(GPIOB, GPIOB_LED);
    set_frequency(90000000);
    palSetPad(GPIOB, GPIOB_LED);
    chThdSleepMilliseconds(50);
  }
#endif

#if 0
  int i;
  int mode = 0;
  if (argc >= 1)
    mode = my_atoi(argv[0]);

  for (i = 0; i < 20; i++) {
    palClearPad(GPIOB, GPIOB_LED);
    ili9341_test(mode);
    palSetPad(GPIOB, GPIOB_LED);
    chThdSleepMilliseconds(50);
  }
#endif

#if 0
  //extern adcsample_t adc_samples[2];
  //shell_printf("adc: %d %d\r\n", adc_samples[0], adc_samples[1]);
  int i;
  int x, y;
  for (i = 0; i < 50; i++) {
    test_touch(&x, &y);
    shell_printf("adc: %d %d\r\n", x, y);
    chThdSleepMilliseconds(200);
  }
  //extern int touch_x, touch_y;
  //shell_printf("adc: %d %d\r\n", touch_x, touch_y);
#endif

  while (argc > 1) {
    int x, y;
    touch_position(&x, &y);
    shell_printf("touch: %d %d\r\n", x, y);
    chThdSleepMilliseconds(200);
  }
}
#endif

#ifndef VERSION
#define VERSION "unknown"
#endif

const char TINYSA_VERSION[] = VERSION;

#ifdef TINYSA4
typedef struct version_t {
  const uint16_t min_adc;
  const uint16_t max_adc;
  const char *text;
  const uint8_t hwid;
  const uint8_t hw_if;
  const char *hw_text;
} version_t;

const version_t hw_version_text[] =
{
 { 165, 179,    "V0.4.5.1",     1,      0, " ZS405"},
 { 180, 195,    "V0.4.5.1.1",   2,      0, " ZS405"},
 { 250, 350,    "V0.4.6",       3,      1, "+ ZS406"},
 { 2200, 2299,  "V0.5.4",       103,    1, "+ ZS407"},
};
#define MAX_VERSION_TEXT    (sizeof(hw_version_text) / sizeof(hw_version_text[0]))

uint16_t hwid = 0;
uint16_t hw_if = 0;
char *hw_text = "";

const char *get_hw_version_text(void)
{
  int v2 = -100;
  int v = adc1_single_read(0);
  while (v-v2 < -20 || v-v2 > +20) {
    v2 = v;
    chThdSleepMilliseconds(1);
    v = adc1_single_read(0);
  }
  for (size_t i=0; i<MAX_VERSION_TEXT;i++) {
    if (hw_version_text[i].min_adc <= v && v <= hw_version_text[i].max_adc) {
      hwid = hw_version_text[i].hwid;
      hw_if = hw_version_text[i].hw_if;
      hw_text = (char *) hw_version_text[i].hw_text;
      return hw_version_text[i].text;
    }
  }
  hwid = 0;
  hw_if = 0;
  return "Unknown";
}
#else
const char *hw_text = "ZS304";
#endif

VNA_SHELL_FUNCTION(cmd_version)
{
  (void)argc;
  (void)argv;
#ifdef TINYSA4
  shell_printf("%s\r\nHW Version:%s %s\r\n", TINYSA_VERSION, get_hw_version_text(), (max2871?"max2871":""));
#else
  shell_printf("%s\r\n", TINYSA_VERSION);
#endif
}

VNA_SHELL_FUNCTION(cmd_vbat)
{
  (void)argc;
  (void)argv;
  shell_printf("%d mV\r\n", adc_vbat_read());
}

#ifdef ENABLE_VBAT_OFFSET_COMMAND
VNA_SHELL_FUNCTION(cmd_vbat_offset)
{
  if (argc != 1 || argv[0][0] == '?') {
    shell_printf("%d\r\n", config.vbat_offset);
    return;
  }
  config.vbat_offset = (int16_t)my_atoi(argv[0]);
}
#endif

#ifdef ENABLE_INFO_COMMAND
VNA_SHELL_FUNCTION(cmd_info)
{
  (void)argc;
  (void)argv;
  int i = 0;
  while (info_about[i]) {
    shell_printf("%s%s\r\n", info_about[i], (i == 0 ? hw_text : ""));
    i++;
  }
#ifdef TINYSA3
  if (has_esd)
    shell_printf("ESD protected\r\n");
#endif
}
#endif

#ifdef ENABLE_COLOR_COMMAND
VNA_SHELL_FUNCTION(cmd_color)
{
  uint32_t color;
  int i;
  if (argc != 2) {
    usage_printf("color {id} {rgb24}\r\n");
    for (i=0; i < MAX_PALETTE; i++) {
      color = GET_PALTETTE_COLOR(i);
      color = HEXRGB(color);
      shell_printf(" %2d: 0x%06x\r\n", i, color);
    }
    return;
  }
  i = my_atoi(argv[0]);
  if (i < 0 || i >= MAX_PALETTE)
    return;
  color = RGBHEX(my_atoui(argv[1]));
  config.lcd_palette[i] = color;

  // Redraw all
  redraw_request|= REDRAW_AREA;
}
#endif

const char *const states[] = {CH_STATE_NAMES};   // also the VERSION page thread list
#ifdef ENABLE_THREADS_COMMAND
#if CH_CFG_USE_REGISTRY == FALSE
#error "Threads Requite enabled CH_CFG_USE_REGISTRY in chconf.h"
#endif
VNA_SHELL_FUNCTION(cmd_threads) 
{
  thread_t *tp;
  (void)argc;
  (void)argv;
  shell_printf("stklimit|        |stk free|    addr|refs|prio|    state|        name"VNA_SHELL_NEWLINE_STR);
  tp = chRegFirstThread();
  do {
    uint32_t max_stack_use = 0U;
#if (CH_DBG_ENABLE_STACK_CHECK == TRUE) || (CH_CFG_USE_DYNAMIC == TRUE)
    uint32_t stklimit = (uint32_t)tp->wabase;
#if CH_DBG_FILL_THREADS == TRUE
    uint8_t *p = (uint8_t *)tp->wabase; while(p[max_stack_use]==CH_DBG_STACK_FILL_VALUE) max_stack_use++;
#endif
#else
    uint32_t stklimit = 0U;
#endif
    shell_printf("%08x|%08x|%08x|%08x|%4u|%4u|%9s|%12s"VNA_SHELL_NEWLINE_STR,
             stklimit, (uint32_t)tp->ctx.sp, max_stack_use, (uint32_t)tp,
             (uint32_t)tp->refs - 1, (uint32_t)tp->prio, states[tp->state],
             tp->name == NULL ? "" : tp->name);
    tp = chRegNextThread(tp);
  } while (tp != NULL);
}
#endif

#ifdef ENABLE_USART_COMMAND
VNA_SHELL_FUNCTION(cmd_usart_cfg)
{
  if (argc != 1 || argv[0][0] == '?') goto result;
  uint32_t speed = my_atoui(argv[0]);
  if (speed < 300) speed = 300;
  config._serial_speed = speed;
  shell_update_speed();
result:
  shell_printf("Serial: %u baud\r\n", config._serial_speed);
}

VNA_SHELL_FUNCTION(cmd_usart)
{
  uint32_t time = 2000; // 200ms wait answer by default
  if (argc == 0 || argc > 2 || (config._mode & _MODE_SERIAL)) return;
  if (argc == 2) time = my_atoui(argv[1])*10;
  sdWriteTimeout(&SD1, (uint8_t *)argv[0], strlen(argv[0]), time);
  sdWriteTimeout(&SD1, (uint8_t *)VNA_SHELL_NEWLINE_STR, sizeof(VNA_SHELL_NEWLINE_STR)-1, time);
  uint32_t size;
  uint8_t buffer[64];
  while ((size = sdReadTimeout(&SD1, buffer, sizeof(buffer), time)))
    streamWrite(&SDU1, buffer, size);
}
#endif
#include "sa_cmd.c"

//=============================================================================
VNA_SHELL_FUNCTION(cmd_help);

#pragma pack(push, 2)
typedef struct {
  const char           *sc_name;
  vna_shellcmd_t    sc_function;
  uint16_t flags;
} VNAShellCommand;
#pragma pack(pop)

static const VNAShellCommand commands[] =
{
    {"version"     , cmd_version     , CMD_DISK_OK},
    {"reset"       , cmd_reset       , CMD_DISK_OK},
    {"freq"        , cmd_freq        , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#ifdef __USE_RTC__
    {"time"        , cmd_time        , CMD_RUN_IN_LOAD},
#endif
#ifndef __SIGINT_NO_LAB__
    {"dac"         , cmd_dac         , CMD_RUN_IN_LOAD},
#endif
#ifdef __SWEEP_OUTPUT__
    {"sweep_voltage",cmd_sweep_voltage,CMD_RUN_IN_LOAD},
#endif
#ifdef __NOISE_FIGURE__
    {"nf",          cmd_nf,            CMD_RUN_IN_LOAD},
#endif
    {"saveconfig"  , cmd_saveconfig  , CMD_RUN_IN_LOAD},
    {"clearconfig" , cmd_clearconfig , CMD_RUN_IN_LOAD},
    {"data"        , cmd_data        , CMD_WAIT_MUTEX},
#ifdef ENABLED_DUMP
    {"dump"        , cmd_dump        , 0},
#endif
    {"frequencies" , cmd_frequencies , 0},
//  {"gamma"       , cmd_gamma       , 0},
    {"scan"        , cmd_scan        , CMD_WAIT_MUTEX},
#ifdef RRSA_PAIR_AUDIT
    {"pairs"       , cmd_pairs       , CMD_WAIT_MUTEX},
#endif
#ifdef TINYSA4
    {"hop"         , cmd_hop         , CMD_WAIT_MUTEX},
#endif
    {"scanraw"     , cmd_scanraw     , CMD_WAIT_MUTEX | CMD_BINARY},
    {"abort"       , cmd_abort       , 0},
    {"zero"        , cmd_zero        , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},   // Will set the scanraw measured value offset (128 or 174)
    {"sweep"       , cmd_sweep       , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#ifndef __SIGINT_NO_LAB__
    {"test"        , cmd_test        , 0},
#endif
    {"touchcal"    , cmd_touchcal    , CMD_WAIT_MUTEX | CMD_UI_ON},
#ifndef __SIGINT_NO_LAB__
    {"touchtest"   , cmd_touchtest   , CMD_WAIT_MUTEX | CMD_UI_ON},
#endif
    {"pause"       , cmd_pause       , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
    {"restart"     , cmd_restart     , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#endif
#endif
    {"resume"      , cmd_resume      , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
    {"wait"        , cmd_wait        , CMD_RUN_IN_LOAD},                                 // This lets the sweep continue
    {"waitscan"    , cmd_waitscan    , CMD_RUN_IN_LOAD},                                 // This lets the sweep continue
    {"repeat"      , cmd_repeat      , CMD_RUN_IN_LOAD},
    {"status"      , cmd_status      , CMD_RUN_IN_LOAD},
    {"caloutput"   , cmd_caloutput   , CMD_WAIT_MUTEX},
    {"save"        , cmd_save        , CMD_RUN_IN_LOAD},
    {"recall"      , cmd_recall      , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
    {"trace"       , cmd_trace       , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
    {"trigger"     , cmd_trigger     , CMD_RUN_IN_LOAD},
    {"marker"      , cmd_marker      , CMD_RUN_IN_LOAD},
    {"channel"     , cmd_channel     , CMD_WAIT_MUTEX },
#ifndef __SIGINT_NO_LAB__
    {"measure"     , cmd_measure     , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#endif
#ifdef __DRAW_LINE__
    {"line"        , cmd_line        , CMD_RUN_IN_LOAD},
#endif
#ifdef ENABLE_USART_COMMAND
    {"usart"       , cmd_usart       , CMD_WAIT_MUTEX},
    {"usart_cfg"   , cmd_usart_cfg   , CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#endif
    {"capture"     , cmd_capture     , CMD_WAIT_MUTEX | CMD_RUN_IN_UI | CMD_BINARY},
#ifdef __SIGINT__
    {"logo"        , cmd_logo        , CMD_WAIT_MUTEX | CMD_RUN_IN_UI},
#ifdef __SIGINT_UIDEMO__
    {"uidemo"      , cmd_uidemo      , CMD_WAIT_MUTEX | CMD_RUN_IN_UI},
#endif
    {"orient"      , cmd_orient      , CMD_WAIT_MUTEX | CMD_RUN_IN_UI},   // also while a keypad waits (capture needs the size)
#endif
#ifdef __REMOTE_DESKTOP__
    {"refresh"     , cmd_refresh     , CMD_DISK_OK},
    {"touch"       , cmd_touch       , CMD_DISK_OK},
    {"release"     , cmd_release     , CMD_DISK_OK},
#endif
#ifdef __UI_OFF__
    {"ui"          , cmd_ui          , CMD_WAIT_MUTEX},     // draws: runs in the sweep thread
#endif
    {"vbat"        , cmd_vbat        , CMD_WAIT_MUTEX},     // Uses same adc as touch!!!!!
#ifdef ENABLE_VBAT_OFFSET_COMMAND
    {"vbat_offset" , cmd_vbat_offset , CMD_RUN_IN_LOAD},
#endif
    {"help"        , cmd_help        , CMD_DISK_OK},
#ifdef ENABLE_INFO_COMMAND
    {"info"        , cmd_info        , CMD_DISK_OK},
#endif
#ifdef ENABLE_COLOR_COMMAND
    {"color"       , cmd_color       , CMD_RUN_IN_LOAD},
#endif
#ifndef __SIGINT_NO_LAB__
    { "if", cmd_if,    CMD_RUN_IN_LOAD },
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
    { "if1", cmd_if1,    CMD_RUN_IN_LOAD },
#endif
#ifndef __SIGINT_NO_LAB__
    { "lna2", cmd_lna2,    CMD_RUN_IN_LOAD },
#endif
#ifndef __SIGINT_NO_LAB__
    { "agc", cmd_agc,    CMD_RUN_IN_LOAD },
#endif
#endif
#ifndef __SIGINT_NO_LAB__
    { "actual_freq", cmd_actual_freq, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
#ifdef TINYSA4
    { "freq_corr", cmd_freq_correction, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
    { "attenuate", cmd_attenuate,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#ifndef __SIGINT_NO_LAB__
    { "level", cmd_level,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
    { "sweeptime", cmd_sweeptime,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
    { "leveloffset", cmd_leveloffset,    CMD_RUN_IN_LOAD },
#ifndef __SIGINT_NO_LAB__
    { "levelchange", cmd_levelchange,    CMD_RUN_IN_LOAD },
#endif
#ifndef __SIGINT_NO_LAB__
    { "modulation", cmd_modulation,    CMD_RUN_IN_LOAD },
#endif
    { "rbw", cmd_rbw,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
    { "mode", cmd_mode,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
#ifdef __SPUR__
    { "spur", cmd_spur,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
    { "avoid", cmd_avoid,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
    { "lna", cmd_lna,    CMD_WAIT_MUTEX },
    { "direct", cmd_direct, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
#ifdef __ULTRA__
    { "ultra", cmd_ultra,    CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
//    { "ultra_start", cmd_ultra_start, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
#endif
    { "load", cmd_load,   CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD },
    { "ext_gain", cmd_ext_gain, CMD_RUN_IN_LOAD},
#ifndef __SIGINT_NO_LAB__
    { "output", cmd_output,    CMD_RUN_IN_LOAD },
#endif
    { "deviceid", cmd_deviceid,    CMD_RUN_IN_LOAD },
#ifdef __UI_OFF__
    { "selftest", cmd_selftest,    CMD_WAIT_MUTEX | CMD_UI_ON },    // ui on: in the sweep thread
#else
    { "selftest", cmd_selftest,    0 },
#endif
    { "correction", cmd_correction,   CMD_RUN_IN_LOAD },
    { "calc", cmd_calc, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD},
    { "menu", cmd_menu, CMD_WAIT_MUTEX | CMD_RUN_IN_LOAD | CMD_UI_ON },
    { "text", cmd_text, CMD_RUN_IN_LOAD},
    { "remark", cmd_remark, CMD_RUN_IN_LOAD },
#ifdef ENABLE_SD_CARD_CMD
    { "sd_list",   cmd_sd_list,   CMD_WAIT_MUTEX },
    { "sd_read",   cmd_sd_read,   CMD_WAIT_MUTEX | CMD_BINARY },
    { "sd_delete", cmd_sd_delete, CMD_WAIT_MUTEX },
#endif
#ifdef __USE_USB_MSC__
    { "usbdisk",   cmd_usbdisk,   CMD_DISK_OK },
#endif
#ifdef __SD_FIRMWARE_UPDATE__
    { "fwupdate",  cmd_fwupdate,  CMD_WAIT_MUTEX },
#endif
#ifdef ENABLE_THREADS_COMMAND
    {"threads"     , cmd_threads     , CMD_DISK_OK},
#endif
#ifdef __SINGLE_LETTER__
   { "y", cmd_y,    CMD_WAIT_MUTEX },
   { "i", cmd_i,	CMD_WAIT_MUTEX },
   { "v", cmd_v,	CMD_WAIT_MUTEX },
   { "a", cmd_a,	CMD_WAIT_MUTEX },
   { "b", cmd_b,	CMD_WAIT_MUTEX },
   { "t", cmd_t,    CMD_WAIT_MUTEX },
#ifdef TINYSA4
   { "k", cmd_k,    CMD_WAIT_MUTEX },
#endif
   { "e", cmd_e,	CMD_WAIT_MUTEX },
   { "s", cmd_s,	CMD_WAIT_MUTEX },
   { "m", cmd_m,	0 },
   { "p", cmd_p,    CMD_WAIT_MUTEX },
   { "w", cmd_w,	CMD_WAIT_MUTEX },
   { "o", cmd_o,    CMD_WAIT_MUTEX },
   { "d", cmd_d,    CMD_WAIT_MUTEX },
   { "f", cmd_f,    CMD_WAIT_MUTEX },
   { "u", cmd_u,    CMD_WAIT_MUTEX },
#endif
#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
   { "q", cmd_q,    CMD_WAIT_MUTEX },
   { "g", cmd_g,    CMD_WAIT_MUTEX },
   { "n", cmd_n,    CMD_WAIT_MUTEX },
   { "z", cmd_z,    CMD_WAIT_MUTEX },
   { "r", cmd_r,    CMD_WAIT_MUTEX },
   { "c", cmd_c,    CMD_WAIT_MUTEX },
   { "h", cmd_h,    CMD_WAIT_MUTEX },
#endif
#if defined(__ADF4351__) && defined(__SINGLE_LETTER__)
    { "x", cmd_x,    CMD_WAIT_MUTEX },
#endif
    {NULL          , NULL            , 0}
};

VNA_SHELL_FUNCTION(cmd_help)
{
  (void)argc;
  (void)argv;
  const VNAShellCommand *scp = commands;
//#ifdef TINYSA4
  shell_printf("commands:");
//#endif
  while (scp->sc_name != NULL
#ifdef __SINGLE_LETTER__
      && scp->sc_function != cmd_y
#endif
      )   {
#ifdef TINYSA4
    if (scp->flags & CMD_RUN_IN_LOAD)
#endif
      shell_printf(" %s", scp->sc_name);
    scp++;
  }
#ifdef TINYSA4
  scp = commands;
  shell_printf("\r\nOther commands:");
  while (scp->sc_name != NULL
#ifdef __SINGLE_LETTER__
      && scp->sc_function != cmd_y
#endif
      )   {
    if (!(scp->flags & CMD_RUN_IN_LOAD))
    shell_printf(" %s", scp->sc_name);
    scp++;
  }
#endif
  shell_printf("\r\n");
  return;
}

/*
 * VNA shell functions
 */
// Check USB connection status
static bool usb_IsActive(void){
  return usbGetDriverStateI(&USBD1) == USB_ACTIVE;
}

// Check active connection for Shell
static bool shell_check_connect(void){
#ifdef __USE_SERIAL_CONSOLE__
  // Serial connection always active
  if (config._mode & _MODE_SERIAL)
    return true;
#endif
  // USB connection can be USB_SUSPENDED
  return usb_IsActive();
}

// Check Serial connection requirements
#ifdef __USE_SERIAL_CONSOLE__
#if HAL_USE_SERIAL == FALSE
#error "For serial console need HAL_USE_SERIAL as TRUE in halconf.h"
#endif

// Before start process command from shell, need select input stream
#define PREPARE_STREAM shell_stream = (config._mode&_MODE_SERIAL) ? (BaseSequentialStream *)&SD1 : (BaseSequentialStream *)&SDU1;

// Update Serial connection speed and settings
void shell_update_speed(void){
  // Update Serial speed settings
  SerialConfig s_config = {config._serial_speed, 0, USART_CR2_STOP1_BITS, 0 };
  sdStop(&SD1);
  sdStart(&SD1, &s_config);  // USART config
}

void shell_reset_console(void){
  osalSysLock();                           // I-class calls below, must run locked
  // Reset I/O queue over USB (for USB need also connect/disconnect)
  if (usb_IsActive()){
    if (config._mode & _MODE_SERIAL)
      sduDisconnectI(&SDU1);
    else
      sduConfigureHookI(&SDU1);
  }
  // Reset I/O queue over Serial
//  oqResetI(&SD1.oqueue);
//  iqResetI(&SD1.iqueue);
  qResetI(&SD1.oqueue);
  qResetI(&SD1.iqueue);
  osalOsRescheduleS();
  osalSysUnlock();
}


static void shell_init_connection(void) {
/*
 * Init shell thread object (need for switch threads)
 */
  osalThreadQueueObjectInit(&shell_thread);
/*
 * Initializes and start serial-over-USB CDC driver SDU1, connected to USBD1
 */
  sduObjectInit(&SDU1);
  sduStart(&SDU1, &serusbcfg);

/*
 * Set Serial speed settings for SD1
 */
  shell_update_speed();

#ifdef __USE_USB_MSC__
/*
 * Start the USB mass storage thread before the host can configure the device
 */
  msc_init();
#endif

/*
 * Activates the USB driver and then the USB bus pull-up on D+.
 * Note, a delay is inserted in order to not have to disconnect the cable
 * after a reset.
 */
  usbDisconnectBus(&USBD1);
  chThdSleepMilliseconds(100);
  usbStart(&USBD1, &usbcfg);
  usbConnectBus(&USBD1);

/*
 *  Set I/O stream (SDU1 or SD1) for shell
 */
  PREPARE_STREAM;
  shell_reset_console();
}

#else
// Only USB console, shell_stream always on USB
#define PREPARE_STREAM shell_stream = (BaseSequentialStream *)&SDU1;

#if 0           // Not used
// Check connection as Active, if no suspend input
static bool shell_check_connect(void){
  return SDU1.config->usbp->state == USB_ACTIVE;
}
#endif

// Init shell I/O connection over USB
static void shell_init_connection(void){
/*
 * Init shell thread object (need for switch threads)
 */
  osalThreadQueueObjectInit(&shell_thread);
/*
 * Initializes and start serial-over-USB CDC driver SDU1, connected to USBD1
 */
  sduObjectInit(&SDU1);
  sduStart(&SDU1, &serusbcfg);

#ifdef __USE_USB_MSC__
/*
 * Start the USB mass storage thread before the host can configure the device
 */
  msc_init();
#endif

/*
 * Activates the USB driver and then the USB bus pull-up on D+.
 * Note, a delay is inserted in order to not have to disconnect the cable
 * after a reset.
 */
  usbDisconnectBus(&USBD1);
  chThdSleepMilliseconds(100);
  usbStart(&USBD1, &usbcfg);
  usbConnectBus(&USBD1);

/*
 *  Set I/O stream SDU1 for shell
 */
  PREPARE_STREAM;
}
#endif

bool global_abort = false;

static inline char* vna_strpbrk(char *s1, const char *s2) {
  do {
    const char *s = s2;
    do {
      if (*s == *s1) return s1;
      s++;
    } while (*s);
    s1++;
  } while(*s1);
  return s1;
}

/*
 * Split line by arguments, return arguments count
 */
int parse_line(char *line, char* args[], int max_cnt) {
  char *lp = line, c;
  const char *brk;
  uint16_t nargs = 0;
  while ((c = *lp) != 0) {                   // While not end
    if (c != ' ' && c != '\t') {             // Skipping white space and tabs.
      if (c == '"') {lp++; brk = "\""; }     // string end is next quote or end
      else          {      brk = " \t";}     // string end is tab or space or end
      if (nargs < max_cnt) args[nargs] = lp; // Put pointer in args buffer (if possible)
      nargs++;                               // Substring count
      lp = vna_strpbrk(lp, brk);             // search end
      if (*lp == 0) break;                   // Stop, end of input string
      *lp = 0;                               // Set zero at the end of substring
    }
    lp++;
  }
  return nargs;
}

const VNAShellCommand *VNAShell_parceLine(char *line){
  // Parse and execute line
  shell_nargs = parse_line(line, shell_args, ARRAY_COUNT(shell_args));
  if (shell_nargs > ARRAY_COUNT(shell_args)) {
    shell_printf("too many arguments, max " define_to_STR(VNA_SHELL_MAX_ARGUMENTS) "" VNA_SHELL_NEWLINE_STR);
    return NULL;
  }
  if (shell_nargs > 0) {
    const VNAShellCommand *scp;
    for (scp = commands; scp->sc_name != NULL; scp++)
      if (get_str_index(scp->sc_name, shell_args[0]) == 0)
        return scp;
  }
  return NULL;
}

//
// Read command line from shell_stream
//
static int VNAShell_readLine(char *line, int max_size)
{
  // send backspace, space for erase, backspace again
  char backspace[] = {0x08, 0x20, 0x08, 0x00};
  uint8_t c;
  // Prepare I/O for shell_stream
  PREPARE_STREAM;
  uint16_t j = 0;
  // Return 0 only if stream not active
  while (streamRead(shell_stream, &c, 1)) {
    // Backspace or Delete
    if (c == 0x08 || c == 0x7f) {
      if (j > 0) {shell_printf(backspace); j--;}
      continue;
    }
    // New line (Enter)
    if (c == '\r') {
      shell_printf(VNA_SHELL_NEWLINE_STR);
      line[j] = 0;
      return 1;
    }
    // Others (skip) or too long - skip
    if (c < ' ' || j >= max_size - 1) continue;
    if (shell_stream) streamPut(shell_stream, c); // Echo
    line[j++] = (char)c;
  }
  return 0;
}

//
// Parse and run command line
//
#ifdef RRSA_CLOCK_LAB
#include "sa_clock.inc"
#endif
static void VNAShell_executeLine(char *line)
{
#ifdef RRSA_CLOCK_LAB
  // Bypass normal dispatch, which can cancel an active measurement.
  if (sa_clock_request(line)) return;
#endif
  // Execute line
  const VNAShellCommand *scp = VNAShell_parceLine(line);
#ifdef __UI_OFF__
  // The UI came back without "ui on" (touch, jog, a command that needs the user): tell the PC
  // here, in this thread before the reply, so it never splits other console output. Not in
  // front of binary data, that would shift it: then before the next text reply.
  if (ui_on_notice && !(scp && (scp->flags & CMD_BINARY))) {
    ui_on_notice = false;
    shell_printf("ui on" VNA_SHELL_NEWLINE_STR);
  }
#endif
  if (scp) {
    uint16_t cmd_flag = scp->flags;
#ifdef __USE_USB_MSC__
    // In USB DISK mode SPI1 and spi_buffer belong to the mass storage, only run commands that do not use them.
    // shell_direct_cmd tells usb_disk_mode() to wait for a command already running in this thread.
    chSysLock();
    bool refuse = msc_disk_mode && !(cmd_flag & CMD_DISK_OK);
#ifdef __SD_FIRMWARE_UPDATE__
    bool fw_update = fwu_active;        // firmware update owns SPI1 and the SD card, refuse all commands
    refuse |= fw_update;
#endif
    if (!refuse && !(cmd_flag & CMD_WAIT_MUTEX))
      shell_direct_cmd = true;
    chSysUnlock();
    if (refuse) {
#ifdef __SD_FIRMWARE_UPDATE__
      if (fw_update)
        shell_printf("firmware update active" VNA_SHELL_NEWLINE_STR VNA_SHELL_PROMPT_STR);
      else
#endif
      shell_printf("usb disk mode active" VNA_SHELL_NEWLINE_STR VNA_SHELL_PROMPT_STR);
      return;
    }
#endif
    // The sweep thread stays in an open keypad until it closes: answer at once instead of a 20 s timeout.
    // A CMD_RUN_IN_UI command (capture) runs there in shell_run_pending().
    if ((cmd_flag & (CMD_WAIT_MUTEX | CMD_RUN_IN_UI)) == CMD_WAIT_MUTEX && keypad_open) {
      shell_printf("keypad active" VNA_SHELL_NEWLINE_STR VNA_SHELL_PROMPT_STR);
      return;
    }
    if (cmd_flag & CMD_WAIT_MUTEX) {
      chSysLock();
      bulk_failed = false;
      shell_function_flags = cmd_flag;
      shell_function = scp->sc_function;
#ifdef __SIGINT__
      // Repeated screen reads must not starve the Hunt meter or recording.
      // Keep very slow manual filters interruptible.
      if (scp->sc_function != cmd_capture ||
          (!(sigint_rec || sigint_walk_active()) || actual_rbw_x10 < 30))
#endif
        operation_requested|=OP_CONSOLE;
      chSysUnlock();
      // Wait execute command in sweep thread
      if (!abort_enabled && shell_function != 0){
        int timeout_count = 0;
        msg_t result;
        do {
          chSysLock();                          // S-class call, must run locked
          if (shell_function)
            result = osalThreadEnqueueTimeoutS(&shell_thread, MS2ST(5000));  // 5 second timeout
          else
            result = MSG_OK;
          chSysUnlock();
          if (result == MSG_TIMEOUT) {
            timeout_count++;
            if (timeout_count > 3) {
              shell_printf("Command timeout\r\n");
              chSysLock();
              shell_function = 0;  // clear stuck command
              chSysUnlock();
              break;
            }
          }
        } while (shell_function);
      }
    } else {
      operation_requested = false; // otherwise commands  will be aborted
      scp->sc_function(shell_nargs - 1, &shell_args[1]);
      shell_printf(VNA_SHELL_PROMPT_STR);
#ifdef __USE_USB_MSC__
      if (dirty && !msc_disk_mode) {
#else
      if (dirty) {
#endif
        chSysLock();
        operation_requested |= OP_CONSOLE;  // ensure output is updated: stop the sweep, not a lever event
        chSysUnlock();
        if (MODE_OUTPUT(setting.mode))
          draw_menu();    // update screen if in output mode and dirty
        else
          redraw_request |= REDRAW_CAL_STATUS | REDRAW_AREA | REDRAW_FREQUENCY;
      }
#ifdef __USE_USB_MSC__
      shell_direct_cmd = false;     // after draw_menu(), which uses SPI1
#endif
    }
    return;
  }
  shell_printf("%s?" VNA_SHELL_NEWLINE_STR, shell_args[0]);
  shell_printf(VNA_SHELL_PROMPT_STR);
}

void shell_executeCMDLine(char *line) {
  // Disable shell output (not allow shell_printf write, but not block other output!!)
  shell_stream = NULL;
  const VNAShellCommand *scp = VNAShell_parceLine(line);
  if (scp && (scp->flags & CMD_RUN_IN_LOAD))
    scp->sc_function(shell_nargs - 1, &shell_args[1]);
  PREPARE_STREAM;
}

#ifdef __SD_CARD_LOAD__
#ifndef __USE_SD_CARD__
#error "Need enable SD card support __USE_SD_CARD__ in nanovna.h, for use ENABLE_SD_CARD_CMD"
#endif
void sd_card_load_config(char *filename){
  // Mount card
  if (f_mount(fs_volume, "", 1) != FR_OK)
    return;

  if (f_open(fs_file, filename, FA_OPEN_EXISTING | FA_READ) != FR_OK)
    return;
  // Reset IO stream
  shell_stream = NULL;
  char *buf = (char *)spi_buffer;
  UINT size = 0;

  uint16_t j = 0, i;
  while (f_read(fs_file, buf, 512, &size) == FR_OK && size > 0){
    i = 0;
    while (i < size) {
      uint8_t c = buf[i++];
      // New line (Enter)
      if (c == '\r') {
//        shell_line[j  ] = '\r';
//        shell_line[j+1] = '\n';
//        shell_line[j+2] = 0;
//        shell_printf(shell_line);
        shell_line[j] = 0; j = 0;
        const VNAShellCommand *scp = VNAShell_parceLine(shell_line);
        if (scp && (scp->flags&CMD_RUN_IN_LOAD))
          scp->sc_function(shell_nargs - 1, &shell_args[1]);
        continue;
      }
      // Others (skip)
      if (c < 0x20) continue;
      // Store
      if (j < VNA_SHELL_MAX_LENGTH - 1)
        shell_line[j++] = (char)c;
    }
  }
  f_close(fs_file);
  // Prepare I/O for shell_stream
  PREPARE_STREAM;
  return;
}
#endif

#ifdef VNA_SHELL_THREAD
static THD_WORKING_AREA(waThread2, /* cmd_* max stack size + alpha */450);
THD_FUNCTION(myshellThread, p)
{
  (void)p;
  chRegSetThreadName("shell");
  shell_printf(VNA_SHELL_NEWLINE_STR"tinySA Shell"VNA_SHELL_NEWLINE_STR);
  shell_printf(VNA_SHELL_PROMPT_STR);
  while (true) {
    if (VNAShell_readLine(shell_line, VNA_SHELL_MAX_LENGTH))
      VNAShell_executeLine(shell_line);
    else // Putting a delay in order to avoid an endless loop trying to read an unavailable stream.
      osalThreadSleepMilliseconds(100);
  }
}
#endif

#pragma GCC pop_options

#ifdef __PWM__
static PWMConfig pwmcfg = {
  400000,                                    /* 400kHz PWM clock frequency.   */
  100,                                      /* Initial PWM frequency is 4kHz  */
  NULL,
  {
   {PWM_OUTPUT_DISABLED, NULL},
   {PWM_OUTPUT_ACTIVE_HIGH, NULL},
   {PWM_OUTPUT_DISABLED, NULL},
   {PWM_OUTPUT_DISABLED, NULL}
  },
  0,
  0
};

#define PWM_TIMER   PWMD3
#define PWM_CHANNEL 1           // Channel 2
void pwm_init(void) {
  palSetPadMode(GPIOA, 4, PAL_MODE_ALTERNATE(2)); // PA4 Time 3 channel 2
//  pwmStart(&PWM_TIMER, &pwmcfg);
//  pwmEnableChannel(&PWM_TIMER, PWM_CHANNEL, PWM_PERCENTAGE_TO_WIDTH(&PWM_TIMER, 5000));
//  pwmEnableChannelNotification(&PWM_TIMER, PWM_CHANNEL);
}

void pwm_start(int f)
{
  pwmcfg.frequency = f*100;
  pwmStart(&PWM_TIMER, &pwmcfg);
//  pwmChangePeriod(&PWM_TIMER, f);
  pwmEnableChannel(&PWM_TIMER, PWM_CHANNEL, PWM_PERCENTAGE_TO_WIDTH(&PWM_TIMER, 5000));
}

void pwm_stop(void)
{
  pwmDisableChannel(&PWM_TIMER, PWM_CHANNEL);
}


static uint16_t audio_mode = A_DAC;

void set_audio_mode(uint16_t new_mode)
{
  if (new_mode == audio_mode)
    return;
  if (new_mode == A_PWM) {
    DAC->CR&= ~DAC_CR_EN1; // Disable DAC CH1
    pwm_init();
  } else {
    palSetPadMode(GPIOA, 4, PAL_MODE_INPUT);        // Back to DAC mode
    DAC->CR|= DAC_CR_EN1 | DAC_CR_EN2; // Use DAC: CH1 and CH2
  }
  audio_mode = new_mode;
}
#endif

static const GPTConfig gpt4cfg = {
  8000000, // 8 MHz timer clock.
  NULL, // No callback
  0, 0
};

#ifdef TINYSA4
#define DELAY_TIMER GPTD4
#else
#define DELAY_TIMER GPTD14
#endif

void my_microsecond_delay(int t)
{
  while (t >= 0x1000) { // 16 bit timer
    gptPolledDelay(&DELAY_TIMER, 0x1000<<3); // t us delay
    t -= 0x1000;
  }
  if (t>1) gptPolledDelay(&DELAY_TIMER, t<<3); // t us delay
}

void my_veryfast_delay(int t) // In 8MHz ticks
{
  while (t >= 0x1000) { // 16 bit timer
    gptPolledDelay(&DELAY_TIMER, 0x1000); // t us delay
    t -= 0x1000;
  }
  if (t>1) gptPolledDelay(&DELAY_TIMER, t); // t us delay
}

/* Main thread stack size defined in makefile USE_PROCESS_STACKSIZE = 0x200
 * Profile stack usage (enable threads command by def ENABLE_THREADS_COMMAND) show:
 *Stack maximum usage = 472 bytes (need test more and run all commands), free stack = 40 bytes
 */
static void dac_init(void){
  rccEnableDAC1(false); // Enable DAC1
}

#ifdef TINYSA4__
#undef PULSE
#define PULSE {   palClearPad(GPIOB, 14); my_microsecond_delay(2); palSetPad(GPIOB, 14); }
#else
#undef PULSE
#define PULSE
#endif

#ifdef TINYSA4
void set_freq_boundaries(void) {
  if (max2871) {    // must all be harmonics of 30MHz
    MAX_LO_FREQ         = 6300000000ULL + config.overclock;
    MAX_ABOVE_IF_FREQ   = 4470000000ULL + config.overclock;         // Range to use for below IF
    MIN_BELOW_IF_FREQ   = 2430000000ULL + config.overclock;         // Range to use for below IF
  } else {
    MAX_LO_FREQ         = 4350000000ULL + config.overclock;
    MAX_ABOVE_IF_FREQ   = 3030000000ULL + config.overclock;           // Range to use for below IF
    MIN_BELOW_IF_FREQ   = 2430000000ULL + config.overclock;           // Range to use for below IF
  }
  set_jump_freq( MAX_ABOVE_IF_FREQ, MIN_BELOW_IF_FREQ, (config.harmonic_start?config.harmonic_start:ULTRA_MAX_FREQ)); // Harmonic must be last
}
#endif

#ifdef TINYSA4
__attribute__((noinline,used,externally_visible)) void factory_hardware(unsigned id, bool plus)
{
  if (plus) {
    ULTRA_THRESHOLD = 800000000ULL;
    NORMAL_MAX_FREQ = 900000000ULL;
    config.frequency_IF1 = DEFAULT_IF_PLUS;
  } else {
    ULTRA_THRESHOLD = 700000000ULL;
    NORMAL_MAX_FREQ = 800000000ULL;
    config.frequency_IF1 = DEFAULT_IF;
  }
  max2871 = id >= 100;
  if (max2871) {
    load_factory_grid(v5_2_correction_frequency, v5_2_db);
    config.harmonic_level_offset = 0;
    config.harmonic_lna_level_offset = 0;
    ULTRA_MAX_FREQ      = 6300000000 + config.frequency_IF1;
  } else {
    if (plus) {
      load_factory_grid(v4_6_correction_frequency, v4_6_db);
      config.harmonic_level_offset = 0;
      config.harmonic_lna_level_offset = 0;
      config.low_level_output_offset = 1;
    }
    ULTRA_MAX_FREQ = 4350000000 + config.frequency_IF1;
    config.direct_start =  config.frequency_IF1 - 10000000;
    config.direct_stop =  config.frequency_IF1 + 10000000;
  }
}
#endif

int main(void)
{
#ifdef TINYSA4
  factory_defaults();
#endif
  halInit();
  /*
   *  Initiate 1/8 micro second timer
   */
  gptStart(&DELAY_TIMER, &gpt4cfg);
  gptPolledDelay(&DELAY_TIMER, 80); // 10 us delay

  PULSE
  chSysInit();
  PULSE
 /*
  * Initialize RTC library (not used ChibiOS RTC module)
  */
  #ifdef __USE_RTC__
    rtc_init();
  #endif
  PULSE

  //palSetPadMode(GPIOB, 8, PAL_MODE_ALTERNATE(1) | PAL_STM32_OTYPE_OPENDRAIN);
  //palSetPadMode(GPIOB, 9, PAL_MODE_ALTERNATE(1) | PAL_STM32_OTYPE_OPENDRAIN);
#ifdef __VNA__
  i2cStart(&I2CD1, &i2ccfg);
  si5351_init();
#endif

#ifdef TINYSA3
  has_esd = ((palReadPort(GPIOB) & (1<<12)) ? false : true );
  bool has_new_switch = ((palReadPort(GPIOA) & (1<<5)) ? false : true ) || ((palReadPort(GPIOB) & (1<<12)) ? false : true );
#endif


#ifdef __SI4432__
 /*
  * Powercycle the RF part to reset SI4432
  */

#if 0
  palClearPad(GPIOB, GPIOA_RF_PWR);
  chThdSleepMilliseconds(200);
#endif
  palSetPad(GPIOB, GPIO_RF_PWR);
  chThdSleepMilliseconds(500);
#endif

#if 0
  palSetPadMode(GPIOA, 9, PAL_MODE_INPUT_ANALOG);
  palSetPadMode(GPIOA, 10, PAL_MODE_OUTPUT_PUSHPULL);
  int s;

  adc_stop();

  // drive high to low on Y line (coordinates from left to right)
  palSetPad(GPIOB, GPIOB_YN);
  palClearPad(GPIOA, GPIOA_YP);
  // Set Y line as output
  palSetPadMode(GPIOB, GPIOB_YN, PAL_MODE_OUTPUT_PUSHPULL);
  palSetPadMode(GPIOA, GPIOA_YP, PAL_MODE_OUTPUT_PUSHPULL);
  // Set X line as input
  palSetPadMode(GPIOB, GPIOB_XN, PAL_MODE_INPUT);        // Hi-z mode
  palSetPadMode(GPIOA, GPIOA_XP, PAL_MODE_INPUT_ANALOG); // <- ADC_TOUCH_X channel


  while (1) {
//      palSetPad(GPIOA, 10);
//      shell_printf("%d\n\r", adc_single_read(ADC_CHSELR_CHSEL9));
//      palClearPad(GPIOA, 10);
      shell_printf("%d\n\r", adc_single_read(ADC_TOUCH_X));
  }
#endif

  spi_init();
  PULSE

//#ifdef __PWM__
//  pwm_init();
//  pwm_start(2000);
//  pwm_stop();
//#endif
  /*
   * Set LCD display brightness (use DAC2 for control)
   * Starting DAC1 driver, setting up the output pin as analog as suggested by the Reference Manual.
   */
  dac_init();
  adc_init();
  PULSE
  DAC->CR|= DAC_CR_EN1 | DAC_CR_EN2; // Use DAC: CH1 and CH2
  DAC->DHR12R1 = 0;                  // Setup DAC: CH1 value

  /*
 * SPI LCD Initialize
 */
#ifdef TINYSA4
  (void) get_hw_version_text();     // This sets the hwid, must be before ili9341_init;
#endif
  ili9341_init();
  PULSE
  // Wait for the saved mode before lighting the panel in the field build.
  #if defined(__LCD_BRIGHTNESS__) && !defined(__SIGINT__)
    // Backlight on only now the screen is cleared: a panel in reset or before its init
    // shows white (the ZS405 panel, ZS406/ZS407 stay black)
    lcd_setBrightness(DEFAULT_BRIGHTNESS);
  #endif

#ifdef TINYSA4
  ili9341_set_foreground(LCD_FG_COLOR);
  PULSE
  ili9341_drawstring_7x13("Starting...", 0, 0);
  PULSE
#ifdef __DISABLE_HOT_INSERT__
  sd_card_inserted_at_boot = SD_Inserted();
#endif
#ifdef __SIGINT__
  PE4302_init();
  PE4302_Write_Byte(60);  // Protect bypass before SD or radio startup can block.
#endif
  disk_initialize(0);
  SI4463_init_rx();             // Needed bacause calldata recall may change SI4463 parameters
  PULSE
//  SD_PowerOn();
#endif


/*
 *  Initiate 1 micro second timer
 */
 gptStart(&DELAY_TIMER, &gpt4cfg);
 gptPolledDelay(&DELAY_TIMER, 80); // 10 us delay

/* restore config */
#ifdef TINYSA3
  if (has_new_switch)
    config.switch_offset = -5.0;
#endif
  int reset_state = btn_side();
#ifdef TINYSA4
  factory_hardware(hwid,hw_if);
  set_freq_boundaries();
#endif
  if (!reset_state) {
    if(config_recall()) {
      clear_backup();
    }
  }
#ifdef TINYSA4
  set_freq_boundaries();        // In case harmonic_start was set
#endif
#ifdef __SIGINT__
  // The field menus no longer expose legacy serial or file format choices.
  config._mode = (config._mode & ~_MODE_CONNECTION_MASK) | _MODE_USB | _MODE_AUTO_FILENAME | _MODE_MHZ_CSV;
#endif
  config.cor_am = 0;        // Should be removed from config
  config.cor_nfm = 0;
  config.cor_wfm = 0;
  ili9341_flip(config.flip);
#ifdef __SIGINT__
  sigint_boot_logo(true);
  // Restoring presets and the sweep grid can paint the waterfall. Keep the
  // logo intact until the UI thread chooses its first screen.
  sigint_booting = true;
#endif

  if (reset_state || caldata_recall(0) == -1) {
    load_LCD_properties();
  }
#ifdef __ULTRA__
  else
    ultra_start = (config.ultra_start == ULTRA_AUTO ? ULTRA_THRESHOLD : config.ultra_start);
#endif


/*
 * Init Shell console connection data (after load config for settings)
 */

  shell_init_connection();

  set_sweep_points(POINTS_COUNT);

  #ifdef __AUDIO__
/*
 * I2S Initialize
 */
  tlv320aic3204_init();
  i2sInit();
  i2sObjectInit(&I2SD2);
  i2sStart(&I2SD2, &i2sconfig);
  i2sStartExchange(&I2SD2);
#endif

  setup_sa();
//  if (setting.mode != -1) {
//    menu_mode_cb(setting.mode,0);
//  }
#ifdef __SIGINT__
  sigint_boot_logo_hold();          // keep the logo up for at least 1.5 s
#else
  redraw_frame();
#endif
#ifdef TINYSA3
  set_mode(M_HIGH);
  set_sweep_frequency(ST_STOP, (freq_t) 30000000);
  sweep(false);
  osalThreadSleepMilliseconds(100);

  set_mode(M_LOW);
  set_sweep_frequency(ST_STOP, (freq_t) 4000000);
  sweep(false);
#endif
#ifdef __WATCHDOG__
  static const WDGConfig scan_wdgcfg = {
    STM32_IWDG_PR_256,
    STM32_IWDG_RL(1 * (40000 / 256)), /* 1 second */
    STM32_IWDG_WIN_DISABLED
  };
  wdgInit();
  wdgStart(&WDGD1, &scan_wdgcfg);
#endif
  if (reset_state|| (caldata_recall(0) == -1)) {
    load_LCD_properties();
  }
  ui_mode_normal();
  if ((!reset_state) && !(config._mode & _MODE_DONT_SAVE_STATE) ) {
    backup_t b;
    uint32_t *f = &backup;
    uint32_t *t = (uint32_t *)&b;
    int i = USED_BACKUP_SIZE;
    while (i--)
      *t++ = *f++;
    uint8_t *c = (uint8_t *)&b;
    int ci = sizeof(backup_t)-1;
    uint8_t checksum = 0x55;
    while (ci--) {
      checksum ^= *c++;
    }
    if (b.data.checksum == checksum) {
#ifdef TINYSA4       // Set mode not working reliably
#ifdef __SIGINT__
      if (b.data.mode == M_GENLOW || b.data.mode == M_GENHIGH)
        b.data.mode = M_LOW;           // receive-only: never wake up transmitting
#endif
      set_mode(b.data.mode);
      switch (b.data.mode) {
      case M_LOW:
      case M_HIGH:
        break;
      case M_GENLOW:
        menu_push_submenu(menu_mode);
        menu_push_submenu(menu_lowoutputmode);
        break;
      case M_GENHIGH:
        menu_push_submenu(menu_mode);
        menu_push_submenu(menu_highoutputmode);
        break;
      }
      set_harmonic(b.data.harmonic);
#endif
      set_external_gain(b.data.external_gain/2);
      if (b.data.frequency0 != 0 || b.data.frequency1 != 0) {
        if (b.data.mode <= M_HIGH){
          set_sweep_frequency(ST_START, b.data.frequency0);
          set_sweep_frequency(ST_STOP, b.data.frequency1);
        } else {
          set_sweep_frequency(ST_CW, (b.data.frequency0 + b.data.frequency1)/2);
          set_sweep_frequency(ST_SPAN, (b.data.frequency1 - b.data.frequency0));
          ui_mode_menu();
        }
        if (b.data.attenuation == 0) {
          set_auto_attenuation();
        } else {
          set_attenuation((b.data.attenuation - 1)/2.0);
        }
        if (b.data.reflevel == 0) {
          set_auto_reflevel(true);
        } else {
          set_auto_reflevel(false);
          user_set_reflevel((float)(b.data.reflevel-140));
        }
        if (b.data.RBW == 0) {
          setting.rbw_x10 = 0;
        } else {
          set_RBW(force_rbw(b.data.RBW-1));
        }
      }
    }
  }
  set_refer_output(-1);
#ifdef __SIGINT__
  field_input(setting.auto_attenuation);  // After preset and backup recall, before the first sweep.
  // Waterfall is the default view at every power-on (unless the big-number meter is in use).
  if (setting.waterfall == W_OFF && !setting.level_meter)
    setting.waterfall = W_BIG;
  set_level_meter_or_waterfall();
#endif
  //  ui_mode_menu();       // Show menu when autostarting mode

  /*
   * Set LCD display brightness (use DAC2 for control)
   * Starting DAC1 driver, setting up the output pin as analog as suggested by the Reference Manual.
   */
#ifdef  __LCD_BRIGHTNESS__
#ifndef __SIGINT__
    lcd_setBrightness(config._brightness);
#endif
  #else
    DAC->DHR12R2 = config.dac_value; // Setup DAC: CH2 value
  #endif

#ifdef __SIGINT__
  // The logo already applied the saved orientation, palette and brightness.
#ifdef __SIGINT_NO_LAB__
  if (setting.step_delay_mode>SD_FAST) set_step_delay(SD_NORMAL);
  setting.fast_speedup=setting.faster_speedup=0;
#endif
  sigint_booting = false;
#endif
  chThdCreateStatic(waThread1, sizeof(waThread1), NORMALPRIO-1, Thread1, NULL);


 // toggle_debug_avoid();

  while (1) {
//    if (SDU1.config->usbp->state == USB_ACTIVE) {
    if (shell_check_connect()) {
#ifdef VNA_SHELL_THREAD
#if CH_CFG_USE_WAITEXIT == FALSE
#error "VNA_SHELL_THREAD use chThdWait, need enable CH_CFG_USE_WAITEXIT in chconf.h"
#endif
      thread_t *shelltp = chThdCreateStatic(waThread2, sizeof(waThread2),
                                            NORMALPRIO + 1,
                                            myshellThread, NULL);
      chThdWait(shelltp);
#else
      shell_printf(VNA_SHELL_NEWLINE_STR"tinySA Shell"VNA_SHELL_NEWLINE_STR);
      shell_printf(VNA_SHELL_PROMPT_STR);
      do {
        if (VNAShell_readLine(shell_line, VNA_SHELL_MAX_LENGTH))
          VNAShell_executeLine(shell_line);
        else
          chThdSleepMilliseconds(200);
//      } while (SDU1.config->usbp->state == USB_ACTIVE);
      } while (shell_check_connect());
#endif
    }
    chThdSleepMilliseconds(1000);
  }
}

/* The prototype shows it is a naked function - in effect this is just an
assembly function. */
void HardFault_Handler(void);

void hard_fault_handler_c(uint32_t *sp) __attribute__((naked));


void HardFault_Handler(void)
{
  uint32_t *sp;
  //__asm volatile ("mrs %0, msp \n\t": "=r" (sp) );
  __asm volatile("mrs %0, psp \n\t" : "=r"(sp));
  hard_fault_handler_c(sp);
}

void hard_fault_handler_c(uint32_t *sp)
{
#ifdef TINYSA4
  uint32_t r0  = sp[0];
  uint32_t r1  = sp[1];
  uint32_t r2  = sp[2];
  uint32_t r3  = sp[3];
  register uint32_t  r4 __asm("r4");
  register uint32_t  r5 __asm("r5");
  register uint32_t  r6 __asm("r6");
  register uint32_t  r7 __asm("r7");
  register uint32_t  r8 __asm("r8");
  register uint32_t  r9 __asm("r9");
  register uint32_t r10 __asm("r10");
  register uint32_t r11 __asm("r11");
  uint32_t r12 = sp[4];
  uint32_t lr  = sp[5];
  uint32_t pc  = sp[6];
  uint32_t psr = sp[7];
  int y = 0;
  int x = OFFSETX + 1;
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_set_foreground(LCD_FG_COLOR);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "SP  0x%08x",  (uint32_t)sp);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R0  0x%08x",  r0);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R1  0x%08x",  r1);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R2  0x%08x",  r2);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R3  0x%08x",  r3);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R4  0x%08x",  r4);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R5  0x%08x",  r5);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R6  0x%08x",  r6);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R7  0x%08x",  r7);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R8  0x%08x",  r8);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R9  0x%08x",  r9);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R10 0x%08x", r10);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R11 0x%08x", r11);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "R12 0x%08x", r12);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "LR  0x%08x",  lr);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "PC  0x%08x",  pc);
  lcd_printf(x, y+=FONT_STR_HEIGHT, "PSR 0x%08x", psr);
#ifdef ENABLE_THREADS_COMMAND
  thread_t *tp;
  tp = chRegFirstThread();
  do {
    uint32_t max_stack_use = 0U;
#if (CH_DBG_ENABLE_STACK_CHECK == TRUE) || (CH_CFG_USE_DYNAMIC == TRUE)
    uint32_t stklimit = (uint32_t)tp->wabase;
#if CH_DBG_FILL_THREADS == TRUE
    uint8_t *p = (uint8_t *)tp->wabase; while(p[max_stack_use]==CH_DBG_STACK_FILL_VALUE) max_stack_use++;
#endif
#else
    uint32_t stklimit = 0U;
#endif
    lcd_printf(x, y+=FONT_STR_HEIGHT, "%08x|%08x|%08x|%08x|%4u|%4u|%9s|%12s",
             stklimit, (uint32_t)tp->ctx.sp, max_stack_use, (uint32_t)tp,
             (uint32_t)tp->refs - 1, (uint32_t)tp->prio, states[tp->state],
             tp->name == NULL ? "" : tp->name);
    tp = chRegNextThread(tp);
  } while (tp != NULL);
#endif
  shell_printf("===================================\r\n");
#else
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_drawstring("FATAL ERROR", OFFSETX, 120);
   (void)sp;
#endif
  while (true) {
  }
}



