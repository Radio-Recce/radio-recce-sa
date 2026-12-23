/* Copyright (c) 2014-2015, TAKAHASHI Tomohiro (TTRFTECH) edy555@gmail.com
 * Copyright (c) 2020-2022, Erik Kaashoek
 * All rights reserved.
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
#include "chprintf.h"
#include "nanovna.h"
#include "usbcfg.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#pragma GCC push_options
#pragma GCC optimize ("Os")

uistat_t uistat = {
 current_trace: 0,
 lever_mode: LM_MARKER,
 marker_delta: FALSE,
 marker_noise: FALSE,
 marker_tracking : FALSE,
 auto_center_marker : FALSE,
 text : "",
};

#define NO_EVENT                    0
#define EVT_BUTTON_SINGLE_CLICK     0x01
#define EVT_BUTTON_DOUBLE_CLICK     0x02
#define EVT_BUTTON_DOWN_LONG        0x04
#define EVT_BUTTON_CLICK_RELEASE    0x08
#define EVT_UP                      0x10
#define EVT_DOWN                    0x20
#define EVT_REPEAT                  0x40

#define BUTTON_DOWN_LONG_TICKS      MS2ST(500)   // 500ms
#define BUTTON_DOUBLE_TICKS         MS2ST(250)   // 250ms
#define BUTTON_REPEAT_TICKS         MS2ST( 40)   //  40ms
#define BUTTON_DEBOUNCE_TICKS       MS2ST(  2)   //   2ms

/* lever switch assignment */
#define BIT_UP1     3
#define BIT_PUSH    2
#define BIT_DOWN1   1

#define READ_PORT() palReadPort(GPIOA)
#define BUTTON_MASK 0b1110

static uint16_t last_button = 0b0000;
static uint32_t last_button_down_ticks;
static uint32_t last_button_repeat_ticks;

#define MENU_USE_AUTOHEIGHT
#ifdef MENU_USE_AUTOHEIGHT
static uint16_t menu_button_height = LCD_LAND_HEIGHT/MENU_BUTTON_MIN-1;   // recomputed per menu
#endif

volatile uint8_t operation_requested = OP_NONE;
volatile uint8_t break_execute = false;
volatile uint8_t abort_enabled = false;

int8_t previous_marker = MARKER_INVALID;

enum {
  UI_NORMAL, UI_MENU, UI_KEYPAD,
#ifdef __SD_FILE_BROWSER__
  UI_BROWSER,
#endif
  UI_SURVEY, UI_END
};

#define NUMINPUT_LEN 12
#ifdef FF_USE_LFN
#define TXTINPUT_LEN (FF_MAX_LFN - 5)
#else
#define TXTINPUT_LEN (8)
#endif

#if NUMINPUT_LEN + 2 > TXTINPUT_LEN + 1
char    kp_buf[NUMINPUT_LEN+2];  // !!!!!! WARNING size must be + 2 from NUMINPUT_LEN or TXTINPUT_LEN + 1
#else
char    kp_buf[TXTINPUT_LEN+1];  // !!!!!! WARNING size must be + 2 from NUMINPUT_LEN or TXTINPUT_LEN + 1
#endif

void ui_set_keypad_text(const char *text)
{
  plot_printf(kp_buf, sizeof(kp_buf), "%s", text);
}

// Set when kp_buf holds a default that the next keypad must start with instead
// of an empty buffer, so a single ENTER accepts it unchanged
static bool keypad_text_preset = false;

// Set while handling a keypad key that was held down longer than a short tap
static bool keypad_long_press = false;

#if defined(__SD_FILE_BROWSER__) || defined(TINYSA4)
// Preset the keypad input with the first len characters of text
static void ui_preset_keypad_text(const char *text, int len)
{
  if (len > (int)sizeof(kp_buf) - 1)
    len = sizeof(kp_buf) - 1;
  memcpy(kp_buf, text, len);
  kp_buf[len] = 0;
  keypad_text_preset = true;
}
#endif

static uint8_t ui_mode = UI_NORMAL;
static uint8_t keypad_mode;
static char   *kp_help_text = NULL;
uint8_t menu_current_level = 0;
static int  selection = 0;
static const uint8_t slider_bitmap[]=
{
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b01111100),
  _BMP8(0b00111000),
  _BMP8(0b00010000)
};

// Button definition (used in MT_ADV_CALLBACK for custom)
#define BUTTON_ICON_NONE            -1
#define BUTTON_ICON_NOCHECK          0
#define BUTTON_ICON_CHECK            1
#define BUTTON_ICON_CHECK_AUTO       2
#define BUTTON_ICON_CHECK_MANUAL     3
#define BUTTON_ICON_GROUP            4
#define BUTTON_ICON_GROUP_CHECKED    5

#define CHECK_ICON(S) ((S) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK)
#define GROUP_ICON(S) ((S) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP)
#define AUTO_ICON(S)  (S>=2?BUTTON_ICON_CHECK_AUTO:S)            // Depends on order of ICONs!!!!!

#define BUTTON_BORDER_NONE           0x00
#define BUTTON_BORDER_WIDTH_MASK     0x07
#define BUTTON_BORDER_NO_FILL        0x08

// Define mask for draw border (if 1 use light color, if 0 dark)
#define BUTTON_BORDER_TYPE_MASK      0xF0
#define BUTTON_BORDER_TOP            0x10
#define BUTTON_BORDER_BOTTOM         0x20
#define BUTTON_BORDER_LEFT           0x40
#define BUTTON_BORDER_RIGHT          0x80

#define BUTTON_BORDER_FLAT           0x00
#define BUTTON_BORDER_RISE           (BUTTON_BORDER_TOP|BUTTON_BORDER_RIGHT)
#define BUTTON_BORDER_FALLING        (BUTTON_BORDER_BOTTOM|BUTTON_BORDER_LEFT)

// Touch screen
#define EVT_TOUCH_NONE     0
#define EVT_TOUCH_DOWN     1
#define EVT_TOUCH_PRESSED  2
#define EVT_TOUCH_RELEASED 3

#define TOUCH_INTERRUPT_ENABLED   1
static uint8_t touch_status_flag = 0;
static int8_t last_touch_status = EVT_TOUCH_NONE;
static int16_t last_touch_x;
static int16_t last_touch_y;

#define KP_CONTINUE 0
#define KP_DONE 1
#define KP_CANCEL 2

static void ui_mode_keypad(int _keypad_mode);
// static void draw_menu(void);
static void leave_ui_mode(void);
static void erase_menu_buttons(void);
static void ui_process_keypad(void);
static void choose_active_marker(void);
static void menu_move_back(bool leave_ui);
static void draw_button(uint16_t x, uint16_t y, uint16_t w, uint16_t h, ui_button_t *b);
//static const menuitem_t menu_marker_type[];

//#ifdef __USE_SD_CARD__
//svoid save_csv(uint8_t mask);
//#endif

#if defined(__UI_OFF__) || defined(__USE_USB_MSC__)
// Redraw the screen after a full screen message: frame, grid and an open menu (output modes)
static void redraw_ui(void)
{
  redraw_frame();
  request_to_redraw_grid();
  if (ui_mode != UI_NORMAL)
    draw_menu();
}
#endif

#ifdef __UI_OFF__
bool ui_off = false;
volatile bool ui_on_notice = false;     // the UI is back: "ui on" starts the next console reply

// A centered line of the ui off screen: 0 the message, 1 the text of ui off "text"
static void ui_off_line(const char *s, int line)
{
  int w = 0;
  for (const char *p = s; *p; p++)
    w += wFONT_GET_WIDTH(*p);
  ili9341_drawstring_10x14(s, (LCD_WIDTH - w)/2, (LCD_HEIGHT - wFONT_GET_HEIGHT)/2 + line*2*wFONT_STR_HEIGHT);
}

// ui off: the screen shows a message and the console never waits for the screen. A touch or
// the jog (ui_process), ui on, a command that needs the user (CMD_UI_ON), USB DISK mode or a
// lost connection give the UI back.
void set_ui(bool on)
{
  if (on == !ui_off)                    // no change
    return;
  if (on) {
    ui_off = false;
    ui_on_notice = true;                // cleared by "ui on" and a lost connection: no need to tell
    redraw_ui();
    return;
  }
#ifdef __SD_FILE_BROWSER__
  if (ui_mode == UI_BROWSER)            // set_ui(true) can not redraw the browser
    ui_mode_normal();
#endif
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  ui_off_line("Remote only mode. Touch screen to enable UI", 0);
  ui_off = true;
}

// ui off "text": the ui off screen with a line under the message, also when the UI is off
// already, e.g. to tell the TG from the SA in a tracking generator setup of two tinySA
void set_ui_text(char *text)
{
  int w = 0;
  for (char *p = text; *p; p++) {
    if ((uint8_t)*p > '~')              // not in the font
      *p = '?';
    w += wFONT_GET_WIDTH(*p);
    if (w > LCD_WIDTH) {                // only the characters that fit on the screen
      *p = 0;
      break;
    }
  }
  ui_off = false;                       // draw the screen again
  set_ui(false);
  ui_off_line(text, 1);
}
#endif

#ifdef __SIGINT__
bool sigint_booting;
static int16_t history_row = -1;
// The crosshair, file picker and SD restore cannot be open simultaneously.
typedef struct {
  uint32_t stamp;
  uint16_t ordinal;
  char name[FF_LFN_BUF+1];
} file_entry;
// Keep their temporary data out of the live survey, plot and calibration.
enum { BACKUP_HEAD = 2560 };
static union {
  struct { uint8_t row[LCD_WIDTH_MAX]; uint16_t col[LCD_WIDTH_MAX/2]; } crosshair;
  uint8_t restore_tail[sizeof(config_t)-BACKUP_HEAD];
  file_entry recent[20];
} field_scratch;
static bool jog_freq, axis_click;
static systime_t axis_time;
static int8_t quick = -1;
bool sigint_main_screen(void) { return !UI_OFF && ui_mode == UI_NORMAL; }
#endif
bool isFullScreenMode(void) {
  if (UI_OFF) return true;              // draw_all() and the sweep progress bar draw nothing
#ifdef __SIGINT__
  if (sigint_booting || history_row>=0 || quick>=0) return true;
  if (ui_mode == UI_MENU && !current_menu_is_form())
    return true;                        // tile menus own the whole screen; the sweep keeps running
#endif
#ifdef __SD_FILE_BROWSER__
  return ui_mode == UI_BROWSER;
#else
  return false;
#endif
}

int btn_side(void)
{
  uint16_t cur_button = READ_PORT() & BUTTON_MASK;
  if (cur_button & (1<<BIT_UP1) || cur_button & (1<<BIT_DOWN1))
    return true;
  return false;
}

static int btn_check(void)
{
  systime_t ticks;
  shell_run_pending(true);            // capture while a screen waits for the jog button
#ifdef __WATCHDOG__
  wdgReset(&WDGD1);
#endif
  // Debounce input
  while(TRUE){
    ticks = chVTGetSystemTimeX();
    if(ticks - last_button_down_ticks > BUTTON_DEBOUNCE_TICKS)
      break;
    chThdSleepMilliseconds(10);
  }
  int status = 0;
  uint16_t cur_button = READ_PORT() & BUTTON_MASK;
  // Detect only changed and pressed buttons
  uint16_t button_set = (last_button ^ cur_button) & cur_button;
  last_button_down_ticks = ticks;
  last_button = cur_button;

  if (button_set & (1<<BIT_PUSH))
    status |= EVT_BUTTON_SINGLE_CLICK;
  if (button_set & (1<<BIT_UP1))
    status |= (config.flip ? EVT_DOWN : EVT_UP);
  if (button_set & (1<<BIT_DOWN1))
    status |= (config.flip ? EVT_UP : EVT_DOWN);
  return status;
}

static int btn_wait_release(void)
{
  while (TRUE) {
#ifdef __WATCHDOG__
    wdgReset(&WDGD1);
#endif
    systime_t ticks = chVTGetSystemTimeX();
    systime_t dt = ticks - last_button_down_ticks;
    // Debounce input
//    if (dt < BUTTON_DEBOUNCE_TICKS){
//      chThdSleepMilliseconds(10);
//      continue;
//    }
    chThdSleepMilliseconds(1);
    uint16_t cur_button = READ_PORT() & BUTTON_MASK;
    uint16_t changed = last_button ^ cur_button;
    if (dt >= BUTTON_DOWN_LONG_TICKS && (cur_button & (1<<BIT_PUSH)))
      return EVT_BUTTON_DOWN_LONG;
    else if (changed & (1<<BIT_PUSH)) { // release
      last_button = cur_button;
      last_button_down_ticks = ticks;
      return EVT_BUTTON_SINGLE_CLICK;
    }
    if (changed) {
      // finished
      last_button = cur_button;
      last_button_down_ticks = ticks;
      return 0;
    }

    if (dt > BUTTON_DOWN_LONG_TICKS &&
      ticks - last_button_repeat_ticks > BUTTON_REPEAT_TICKS) {  // elapsed time, wrap safe
      int status = 0;
      if (cur_button & (1<<BIT_DOWN1))
        status |= (config.flip ? EVT_UP: EVT_DOWN) | EVT_REPEAT;
      if (cur_button & (1<<BIT_UP1))
        status |= (config.flip ? EVT_DOWN:EVT_UP) | EVT_REPEAT;
      last_button_repeat_ticks = ticks;
      return status;
    }
  }
}


#define SOFTWARE_TOUCH
//*******************************************************************************
// Software Touch module
//*******************************************************************************
#ifdef SOFTWARE_TOUCH
// ADC read count for measure X and Y (2^N count)
#define TOUCH_X_N 3
#define TOUCH_Y_N 4
static int
touch_measure_y(void)
{
  // drive low to high on X line (At this state after touch_prepare_sense)
//  palSetPadMode(GPIOB, GPIOB_XN, PAL_MODE_OUTPUT_PUSHPULL); //
//  palSetPadMode(GPIOA, GPIOA_XP, PAL_MODE_OUTPUT_PUSHPULL); //
  // drive low to high on X line (coordinates from top to bottom)
  palClearPad(GPIOB, GPIOB_XN);
//  palSetPad(GPIOA, GPIOA_XP);

  // open Y line (At this state after touch_prepare_sense)
//  palSetPadMode(GPIOB, GPIOB_YN, PAL_MODE_INPUT);        // Hi-z mode
  palSetPadMode(GPIOA, GPIOA_YP, PAL_MODE_INPUT_ANALOG);   // <- ADC_TOUCH_Y channel

//  chThdSleepMilliseconds(20);
  uint32_t v = 0, cnt = 1<<TOUCH_Y_N;
  do{v+=adc_single_read(ADC_TOUCH_Y);}while(--cnt);
  return v>>TOUCH_Y_N;
}

static int
touch_measure_x(void)
{
  // drive high to low on Y line (coordinates from left to right)
  palSetPad(GPIOB, GPIOB_YN);
  palClearPad(GPIOA, GPIOA_YP);
  // Set Y line as output
  palSetPadMode(GPIOB, GPIOB_YN, PAL_MODE_OUTPUT_PUSHPULL);
  palSetPadMode(GPIOA, GPIOA_YP, PAL_MODE_OUTPUT_PUSHPULL);
  // Set X line as input
  palSetPadMode(GPIOB, GPIOB_XN, PAL_MODE_INPUT);        // Hi-z mode
  palSetPadMode(GPIOA, GPIOA_XP, PAL_MODE_INPUT_ANALOG); // <- ADC_TOUCH_X channel

  uint32_t v = 0, cnt = 1<<TOUCH_X_N;
  do{v+=adc_single_read(ADC_TOUCH_X);}while(--cnt);
  return v>>TOUCH_X_N;
}
// Manually measure touch event
static inline int
touch_status(void)
{
#ifdef __WATCHDOG__
  wdgReset(&WDGD1);
#endif
  return adc_single_read(ADC_TOUCH_Y) > TOUCH_THRESHOLD;
}

static void
touch_prepare_sense(void)
{
  // Set Y line as input
  palSetPadMode(GPIOB, GPIOB_YN, PAL_MODE_INPUT);          // Hi-z mode
  palSetPadMode(GPIOA, GPIOA_YP, PAL_MODE_INPUT_PULLDOWN); // Use pull
  // drive high on X line (for touch sense on Y)
  palSetPad(GPIOB, GPIOB_XN);
  palSetPad(GPIOA, GPIOA_XP);
  // force high X line
  palSetPadMode(GPIOB, GPIOB_XN, PAL_MODE_OUTPUT_PUSHPULL);
  palSetPadMode(GPIOA, GPIOA_XP, PAL_MODE_OUTPUT_PUSHPULL);

//  chThdSleepMilliseconds(10); // Wait 10ms for denounce touch
}

static void
touch_start_watchdog(void)
{
  if (touch_status_flag&TOUCH_INTERRUPT_ENABLED) return;
  touch_status_flag^=TOUCH_INTERRUPT_ENABLED;
  adc_start_analog_watchdog();
#ifdef __REMOTE_DESKTOP__
  remote_mouse_down = 0;
#endif
}
static void
touch_stop_watchdog(void)
{
  if (!(touch_status_flag&TOUCH_INTERRUPT_ENABLED)) return;
  touch_status_flag^=TOUCH_INTERRUPT_ENABLED;
  adc_stop_analog_watchdog();
}

// Touch panel timer check (check press frequency 20Hz)
static const GPTConfig gpt3cfg = {
  20,     // 200Hz timer clock. 200/10 = 20Hz touch check
  NULL,   // Timer callback.
  0x0020, // CR2:MMS=02 to output TRGO
  0
};

//
// Touch init function init timer 3 trigger adc for check touch interrupt, and run measure
//
static void touch_init(void){
  // Prepare pin for measure touch event
  touch_prepare_sense();
  // Start touch interrupt, used timer_3 ADC check threshold:
#ifdef TINYSA4
  gptStart(&GPTD1, &gpt3cfg);         // Init timer 1
  gptStartContinuous(&GPTD1, 10);     // Start timer 1 vs timer 10 interval
#else
  gptStart(&GPTD3, &gpt3cfg);         // Init timer 3
  gptStartContinuous(&GPTD3, 10);     // Start timer 3 vs timer 10 interval
#endif
  touch_start_watchdog();             // Start ADC watchdog (measure by timer 3 interval and trigger interrupt if touch pressed)
}

// Main software touch function, should:
// set last_touch_x and last_touch_x
// return touch status
static int
touch_check(void)
{
  shell_run_pending(true);            // capture while a screen waits for a touch
#ifdef TINYSA4
  if (setting.lock_display)
    return EVT_TOUCH_NONE;
#endif
  touch_stop_watchdog();

  int stat = touch_status();
  if (stat) {
    int y = touch_measure_y();
    int x = touch_measure_x();
    touch_prepare_sense();
    if (touch_status())
    {
      last_touch_x = x;
      last_touch_y = y;
    }
#ifdef __REMOTE_DESKTOP__
    remote_mouse_down = 0;
  } else {
    uint8_t remote=remote_mouse_down;
    stat=remote==REMOTE_PRESS;
#ifdef __SIGINT__
    if (remote==REMOTE_TAP) {
      remote_mouse_down=REMOTE_RELEASE;
      stat=!last_touch_status; // A held press was already dispatched.
    }
#endif
#endif
  }
  if (stat != last_touch_status) {
    last_touch_status = stat;
    return stat ? EVT_TOUCH_PRESSED : EVT_TOUCH_RELEASED;
  }
  return stat ? EVT_TOUCH_DOWN : EVT_TOUCH_NONE;
}
//*******************************************************************************
// End Software Touch module
//*******************************************************************************
#endif // end SOFTWARE_TOUCH

void touch_set(int16_t x, int16_t y) {
  last_touch_x = x;
  last_touch_y = y;
}

void
touch_wait_release(void)
{
  while (touch_check() != EVT_TOUCH_NONE) {
    chThdSleepMilliseconds(20);
  }
}
#ifdef __SIGINT__
// Loss of the remote host ends the wait, but does not confirm the press.
static bool touch_confirmed(void)
{
  touch_wait_release();
  return remote_mouse_down != REMOTE_CANCEL;
}
#endif
#if 0
static inline void
touch_wait_pressed(void)
{
  while (touch_check() != EVT_TOUCH_PRESSED)
    ;
}
#endif

static inline void
touch_wait_released(void)
{
  while (touch_check() != EVT_TOUCH_RELEASED)
    ;
}


#if 0
void
touch_cal_exec(void)
{
  int x1, x2, y1, y2;
  int old_flip = config.flip;
  config.flip = 0;
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  ili9341_line(0, 0, 0, 32);
  ili9341_line(0, 0, 32, 0);
  ili9341_line(0, 0, 32, 32);
  ili9341_drawstring("TOUCH UPPER LEFT", 40, 40);
  touch_wait_released();
//  touch_wait_release();
  x1 = last_touch_x;
  y1 = last_touch_y;

  ili9341_clear_screen();
  ili9341_line(LCD_WIDTH-1, LCD_HEIGHT-1, LCD_WIDTH-1, LCD_HEIGHT-32);
  ili9341_line(LCD_WIDTH-1, LCD_HEIGHT-1, LCD_WIDTH-32, LCD_HEIGHT-1);
  ili9341_line(LCD_WIDTH-1, LCD_HEIGHT-1, LCD_WIDTH-32, LCD_HEIGHT-32);
  ili9341_drawstring("TOUCH LOWER RIGHT", LCD_WIDTH-17*(FONT_WIDTH)-30, LCD_HEIGHT-FONT_GET_HEIGHT-35);

  touch_wait_released();
 // touch_wait_release();
  x2 = last_touch_x;
  y2 = last_touch_y;

  config.touch_cal[0] = x1;
  config.touch_cal[1] = y1;
  config.touch_cal[2] = (x2 - x1) * 16 / LCD_WIDTH;
  config.touch_cal[3] = (y2 - y1) * 16 / LCD_HEIGHT;

  config.flip = old_flip;


  //redraw_all();
}

#else

#define CALIBRATION_OFFSET 16
#define TOUCH_MARK_W        9
#define TOUCH_MARK_H        9
#define TOUCH_MARK_X        4
#define TOUCH_MARK_Y        4
static const uint8_t touch_bitmap[]={
  _BMP16(0b0000100000000000),
  _BMP16(0b0100100100000000),
  _BMP16(0b0010101000000000),
  _BMP16(0b0000100000000000),
  _BMP16(0b1111011110000000),
  _BMP16(0b0000100000000000),
  _BMP16(0b0010101000000000),
  _BMP16(0b0100100100000000),
  _BMP16(0b0000100000000000),
};

static void getTouchPoint(uint16_t x, uint16_t y, const char *name, int16_t *data) {
  // Clear screen and ask for press
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  ili9341_blitBitmap(x, y, TOUCH_MARK_W, TOUCH_MARK_H, touch_bitmap);
  lcd_printf((LCD_WIDTH-18*FONT_WIDTH)/2, (LCD_HEIGHT-FONT_GET_HEIGHT)/2, "TOUCH %s *", name);
  // Wait release, and fill data
  touch_wait_released();
  data[0] = last_touch_x;
  data[1] = last_touch_y;
}

void
touch_cal_exec(void)
{
  const uint16_t x1 = CALIBRATION_OFFSET - TOUCH_MARK_X;
  const uint16_t y1 = CALIBRATION_OFFSET - TOUCH_MARK_Y;
  const uint16_t x2 = LCD_WIDTH  - 1 - CALIBRATION_OFFSET - TOUCH_MARK_X;
  const uint16_t y2 = LCD_HEIGHT - 1 - CALIBRATION_OFFSET - TOUCH_MARK_Y;
  uint16_t p1 = 0, p2 = 2;
  if (config.flip) {p1 = 2, p2 = 0;}
#ifdef __SIGINT__
  bool portrait = sigint_portrait;      // the calibration is always done in landscape
  if (portrait) sigint_orientation_set(false);
  const uint16_t lx2 = LCD_WIDTH  - 1 - CALIBRATION_OFFSET - TOUCH_MARK_X;
  const uint16_t ly2 = LCD_HEIGHT - 1 - CALIBRATION_OFFSET - TOUCH_MARK_Y;
  getTouchPoint(x1, y1, "UPPER LEFT", &config.touch_cal[p1]);
  getTouchPoint(lx2, ly2, "LOWER RIGHT", &config.touch_cal[p2]);
  (void)x2; (void)y2;
  if (portrait) sigint_apply_orientation();
#else
  getTouchPoint(x1, y1, "UPPER LEFT", &config.touch_cal[p1]);
  getTouchPoint(x2, y2, "LOWER RIGHT", &config.touch_cal[p2]);
#endif
  config_save();            // Auto save touch calibration
}


#endif
#ifndef __SIGINT_NO_LAB__
void
touch_draw_test(void)
{
  int x0, y0;
  int x1, y1;

  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  ili9341_drawstring("TOUCH PANEL, DRAW LINES, PRESS BUTTON TO FINISH", OFFSETX, LCD_HEIGHT - FONT_GET_HEIGHT);

  int old_button_state = 0;
  lcd_set_font(FONT_NORMAL);
  while (touch_check() != EVT_TOUCH_PRESSED) {
    int button_state = READ_PORT() & BUTTON_MASK;
    if (button_state != old_button_state) {
      lcd_printf(120, 120, "STATE: % 4d ", button_state);
      old_button_state = button_state;
    }

  }
  lcd_set_font(FONT_SMALL);
  do {
    if (touch_check() == EVT_TOUCH_PRESSED){
      touch_position(&x0, &y0);
      do {
        chThdSleepMilliseconds(50);
        touch_position(&x1, &y1);
        ili9341_line(x0, y0, x1, y1);
        x0 = x1;
        y0 = y1;
      } while (touch_check() != EVT_TOUCH_RELEASED);
    }
  }while (!(btn_check() & EVT_BUTTON_SINGLE_CLICK));
}
#endif
#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
void
touch_notepad(void)
{
  int x0, y0;
  int x1, y1;
  bool first = true;
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  ili9341_drawstring("TOUCH PANEL TO DRAW, PRESS JOG BUTTON TO CLEAR, RESTART TO EXIT", OFFSETX, LCD_HEIGHT - FONT_GET_HEIGHT);
  lcd_set_font(FONT_SMALL);
  while (true) {
  do {
    if (touch_check() == EVT_TOUCH_PRESSED){
      if (first) {
        ili9341_clear_screen();
        first = false;
      }
      touch_position(&x0, &y0);
      do {
        chThdSleepMilliseconds(50);
        touch_position(&x1, &y1);
        ili9341_line(x0, y0, x1, y1);
        x0 = x1;
        y0 = y1;
      } while (touch_check() != EVT_TOUCH_RELEASED);
    }
    }while (!(btn_check() & EVT_BUTTON_SINGLE_CLICK));
    ili9341_clear_screen();
    ili9341_drawstring("TOUCH PANEL TO DRAW, PRESS JOG BUTTON TO CLEAR, RESTART TO EXIT", OFFSETX, LCD_HEIGHT - FONT_GET_HEIGHT);
    first = true;
  }
}
#endif

void
touch_position(int *x, int *y)
{
#ifdef __REMOTE_DESKTOP__
  if (remote_mouse_down) {
    *x = last_touch_x;
    *y = last_touch_y;
    return;
  }
#endif
#if 0

  int tx = (last_touch_x - config.touch_cal[0]) * 16 / config.touch_cal[2];
  int ty = (last_touch_y - config.touch_cal[1]) * 16 / config.touch_cal[3];
#else
  // The calibration is in landscape panel coordinates
  int tx = ((LCD_LAND_WIDTH-1-CALIBRATION_OFFSET)*(last_touch_x - config.touch_cal[0]) + CALIBRATION_OFFSET * (config.touch_cal[2] - last_touch_x)) / (config.touch_cal[2] - config.touch_cal[0]);
  if (tx<0) tx = 0; else if (tx>=LCD_LAND_WIDTH ) tx = LCD_LAND_WIDTH -1;
  int ty = ((LCD_LAND_HEIGHT-1-CALIBRATION_OFFSET)*(last_touch_y - config.touch_cal[1]) + CALIBRATION_OFFSET * (config.touch_cal[3] - last_touch_y)) / (config.touch_cal[3] - config.touch_cal[1]);
  if (ty<0) ty = 0; else if (ty>=LCD_LAND_HEIGHT) ty = LCD_LAND_HEIGHT-1;

#endif
#ifdef __SIGINT__
  if (sigint_portrait) {                // landscape turned a quarter clockwise (ili9341_flip)
    int px = LCD_LAND_HEIGHT - 1 - ty;
    ty = tx;
    tx = px;
  }
#endif
  if (config.flip) {
    tx = LCD_WIDTH - 1 - tx;
    ty = LCD_HEIGHT - 1 - ty;
  }
  *x = tx;
  *y = ty;
}
#ifdef TINYSA4
extern const char *get_hw_version_text(void);
#endif

void
show_version(void)
{
  int x = 5, y = 5, i = 0;
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);

  ili9341_clear_screen();
  uint16_t shift = 0b00000100001;
// Version text for tinySA3
#ifdef TINYSA3
  ili9341_drawstring_10x14(info_about[i++], x , y);
  y+=FONT_GET_HEIGHT*3+3-5;
  while (info_about[i]) {
    do {shift>>=1; y+=5;} while (shift&1);
    ili9341_drawstring(info_about[i++], x, y+=FONT_STR_HEIGHT+3-5);
  }
  if (has_esd)
    ili9341_drawstring("ESD protected", x, y+=FONT_STR_HEIGHT + 2);

  y+=FONT_STR_HEIGHT + 1;
#endif
// Version text for tinySA4
#ifdef TINYSA4
  ili9341_drawstring_10x14(info_about[i++], x , y);
  ili9341_drawstring_10x14(hw_text, x + 138 , y);
  y+=FONT_GET_HEIGHT*3+2-5;
  ili9341_drawstring_7x13(info_about[i++], x , y);
  while (info_about[i]) {
    do {shift>>=1; y+=5;} while (shift&1);
    ili9341_drawstring_7x13(info_about[i++], x, y+=bFONT_STR_HEIGHT+2-5);
  }
  lcd_set_font(FONT_NORMAL);
  lcd_printf(x, y+=bFONT_STR_HEIGHT, "HW Version:%s (%d) %s", get_hw_version_text(), adc1_single_read(0), (si5351_available?"SI5351":""));

extern const char *states[];
#define ENABLE_THREADS_COMMAND
#ifdef ENABLE_THREADS_COMMAND
  y+=FONT_STR_HEIGHT + 1;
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
    // The font is proportional (a space is narrower than a digit), padding with spaces does not align:
    // zero padded numbers, the name after them, the state at a fixed position
    lcd_printf(x, y+=bFONT_STR_HEIGHT, "%08x|%08x|%08x|%08x|%u|%03u|%s",
             stklimit, (uint32_t)tp->ctx.sp, max_stack_use, (uint32_t)tp,
             (uint32_t)tp->refs - 1, (uint32_t)tp->prio, tp->name == NULL ? "" : tp->name);
    lcd_printf(x + 330, y, "%s", states[tp->state]);
    tp = chRegNextThread(tp);
  } while (tp != NULL);
#endif
  y+=bFONT_STR_HEIGHT + 1;
#endif  // TINYSA4
  uint16_t cnt = 0;
  while (true) {
    if (touch_check() == EVT_TOUCH_PRESSED)
      break;
    if (btn_check() & EVT_BUTTON_SINGLE_CLICK)
      break;
    chThdSleepMilliseconds(40);
    if ((cnt++)&0x07) continue; // Not update time so fast
#ifdef __WATCHDOG__
    wdgReset(&WDGD1);
#endif

#ifdef TINYSA4
#ifdef __USE_RTC__
    uint32_t tr = rtc_get_tr_bin(); // TR read first
    uint32_t dr = rtc_get_dr_bin(); // DR read second
    lcd_printf(x, y, "Time: 20%02d/%02d/%02d %02d:%02d:%02d" " (LS%c)",
      RTC_DR_YEAR(dr),
      RTC_DR_MONTH(dr),
      RTC_DR_DAY(dr),
      RTC_TR_HOUR(tr),
      RTC_TR_MIN(tr),
      RTC_TR_SEC(tr),
      (RCC->BDCR & STM32_RTCSEL_MASK) == STM32_RTCSEL_LSE ? 'E' : 'I');
#endif
#if 0
    uint32_t vbat=adc_vbat_read();
    lcd_printf(x, y + bFONT_STR_HEIGHT + 1, "Batt: %d.%03dV", vbat/1000, vbat%1000);
#endif
#endif // TINYSA4
  }
  lcd_set_font(FONT_SMALL);
}

// Also used by "reset dfu" on the tinySA4, which has no DFU menu (__HAS_DFU__)
void
enter_dfu(void)
{
  int x = 5, y = 5;
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  // leave a last message
  ili9341_clear_screen();
  ili9341_drawstring_7x13("DFU: Device Firmware Update Mode\n"
                          "To exit DFU mode, please reset device yourself.", x, y);
  // see __early_init in ./NANOVNA_STM32_F072/board.c and ./NANOVNA_STM32_F303/board.c
  *((unsigned long *)BOOT_FROM_SYTEM_MEMORY_MAGIC_ADDRESS) = BOOT_FROM_SYTEM_MEMORY_MAGIC;
  NVIC_SystemReset();
}

static void
select_lever_mode(int mode)
{
  if (uistat.lever_mode != mode) {
    uistat.lever_mode = mode;
    redraw_request |= REDRAW_FREQUENCY | REDRAW_MARKER;
  }
}

// type of menu item 
enum {
  MT_NONE,                      // sentinel menu
//  MT_BLANK,                     // blank menu (nothing draw)
  MT_SUBMENU,                   // enter to submenu
  MT_CALLBACK,                  // call user function
  MT_ADV_CALLBACK,              // adv call user function
  MT_CANCEL,                    // menu, step back on one level up
  MT_TITLE,                     // Title
  MT_KEYPAD,
  MT_REPEATS = 0x08,
  MT_ICON = 0x10,
  MT_HIGH = 0x20,               // Only applicable to high mode
  MT_LOW = 0x40,                // Only applicable to low mode
#if defined(TINYSA4) && defined(__SIGINT_NO_LAB__)
  // All remaining menus, including the reference picker, use the tile grid.
  // Let the compiler drop the stock form renderer and its drag handlers.
  MT_FORM = 0,
#else
  MT_FORM = 0x80,               // Large button menu
#endif
};
//#define MT_BACK     0x40
//#define MT_LEAVE    0x20
#define MT_MASK(x) (0x7 & (x))
#define DATA_STARTS_REPEATS(S,R)  (((R)<<4)+(S))

#define MT_CUSTOM_LABEL  0

// Call back functions for MT_CALLBACK type
typedef void (*menuaction_cb_t)(int item, uint16_t data);
#define UI_FUNCTION_CALLBACK(ui_function_name) void ui_function_name(int item, uint16_t data)

typedef void (*menuaction_acb_t)(int item, uint16_t data, ui_button_t *b);
#define UI_FUNCTION_ADV_CALLBACK(ui_function_name) void ui_function_name(int item, uint16_t data, ui_button_t *b)

static freq_t
get_marker_frequency(int marker)
{
  if (marker < 0 || marker >= MARKERS_MAX)
    return 0;
  if (!markers[marker].enabled)
    return 0;
  return getFrequency(markers[marker].index);
}

static UI_FUNCTION_CALLBACK(menu_marker_op_cb)
{
  (void)item;
  freq_t freq = get_marker_frequency(active_marker);
  if (freq == 0)
    return; // no active marker

  switch (data) {
  case 0: /* MARKER->START */
  case 1: /* MARKER->STOP */
  case 2: /* MARKER->CENTER */
    set_sweep_frequency(data, freq);
    if (data == 2) {
      uistat.lever_mode = LM_SPAN;
      uistat.auto_center_marker = true;
    }
    break;
  case 3: /* MARKERS->SPAN */
    {
      if (previous_marker == MARKER_INVALID || active_marker == previous_marker) {
        // if only 1 marker is active, keep center freq and make span the marker comes to the edge
        freq_t center = get_sweep_frequency(ST_CENTER);
        freq_t span = center > freq ? center - freq : freq - center;
        set_sweep_frequency(ST_SPAN, span * 2);
      } else {
        // if 2 or more marker active, set start and stop freq to each marker
        freq_t freq2 = get_marker_frequency(previous_marker);
        if (freq2 == 0)
          return;
        if (freq > freq2) {
          freq2 = freq;
          freq = get_marker_frequency(previous_marker);
        }
        set_sweep_frequency(ST_START, freq);
        set_sweep_frequency(ST_STOP, freq2);
      }
    }
    break;
  case 4: // marker -> ref level
    {
    float l = actual_t[markers[active_marker].index];
#if 1
    user_set_reflevel(l);
#else
    float s_max = value(l)/setting.scale;
    user_set_reflevel(setting.scale*(floorf(s_max)+2));
#endif
    }
    break;
#ifdef __VNA__
  case 4: /* MARKERS->EDELAY */
    { 
      if (uistat.current_trace == -1)
        break;
      float (*array)[2] = measured[trace[uistat.current_trace].channel];
      float v = groupdelay_from_array(markers[active_marker].index, array);
      set_electrical_delay(electrical_delay + (v / 1e-12));
    }
    break;
#endif
  }
  menu_move_back(true);
  redraw_request |= REDRAW_CAL_STATUS;
  //redraw_all();
}

static UI_FUNCTION_ADV_CALLBACK(menu_markers_reset_acb)
{
  (void)item;
  if(b){
    b->param_1.i = data;
#ifdef __SIGINT__
    if (data > 1) {                     // radio: which count is shown now
      int on = 0;
      for (int i = 0; i < MARKERS_MAX; i++) if (markers[i].enabled) on++;
      b->icon = on == data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    }
#endif
    return;
  }
  markers_reset();
  for (uint8_t i = 0; i< data; i++) {
    markers[i].mtype = M_TRACKING;
    markers[i].enabled = M_ENABLED;
  }
}

static UI_FUNCTION_CALLBACK(menu_marker_search_cb)
{
  (void)item;
  int i = -1;
  if (active_marker == MARKER_INVALID)
    return;
  markers[active_marker].mtype &= ~M_TRACKING;
  switch (data) {
  case 0: /* search Left */
    i = marker_search_left_min(active_marker);
    break;
  case 1: /* search right */
    i = marker_search_right_min(active_marker);
    break;
  case 2: /* search Left */
    i = marker_search_left_max(active_marker);
    break;
  case 3: /* search right */
    i = marker_search_right_max(active_marker);
    break;
  case 4: /* peak search */
    i = marker_search_max(active_marker);
    break;
  }
  if (i != -1) {
    markers[active_marker].index = i;
    if (data > 1) // Maximum related
      interpolate_maximum(active_marker);
    else
      markers[active_marker].frequency = getFrequency(i);
  }
  redraw_marker(active_marker);
//  if (setting.jog_jump)
//    select_lever_mode(LM_SEARCH); // Jump from maximum to maximum
//  else
    select_lever_mode(LM_MARKER);   // Allow any position with level
}

#if 0
static UI_FUNCTION_ADV_CALLBACK(menu_marker_tracking_acb){
  (void)item;
  (void)data;
  if (active_marker == MARKER_INVALID) return;
  if(b){
    b->icon = markers[active_marker].mtype & M_TRACKING ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  markers[active_marker].mtype ^= M_TRACKING;
}
#endif

#ifdef __VNA__
static void
menu_marker_smith_cb(int item, uint8_t data)
{
  (void)item;
  marker_smith_format = data;
  redraw_marker(active_marker);
  draw_menu();
}
#endif

static void
active_marker_select(int item)  // used only to select an active marker from the modify marker selection menu
{
  if (item == -1) {
    active_marker = previous_marker;
    previous_marker = MARKER_INVALID;
    if (active_marker == MARKER_INVALID) {
      choose_active_marker();
    }
  } else {
    if (previous_marker != active_marker) {
      previous_marker = active_marker;
      active_marker = item;
    } else {
      active_marker = item;
    }
  }
}

//----------------------- iu_sa.c inserted -------------------

#define FORM_ICON_WIDTH      16
#define FORM_ICON_HEIGHT     16

static const uint8_t left_icons [] =
{
#define I_EMPTY   (0*16)
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),

#define I_HIGH_INPUT (1*16)
                              // +----------------+
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000001100000), // |         **     |
  _BMP16(0b0000000000111001), // |          ***  *|
  _BMP16(0b0000111111111111), // |   *************|
  _BMP16(0b0000000000111001), // |          ***  *|
  _BMP16(0b0000000001100000), // |         **     |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
                              // +----------------+
#define I_LOW_INPUT (2*16)
                              // +----------------+
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000001), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000001100000), // |         **     |
  _BMP16(0b0000000000111001), // |         ****  *|
  _BMP16(0b0000111111111111), // |   *************|
  _BMP16(0b0000000000111001), // |         ****  *|
  _BMP16(0b0000000001100000), // |         **     |
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0000000000000000), // |                |
                              // +----------------+
#define I_LOW_OUTPUT (3*16)
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000110000000),
  _BMP16(0b0000011100000001),
  _BMP16(0b0000111111111111),
  _BMP16(0b0000011100000001),
  _BMP16(0b0000000110000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),

#define I_HIGH_OUTPUT (4*16)
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000110000000),
  _BMP16(0b0000011100000001),
  _BMP16(0b0000111111111111),
  _BMP16(0b0000011100000001),
  _BMP16(0b0000000110000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000001),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),

#define I_CONNECT (5*16)
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000110000),
  _BMP16(0b0000000000111101),
  _BMP16(0b0000001111111111),
  _BMP16(0b0000010000111101),
  _BMP16(0b0000100000110000),
  _BMP16(0b0001000000000000),
  _BMP16(0b0001000000000000),
  _BMP16(0b0000100000110000),
  _BMP16(0b0000010000111101),
  _BMP16(0b0000001111111111),
  _BMP16(0b0000000000111101),
  _BMP16(0b0000000000110000),
  _BMP16(0b0000000000000000),
  _BMP16(0b0000000000000000),
};

const uint8_t right_icons [] =
{
#define I_SA    0
                              // +----------------+
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0111111111111111), // | ***************|
  _BMP16(0b0100000000000001), // | *             *|
  _BMP16(0b1100000000000001), // |**             *|
  _BMP16(0b1100000000000001), // |**  *          *|
  _BMP16(0b1100000000000001), // |**  *          *|
  _BMP16(0b0100100000000001), // | *  *   *      *|
  _BMP16(0b0100100000000001), // | *  *   *      *|
  _BMP16(0b0100101010001001), // | *  *   *   *  *|
  _BMP16(0b0100101010101001), // | *  * * *   *  *|
  _BMP16(0b1100101010101001), // |**  * * * * *  *|
  _BMP16(0b1101111111111101), // |**  * * * * *  *|
  _BMP16(0b1100000000000001), // |** *********** *|
  _BMP16(0b0100000000000001), // | *             *|
  _BMP16(0b0111111111111111), // | ***************|
  _BMP16(0b0000000000000000), // |                |
                              // +----------------+

#define I_GEN   1
                              // +----------------+
  _BMP16(0b0000000000000000), // |                |
  _BMP16(0b0111111111111111), // | ***************|
  _BMP16(0b0100000000000001), // | *             *|
  _BMP16(0b1100000000000001), // |**             *|
  _BMP16(0b1100111110001101), // |**  *****   ** *|
  _BMP16(0b1100100010001001), // |**  *   *   *  *|
  _BMP16(0b0100100010001001), // | *  *   *   *  *|
  _BMP16(0b0100100010001001), // | *  *   *   *  *|
  _BMP16(0b0100100010001001), // | *  *   *   *  *|
  _BMP16(0b0100100010001001), // | *  *   *   *  *|
  _BMP16(0b1100100010001001), // |**  *   *   *  *|
  _BMP16(0b1101100011111001), // |** **   *****  *|
  _BMP16(0b1100000000000001), // |**             *|
  _BMP16(0b0100000000000001), // | *             *|
  _BMP16(0b0111111111111111), // | ***************|
  _BMP16(0b0000000000000000), // |                |
                              // +----------------+
#define I_CONFIG 2
  _BMP16(0b0000000000000000),
  _BMP16(0b0111111111111111),
  _BMP16(0b0100000000000001),
  _BMP16(0b1100000010000001),
  _BMP16(0b1100001111000001),
  _BMP16(0b1100011110001001),
  _BMP16(0b0100011100011101),
  _BMP16(0b0100011110111001),
  _BMP16(0b0100001111111001),
  _BMP16(0b0100011111110001),
  _BMP16(0b1100111110000001),
  _BMP16(0b1101111100000001),
  _BMP16(0b1100111000000001),
  _BMP16(0b0100000000000001),
  _BMP16(0b0111111111111111),
  _BMP16(0b0000000000000000),

#define I_SINE 3
  _BMP16(0b0000000000000000),
  _BMP16(0b0111111111111111),  // 1
  _BMP16(0b0100000000000001),  // 2
  _BMP16(0b1100000000000001),  // 3
  _BMP16(0b1100000000110001),  // 4
  _BMP16(0b1100000001001001),  // 5
  _BMP16(0b0100000010000101),  // 6
  _BMP16(0b0101000010000101),  // 7
  _BMP16(0b0101000010000101),  // 8
  _BMP16(0b0101000010000001),  // 9
  _BMP16(0b1100100100000001),  //10
  _BMP16(0b1100011000000001),  //11
  _BMP16(0b1100000000000001),  //12
  _BMP16(0b0100000000000001),  //13
  _BMP16(0b0111111111111111),  //14
  _BMP16(0b0000000000000000),
};

#define KP_X(x) (48*(x) + 2 + (LCD_WIDTH-BUTTON_WIDTH-192))
#define KP_Y(y) (48*(y) + 2)

#define KP_PERIOD    10
#define KP_MINUS     11
#define KP_X1        12
#define KP_K         13
#define KP_M         14
#define KP_G         15
#define KP_BS        16
#define KP_INF       17
#define KP_DB        18
#define KP_PLUSMINUS 19
#define KP_KEYPAD    20
#define KP_m         21
#define KP_u         22
#define KP_n         23
#define KP_p         24
#define KP_ENTER     25
#define KP_EMPTY     99

#define KP_0    31
#define KP_1    32
#define KP_2    33
#define KP_5    34
#define KP_10   35
#define KP_20   36
#define KP_50   37
#define KP_100  38
#define KP_200  39
#define KP_500  40

enum {NUM_KEYBOARD, TXT_KEYBOARD};
#ifdef __USE_SD_CARD__
#define IS_TXT_KEYBOARD (keypads[0].c == TXT_KEYBOARD)
#else
#define IS_TXT_KEYBOARD false           // keypads_text needs the SD card, the text keypad code is left out
#endif

typedef struct {
  uint16_t x_offs;
  uint16_t y_offs;
  uint16_t width;
  uint16_t height;
} keypad_pos_t;

// Keyboard size and position data
#ifdef __SIGINT__
// The sizes follow the orientation, so the table is filled when a keypad is used
static keypad_pos_t key_pos[2];
static void key_pos_update(void)
{
  // pitch = key + 6 px gap; keys start under the entry field (KP_TOP = 62)
  if (sigint_portrait) {
    key_pos[NUM_KEYBOARD] = (keypad_pos_t){6, 62, 78, 83};   // 4 columns, row 4: CANCEL / ENTER
    key_pos[TXT_KEYBOARD] = (keypad_pos_t){2, 62, 32, 83};   // 10 x 5
  } else {
    key_pos[NUM_KEYBOARD] = (keypad_pos_t){6, 62, 94, 64};   // 4 rows, column 4: CANCEL / ENTER
    key_pos[TXT_KEYBOARD] = (keypad_pos_t){5, 62, 47, 51};   // 10 x 5
  }
}
#else
static const keypad_pos_t key_pos[] = {
  [NUM_KEYBOARD] = {KP_X_OFFSET, KP_Y_OFFSET, KP_WIDTH, KP_HEIGHT},
  [TXT_KEYBOARD] = {KPF_X_OFFSET, KPF_Y_OFFSET, KPF_WIDTH, KPF_HEIGHT}
};
#endif

typedef struct {
  uint8_t pos;
  int8_t  c;
} keypads_t;

static const keypads_t *keypads;

#ifdef TINYSA4
// 7 8 9 M
// 4 5 6 k
// 1 2 3 -
// 0 . < x

static const keypads_t keypads_plusmin_freq[] = {
  { 16 ,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 3 },
  { 0x01, 4 },
  { 0x11, 5 },
  { 0x21, 6 },
  { 0x00, 7 },
  { 0x10, 8 },
  { 0x20, 9 },
  { 0x30, KP_M },
  { 0x31, KP_K },
  { 0x32, KP_MINUS },
  { 0x33, KP_X1 },
  { 0x23, KP_BS }
};
#endif

// 7 8 9 G
// 4 5 6 M
// 1 2 3 k
// 0 . < x

static const keypads_t keypads_freq[] = {
  { 16 ,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 3 },
  { 0x01, 4 },
  { 0x11, 5 },
  { 0x21, 6 },
  { 0x00, 7 },
  { 0x10, 8 },
  { 0x20, 9 },
  { 0x30, KP_G },
  { 0x31, KP_M },
  { 0x32, KP_K },
  { 0x33, KP_X1 },
  { 0x23, KP_BS }
};

// 7 8 9
// 4 5 6
// 1 2 3
// 0 . < x
static const keypads_t keypads_positive[] = {
  { 16 ,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 3 },
  { 0x01, 4 },
  { 0x11, 5 },
  { 0x21, 6 },
  { 0x00, 7 },
  { 0x10, 8 },
  { 0x20, 9 },
  { 0x33, KP_ENTER },
  { 0x23, KP_BS },
  { 0x30, KP_EMPTY },
  { 0x31, KP_EMPTY },
  { 0x32, KP_EMPTY },
};

// 100 200 500 n
// 10  20  50  u
// 1   2   5   m
// 0   .   <   x

static const keypads_t keypads_pos_unit[] = {
  { 16 ,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 5 },
  { 0x01, KP_10 },
  { 0x11, KP_20 },
  { 0x21, KP_50 },
  { 0x00, KP_100 },
  { 0x10, KP_200 },
  { 0x20, KP_500 },
  { 0x30, KP_n },
  { 0x31, KP_u },
  { 0x32, KP_m },
  { 0x33, KP_X1 },
  { 0x23, KP_BS },
};

// 7 8 9 u
// 4 5 6 m
// 1 2 3 -
// 0 . < x
#ifdef __SIGINT__
// A logarithmic trigger uses signed numbers, never metric multipliers.
static const keypads_t keypads_db[] = {
  { 13, NUM_KEYBOARD },
  { 0x13, KP_PERIOD }, { 0x03, 0 }, { 0x02, 1 }, { 0x12, 2 },
  { 0x22, 3 }, { 0x01, 4 }, { 0x11, 5 }, { 0x21, 6 },
  { 0x00, 7 }, { 0x10, 8 }, { 0x20, 9 },
  { 0x32, KP_MINUS }, { 0x23, KP_BS }
};
#endif
static const keypads_t keypads_plusmin[] = {
  { 16,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 3 },
  { 0x01, 4 },
  { 0x11, 5 },
  { 0x21, 6 },
  { 0x00, 7 },
  { 0x10, 8 },
  { 0x20, 9 },
  { 0x30, KP_u},
  { 0x31, KP_m},
  { 0x32, KP_MINUS },
  { 0x33, KP_X1 },
  { 0x23, KP_BS }
};

// 7 8 9
// 4 5 6
// 1 2 3 m
// 0 . < x
static const keypads_t keypads_time[] = {
  { 16 ,  NUM_KEYBOARD },   // size and position
  { 0x13, KP_PERIOD },
  { 0x03, 0 },
  { 0x02, 1 },
  { 0x12, 2 },
  { 0x22, 3 },
  { 0x01, 4 },
  { 0x11, 5 },
  { 0x21, 6 },
  { 0x00, 7 },
  { 0x10, 8 },
  { 0x20, 9 },
//  { 0x30, KP_n},
//  { 0x31, KP_u},
  { 0x23, KP_BS },
  { 0x32, KP_m },
  { 0x33, KP_X1 },
  { 0x30, KP_EMPTY },
  { 0x31, KP_EMPTY },
};

#ifdef __USE_SD_CARD__
// Symbols on the top row are all legal in FAT long file names
// ( '"', '*', '/', ':', '<', '>', '?', '\' and '|' are rejected by FatFs )
static const keypads_t keypads_text[] = {
  {50, TXT_KEYBOARD },   // size and position
  {0x00, '.'}, {0x10, ','}, {0x20, '('}, {0x30, ')'}, {0x40, '['}, {0x50, ']'}, {0x60, '+'}, {0x70, '&'}, {0x80, '#'}, {0x90, '@'},
  {0x01, '1'}, {0x11, '2'}, {0x21, '3'}, {0x31, '4'}, {0x41, '5'}, {0x51, '6'}, {0x61, '7'}, {0x71, '8'}, {0x81, '9'}, {0x91, '0'},
  {0x02, 'Q'}, {0x12, 'W'}, {0x22, 'E'}, {0x32, 'R'}, {0x42, 'T'}, {0x52, 'Y'}, {0x62, 'U'}, {0x72, 'I'}, {0x82, 'O'}, {0x92, 'P'},
  {0x03, 'A'}, {0x13, 'S'}, {0x23, 'D'}, {0x33, 'F'}, {0x43, 'G'}, {0x53, 'H'}, {0x63, 'J'}, {0x73, 'K'}, {0x83, 'L'}, {0x93, '_'},
  {0x04, '-'}, {0x14, 'Z'}, {0x24, 'X'}, {0x34, 'C'}, {0x44, 'V'}, {0x54, 'B'}, {0x64, 'N'}, {0x74, 'M'}, {0x84, C_LARROW}, {0x94, C_ENTER},
};
#endif

enum {
  KM_START, KM_STOP, KM_CENTER, KM_SPAN, KM_CW, // These must be first to share common help text
  //#5
  KM_REFLEVEL, KM_SCALE, KM_ATTENUATION, KM_ACTUALPOWER, KM_IF,
  // #10
  KM_SAMPLETIME, KM_LOWOUTLEVEL, KM_DECAY, KM_NOISE,
#ifdef TINYSA4
  KM_FREQ_CORR,
#else
  KM_10MHZ,
#endif
  // #15
  KM_REPEAT, KM_EXT_GAIN, KM_TRIGGER, KM_LEVELSWEEP, KM_SWEEP_TIME,
  // #20
  KM_OFFSET_DELAY, KM_FAST_SPEEDUP, KM_FASTER_SPEEDUP, KM_GRIDLINES, KM_MARKER, KM_WATCH, KM_MODULATION,
  // #25
  KM_HIGHOUTLEVEL,
#ifdef TINYSA4
  KM_COR_AM,  KM_COR_WFM, KM_COR_NFM,
  KM_DEVIATION, KM_DEPTH,
  KM_IF2,
  // #30
  KM_R,KM_MOD,KM_CP,
#endif
  KM_ATTACK,
#ifdef __ULTRA__
  KM_ULTRA_START,
  KM_HARM_START,
#endif
#ifdef TINYSA4
  KM_EXP_AVER,
#endif
  KM_LEVEL,
#ifdef __LIMITS__
  KM_LIMIT_FREQ, KM_LIMIT_LEVEL,
#endif
#ifdef __BANDS__
  KM_BAND_START, KM_BAND_END, KM_BAND_CENTER, KM_BAND_SPAN, KM_BAND_LEVEL,KM_BAND_NAME,
#endif
  KM_MARKER_TIME,
  // #35
  KM_VAR,
#ifdef __NOISE_FIGURE__
  KM_NF,
#endif
  KM_LINEAR_SCALE,
#ifdef TINYSA4
  KM_DIRECT_START,
  KM_DIRECT_STOP,
  KM_OVERCLOCK,
#ifdef __USE_RTC__
  KM_RTC_DATE,
  KM_RTC_TIME,
  KM_INTERVAL,
  KM_PRESET_NAME,
#endif
#endif
  KM_CODE,
#ifdef __USE_SD_CARD__
  KM_FILENAME,
#endif
  KM_TRIGGER_GRID,
#ifdef __BURST__
  KM_BURST_PERIOD, KM_BURST_ON, KM_BURST_COUNT,
#endif
  KM_NONE // always at enum end
};

static const struct {
  const keypads_t *keypad_type;
  char * name;
} keypads_mode_tbl[KM_NONE] = {
#ifdef __SIGINT_NO_LAB__
// Field menus and direct entries. Keep mode numbers stable for stock builds.
[KM_START]        = {keypads_freq        , "START"}, // start
[KM_STOP]         = {keypads_freq        , "STOP"}, // stop
[KM_CENTER]       = {keypads_freq        , "CENTER"}, // center
[KM_SPAN]         = {keypads_freq        , "SPAN"}, // span
[KM_CW]           = {keypads_freq        , "FREQ"}, // cw freq
[KM_REFLEVEL]     = {keypads_plusmin     , "REF\nLEVEL"}, // reflevel #5
[KM_SCALE]        = {keypads_pos_unit    , "SCALE"}, // scale
[KM_ATTENUATION]  = {keypads_positive    , "ATTENUATE"}, // attenuation
[KM_ACTUALPOWER]  = {keypads_db          , "ACTUAL\nPOWER"}, // actual power
[KM_FREQ_CORR]    = {keypads_db, "PPB"},    // KM_FREQ_CORR
[KM_REPEAT]       = {keypads_positive    , "SAMPLE\nREPEAT"},    // KM_REPEA #15
[KM_EXT_GAIN]     = {keypads_plusmin     , "EXT\nGAIN"},    // KM_EXT_GAIN
[KM_TRIGGER]      = {keypads_plusmin     , "LEVEL"},    // KM_TRIGGER
[KM_SWEEP_TIME]   = {keypads_time        , "SWEEP\nSECONDS"},    // KM_SWEEP_TIME
[KM_GRIDLINES]    = {keypads_positive    , "MINIMUM\nGRIDLINES"}, // KM_GRIDLINES
[KM_WATCH]        = {keypads_freq        , "Watch\nfrequency"},
[KM_MARKER]       = {keypads_freq        , "MARKER\nFREQ"}, // KM_MARKER
[KM_MARKER_TIME]  = {keypads_time        , "MARKER\nTIME"}, // KM_MARKER_TIME
[KM_LINEAR_SCALE] = {keypads_plusmin     , "SCALE"}, // scale for linear units
[KM_RTC_DATE]     = {keypads_positive    , "SET DATE\n YYMMDD"}, // Date
[KM_RTC_TIME]     = {keypads_positive    , "SET TIME\n HHMMSS"}, // Time
[KM_PRESET_NAME]   = {keypads_text ,          "NAME"},  // KM_PRESET_NAME
[KM_CODE]         = {keypads_positive    , "CODE"},              // KM_CODE
[KM_FILENAME]     = {keypads_text        , "NAME"},  // filename
#else
[KM_START]        = {keypads_freq        , "START"}, // start
[KM_STOP]         = {keypads_freq        , "STOP"}, // stop
[KM_CENTER]       = {keypads_freq        , "CENTER"}, // center
[KM_SPAN]         = {keypads_freq        , "SPAN"}, // span
[KM_CW]           = {keypads_freq        , "FREQ"}, // cw freq
[KM_REFLEVEL]     = {keypads_plusmin     , "REF\nLEVEL"}, // reflevel #5
[KM_SCALE]        = {keypads_pos_unit    , "SCALE"}, // scale
[KM_ATTENUATION]  = {keypads_positive    , "ATTENUATE"}, // attenuation
[KM_ACTUALPOWER]  = {keypads_plusmin     , "ACTUAL\nPOWER"}, // actual power
[KM_IF]           = {keypads_freq        , "IF"}, // IF
[KM_SAMPLETIME]   = {keypads_positive    , "SAMPLE\nDELAY"}, // sample delay #10
[KM_LOWOUTLEVEL]  = {keypads_plusmin     , "OUTPUT\nLEVEL"},    // KM_LOWOUTLEVEL
[KM_DECAY]        = {keypads_positive    , "DECAY"},    // KM_DECAY
[KM_NOISE]        = {keypads_positive    , "NOISE\nLEVEL"},    // KM_NOISE
#ifdef TINYSA4
[KM_FREQ_CORR]    = {keypads_plusmin_freq, "PPB"},    // KM_FREQ_CORR
#else
[KM_10MHZ]        = {keypads_freq        , "FREQ"},    // KM_10MHz
#endif
[KM_REPEAT]       = {keypads_positive    , "SAMPLE\nREPEAT"},    // KM_REPEA #15
[KM_EXT_GAIN]     = {keypads_plusmin     , "EXT\nGAIN"},    // KM_EXT_GAIN
[KM_TRIGGER]      = {keypads_plusmin     , "LEVEL"},    // KM_TRIGGER
[KM_LEVELSWEEP]   = {keypads_plusmin     , "LEVEL\nSWEEP"},    // KM_LEVELSWEEP
[KM_SWEEP_TIME]   = {keypads_time        , "SWEEP\nSECONDS"},    // KM_SWEEP_TIME
[KM_OFFSET_DELAY] = {keypads_positive    , "OFFSET\nDELAY"}, // KM_OFFSET_DELAY #20
[KM_FAST_SPEEDUP] = {keypads_positive    , "NARROW\nSPEEDUP"}, // KM_FAST_SPEEDUP
[KM_FASTER_SPEEDUP] = {keypads_positive  , "WIDE\nSPEEDUP"}, // KM_FAST_SPEEDUP
[KM_GRIDLINES]    = {keypads_positive    , "MINIMUM\nGRIDLINES"}, // KM_GRIDLINES
[KM_WATCH]        = {keypads_freq        , "Watch\nfrequency"},
[KM_MARKER]       = {keypads_freq        , "MARKER\nFREQ"}, // KM_MARKER
[KM_MODULATION]   = {keypads_positive    , "MODULATION\nFREQ"}, // KM_MODULATION
[KM_HIGHOUTLEVEL] = {keypads_plusmin     , "OUTPUT\nLEVEL"},    // KM_HIGHOUTLEVEL #25
#ifdef TINYSA4
[KM_COR_AM]       = {keypads_plusmin     , "COR\nAM"},    // KM_COR_AM
[KM_COR_WFM]      = {keypads_plusmin     , "COR\nWFM"},    // KM_COR_WFM
[KM_COR_NFM]      = {keypads_plusmin     , "COR\nNFM"},    // KM_COR_NFM
[KM_DEVIATION]    = {keypads_freq        , "DEVIATION"}, // KM_DEVIATION
[KM_DEPTH]        = {keypads_positive    , "DEPTH%"}, // KM_DEPTH
[KM_IF2]          = {keypads_freq        , "IF2"}, // KM_IF2
[KM_R]            = {keypads_plusmin     , "R"}, // KM_R    #30
[KM_MOD]          = {keypads_positive    , "MODULO"}, // KM_MOD
[KM_CP]           = {keypads_positive    , "CP"}, // KM_CP
#endif
[KM_ATTACK]       = {keypads_positive    , "ATTACK"},    // KM_ATTACK
#ifdef __ULTRA__
[KM_ULTRA_START]  = {keypads_freq        , "ULTRA\nSTART"}, // KM_ULTRA_START
[KM_HARM_START]   = {keypads_freq        , "HARM\nSTART"}, // KM_HARM_START
#endif
#ifdef TINYSA4
[KM_EXP_AVER]     = {keypads_positive    , "EXPONENTIAL\nAVERAGING"}, //KM_EXP_AVER
#endif
[KM_LEVEL]        = {keypads_plusmin     , "LEVEL"}, // KM_LEVEL
#ifdef __LIMITS__
[KM_LIMIT_FREQ]   = {keypads_freq         , "FREQ"},  // KM_LIMIT_FREQ
[KM_LIMIT_LEVEL]  = {keypads_plusmin     , "LEVEL"},  // KM_LIMIT_LEVEL
#endif
#ifdef __BANDS__
[KM_BAND_START]  = {keypads_freq         , "START\nFREQ"},  // KM_BAND_START
[KM_BAND_END]    = {keypads_freq         , "STOP\nFREQ"},  // KM_BAND_END
[KM_BAND_CENTER]  = {keypads_freq         , "CENTER\nFREQ"},  // KM_BAND_CENTER
[KM_BAND_SPAN]   = {keypads_freq         , "SPAN\nFREQ"},  // KM_BAND_SPAN
[KM_BAND_LEVEL]  = {keypads_plusmin     , "LEVEL"},  // KM_BAND_LEVEL
[KM_BAND_NAME]   = {keypads_text ,          "NAME"},  // KM_BAND_NAME
#endif
[KM_MARKER_TIME]  = {keypads_time        , "MARKER\nTIME"}, // KM_MARKER_TIME
[KM_VAR]          = {keypads_freq        , "JOG\nSTEP"}, // jog step
#ifdef __NOISE_FIGURE__
[KM_NF]           = {keypads_plusmin     , "NOISE\nFIGURE"}, // noise figure of tinySA
#endif
[KM_LINEAR_SCALE] = {keypads_plusmin     , "SCALE"}, // scale for linear units
#ifdef TINYSA4
[KM_DIRECT_START] = {keypads_freq        , "DIRECT\nSTART"}, // KM_DIRECT_START
[KM_DIRECT_STOP]  = {keypads_freq        , "DIRECT\nSTOP"}, // KM_DIRECT_STOP
[KM_OVERCLOCK]       = {keypads_freq        , "OVERCLOCK"},       // KM_OVERCLOCK
#ifdef __USE_RTC__
[KM_RTC_DATE]     = {keypads_positive    , "SET DATE\n YYMMDD"}, // Date
[KM_RTC_TIME]     = {keypads_positive    , "SET TIME\n HHMMSS"}, // Time
[KM_INTERVAL]     = {keypads_positive    , "REPEAT\nHHMMSS"}, // Interval
#endif
[KM_PRESET_NAME]   = {keypads_text ,          "NAME"},  // KM_PRESET_NAME
#endif
[KM_CODE]         = {keypads_positive    , "CODE"},              // KM_CODE
#ifdef __USE_SD_CARD__
[KM_FILENAME]     = {keypads_text        , "NAME"},  // filename
#endif
[KM_TRIGGER_GRID] = {keypads_time        , "INTERVAL"},              // KM_CODE
#ifdef __BURST__
[KM_BURST_PERIOD] = {keypads_plusmin     , "BURST\nPERIOD"},
[KM_BURST_ON]     = {keypads_plusmin     , "BURST\nON TIME"},
[KM_BURST_COUNT]  = {keypads_positive    , "BURST\nCOUNT"},
#endif
#endif
};

#if 0 // Not used
enum { SL_GENLOW_FREQ, SL_GENHIGH_FREQ, SL_GENLOW_LEVEL, SL_GENHIGH_LEVEL };
ui_slider_t ui_sliders [] =
{
 { KM_CENTER,       true, 0, 1000000,   0,          350000000,  M_GENLOW},
 { KM_CENTER,       true, 0, 1000000,   240000000,  960000000,  M_GENHIGH},
 { KM_LOWOUTLEVEL,  false,0, 1,         -76,        -6,         M_GENLOW},
 { KM_HIGHOUTLEVEL, false,0, 1,         -38,        +6,         M_GENHIGH},
};
#endif


// ===[MENU CALLBACKS]=========================================================
const menuitem_t  menu_lowoutputmode[];
const menuitem_t  menu_highoutputmode[];
const menuitem_t  menu_mode[];
#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_modulation[];
#endif
static const menuitem_t  menu_top[];
#ifdef __TRIGGER_TRACE__
static const menuitem_t  menu_trigger_level[];
#endif
static const menuitem_t  menu_trace[];
static const menuitem_t  menu_marker_trace[];
static const menuitem_t  menu_subtract_trace[];
#ifdef __LIMITS__
static const menuitem_t  menu_limit_modify[];
static const menuitem_t  menu_limit_select[];
#endif
#ifdef __BANDS__
static const menuitem_t  menu_band_modify[];
static const menuitem_t  menu_band_select[];
#endif
static const menuitem_t  menu_average[];
static const menuitem_t  menu_reffer[];
static const menuitem_t  menu_sweep_points[];
#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_sweep_points_form[];
#endif
#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_modulation[];
#endif
static const menuitem_t  menu_marker_ref_select[];
#ifdef __USE_SERIAL_CONSOLE__
static const menuitem_t  menu_connection[];
#endif
//static const menuitem_t  menu_drive_wide[];
static const menuitem_t  menu_config[];
#ifdef __CURVE_EDIT__
static const menuitem_t  menu_curve[];
static const menuitem_t  menu_curve_confirm[];
#endif
#ifdef TINYSA4
static const menuitem_t  menu_settings3[];
#ifdef __NOISE_FIGURE__
static const menuitem_t  menu_measure_noise_figure[];
#endif
static const menuitem_t  menu_calibrate_harmonic[];
static const menuitem_t  menu_calibrate_normal[];
//static const menuitem_t  menu_calibrate_max[];
#endif
static const menuitem_t  menu_calibrate[];
#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_sweep[];
#endif
static const menuitem_t  menu_settings[];
static const menuitem_t  menu_settings2[];
#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_lowoutput_settings[];
static const menuitem_t  menu_lowoutput_settings_max[];
#endif
extern bool dirty;
char range_text[20];
#ifdef TINYSA4
const char * const measurement_text[] = {MEASUREMENT_TEXT};
#endif

#ifdef TINYSA4
int input_is_calibrated(void)
{
  if (config.input_is_calibrated)
    return true;
  drawMessageBox("Error", (max2871?"First calibrate 100kHz to 7.25GHz input":"First calibrate 100kHz to 5.34GHz input"), 2000);
  redraw_request|= REDRAW_AREA;
  return false;
}

int output_is_calibrated(void)
{
  if (config.output_is_calibrated)
    return true;
  drawMessageBox("Error", "First calibrate 30MHz output", 2000);
  redraw_request|= REDRAW_AREA;
  return false;
}

static int unlock_internals = 0;

static UI_FUNCTION_ADV_CALLBACK(menu_internals_acb)
{
  (void)data;
  (void)item;
  if (b){
    return;
  }
  if (unlock_internals != 5432) {
    kp_help_text = "Internals access code";
    ui_mode_keypad(KM_CODE);
    if (uistat.value != 5432) {
      return;
    }
    unlock_internals = 5432;
  }
  menu_push_submenu(menu_settings2);
}

#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_sweep_acb)
{
  (void)data;
  (void)item;
  if (b){
    if (setting.level_sweep != 0 || get_sweep_frequency(ST_SPAN) != 0)  {
#ifdef TINYSA4
      plot_printf(b->text, sizeof b->text, "SW:%.3Q-%.3QHz %+ddB %.3Fs",
                  get_sweep_frequency(ST_START), get_sweep_frequency(ST_STOP),
#else
      plot_printf(b->text, sizeof b->text, "SW:%3.2fMHz %+ddB %.3Fs",
                  get_sweep_frequency(ST_SPAN) / 1000000.0,
#endif
                  (int)setting.level_sweep,
                  setting.sweep_time_us/(float)ONE_SECOND_TIME);
    }
    else
      plot_printf(b->text, sizeof b->text, "SWEEP: OFF");
    return;
  }
  menu_push_submenu(menu_sweep);
}
#endif

#ifdef __SWEEP_RESTART__
static UI_FUNCTION_ADV_CALLBACK(menu_restart_acb){
  (void)item;
  (void)data;
  if(b){
#ifdef __BURST__
    if (setting.modulation == MO_BURST)
      plot_printf(b->text, sizeof b->text, "START BURST");
    else
#endif
    if (setting.sweep) {
      if (current_index >= 0) {
        float current_level = setting.level + ((float)current_index)* setting.level_sweep / (float)sweep_points;
        plot_printf(b->text, sizeof b->text, "STOP %5.3QHz %+.1fdBm", getFrequency(current_index), current_level);
      } else
        plot_printf(b->text, sizeof b->text, "STOP SWEEP");
    }
    else
      plot_printf(b->text, sizeof b->text, "START SWEEP");
    return;
  }
#ifdef __BURST__
  if (setting.modulation == MO_BURST) {
    burst_trigger();                      // COUNT bursts, or restart the continuous bursts
    return;
  }
#endif
  setting.sweep = !setting.sweep;
  dirty = true;
}
#endif

#ifdef __CURVE_EDIT__

float local_actual_level;
int current_curve;
int current_curve_index;

static UI_FUNCTION_ADV_CALLBACK(menu_curve_acb)
        {
  (void)item;
  if (b){
    plot_printf(b->text, sizeof b->text, "%8.3QHz %+4.1fdB",
                config.correction_frequency[current_curve][data],
                config.correction_value[current_curve][data]);
    return;
  }
  int old_m = 0;
  (void)old_m;
  switch(current_curve) {
#ifdef TINYSA4
  case CORRECTION_LOW_OUT:
  case CORRECTION_LOW_OUT_DIRECT:
  case CORRECTION_LOW_OUT_ADF:
  case CORRECTION_LOW_OUT_MIXER:
    { int old_m;
    old_m = setting.mode;
    reset_settings(M_GENLOW);
    force_signal_path=true;
    dirty = true;
    test_output_drive = -1;
    test_path = PATH_LOW + current_curve - CORRECTION_LOW_OUT;  // This assumes the order is the SAME!!!!!
    set_level(-35);
    set_sweep_frequency(ST_CW, config.correction_frequency[current_curve][data]);
    setting.mute = false;
    perform(false, 0, config.correction_frequency[current_curve][data], false);
    perform(false, 1, config.correction_frequency[current_curve][data], false);
    plot_printf(uistat.text, sizeof uistat.text, "Level of %.3QHz output",
                config.correction_frequency[current_curve][data]);
    kp_help_text = uistat.text;
    kp_buf[0]=0;
    ui_mode_keypad(KM_LEVEL);

    if (kp_buf[0] != 0) {
      float new_offset = (-35.0) - uistat.value + config.correction_value[current_curve][data];        // calculate offset based on difference between measured peak level and known peak level
      if (new_offset > -25 && new_offset < 25) {
        config.correction_value[current_curve][data] = new_offset;
        config_save();
      }
    }
    reset_settings(old_m);
    }
    break;
  case CORRECTION_LNA_DIRECT:
  case CORRECTION_LNA_HARM:
  case CORRECTION_LNA:
  case CORRECTION_LNA_ULTRA:
    reset_settings(M_LOW);
    setting.extra_lna = true;
    goto common;
#else
  case CORRECTION_LOW_OUT:
    old_m = setting.mode;
    reset_settings(M_GENLOW);
    goto common_out;
//  case CORRECTION_HIGH_OUT:
//    old_m = setting.mode;
//    reset_settings(M_GENHIGH);
    common_out:
    dirty = true;
    set_level(-25);
    set_sweep_frequency(ST_CW, config.correction_frequency[current_curve][data]);
    setting.mute = false;
    perform(false, 0, config.correction_frequency[current_curve][data], false);
    perform(false, 1, config.correction_frequency[current_curve][data], false);
    plot_printf(uistat.text, sizeof uistat.text, "Level of %.3QHz output",
                config.correction_frequency[current_curve][data]);
    kp_help_text = uistat.text;
    kp_buf[0]=0;
    ui_mode_keypad(KM_LEVEL);

    if (kp_buf[0] != 0) {
      float new_offset = (-25.0) - uistat.value + config.correction_value[current_curve][data];        // calculate offset based on difference between measured peak level and known peak level
      if (new_offset > -25 && new_offset < 25) {
        config.correction_value[current_curve][data] = new_offset;
        config_save();
      }
    }
    reset_settings(old_m);
    break;
#endif

#ifdef TINYSA4
  case CORRECTION_DIRECT:
  case CORRECTION_HARM:
  case CORRECTION_LOW_ULTRA:
    goto common;
#else
  case CORRECTION_HIGH_IN:
    reset_settings(M_HIGH);
    goto common;
#endif
  case CORRECTION_LOW_IN:
    reset_settings(M_LOW);
    common:
    set_sweep_frequency(ST_SPAN,   1000000);
    set_sweep_frequency(ST_CENTER, config.correction_frequency[current_curve][data]);
    setting.step_delay_mode = SD_PRECISE;
    setting.repeat = 10;
    current_curve_index = data;
    force_signal_path = true;
    test_path = current_curve;
    menu_push_submenu(menu_curve_confirm);
    break;
  }
}

extern float peakLevel;

UI_FUNCTION_CALLBACK(menu_curve_confirm_cb)
{
  (void)item;
  if (data) {
    set_actual_correction_value(current_curve,current_curve_index, local_actual_level);
//    float new_offset = local_actual_level - peakLevel + config.correction_value[current_curve][current_curve_index];        // calculate offset based on difference between measured peak level and known peak level
//    if (new_offset > -30 && new_offset < 30) {
//      config.correction_value[current_curve][current_curve_index] = new_offset;
    config_save();
  }
  force_signal_path = false;
  menu_move_back(false);
}

#if 0
UI_FUNCTION_CALLBACK(menu_noise_figure_confirm_cb)
{
  (void)item;
  if (data) {
    if (measured_noise_figure > 3 && measured_noise_figure < 15) {
      config.noise_figure = measured_noise_figure;
      config_save();
      nf_gain = 0.00001;                            // almost zero
      set_measurement(M_NF_VALIDATE);               // Continue to validate
      return;
    }
  }
  menu_move_back(false);
}
#endif

static UI_FUNCTION_CALLBACK(menu_input_curve_prepare_cb)
{
  (void)item;
#ifdef TINYSA4
  if (!input_is_calibrated())
    return;
#endif
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = data;
    menu_push_submenu(menu_curve);
  }
}
#ifdef TINYSA3
#if 0   // Not enabled currently
static UI_FUNCTION_CALLBACK(menu_high_curve_prepare_cb)
{
  (void)item;
  (void)data;
#ifdef TINYSA4
  if (!input_is_calibrated())
    return;
#endif
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_HIGH_IN;
    menu_push_submenu(menu_curve);
  }
}
#endif
#endif
#if 0
static UI_FUNCTION_CALLBACK(menu_lna_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_LNA;
    menu_push_submenu(menu_curve);
  }
}

static UI_FUNCTION_CALLBACK(menu_lna_u_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_LNA_ULTRA;
    menu_push_submenu(menu_curve);
  }
}

static UI_FUNCTION_CALLBACK(menu_lna_h_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_LNA_HARM;
    menu_push_submenu(menu_curve);
  }
}

static UI_FUNCTION_CALLBACK(menu_ultra_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_LOW_ULTRA;
    menu_push_submenu(menu_curve);
  }
}

static UI_FUNCTION_CALLBACK(menu_direct_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_LOW_ULTRA;
    menu_push_submenu(menu_curve);
  }
}

static UI_FUNCTION_CALLBACK(menu_harm_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!input_is_calibrated())
    return;
  kp_help_text = "Enter actual input level";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    local_actual_level = uistat.value;
    current_curve = CORRECTION_HARM;
    menu_push_submenu(menu_curve);
  }
}
#endif

static UI_FUNCTION_CALLBACK(menu_output_curve_prepare_cb)
{
  (void)item;
  (void)data;
#ifdef TINYSA4
  if (!output_is_calibrated())
    return;
#endif
  current_curve = data;
  menu_push_submenu(menu_curve);
}

#if 0
static UI_FUNCTION_CALLBACK(menu_output_ultra_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!output_is_calibrated())
    return;
  current_curve = CORRECTION_LOW_OUT_MIXER;
  menu_push_submenu(menu_curve);
}

static UI_FUNCTION_CALLBACK(menu_output_direct_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!output_is_calibrated())
    return;
  current_curve = CORRECTION_LOW_OUT_DIRECT;
  menu_push_submenu(menu_curve);
}

static UI_FUNCTION_CALLBACK(menu_output_adf_curve_prepare_cb)
{
  (void)item;
  (void)data;
  if (!output_is_calibrated())
    return;
  current_curve = CORRECTION_LOW_OUT_ADF;
  menu_push_submenu(menu_curve);
}
#endif
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_output_level_acb)
{
  (void)item;
  (void)data;
  if (b){
    return;
  }
  int old_m = setting.mode;
  reset_settings(M_GENLOW);
#ifdef TINYSA4
#define TEST_LEVEL -30
#else
#define TEST_LEVEL -25
#endif
  set_level(TEST_LEVEL);
  set_sweep_frequency(ST_CW, 30000000);
  setting.mute = false;
  perform(false, 0, 30000000, false);
  perform(false, 1, 30000000, false);
  kp_help_text = "Enter actual level of 30MHz output";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    float old_offset = config.low_level_output_offset;
//    if (!config.input_is_calibrated) old_offset = 0;
    volatile float new_offset = old_offset + (uistat.value - (TEST_LEVEL));        // calculate offset based on difference between measured peak level and known peak level
    if (uistat.value == 100) { new_offset = 0; config.input_is_calibrated = false; }
    if (new_offset > -15 && new_offset < 15) {
      config.output_is_calibrated = true;
      config.low_level_output_offset = new_offset;
      config_save();
    }
  }
  reset_settings(old_m);
}
#endif

#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_output_level2_acb)
{
  (void)item;
  (void)data;
  if (b){
    return;
  }
  if (!output_is_calibrated())
    return;
  int old_m = setting.mode;
  reset_settings(M_GENLOW);
  set_level(-30);
  set_sweep_frequency(ST_CW, 1000000000);
  setting.mute = false;
  perform(false, 0, 1000000000, false);
  perform(false, 1, 1000000000, false);
  kp_help_text = "Enter actual level of 1GHz output";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    float old_offset = config.direct_level_output_offset;
    float new_offset = (-30.0) - uistat.value  + old_offset;        // calculate offset based on difference between measured peak level and known peak level
    if (new_offset > -10 && new_offset < 10) {
      config.direct_level_output_offset = new_offset;
      config_save();
    }
  }
  reset_settings(old_m);
}
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_output_level3_acb)
{
  (void)item;
  (void)data;
  if (b){
    return;
  }
  if (!output_is_calibrated())
    return;
  int old_m = setting.mode;
  reset_settings(M_GENLOW);

  force_signal_path = true;
  test_path = PATH_LEAKAGE;
  test_output_drive = -1;

  set_level(-30);
  set_sweep_frequency(ST_CW, 1200000000);
  setting.mute = false;
  perform(false, 0, 1200000000, false);
  perform(false, 1, 1200000000, false);
  kp_help_text = "Enter actual level of 1.2GHz output";
  kp_buf[0]=0;
  ui_mode_keypad(KM_LEVEL);
  if (kp_buf[0] != 0) {
    float old_offset = config.adf_level_offset;
    float new_offset = (-30.0) - uistat.value  + old_offset;        // calculate offset based on difference between measured peak level and known peak level
    if (new_offset > -10 && new_offset < 10) {
      config.adf_level_offset = new_offset;
      config_save();
    }
  }
  force_signal_path = false;
  reset_settings(old_m);
}
#endif

#endif

#ifdef TINYSA4
static const int item_to_mode[2] = { 0,2 };
#else
static const int item_to_mode[4] = { 0,1,2,3 };
#endif
static UI_FUNCTION_ADV_CALLBACK(menu_mode_acb)
{
  (void)data;
  item = item_to_mode[item];
  if (b){
    if (item == setting.mode)  {
      b->param_1.text = "Return";
      b->bg = LCD_MENU_ACTIVE_COLOR;
      b->border = BUTTON_BORDER_FALLING | MENU_BUTTON_BORDER;
    }
    else
      b->param_1.text = "Switch";
    return;
  }
  set_mode(item);
//  draw_cal_status();
  switch (item) {
  case 0:
//    if (setting.mode != M_LOW)
//      set_mode(M_LOW);
    menu_move_back(true);
    break;
  case 1:
//    if (setting.mode != M_HIGH)
//      set_mode(M_HIGH);
    menu_move_back(true);
    break;
  case 2:
    menu_push_submenu(menu_lowoutputmode);
    break;
  case 3:
    menu_push_submenu(menu_highoutputmode);
    break;
  }
  redraw_request |= REDRAW_CAL_STATUS;
}

// After a preset load: a generator preset starts with the output off, a mode change shows the menu of the new mode
static void menu_preset_loaded(int old_mode)
{
#ifdef __SIGINT__
  if (MODE_OUTPUT(setting.mode)) {      // receive-only: a generator preset is not used
    set_mode(M_LOW);
    menu_move_top();
    ui_mode_normal();
    drawMessageBox("Receive-only", "Generator preset ignored", 2000);
    redraw_request |= REDRAW_AREA;
    return;
  }
#endif
  bool output = MODE_OUTPUT(setting.mode);
  if (output)
    setting.mute = true;
  if (setting.mode == old_mode) {
    menu_move_back(!output);      // a generator returns to its form menu
    return;
  }
  menu_move_top();
  if (output)
    menu_push_submenu(setting.mode == M_GENLOW ? menu_lowoutputmode : menu_highoutputmode);
  else
    ui_mode_normal();
}

static UI_FUNCTION_ADV_CALLBACK(menu_load_preset_acb)
{
  (void)item;
  if(b){
    setting_t *p = caldata_pointer(data);
    if (p) {
#ifdef TINYSA4
      if (p->preset_name[0])
        plot_printf(b->text, sizeof(b->text), "LOAD\n\b%s", p->preset_name);
      else
#endif
        plot_printf(b->text, sizeof(b->text), "%.6FHz\n%.6FHz", (float)p->frequency0, (float)p->frequency1);
    } else
      plot_printf(b->text, sizeof(b->text), "EMPTY %d", (int)data);
    return;
  }
  int old_mode = setting.mode;
  if (caldata_recall(data) == -1) {
    if (data == 0)
      reset_settings(setting.mode);  // Restore factory defaults
  }
  menu_preset_loaded(old_mode);
}

static UI_FUNCTION_ADV_CALLBACK(menu_store_preset_acb)
{
  (void)item;
  if(b){
#if 1
    setting_t *p = caldata_pointer(data);
    if (p) {
#ifdef TINYSA4
      if (p->preset_name[0])
        plot_printf(b->text, sizeof(b->text), "STORE\n\b%s", p->preset_name);
      else
#endif
        plot_printf(b->text, sizeof(b->text), "%.6FHz\n%.6FHz", (float)p->frequency0, (float)p->frequency1);
    } else
      plot_printf(b->text, sizeof(b->text), "STORE %d", (int)data);
#else
    b->param_1.u = data;
#endif
    return;
  }
  if (data >= 100) {
    reset_settings(M_LOW);  // Restore all defaults in Low mode
    set_refer_output(-1);
 //   setting.mode = -1;
    if (data == 101) clear_backup();
    data = 0;
  }
#ifdef TINYSA4
  else {
    // Offer the name of the active preset, so a single ENTER keeps it: the SD file
    // it was loaded from, else the name it was stored under
    const char *name = setting.preset_name;
    int len = strlen(name);
#ifdef __SD_FILE_BROWSER__
    if (sd_preset_path[0]) {
      name = sd_preset_path;
      len = strlen(name);
      int ext = sizeof(".prs") - 1;
      if (len > ext && name[len - ext] == '.')
        len -= ext;
    }
#endif
    if (len > PRESET_NAME_LENGTH - 1)             // show only what the slot can hold
      len = PRESET_NAME_LENGTH - 1;
    if (len > 0)
      ui_preset_keypad_text(name, len);
    kp_help_text = "Preset name";
    ui_mode_keypad(KM_PRESET_NAME);
  }
#endif
  caldata_save(data);
  menu_move_back(true);
}

#ifdef __SD_CARD_LOAD__
UI_FUNCTION_CALLBACK(menu_load_config_cb)
{
  (void)item;
  (void)data;
  sd_card_load_config("config.ini");
  ui_mode_normal();
}
#endif

UI_FUNCTION_CALLBACK(menu_autosettings_cb)
{
  (void)item;
  (void)data;
  reset_settings(setting.mode);

  markers_reset();
  //  set_refer_output(1);

  //  SetPowerLevel(100); // Reset
//  set_clear_storage();
  dirty = true;
  //  menu_move_back(true);   // stay in input menu
  ui_mode_normal();
//  draw_cal_status();
}

static UI_FUNCTION_CALLBACK(menu_scale_cb)
{
  (void)item;
  (void)data;
  kp_help_text = "Enter scale";
  kp_buf[0]=0;

  if (UNIT_IS_LINEAR(setting.unit))
    ui_mode_keypad(KM_LINEAR_SCALE);
  else
    ui_mode_keypad(KM_SCALE);
  ui_mode_normal();
}
#ifdef TINYSA4
//char hstart[6];

static UI_FUNCTION_ADV_CALLBACK(menu_calibrate_normal_acb)
{
  (void)item;
  if(b){
    plot_printf(uistat.text, sizeof uistat.text, "%.3Q", (config.harmonic_start?config.harmonic_start:ULTRA_MAX_FREQ));
    b->param_1.text = uistat.text;
    return;
  }
  if (data == 0)
    menu_push_submenu(menu_calibrate_normal);
}

static UI_FUNCTION_ADV_CALLBACK(menu_calibrate_harmonic_acb)
{
  (void)item;
  if(b){
    plot_printf(uistat.text, sizeof uistat.text, "%.3Q", (config.harmonic_start?config.harmonic_start:ULTRA_MAX_FREQ));
    b->param_1.text = uistat.text;
    return;
  }
  if (data == 0)
    menu_push_submenu(menu_calibrate_harmonic);
}
#endif

#ifdef __CALIBRATE__
static UI_FUNCTION_CALLBACK(menu_calibrate_cb)
{
  (void)data;
  (void)item;
  switch (data) {
  case 1:
    sweep_mode = SWEEP_CALIBRATE;
#ifdef TINYSA4
    menu_move_back(false);
#endif
    menu_move_back(true);
    break;
  case 2:
    reset_calibration();
    break;
#ifdef TINYSA4
  case 3:
    if (!input_is_calibrated())
      return;
    sweep_mode = SWEEP_CALIBRATE_HARMONIC;
    menu_move_back(false);
    menu_move_back(true);
    break;
#endif
  }
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_scanning_speed_acb)
{
  (void)item;
  if(b){
    b->icon = data == setting.step_delay_mode ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  set_step_delay(data);
#ifdef __SIGINT__
  menu_move_back(false);
#else
  ui_mode_normal();
#endif
}

#define CONFIG_MENUITEM_TOUCH_CAL   0
#define CONFIG_MENUITEM_TOUCH_TEST  1
#define CONFIG_MENUITEM_SELFTEST    2
#define CONFIG_MENUITEM_VERSION     3
#define CONFIG_MENUITEM_CALIBRATE   4
#define CONFIG_MENUITEM_NOTEPAD     5
#ifdef __SIGINT__
static void field_about(void);
#endif
static UI_FUNCTION_CALLBACK(menu_config_cb)
{
  (void)item;
#ifdef __SIGINT__
  // Their screens are laid out for landscape only
  if (sigint_portrait && (data == CONFIG_MENUITEM_SELFTEST || data == CONFIG_MENUITEM_CALIBRATE)) {
    drawMessageBox("Landscape only", "Settings > Display > Layout", 2000);
    return;
  }
#endif
  switch (data) {
  case CONFIG_MENUITEM_TOUCH_CAL:
    touch_cal_exec();
    break;
#ifndef __SIGINT_NO_LAB__
  case CONFIG_MENUITEM_TOUCH_TEST:
    touch_draw_test();
    break;
#endif
#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
    case CONFIG_MENUITEM_NOTEPAD:
    touch_notepad();
    break;
#endif
  case CONFIG_MENUITEM_SELFTEST:
    sweep_mode = 0;         // Suspend sweep to save time
    menu_move_back(true);
    setting.test = 0;
    setting.test_argument = 0;
    sweep_mode = SWEEP_SELFTEST;
    return;
  case CONFIG_MENUITEM_VERSION:
#ifdef __SIGINT__
    field_about();
    return;
#else
    show_version();
    break;
#endif
  case CONFIG_MENUITEM_CALIBRATE:
//#ifdef TINYSA4
//    menu_push_submenu(max2871?menu_calibrate_max:menu_calibrate);
//#else
    menu_push_submenu(menu_calibrate);
//#endif
    return;
  }
  ui_mode_normal();
  redraw_frame();
  request_to_redraw_grid();
}

#ifdef TINYSA4
static UI_FUNCTION_CALLBACK(menu_lock_display_cb)
{
  (void)item;
  (void)data;
  setting.lock_display = data;
  ui_mode_normal();
#ifdef __SIGINT__
  if (data) drawMessageBox("Touch locked","Press jog to unlock",1500);
#endif
}
#endif

#ifdef __HAS_DFU__
static UI_FUNCTION_CALLBACK(menu_dfu_cb)
{
  (void)data;
  (void)item;
  enter_dfu();
}
#endif

#ifdef __LISTEN__
static UI_FUNCTION_ADV_CALLBACK(menu_listen_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = (setting.listen) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  setting.listen = !setting.listen;
  ui_mode_normal();
  redraw_frame();
  request_to_redraw_grid();
}
#endif
#ifdef TINYSA4

static UI_FUNCTION_ADV_CALLBACK(menu_jog_jump_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = (setting.jog_jump) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  setting.jog_jump = !setting.jog_jump;
  ui_mode_normal();
}

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_lowoutput_settings_acb)
{
  static char mode_string[26];
  (void)item;
  if (b){
    if (data == 255) {
      plot_printf(mode_string, sizeof mode_string, "%s%s%s%s%s",
                  (!force_signal_path ? "" : path_text[test_path]),
                  (get_sweep_frequency(ST_START) < MINIMUM_DIRECT_FREQ ? " SINE" : "" ),
                  (get_sweep_frequency(ST_STOP) >= MINIMUM_DIRECT_FREQ ? " SQUARE WAVE" : ""),
                  (get_sweep_frequency(ST_STOP) > MAX_LOW_OUTPUT_FREQ && setting.mixer_output ? " MIXER" : ""),
                  (LO_harmonic ? " HARM" : "")
                  );
      b->param_1.text = mode_string;
      return; }
    b->icon = data == setting.mixer_output ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  switch(data) {
  case 255:
    menu_push_submenu(max2871?menu_lowoutput_settings_max:menu_lowoutput_settings);
    return;
  case 0:
    setting.mixer_output = false;
    dirty = true;
    update_min_max_freq();
    set_sweep_frequency(ST_CENTER,get_sweep_frequency(ST_CENTER)); // Just to update center if above 4.4GHz
    break;
  case 1:
    setting.mixer_output = true;
    dirty = true;
    update_min_max_freq();
    break;
  }
  menu_move_back(false);
}
#endif

#endif
#ifndef __SIGINT_NO_LAB__
// const int menu_modulation_value[]={MO_NONE,MO_AM, MO_NFM, MO_WFM, MO_EXTERNAL};
const char * const menu_modulation_text[MO_MAX]=
{  "None", "AM 30%",
#ifdef TINYSA4
   "FM 2.5kHz",
   "FM 3kHz",
   "FM 5kHz",
#else
   "FM 3kHz",
#endif
   "FM 75kHz", "External",
#ifdef __BURST__
   "Burst",
#endif
};

static UI_FUNCTION_ADV_CALLBACK(menu_modulation_acb)
{
  (void)item;
  if (b){
    plot_printf(b->text, sizeof b->text, "%s", menu_modulation_text[data]);
    b->icon = data == setting.modulation ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
//Serial.println(item);
  if (data) {
    set_sweep_frequency(ST_SPAN, 0);      // No other scanning allowed when modulation is on!!!!!
    set_level_sweep(0);
  }
  set_modulation(data);
//  menu_move_back(false);  // Don't move back
}

static UI_FUNCTION_ADV_CALLBACK(menu_level_in_dBuV)
{
  (void)item;
  (void)data;
  if (b){
    b->icon = setting.dBuV ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  setting.dBuV = !setting.dBuV;
  menu_move_back(false);
}

#ifdef TINYSA4
static UI_FUNCTION_ADV_CALLBACK(menu_audible_harmonic)
{
  (void)item;
  (void)data;
  if (b){
#ifdef __BURST__
    if (setting.modulation == MO_BURST) {         // blank button, CTCSS has no meaning for a burst
      b->text[0] = 0;
      return;
    }
#endif
    plot_printf(b->text, sizeof b->text, "CTCSS + 1 kHz");
    b->icon = (config.wfm_1khz_harmonic && setting.modulation_frequency < MAX_CTCSS_FREQ) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
#ifdef __BURST__
  if (setting.modulation == MO_BURST)
    return;
#endif
  if (setting.modulation_frequency >= MAX_CTCSS_FREQ)
    return;
  config.wfm_1khz_harmonic = config.wfm_1khz_harmonic ? 0 : 100;  // Toggle between off and 100%
  dirty = true;
//  menu_move_back(false);
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_smodulation_acb){
  (void)item;
  (void)data;
  if(b){
    if (setting.modulation == MO_NONE || setting.modulation == MO_EXTERNAL)
      plot_printf(b->text, sizeof b->text, "MOD: %s", menu_modulation_text[setting.modulation]);
    else {
#ifdef TINYSA4
#ifdef __BURST__
      if (setting.modulation == MO_BURST) {
        if (!setting.mixer_output && get_sweep_frequency(ST_STOP) >= MAX_LOW_OUTPUT_FREQ)  // output straight from the ADF, the Si4468 can not key it
          plot_printf(b->text, sizeof b->text, "MOD: BURST N/A");
        else
          plot_printf(b->text, sizeof b->text, setting.burst_count ? "MOD: BURST %.3Fs/%.3Fs x%d" : "MOD: BURST %.3Fs/%.3Fs",
                      setting.burst_on_time, setting.burst_period, setting.burst_count);
      } else
#endif
      if (setting.modulation == MO_AM)
        plot_printf(b->text, sizeof b->text, "MOD: %8.4FHz AM %d%%", setting.modulation_frequency, setting.modulation_depth_x100);
      else
        plot_printf(b->text, sizeof b->text, "MOD: %8.4FHz FM %4QHz", setting.modulation_frequency, (freq_t)(setting.modulation_deviation_div100*100));
#else
      plot_printf(b->text, sizeof b->text, "MOD: %4dHz %s", (int)(setting.modulation_frequency), menu_modulation_text[setting.modulation]);
#endif
    }
    return;
  }
  menu_push_submenu(menu_modulation);
}
#endif

//                               0      1       2       3      4      5      6      7
const char *const menu_reffer_text[]={"OFF","30MHz","15MHz","10MHz","4MHz","3MHz","2MHz","1MHz"};
static UI_FUNCTION_ADV_CALLBACK(menu_reffer_acb)
{
  (void)item;
  if (b){
    b->icon = setting.refer == ((int)data-1) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    b->param_1.text = menu_reffer_text[data];
    return;
  }
//Serial.println(item);
  set_refer_output((int)data - 1);
  menu_move_back(false);
//  ui_mode_normal();   // Stay in menu mode
//  draw_cal_status();
}

static UI_FUNCTION_ADV_CALLBACK(menu_sreffer_acb){
  (void)item;
  (void)data;
  if(b){
    b->param_1.text = menu_reffer_text[setting.refer+1];
    return;
  }
  menu_push_submenu(menu_reffer);
}

#ifdef TINYSA3
static UI_FUNCTION_ADV_CALLBACK(menu_lo_drive_acb)
{
  (void)item;
  if(b){
    b->param_1.i = drive_dBm[data];
    b->icon = data == setting.lo_drive ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
//Serial.println(item);
  set_lo_drive(data);
  menu_move_back(false);
//  ui_mode_normal();
//  draw_cal_status();
}
#else
static UI_FUNCTION_ADV_CALLBACK(menu_mixer_drive_acb)
{
  (void)item;
  if(b){
    b->param_1.i = data;
    b->icon = data == setting.lo_drive ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
//Serial.println(item);
  set_lo_drive(data);
  menu_move_back(false);
//  ui_mode_normal();
//  draw_cal_status();
}
#endif

#if 0
static UI_FUNCTION_ADV_CALLBACK(menu_sdrive_acb){
  (void)item;
  (void)data;
  if(b){
#ifdef TINYSA4
    b->param_1.i = setting.lo_drive;
#else
    b->param_1.i = drive_dBm[setting.lo_drive] + (setting.mode==M_GENHIGH ? setting.external_gain : 0);
#endif
    return;
  }
  menu_push_submenu(menu_drive_wide);
}
#endif

#ifdef __SPUR__
static UI_FUNCTION_ADV_CALLBACK(menu_spur_acb)
{
  (void)data;
  (void)item;
  if (b){
    if (setting.mode == M_LOW) {
      b->param_1.text = "SPUR\nREMOVAL";
      b->icon = AUTO_ICON(setting.spur_removal);
    } else {
      b->param_1.text = "MIRROR\nMASKING";
#ifdef TINYSA4
      b->icon = AUTO_ICON(setting.mirror_masking ? 1 : 0);  // mirror_masking does not yet have an auto mode so this is never an auto icon
#else
      b->icon = setting.mirror_masking == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
#endif
    }
    return;
  }
  if (setting.mode == M_LOW) {
    toggle_spur();
  } else
    toggle_mirror_masking();
#ifndef __SIGINT__
  ui_mode_normal();
#endif
}
#if 0
#ifdef __HARMONIC__
static UI_FUNCTION_ADV_CALLBACK(menu_harmonic_spur_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = AUTO_ICON(setting.spur_removal);
    return;
  }
  toggle_spur();
  ui_mode_normal();
}#endif
#endif
#endif
#endif

#ifdef __ULTRA__
#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_debug_spur_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = debug_spur == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  toggle_debug_spur();
  //  menu_move_back();
  ui_mode_normal();
}
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_debug_level_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = debug_level == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  toggle_debug_level();
  //  menu_move_back();
  ui_mode_normal();
}
#endif
#endif

#ifdef TINYSA4
static UI_FUNCTION_ADV_CALLBACK(menu_hide_21MHz_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = config.hide_21MHz == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  config.hide_21MHz = ! config.hide_21MHz;
  //  menu_move_back();
  ui_mode_normal();
}

static UI_FUNCTION_ADV_CALLBACK(menu_progress_bar_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = progress_bar == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  progress_bar = !progress_bar;
  //  menu_move_back();
  ui_mode_normal();
}

static UI_FUNCTION_ADV_CALLBACK(menu_extra_lna_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = setting.extra_lna == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  toggle_extra_lna();
  //  menu_move_back(false);
  ui_mode_normal();
}
#ifndef __NEW_SWITCHES__
static UI_FUNCTION_ADV_CALLBACK(menu_adf_out_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = config.high_out_adf4350 == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  toggle_high_out_adf4350();
  //  menu_move_back(false);
  ui_mode_normal();
}
#endif

#ifdef __WAIT_CTS_WHILE_SLEEPING__
volatile int sleep = 0;
static UI_FUNCTION_ADV_CALLBACK(menu_sleep_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = sleep == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  sleep = !sleep;
}
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_debug_avoid_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = debug_avoid == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  toggle_debug_avoid();
  //  menu_move_back();
  ui_mode_normal();
}
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_debug_freq_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = debug_frequencies == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  debug_frequencies = ! debug_frequencies;
  //  menu_move_back();
  ui_mode_normal();
}
#endif


static UI_FUNCTION_ADV_CALLBACK(menu_linear_averaging_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = linear_averaging == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  linear_averaging = ! linear_averaging;
  dirty = true;
  //  menu_move_back();
  ui_mode_normal();
}

static UI_FUNCTION_ADV_CALLBACK(menu_audio_agc_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = config.no_audio_agc ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  config.no_audio_agc = ! config.no_audio_agc;
  dirty = true;
  config_save();
  //  menu_move_back();
  ui_mode_normal();
}


#endif

#ifdef __ULTRA__
static UI_FUNCTION_ADV_CALLBACK(menu_ultra_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = config.ultra == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  if (!config.ultra) {
    drawMessageBox("Info", "Visit tinysa.org/ultra for unlock code", 2000);

    kp_help_text = "Ultra unlock code";
    uistat.value = 0;  // Cancel must not reuse the last numeric entry.
    ui_mode_keypad(KM_CODE);
    if (uistat.value != 4321) {
#ifdef __SIGINT__
      ui_mode_menu();
#endif
      return;
    }
  }
  config.ultra = !config.ultra;
  config_save();
  reset_settings(M_LOW);
  if (config.ultra){
    set_sweep_frequency(ST_START, 0);
    set_sweep_frequency(ST_STOP, 3000000000ULL);
  }
  //  menu_move_back(false);
  ui_mode_normal();
}

static UI_FUNCTION_ADV_CALLBACK(menu_direct_acb)
{
  (void)data;
  (void)item;
  if (b){
    b->icon = config.direct == 0 ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  config.direct = !config.direct;
  config_save();
  //  menu_move_back(false);
  ui_mode_normal();
}

#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_CALLBACK(menu_clearconfig_cb)
{
  (void)data;
  (void)item;
  kp_help_text = "Clear unlock code";
  ui_mode_keypad(KM_CODE);
  if (uistat.value != 1234) {
    drawMessageBox("Error", "Incorrect code, use 1234", 2000);
    redraw_request|= REDRAW_AREA;
    return;
  }
  clear_all_config_prop_data();
#ifndef TINYSA4
#define SCB_AIRCR_VECTKEYSTAT_LSB 16
#define SCB_AIRCR_VECTKEYSTAT       (0xFFFF << SCB_AIRCR_VECTKEYSTAT_LSB)
#define SCB_AIRCR_VECTKEY       (0x05FA << SCB_AIRCR_VECTKEYSTAT_LSB)
#define SCB_AIRCR_SYSRESETREQ         (1 << 2)
  SCB->AIRCR = SCB_AIRCR_VECTKEY | SCB_AIRCR_SYSRESETREQ;
          while(true);
#else
  rccEnableWWDG(FALSE);
  WWDG->CFR = 0x60;
  WWDG->CR = 0xff;
  /* wait forever */
#endif
  while (1)
    ;
}
#endif

#ifdef __SIGINT__
extern bool sigint_bands_from_bar;
#endif
float nf_gain;
const char * const averageText[] = { "OFF", "MINH", "MAXH", "MAXD", " AVER4", "A16", "AVER", "QUASI", "TABLE", "DECONV"};

#ifdef __SIGINT_NO_LAB__
static void watch_scan_stop(void);
// Stage a keypad value until the operator confirms it.
static bool pending_number;
static bool field_number(int mode, char *help)
{
  bool from_bar=sigint_bands_from_bar;
  pending_number=true;
  kp_help_text=help;
  ui_mode_keypad(mode);
  sigint_bands_from_bar=from_bar;
  if (!pending_number) return true;
  pending_number=false;
  return false;
}

static const char *field_running(void);
static uint8_t zoom_n;
// Older presets may still contain a measurement mode.
static void measure_end(void)
{
  if (setting.measurement==M_OFF) return;
  markers_reset();
  set_average(0,AV_OFF);
  set_measurement(M_OFF);
  set_RBW(0);
}
#else
// measure console command: the values the MEASURE menu asks with a keypad come from its arguments
static char **measure_argv;
static int measure_argc;

static void measure_keypad(int mode, char *help)
{
  if (measure_argv == NULL) {
    kp_help_text = help;
    ui_mode_keypad(mode);
    return;
  }
  char *arg = measure_argc-- > 0 ? *measure_argv++ : "0";  // only an optional value can be missing
  keypad_mode = mode;           // as if typed on the keypad
  uistat.value = my_atof(arg);
  uistat.freq_value = my_atoui(arg);
  set_numeric_value();
}

#define MEASURE_RESET() reset_settings(setting.mode)

static UI_FUNCTION_ADV_CALLBACK(menu_measure_acb)
{
  (void)item;
  if (b){
    b->icon = data == setting.measurement ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  menu_move_back(false);
#ifdef __NOISE_FIGURE__
  // Store the NF of a running TINYSA NF measurement: here, before markers_reset(), as the marker
  // info would show it (with the UI off nothing draws it)
  float nf = (data == M_NF_STORE && setting.measurement == M_NF_TINYSA) ? noise_figure() : 0;
#endif
  markers_reset();

  if ((data != M_OFF && setting.measurement != M_OFF) || data == M_OFF )
  {
    //      reset_settings(setting.mode);
    if (0) {
    no_measurement:
      drawMessageBox("Error", "Incorrect input", 2000);
      redraw_request|= REDRAW_AREA;

      data = M_OFF;
    }
    if (setting.measurement == M_LINEARITY) {
      TRACE_DISABLE(TRACE_STORED_FLAG);
    }
    set_average(0,AV_OFF);
//    set_external_gain(0.0);
#ifdef TINYSA4
    set_extra_lna(false);
#endif
  }
  switch(data) {
    case M_OFF:                                     // Off
//      set_measurement(M_OFF);
      break;
#ifndef __SIGINT_NO_LAB__
    case M_IMD:                                     // IMD
      reset_settings(setting.mode);
      for (int i = 1; i< MARKERS_MAX; i++) {
        markers[i].mtype = M_DELTA;
      }
      measure_keypad(KM_CENTER, "Frequency of fundamental");
      freq_t fundamental = uistat.value;
#ifdef __BANDS__
      measure_keypad(KM_CENTER, "Span (0=full span)");
      freq_t half_span = uistat.value/2;
      if (half_span > fundamental/2)
        half_span = fundamental/2;
      if (half_span != 0) {
        for (int i = 0; i< BANDS_MAX; i++) {
          setting.bands[i].start = fundamental*(i+1) - half_span;
          setting.bands[i].end = fundamental*(i+1) + half_span;
          setting.bands[i].enabled = true;
          setting.bands[i].name[0] = 0;
        }
        setting.multi_band = true;
        setting.multi_trace = false;
        update_bands();
      }
      else
#endif
      {
        set_sweep_frequency(ST_START, 0);
        set_sweep_frequency(ST_STOP, fundamental*(MARKERS_MAX+1));
      }
      set_average(0,AV_4);
//      set_measurement(M_IMD);
      break;
    case M_OIP3:                                     // OIP3
      reset_settings(setting.mode);
      for (int i = 0; i< 4; i++) {
        markers[i].enabled = M_ENABLED;
      }
      markers[1].mtype = M_TRACKING;
      measure_keypad(KM_CENTER, "Frequency of left signal");
      freq_t left =  uistat.value;
      measure_keypad(KM_CENTER, "Right signal");
      freq_t right =  uistat.value;
      set_sweep_frequency(ST_CENTER, (left+right)/2);
      freq_t local_span = (right - left)*10;
#ifdef TINYSA4
      if (local_span < 3000)
        local_span = 3000;
#else
      if (local_span < 30000)
        local_span = 30000;
#endif
      set_sweep_frequency(ST_SPAN, local_span);
      set_average(0,AV_4);
//      set_measurement(M_OIP3);
      break;
    case M_PHASE_NOISE:                             // Phase noise
      reset_settings(setting.mode);
      markers[1].enabled = M_ENABLED;
      markers[1].mtype = M_DELTA | M_NOISE;
      measure_keypad(KM_CENTER, "Frequency of signal");
      measure_keypad(KM_SPAN, "Frequency offset");
      set_sweep_frequency(ST_SPAN, uistat.value*4);
//      set_measurement(M_PHASE_NOISE);
      set_average(0,AV_4);

      break;
#endif
    case M_SNR:                             // STop band measurement
      MEASURE_RESET();
      measure_keypad(KM_CENTER, "Frequency of signal");
      measure_keypad(KM_SPAN, "Bandwidth");
      set_sweep_frequency(ST_SPAN, uistat.value*3);
//      set_measurement(M_SNR);
      set_average(0,AV_4);

      break;
    case M_PASS_BAND:                             // pass band measurement
//      reset_settings(setting.mode);
      markers[1].enabled = M_ENABLED;
      markers[2].enabled = M_ENABLED;
//      kp_help_text = "Frequency of signal";
//      ui_mode_keypad(KM_CENTER);
//      kp_help_text = "Width of signal";
//      ui_mode_keypad(KM_SPAN);
//      set_sweep_frequency(ST_SPAN, uistat.value*2);
      set_measurement(M_PASS_BAND);
//      SetAverage(4);

      break;
    case M_WIDTH:                             // occupied width measurement
//      reset_settings(setting.mode);
      markers[1].enabled = M_ENABLED;
      markers[2].enabled = M_ENABLED;
#ifdef __SIGINT__
      measure_keypad(KM_LEVEL, "dB below the peak, e.g. -26");
      if (uistat.value > 0) uistat.value = -uistat.value;   // "26" means 26 dB down
      if (uistat.value > -1.0f) {
        markers[1].enabled = markers[2].enabled = M_DISABLED;
        goto no_measurement;
      }
      sigint_width_dbc = uistat.value;    // kept apart: uistat.value is reused by every keypad
#else
      measure_keypad(KM_LEVEL, "dBc");
#endif
      set_measurement(M_WIDTH);
//      SetAverage(4);

      break;
#ifdef __LINEARITY__
    case M_LINEARITY:
      TRACE_ENABLE(TRACE_STORED_FLAG);
//      set_measurement(M_LINEARITY);
      break;
#endif
    case M_AM:                                     // AM
      MEASURE_RESET();
      for (int i = 1; i< 3; i++) {
        markers[i].enabled = M_ENABLED;
#ifdef TINYSA4
        markers[i].mtype = M_DELTA| M_TRACKING;
#else
//        markers[i].mtype = M_DELTA;// | M_TRACKING;
#endif
      }
#ifdef TINYSA4
      freq_t span;
#else
      freq_t center, span;
      markers[0].mtype = M_NORMAL; // M_REFERENCE | M_TRACKING;           // Not M_TRACKING!!!!
#endif
      measure_keypad(KM_CENTER, "Frequency of signal");
#ifdef TINYSA3
      center = uistat.value;
#endif
#ifdef TINYSA4
      measure_keypad(KM_SPAN, "Modulation frequency: 500hz .. 10kHz");
#else
      measure_keypad(KM_SPAN, "Modulation frequency: 3 .. 10kHz");
#endif
      span = uistat.value;
#ifdef TINYSA4
      if (span < 500 || span > 10000)
        goto no_measurement;
#endif
#ifdef TINYSA4
      set_RBW((span * 5 / 50) / 100);
#endif
      set_sweep_frequency(ST_SPAN, span * 5);
//      update_frequencies();                     // To ensure markers are positioned right!!!!!!
//      set_measurement(M_AM);
#ifndef TINYSA4
      set_marker_frequency(0, center);
      set_marker_frequency(1, center-span);
      set_marker_frequency(2, center+span);
#endif
      set_average(0,AV_4);
      break;
    case M_FM:                                     // FM
      MEASURE_RESET();
      for (int i = 1; i< 3; i++) {
        markers[i].enabled = M_ENABLED;
      }
      markers[0].mtype = M_NORMAL;              /// Not M_TRACKING !!!!
      measure_keypad(KM_CENTER, "Frequency of signal");
      set_marker_frequency(0, uistat.value);
#ifdef TINYSA4
      measure_keypad(KM_SPAN, "Modulation frequency: 50Hz .. 20kHz");
      if (uistat.value < 50 || uistat.value > 20000)
        goto no_measurement;
      set_RBW(uistat.value/300);
#else
      measure_keypad(KM_SPAN, "Modulation frequency: 1 .. 2.5kHz");
      if (uistat.value < 1000 || uistat.value > 2500)
        goto no_measurement;
      set_RBW(uistat.value/100);
#endif
      // actual_rbw_x10
#ifdef TINYSA4
      measure_keypad(KM_SPAN, "Frequency deviation: 3 .. 500kHz");
#define MINIMUM_DEVIATION   1500
#else
      measure_keypad(KM_SPAN, "Frequency deviation: 500Hz .. 500kHz");
#define MINIMUM_DEVIATION   12000
#endif
      if (uistat.value < MINIMUM_DEVIATION)
        uistat.value = MINIMUM_DEVIATION;   // minimum span
      set_sweep_frequency(ST_SPAN, uistat.value*4);
//      set_measurement(M_FM);
      break;
#ifndef __SIGINT_NO_LAB__
    case M_THD:
      set_average(0,AV_4);
//      set_measurement(M_THD);
      break;
#endif
#ifdef __CHANNEL_POWER__
    case M_CP:                             // channel power
      MEASURE_RESET();
      markers[0].enabled = M_DISABLED;
      measure_keypad(KM_CENTER, "Channel frequency");
      measure_keypad(KM_SPAN, "Channel width");
      set_sweep_frequency(ST_SPAN, uistat.value*3);
//      set_measurement(M_CP);
      break;
#endif
#ifdef __NOISE_FIGURE__
    case M_NF_TINYSA:
      reset_settings(setting.mode);
      set_refer_output(-1);
      nf_gain = 0;
      goto noise_figure;
    case M_NF_STORE:
      if (nf > 2 && nf < 20) {
        config.noise_figure = nf;
        config_save();
        data = M_NF_VALIDATE;               // Continue to validate
        goto validate;
      } else {
        drawMessageBox("Error", "NF out of range",1000);
        data = M_NF_TINYSA;               // Continue to measure
      }
      break;
    case M_NF_VALIDATE:
validate:
      nf_gain = 0.00001;                            // almost zero
      goto noise_figure;
    case M_NF_AMPLIFIER: ;                           // noise figure (';' lets GCC 7 accept the declaration below)
#if 0
      reset_settings(setting.mode);
      set_refer_output(-1);
#endif
      float old_gain = setting.external_gain;
      measure_keypad(KM_EXT_GAIN, "Amplifier Gain ");
      nf_gain = setting.external_gain;
      setting.external_gain = old_gain;
  noise_figure:
      markers[0].enabled = M_ENABLED;
      markers[0].mtype = M_NOISE | M_AVER;          // Not tracking
      set_extra_lna(true);
      set_attenuation(0);
      if (data == M_NF_TINYSA) {
        measure_keypad(KM_CENTER, "Noise center frequency");
        set_marker_frequency(0, uistat.value);
#if 0
        kp_help_text = "Noise span";
        ui_mode_keypad(KM_SPAN);
#else
        set_sweep_frequency(ST_SPAN, 100000);
#endif
        set_RBW(1000);  // 300kHz
      }

//      set_sweep_frequency(ST_SPAN, 0);
      set_average(0,AV_100);
      if (data == M_NF_TINYSA || data == M_NF_VALIDATE ) {
        menu_push_submenu(menu_measure_noise_figure);
        goto leave;
      }
      break;
#endif
#ifdef __BANDS__xx
    case M_BANDS:
      menu_push_submenu(menu_band_select);
      goto leave;
      break;
#endif
#ifdef __FFT_DECONV__
    case M_DECONV:
      set_average(0,AV_DECONV);
      break;
#endif
  }

//  selection = -1;
  ui_mode_normal();
  goto leave;       // to get rid of warning
leave:
  set_measurement(data);
//  draw_cal_status();
}

void ui_measure(int m, int argc, char *argv[])
{
  ui_mode_normal();
  menu_current_level = 0;
  measure_argc = argc;
  measure_argv = argv;
  menu_measure_acb(0, m, NULL);
  measure_argv = NULL;
}

#endif

static UI_FUNCTION_ADV_CALLBACK(menu_atten_acb)
{
  (void)item;
  (void)data;
  if(b){
    if  (MODE_HIGH(setting.mode)) {
      b->param_1.text = "0dB";
      b->icon = (setting.atten_step*30 == data) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    }
    else {
      b->param_1.text = "AUTO";
      b->icon = setting.auto_attenuation ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    }
    return;
  }
  if  (MODE_HIGH(setting.mode)) {
    setting.auto_attenuation = false;
    set_attenuation(0);
  } else
    set_auto_attenuation();
#ifdef __SIGINT__
  menu_move_back(false);
#else
  menu_move_back(true);
#endif
}

static UI_FUNCTION_ADV_CALLBACK(menu_atten_high_acb)
{
  (void)item;
  if(b){
    b->icon = (setting.atten_step*30 == data) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  setting.auto_attenuation = false;
  set_attenuation(data);
#ifdef __SIGINT__
  menu_move_back(false);
#else
  menu_move_back(true);
#endif
}

static UI_FUNCTION_ADV_CALLBACK(menu_reflevel_acb)
{
  (void)item;
  (void)data;
  if(b){
    b->icon = setting.auto_reflevel ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  set_auto_reflevel(true);
#ifdef __SIGINT__
  menu_move_back(false);
#else
  menu_move_back(true);
#endif
}

static uint8_t current_trace = TRACE_ACTUAL;

static UI_FUNCTION_ADV_CALLBACK(menu_average_acb)
{
  (void)item;
  if (b){
    b->icon = setting.average[current_trace] == data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  // Browsing an empty table must not disable the live trace.
  if (data == AV_TABLE)
    menu_push_submenu(menu_limit_select);
  else {
    set_average(current_trace,data);
    ui_mode_normal();
  }
//  menu_move_back(true);
}

#ifdef __TRIGGER_TRACE__
static UI_FUNCTION_ADV_CALLBACK(menu_trigger_level_acb)
{
  (void)item;
  if(b){
    if (data == 254) {
      if (setting.trigger_trace == 255) {
        char *format;
        if (setting.multi_band)
          format = "LEVEL\n\bMULTI";
        else if (UNIT_IS_LINEAR(setting.unit))
          format = "LEVEL\n\b%.3F%s"; // 5 characters incl u, m, etc...
        else
          format = "LEVEL\n\b%.1f%s";
        plot_printf(b->text, sizeof(b->text), format, value(setting.trigger_level),unit_string[setting.unit]);
      } else {
        plot_printf(b->text, sizeof(b->text), "LEVEL\n\bTRACE %d", setting.trigger_trace+1);
      }
      return;
    }
    b->param_1.i = data+1;
    b->icon = (data == setting.trigger_trace) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    if (data != setting.trigger_trace && data <255 && IS_TRACE_ENABLE(data))
      b->fg = LCD_DARK_GREY;
    return;
  }
  if (data == 254) {
    menu_push_submenu(menu_trigger_level);
    return;
  }
  if (setting.trigger_trace < 255 && setting.trigger_trace != data && setting.average[setting.trigger_trace] == AV_TABLE) {
    setting.stored[setting.trigger_trace] = false;
    TRACE_DISABLE(1<<setting.trigger_trace);
    set_average(setting.trigger_trace,AV_OFF);
  }
  if (data == 255) {
    setting.trigger_trace = data;
    if (!setting.multi_band)
      ui_mode_keypad(KM_TRIGGER);
//    return;
  } else {
    if (IS_TRACE_ENABLE(data) && data != setting.trigger_trace)
      return;
    setting.trigger_trace = data;
    current_trace = data;
    setting.stored[current_trace] = true;
    TRACE_ENABLE(1<<current_trace);
    set_average(current_trace,AV_TABLE);
    menu_push_submenu(menu_limit_select);
    return;
  }
  menu_move_back(false);
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_trace_acb)
{
  (void)item;
  if(b){
    b->param_1.i = data+1;
    b->icon = (data == current_trace) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    b->bg = LCD_TRACE_1_COLOR+data;
    return;
  }
  if (setting.normalized_trace != -1 && data == TRACE_TEMP) {
    drawMessageBox("Error", "Disable normalization first", 2000);
    redraw_request|= REDRAW_AREA;
  } else
    current_trace = data;
  menu_move_back(false);
}

static UI_FUNCTION_ADV_CALLBACK(menu_marker_trace_acb)
{
  (void)item;
  if(b){
    b->param_1.i = data+1;
    b->icon = (data == markers[active_marker].trace) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    b->bg = LCD_TRACE_1_COLOR+data;
    return;
  }
  markers[active_marker].trace = data;
  menu_move_back(false);
}

static UI_FUNCTION_ADV_CALLBACK(menu_store_trace_acb)
{
  (void)item;
  if(b){
    plot_printf(b->text, sizeof(b->text), S_RARROW"TRACE %d", data+1);
    b->bg = LCD_TRACE_1_COLOR+data;
    if (current_trace == data)
      b->fg = LCD_DARK_GREY;
    return;
  }
  store_trace(current_trace,data);
  menu_move_back(false);
}


static UI_FUNCTION_ADV_CALLBACK(menu_subtract_trace_acb)
{
  (void)item;
  if(b){
    if (data) {
      plot_printf(b->text, sizeof(b->text), "SUBTRACT\nTRACE %d", data);
      b->bg = LCD_TRACE_1_COLOR+data-1;
    }
    else
      plot_printf(b->text, sizeof(b->text), "SUBTRACT\nOFF");
    b->icon = (data == setting.subtract[current_trace]) ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    if (data - 1 == current_trace)
      b->fg = LCD_DARK_GREY;
    return;
  }
  subtract_trace(current_trace,data-1);
  menu_move_back(false);
}

static UI_FUNCTION_ADV_CALLBACK(menu_traces_acb)
{
  (void)item;
  int count = 0;
  if(b){
    if (data == 0) {                // Select trace
      b->param_1.i = current_trace+1;
      b->bg = LCD_TRACE_1_COLOR+current_trace;
    } else if (data == 1) {           // View
      b->icon = IS_TRACE_ENABLE(current_trace) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    }
    else if (data == 2)               // freeze
      b->icon = setting.stored[current_trace] ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    else if (data == 5) {
      if (setting.subtract[current_trace]) {
        b->icon = BUTTON_ICON_CHECK;
        plot_printf(b->text, sizeof(b->text), "SUBTRACT\nTRACE %d", setting.subtract[current_trace]);
      } else {
        b->icon = BUTTON_ICON_NOCHECK;
        plot_printf(b->text, sizeof(b->text), "SUBTRACT\nOFF");
      }
      // b->icon = setting.subtract[current_trace] ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;  // icon not needed
    } else if (data == 4) {
      if (current_trace == TRACES_MAX-1)
        b->fg = LCD_DARK_GREY;
      else
        b->icon = setting.normalized[current_trace] ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    } else if (data == 3) {
      b->icon = setting.average[current_trace] != AV_OFF ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
      plot_printf(b->text, sizeof(b->text), "CALC\n%s", averageText[setting.average[current_trace]]);
      // b->icon = setting.average[current_trace] ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK; // icon not needed
    }
    return;
  }
  switch(data) {
  case 0:
    menu_push_submenu(menu_trace);
    return;
  case 1:
    for (int i=0;i<TRACES_MAX;i++)
      if (IS_TRACE_ENABLE(i))
        count++;
    if (IS_TRACE_ENABLE(current_trace)) {
      if (count > 1)  {                   // Always 1 trace enabled
        TRACE_DISABLE(1<<current_trace);
      } else {
        drawMessageBox("Trace", "Enable at least one trace", 2000);
        redraw_request|= REDRAW_AREA;
      }
    } else {
      TRACE_ENABLE(1<<current_trace);
    }
    break;
  case 2:                               // Freeze
    setting.stored[current_trace] = !setting.stored[current_trace];
    break;
  case 5:
    menu_push_submenu(menu_subtract_trace);
    return;
    break;
  case 4:
    if (current_trace < TRACES_MAX-1) {
      toggle_normalize(current_trace);
      if (setting.normalized[current_trace]) {
//        kp_help_text = "Ref level";
//        ui_mode_keypad(KM_REFLEVEL);
//        setting.normalize_level = 20.0; // uistat.value;
      } else {
//        set_auto_reflevel(true);
      }
    }
    break;
  case 3:
    menu_push_submenu(menu_average);
    return;
    break;

#ifdef __USE_SD_CARD__
    case 6:
      save_csv(1+(2<<current_trace));      // frequencies + trace
      break;
#endif
  }
//  ui_mode_normal();
//  draw_cal_status();
}

static UI_FUNCTION_ADV_CALLBACK(menu_waterfall_acb){
  (void)item;
  (void)data;
  if (b){
#ifdef TINYSA4
    if (!(sweep_mode & SWEEP_ENABLE)){
      b->icon = (sweep_mode & SWEEP_ONCE) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
      plot_printf(b->text, sizeof(b->text), "SINGLE\nSWEEP");
    } else {
#ifdef __SIGINT__
      const char *size=setting.waterfall==W_SMALL?"Small":setting.waterfall==W_BIG?"Medium":setting.waterfall==W_SUPER?"Large":"Off";
      plot_printf(b->text,sizeof b->text,"Waterfall\b%s",size);
#else
      b->icon = setting.waterfall ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
      plot_printf(b->text, sizeof(b->text), "WATERFALL");
#endif
    }
#else
    b->icon = setting.waterfall ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    plot_printf(b->text, sizeof(b->text), "WATERFALL");
#endif
    return;
  }
#ifdef TINYSA4
  if (is_paused()) {
    resume_once(1);
  } else
#endif
  {
#ifdef TINYSA4
#define BIGGEST W_SUPER
#else
#define BIGGEST W_BIG
#endif
    setting.waterfall++; if (setting.waterfall>BIGGEST)setting.waterfall = W_OFF;
    if (setting.waterfall != W_OFF)
      setting.level_meter = false;
#ifndef __SIGINT__
    set_level_meter_or_waterfall();
    ui_mode_normal();
#endif // Field firmware recomputes graph dimensions on leaving Display.
  }
}

#ifdef __LEVEL_METER__
static UI_FUNCTION_ADV_CALLBACK(menu_level_meter_acb){
  (void)item;
  (void)data;
  if (b){
    b->icon = setting.level_meter ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  setting.level_meter = !setting.level_meter;
  if (setting.level_meter)
    setting.waterfall = W_OFF;
#ifdef __SIGINT__
  else if (setting.waterfall == W_OFF)
    setting.waterfall = W_BIG;          // the waterfall is this build's default view: bring it back
#endif
#ifdef __SIGINT__
  if (data==0) return;  // Display stays open. Repaint the graph on exit.
#endif
  set_level_meter_or_waterfall();
  ui_mode_normal();
}

#endif

#ifdef __LIMITS__
uint8_t active_limit = 0;
static UI_FUNCTION_ADV_CALLBACK(menu_limit_select_acb)
{
  (void)item;
  if(b){
    b->icon = (setting.limits[current_trace][data].enabled?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK) ;
    plot_printf(b->text, sizeof(b->text), "%.6FHz\n%.2F%s", (float)setting.limits[current_trace][data].frequency, value(setting.limits[current_trace][data].level),unit_string[setting.unit]);
    return;
  }
  active_limit = data;
  set_average(current_trace,AV_TABLE);
  setting.limits[current_trace][active_limit].enabled = true;
  dirty = true;
  limits_update();
  menu_push_submenu(menu_limit_modify);
}

#endif

#ifdef __BANDS__
uint8_t active_band = 0;
static UI_FUNCTION_ADV_CALLBACK(menu_band_select_acb)
{
  (void)item;
  if(b){
    int count = 0;
    for (int i=0;i<BANDS_MAX;i++) {if (setting.bands[i].enabled) count++; }
    if (count == 0) setting.bands[0].enabled = true;
    b->icon = (setting.bands[data].enabled?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK) ;
    if (setting.bands[data].name[0])
      plot_printf(b->text, sizeof(b->text), "%s", setting.bands[data].name);
    else
      plot_printf(b->text, sizeof(b->text), "%.6FHz\n%.6FHz", (float)setting.bands[data].start, (float)setting.bands[data].end);
    reset_band();
    return;
  }
  active_band = data;
  setting.bands[active_band].enabled = true;
  dirty = true;
  update_frequencies();
  update_grid();
//  BANDs_update();
  menu_push_submenu(menu_band_modify);
}

static UI_FUNCTION_ADV_CALLBACK(menu_multi_band_acb)
{
  (void)item;
  (void)data;
  if(b){
    b->icon = (setting.multi_band?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK) ;
    return;
  }
  dirty = true;
  freq_t old_start = get_sweep_frequency(ST_START);
  freq_t old_stop = get_sweep_frequency(ST_STOP);
  setting.multi_band = ! setting.multi_band;
  redraw_request|= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
  if (setting.multi_band) {
    if (setting.bands[0].end == 0) {
      setting.bands[0].start = old_start;
      setting.bands[0].end = old_stop;
    }
    menu_push_submenu(menu_band_select);
  } else {
    for (int i=0;i< BANDS_MAX;i++) {
      if (setting.bands[i].enabled) {
        set_sweep_frequency(ST_START,setting.bands[i].start);
        break;
      }
    }
    for (int i=BANDS_MAX-1;i>=0;i--) {
      if (setting.bands[i].enabled) {
        set_sweep_frequency(ST_STOP,setting.bands[i].end);
        break;
      }
    }
  }
}

static UI_FUNCTION_ADV_CALLBACK(menu_multi_trace_acb)
{
  (void)item;
  (void)data;
  if(b){
    b->icon = (setting.multi_trace?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK) ;
    return;
  }
  dirty = true;
  setting.multi_trace = ! setting.multi_trace;
  redraw_request|= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

#
#endif

extern const menuitem_t menu_marker_select[];

static UI_FUNCTION_ADV_CALLBACK(menu_marker_modify_acb)
{
  (void)item;
  if (active_marker == MARKER_INVALID) return;
  if(b){
    uistat.text[0] = 0;
    uistat.text[1] = 0;
    switch(data) {
    case 0:
      uistat.text[0] = active_marker+'1';
      break;
    case M_DELTA:
      uistat.text[0] = markers[active_marker].ref+'1';
      /* fall through */
    case M_NOISE:
    case M_TRACKING:
    case M_AVER:
      b->icon = BUTTON_ICON_NOCHECK;
      if (markers[active_marker].mtype & data)
        b->icon = BUTTON_ICON_CHECK;
      break;
    case M_STORED:
      uistat.text[0] = markers[active_marker].trace+'1';
      b->bg = LCD_TRACE_1_COLOR+markers[active_marker].trace;
      break;
    }
    b->param_1.text = uistat.text;
    return;
  }
  if (data == M_DELTA && !(markers[active_marker].mtype & M_DELTA)) {   // Not yet set
    menu_push_submenu(menu_marker_ref_select);
    goto set_delta;
    return;
  } else if (data == M_STORED) {
    current_trace = 0;
    menu_push_submenu(menu_marker_trace);
    return;
  } else if (markers[active_marker].mtype & data)
    markers[active_marker].mtype &= ~data;
  else if (data) {
    set_delta:
    markers[active_marker].mtype |= data;
  } else
    menu_push_submenu(menu_marker_select);
  markmap_all_markers();
//  redraw_marker(active_marker, TRUE);
//  menu_move_back(false);
}

static UI_FUNCTION_ADV_CALLBACK(menu_marker_ref_select_acb)
{
  (void)item;
  if(b){
//    b->icon = markers[data-1].enabled ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    b->icon = (markers[active_marker].ref == data-1 ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP );
    b->param_1.i = data;
    return;
  }
  markers[data-1].enabled = true;
//  interpolate_maximum(data-1);        // possibly not a maximum
  set_marker_index(data-1, markers[data-1].index);
  markers[active_marker].ref = data-1;
  redraw_marker(active_marker);
  menu_move_back(false);
}

extern const menuitem_t menu_marker_modify[];
static UI_FUNCTION_ADV_CALLBACK(menu_marker_select_acb)
{
  (void)item;
  if(b){
    b->icon = markers[data-1].enabled ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    b->param_1.i = data;
    return;
  }
  markers[data-1].enabled = true;
//  interpolate_maximum(data-1);        // possibly not a maximum
  set_marker_index(data-1, markers[data-1].index);
  active_marker_select(data-1);
//  menu_push_submenu(menu_marker_modify);
  redraw_marker(active_marker);
  menu_move_back(false);
}

static UI_FUNCTION_CALLBACK(menu_marker_delete_cb)
{
  (void)item;
  (void)data;
  if (active_marker>=0){
    for (int i = 0; i<MARKER_COUNT; i++ ) {
      if (markers[i].enabled && (markers[i].mtype & M_DELTA) && markers[i].ref == active_marker)
        markers[i].enabled = false;
    }
    markers[active_marker].enabled = false;
    markmap_all_markers();
    menu_move_back(false);
  }
}

#ifdef __LIMITS__
static UI_FUNCTION_CALLBACK(menu_limit_disable_cb)
{
  (void)item;
  (void)data;
  int count = 0;
  for (int i=0;i<LIMITS_MAX;i++) {if (setting.limits[current_trace][i].enabled) count++; }
  if (count == 1 && setting.limits[current_trace][active_limit].enabled) {
    drawMessageBox("Error", "At least one entry",1000);
    return;
  }

  if (active_limit<LIMITS_MAX){
    setting.limits[current_trace][active_limit].enabled = false;
    dirty = true;
    limits_update();
    menu_move_back(false);
  }
}
#endif


#ifdef __BANDS__
static UI_FUNCTION_CALLBACK(menu_BAND_disable_cb)
{
  (void)item;
  (void)data;
  int count = 0;
  for (int i=0;i<BANDS_MAX;i++) {if (setting.bands[i].enabled) count++; }
  if (count == 1 && setting.bands[active_band].enabled) {
    drawMessageBox("Error", "At least one entry",1000);
    return;
  }

  if (active_band<BANDS_MAX){
    setting.bands[active_band].enabled = false;
    setting.bands[active_band].name[0] = 0;
    dirty = true;
    update_frequencies();
    update_grid();
//    BANDs_update();
    menu_move_back(false);
  }
}
#endif

#ifdef TINYSA4
static const uint16_t rbwsel_x10[]={0,2,10,30,100,300,1000,3000,6000,8500};
static const char* rbwsel_text[]={"AUTO","200","1k","3k","10k","30k","100k","300k","600k","850k"};
#else
static const uint16_t rbwsel_x10[]={0,30,100,300,1000,3000,6000};
#endif
#ifdef __VBW__
static const uint16_t vbwsel_x100[]={0,100,30,10,3,1};
//static const char* vbwsel_text[]={"AUTO","0.01","0.03", "0.1", "0.3","   "};
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_rbw_acb)
{
  (void)item;
  if (b){
#ifdef TINYSA4
  b->param_1.text = rbwsel_text[data];
#else
    b->param_1.u = rbwsel_x10[data]/10;
#endif
  b->icon = setting.rbw_x10 == rbwsel_x10[data] ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  set_RBW(rbwsel_x10[data]);
#ifdef __SIGINT__
  menu_move_back(false);
#else
  menu_move_back(true);
#endif
}

#ifdef __VBW__
static UI_FUNCTION_ADV_CALLBACK(menu_vbw_acb)
{
  (void)item;
  if (b){
  b->param_1.f = vbwsel_x100[data] > 0 ? 1.0f/vbwsel_x100[data] : 0;
  b->icon = setting.vbw_x100 == vbwsel_x100[data] ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  set_VBW(vbwsel_x100[data]);
  menu_move_back(true);
}

#endif

static UI_FUNCTION_ADV_CALLBACK(menu_unit_acb)
{
  (void)item;
  if (b){
    b->icon = data == setting.unit ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  set_unit(data);
  menu_move_back(true);
}

#if 0
enum {
  S_20,S_10,S_5,S_2,S_1,S_P5,S_P2,S_P1,S_P05,S_P02,S_P01
};
static const float menu_scale_per_value[11]={20,10,5,2,1,0.5,0.2,0.1,0.05,0.02,0.01};

static UI_FUNCTION_ADV_CALLBACK(menu_scale_per_acb)
{
  (void)item;
  if(b){
    return;
  }
  set_scale(menu_scale_per_value[data]);
  menu_move_back(true);
}
#endif

const char *mode_text[] = {"PRE","POST","MID"};

static UI_FUNCTION_ADV_CALLBACK(menu_trigger_acb)
{
  (void)item;
  if(b){
    if (data == T_MODE)
      b->param_1.text = mode_text[setting.trigger_mode - T_PRE];
    else if (data == T_UP || data == T_DOWN)
#if 0
      b->icon = setting.trigger_direction == data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
#else
      b->param_1.text = setting.trigger_direction == T_UP ? "UP" : "DOWN";
#endif
#ifdef __BEEP__
    else if (data == T_BEEP)
      b->icon = setting.trigger_beep ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
#endif
#ifdef TINYSA4
    else if (data == T_AUTO_SAVE)
      b->icon = setting.trigger_auto_save ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
#endif
    else
      b->icon = setting.trigger == data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  if (data == T_MODE) {
    setting.trigger_mode += 1;
    if (setting.trigger_mode > T_MID)
      setting.trigger_mode = T_PRE;
    set_trigger(setting.trigger_mode);
#ifdef __BEEP__
  } else if (data == T_BEEP) {
    setting.trigger_beep = !setting.trigger_beep;
#endif
#ifdef TINYSA4
  } else if (data == T_AUTO_SAVE) {
    setting.trigger_auto_save = !setting.trigger_auto_save;
    last_auto_save = 0;
#endif
  } else if (data == T_UP || data == T_DOWN) {
    if (setting.trigger_direction == T_UP)
      setting.trigger_direction = T_DOWN;
    else
      setting.trigger_direction = T_UP;
  } else if (data != T_DONE) {
  set_trigger(data);
//  menu_move_back(false);
  ui_mode_normal();
  }
  completed = true;
}

#if 0
static void choose_active_trace(void)
{
  int i;
  if (trace[uistat.current_trace].enabled)
    // do nothing
    return;
  for (i = 0; i < TRACE_COUNT ; i++)
    if (trace[i].enabled) {
      uistat.current_trace = i;
      return;
    }
}
#endif
static void choose_active_marker(void)
{
  int i;
  for (i = 0; i < MARKER_COUNT; i++)
    if (markers[i].enabled == M_ENABLED) {
      active_marker = i;
      return;
    }
  active_marker = MARKER_INVALID;
}
#ifdef TINYSA4
#define __HARMONIC__
#endif

#ifdef __HARMONIC__
static UI_FUNCTION_ADV_CALLBACK(menu_harmonic_acb)
{
  (void)item;
  if(b){
    b->icon = setting.harmonic == data ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  set_harmonic(data);
  config_save();
}
#endif


static UI_FUNCTION_ADV_CALLBACK(menu_settings_agc_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = AUTO_ICON(setting.agc);
    return;
  }
  toggle_AGC();
}

static UI_FUNCTION_ADV_CALLBACK(menu_settings_lna_acb){
  (void)item;
  (void)data;
  if(b){
    if (S_IS_AUTO(setting.lna))
      b->icon = BUTTON_ICON_CHECK_AUTO;
    else
      b->icon = setting.lna ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_LNA();
}

static UI_FUNCTION_ADV_CALLBACK(menu_settings_bpf_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = setting.tracking ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_tracking();
}

#ifdef __LCD_BRIGHTNESS__
static UI_FUNCTION_ADV_CALLBACK(menu_brightness_acb)
{
  (void)item;
  (void)data;
  if (b){
    b->param_1.u = config._brightness;
    return;
  }
  int16_t value = config._brightness;
  ili9341_set_foreground(LCD_MENU_TEXT_COLOR);
  ili9341_set_background(LCD_MENU_COLOR);
  lcd_set_font(FONT_NORMAL);
  ili9341_fill(LCD_WIDTH/2-12*bFONT_WIDTH, LCD_HEIGHT/2-20, 23*bFONT_WIDTH, 40);
  lcd_printf(LCD_WIDTH/2-8*bFONT_WIDTH, LCD_HEIGHT/2-13, "BRIGHTNESS %3d%% ", value);
  lcd_printf(LCD_WIDTH/2-11*bFONT_WIDTH, LCD_HEIGHT/2+2, S_LARROW " USE LEVELER BUTTON " S_RARROW);
  while (TRUE) {
    uint16_t status = btn_check();
    if (status & (EVT_UP|EVT_DOWN)) {
      do {
        if (status & EVT_UP  ) value+=5;
        if (status & EVT_DOWN) value-=5;
        if (value <   0) value =   0;
        if (value > 100) value = 100;
        lcd_printf(LCD_WIDTH/2-8*bFONT_WIDTH, LCD_HEIGHT/2-13, "BRIGHTNESS %3d%% ", value);
        lcd_setBrightness(value);
        chThdSleepMilliseconds(100);
      } while ((status = btn_wait_release()) != 0);
    }
    if (status == EVT_BUTTON_SINGLE_CLICK)
      break;
  }
  config._brightness = (uint8_t)value;
  redraw_request|= REDRAW_AREA;
  lcd_set_font(FONT_SMALL);
  ui_mode_normal();
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_settings_pulse_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = setting.pulse ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_pulse();
}

static UI_FUNCTION_ADV_CALLBACK(menu_save_state_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = (config._mode & _MODE_DONT_SAVE_STATE) ? BUTTON_ICON_NOCHECK : BUTTON_ICON_CHECK;
    return;
  }
  config._mode ^= _MODE_DONT_SAVE_STATE;
  config_save();
}

#ifdef __DRAW_LINE__
static UI_FUNCTION_ADV_CALLBACK(menu_settings_draw_line_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = setting.draw_line ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
#ifdef __SIGINT_NO_LAB__
  toggle_draw_line();
#else
  toggle_draw_line();
  if (setting.draw_line) {
    kp_help_text = "Level";
    ui_mode_keypad(KM_TRIGGER);
    setting.draw_line = true;
    set_trigger(T_AUTO);
  }
#endif
}
#endif
#ifdef __HAM_BAND__
// data: 1 = HAM bands, 2 = band table (multi band off)
static UI_FUNCTION_ADV_CALLBACK(menu_settings_ham_bands){
  (void)item;
  if(b){
    b->icon = config.hambands & data ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.hambands ^= data;
  redraw_request|= REDRAW_AREA;
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_settings_below_if_acb){
  (void)item;
  (void)data;
  if(b){
    if (S_IS_AUTO(setting.below_IF))
      b->icon = BUTTON_ICON_CHECK_AUTO;
    else
      b->icon = setting.below_IF ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_below_IF();
}

#if 0
static UI_FUNCTION_ADV_CALLBACK(menu_settings_ultra_acb){
  (void)item;
  (void)data;
  if(b){
    if (S_IS_AUTO(setting.ultra))
      b->icon = BUTTON_ICON_CHECK_AUTO;
    else
      b->icon = setting.ultra ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_ultra();
}
#endif

//#ifdef TINYSA4
static UI_FUNCTION_ADV_CALLBACK(menu_lo_output_acb){
  (void)item;
  (void)data;
  if(b){
    b->icon = setting.tracking_output ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_tracking_output();
}
//#endif

static UI_FUNCTION_ADV_CALLBACK(menu_pause_acb)
{
  (void) data;
  (void) item;
  if (b){
    b->icon = !(sweep_mode & SWEEP_ENABLE) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  toggle_sweep();
#ifdef __SIGINT__
  ui_mode_normal();
#endif
//  menu_move_back(true);
//  draw_cal_status();
}

#ifdef __SIGINT__
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_portrait_acb);
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_hidebar_acb);
#endif
static UI_FUNCTION_ADV_CALLBACK(menu_flip_acb)
{
  (void) data;
  (void) item;
  if (b){
    b->icon=config.flip?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK;
    return;
  }
  config.flip = ! config.flip;
  ili9341_flip(config.flip);
  config_save();
  redraw_request|= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

static UI_FUNCTION_ADV_CALLBACK(menu_shift_acb)
{
  (void) data;
  (void) item;
  if (b){
    b->icon = setting.frequency_offset != FREQUENCY_SHIFT ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  if (setting.frequency_offset != FREQUENCY_SHIFT) {
    setting.frequency_offset = FREQUENCY_SHIFT;
  } else {
    if (FREQ_IS_STARTSTOP()) {
      freq_t old_start = get_sweep_frequency(ST_START);
      freq_t old_stop = get_sweep_frequency(ST_STOP);
      kp_help_text = "Actual start frequency";
      ui_mode_keypad(KM_START);
      setting.frequency_offset = uistat.value - old_start + FREQUENCY_SHIFT;
      set_sweep_frequency(ST_START, old_start);
      set_sweep_frequency(ST_STOP, old_stop);
    } else {
      freq_t old_center = get_sweep_frequency(ST_CENTER);
      freq_t old_span = get_sweep_frequency(ST_SPAN);
      kp_help_text = "Actual center frequency";
      ui_mode_keypad(KM_CENTER);
      setting.frequency_offset = uistat.value - old_center + FREQUENCY_SHIFT;
      set_sweep_frequency(ST_CENTER, old_center);
      set_sweep_frequency(ST_SPAN, old_span);
    }
  }
  ui_mode_normal();
//  menu_move_back(true);
//  draw_cal_status();
}

#ifdef __REMOTE_DESKTOP__
#if 0   // Not used in UI
static UI_FUNCTION_ADV_CALLBACK(menu_send_display_acb)
{
  (void) data;
  (void) item;
  if (b){
    b->icon = auto_capture ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  auto_capture = ! auto_capture;
  // Update all screen to CPU
  if (auto_capture)
    redraw_request|=REDRAW_AREA|REDRAW_BATTERY|REDRAW_FREQUENCY|REDRAW_CAL_STATUS;
}
#endif
#endif

#ifndef __SIGINT_NO_LAB__
static UI_FUNCTION_ADV_CALLBACK(menu_outputmode_acb)
{
  (void) data;
  (void) item;
  if(b){
    b->param_1.text = setting.mute ? "OFF" : "ON";
    return;
  }
  toggle_mute();
}
#endif

static UI_FUNCTION_ADV_CALLBACK(menu_enter_marker_acb)
{
  (void) data;
  (void) item;
  if(b){
    b->param_1.text = FREQ_IS_CW() ? "TIME" : "FREQUENCY";
    return;
  }
  if (FREQ_IS_CW())
    ui_mode_keypad(KM_MARKER_TIME);
  else
    ui_mode_keypad(KM_MARKER);
}

#ifdef TINYSA4
static const uint16_t points_setting[] = {25, 50, 100, 200, 290, 450};
#else
static const uint16_t points_setting[] = {51, 101, 145, 290};
#endif
static UI_FUNCTION_ADV_CALLBACK(menu_points_acb){
  (void)item;
  if(b){
    b->icon = points_setting[data] == sweep_points ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    b->param_1.i = points_setting[data];
    return;
  }
  set_sweep_points(points_setting[data]);
}

#ifdef __USE_SERIAL_CONSOLE__
static UI_FUNCTION_ADV_CALLBACK(menu_serial_speed_acb)
{
  static const uint32_t usart_speed[] = {19200, 38400, 57600, 115200, 230400, 460800, 921600, 1843200, 2000000, 3000000};
  (void)item;
  uint32_t speed = usart_speed[data];
  if (b){
    b->icon = config._serial_speed == speed ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    b->param_1.u = speed;
    return;
  }
  config._serial_speed = speed;
  shell_update_speed();
}

static UI_FUNCTION_ADV_CALLBACK(menu_connection_acb)
{
  (void)item;
  if (b){
    b->icon = (config._mode&_MODE_CONNECTION_MASK) == data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  config._mode&=~_MODE_CONNECTION_MASK;
  config._mode|=data;
  config_save();
  shell_reset_console();
}
#endif

#ifdef __USE_SD_CARD__
//*******************************************************************************************
#ifndef __SIGINT__
// Bitmap file header for LCD_WIDTH x LCD_HEIGHT image 16bpp (v4 format allow set RGB mask)
//*******************************************************************************************
#define BMP_UINT32(val)  ((val)>>0)&0xFF, ((val)>>8)&0xFF, ((val)>>16)&0xFF, ((val)>>24)&0xFF
#define BMP_UINT16(val)  ((val)>>0)&0xFF, ((val)>>8)&0xFF
#define BMP_H1_SIZE      (14)                        // BMP header 14 bytes
#define BMP_V4_SIZE      (108)                       // v4  header 108 bytes
#define BMP_HEAD_SIZE    (BMP_H1_SIZE + BMP_V4_SIZE) // Size of all headers
#define BMP_SIZE         (2*LCD_LAND_WIDTH*LCD_LAND_HEIGHT) // Bitmap size = 2*w*h (same in portrait)
#define BMP_FILE_SIZE    (BMP_SIZE + BMP_HEAD_SIZE)  // File size = headers + bitmap
static const uint8_t bmp_header_v4[BMP_H1_SIZE + BMP_V4_SIZE] = {
// BITMAPFILEHEADER (14 byte size)
  0x42, 0x4D,                // BM signature
  BMP_UINT32(BMP_FILE_SIZE), // File size (h + v4 + bitmap)
  BMP_UINT16(0),             // reserved
  BMP_UINT16(0),             // reserved
  BMP_UINT32(BMP_HEAD_SIZE), // Size of all headers (h + v4)
// BITMAPINFOv4 (108 byte size)
  BMP_UINT32(BMP_V4_SIZE),   // Data offset after this point (v4 size)
  BMP_UINT32(LCD_LAND_WIDTH), // Width  (bytes 18..21, patched for portrait when written)
  BMP_UINT32(LCD_LAND_HEIGHT),// Height (bytes 22..25)
  BMP_UINT16(1),             // Planes
  BMP_UINT16(16),            // 16bpp
  BMP_UINT32(3),             // Compression (BI_BITFIELDS)
  BMP_UINT32(BMP_SIZE),      // Bitmap size (w*h*2)
  BMP_UINT32(0x0EC4),        // x Resolution (96 DPI = 96 * 39.3701 inches per meter = 0x0EC4)
  BMP_UINT32(0x0EC4),        // y Resolution (96 DPI = 96 * 39.3701 inches per meter = 0x0EC4)
  BMP_UINT32(0),             // Palette size
  BMP_UINT32(0),             // Palette used
// Extend v4 header data (color mask for RGB565)
  BMP_UINT32(0b1111100000000000),// R mask = 0b11111000 00000000
  BMP_UINT32(0b0000011111100000),// G mask = 0b00000111 11100000
  BMP_UINT32(0b0000000000011111),// B mask = 0b00000000 00011111
  BMP_UINT32(0b0000000000000000),// A mask = 0b00000000 00000000
  'B','G','R','s',           // CSType = 'sRGB'
  BMP_UINT32(0),             // ciexyzRed.ciexyzX    Endpoints
  BMP_UINT32(0),             // ciexyzRed.ciexyzY
  BMP_UINT32(0),             // ciexyzRed.ciexyzZ
  BMP_UINT32(0),             // ciexyzGreen.ciexyzX
  BMP_UINT32(0),             // ciexyzGreen.ciexyzY
  BMP_UINT32(0),             // ciexyzGreen.ciexyzZ
  BMP_UINT32(0),             // ciexyzBlue.ciexyzX
  BMP_UINT32(0),             // ciexyzBlue.ciexyzY
  BMP_UINT32(0),             // ciexyzBlue.ciexyzZ
  BMP_UINT32(0),             // GammaRed
  BMP_UINT32(0),             // GammaGreen
  BMP_UINT32(0),             // GammaBlue
};

static void swap_bytes(uint16_t *buf, int size) {
  for (int i = 0; i < size; i++)
    buf[i] = __REVSH(buf[i]); // swap byte order (example 0x10FF to 0xFF10)
}

#endif
static uint16_t file_mask;

// Save format enum
enum {
#ifndef __SIGINT__
  FMT_BMP_FILE,
#endif
  FMT_CSV_FILE,
#if defined(__SD_CARD_DUMP_FIRMWARE__) || defined(__SD_FIRMWARE_UPDATE__)
  FMT_BIN_FILE,
#endif
  FMT_LOG_FILE, FMT_ACTIVITY_FILE, FMT_RRS_FILE,
  FMT_CMD_FILE,
  FMT_CFG_FILE,
  FMT_PRS_FILE,
  FMT_TBL_FILE,
#ifdef __BANDS__
  FMT_BND_FILE,
#endif
  FMT_RECORDINGS,
};

// Save file extension
static const char *file_ext[] = {
#ifndef __SIGINT__
  [FMT_BMP_FILE] = "bmp",
#endif
  [FMT_CSV_FILE] = "csv",
#if defined(__SD_CARD_DUMP_FIRMWARE__) || defined(__SD_FIRMWARE_UPDATE__)
  [FMT_BIN_FILE] = "bin",
#endif
  [FMT_LOG_FILE] = "csv",
  [FMT_ACTIVITY_FILE] = "csv",
  [FMT_RECORDINGS] = "csv",
  [FMT_RRS_FILE] = "rrs",
  [FMT_CMD_FILE] = "cmd",
  [FMT_CFG_FILE] = "cfg",
  [FMT_PRS_FILE] = "prs",
  [FMT_TBL_FILE] = "tbl",
  [FMT_BND_FILE] = "bnd",
};

#ifdef __SD_FILE_BROWSER__
// Full path of the preset last loaded from SD, empty when the active preset did
// not come from SD (startup preset, stored slot or factory defaults).
char sd_preset_path[FF_LFN_BUF] = {0};
#endif

static void sa_save_file(uint8_t format);

static UI_FUNCTION_CALLBACK(menu_sdcard_cb) {
  (void)item;
  sa_save_file(data);
}

#ifndef __SIGINT__
static UI_FUNCTION_CALLBACK(menu_save_traces_cb) {
  (void)item;
  (void) data;
  file_mask = 1 | (IS_TRACE_ENABLE(0) ? 2 : 0) | (IS_TRACE_ENABLE(1) ? 4 : 0) | (IS_TRACE_ENABLE(2) ? 8 : 0) | (IS_TRACE_ENABLE(3) ? 16 : 0)  ;
  sa_save_file(FMT_CSV_FILE);
}

#endif
#ifdef __USE_USB_MSC__
// USB DISK mode: the SD card is a USB drive on the PC (usb_msc.c), sweeping and screen updates stop.
// While the medium is ready the mass storage thread owns SPI1 and spi_buffer, so nothing is drawn.
void usb_disk_mode(void)
{
#ifdef __SIGINT__
  sigint_rec_stop();                    // the PC is about to own the card
#endif
  int x = 10, y = 10;
  DWORD blocks = 0;
  const char *error = NULL;
  // A command running in the shell thread could still use SPI1, wait until it is finished
  chSysLock();
  msc_disk_mode = true;
  chSysUnlock();
  systime_t start = chVTGetSystemTimeX();
  while (shell_direct_cmd && chVTGetSystemTimeX() - start < MS2ST(2000))
    chThdSleepMilliseconds(5);
  if (shell_direct_cmd)
    error = "busy, try again";
  else if (!SD_Inserted())
    error = "no SD card";
  else {
#ifdef __MCU_CLOCK_SHIFT__
    clock_at_48MHz();                // The sweep shifts the MCU clock, which also clocks USB
#endif
    SD_PowerOff();                   // Force a full card initialization
    if ((disk_initialize(0) & STA_NOINIT) || disk_ioctl(0, GET_SECTOR_COUNT, &blocks) != RES_OK || blocks == 0)
      error = "SD card error";
  }
#ifdef __UI_OFF__
  set_ui(true);                      // this screen needs the user
#endif
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  lcd_set_font(FONT_NORMAL);
  if (error) {
    lcd_printf(x, y, "USB DISK: %s", error);
    lcd_printf(x, y + 2*bFONT_STR_HEIGHT, "Touch screen or press to continue");
  } else {
    lcd_printf(x, y, "USB DISK MODE");
    y += 2*bFONT_STR_HEIGHT;
    lcd_printf(x, y, "The SD card (%d MB) is a USB drive on the PC.", (int)(blocks / 2048));
    y += bFONT_STR_HEIGHT;
    lcd_printf(x, y, "Measurements are stopped.");
    y += 2*bFONT_STR_HEIGHT;
    lcd_printf(x, y, "Eject the drive on the PC,");
    y += bFONT_STR_HEIGHT;
    lcd_printf(x, y, "then touch the screen or press to exit.");
  }
  lcd_set_font(FONT_SMALL);
  ili9341_bulk_finish();             // No SPI1 use from here until msc_medium_stop()
  msc_exit_request = false;
  if (!error)
    msc_medium_start(blocks);
  while (true) {
    if (touch_check() == EVT_TOUCH_PRESSED)
      break;
    if (btn_check() & EVT_BUTTON_SINGLE_CLICK)
      break;
    if (msc_exit_request)
      break;
    if (!error && (msc_eject_requested() || !SD_Inserted()))
      break;
    chThdSleepMilliseconds(40);
#ifdef __WATCHDOG__
    wdgReset(&WDGD1);
#endif
  }
  if (!error)
    msc_medium_stop();
  SD_PowerOff();                     // The PC may have changed the card
  msc_exit_request = false;
  msc_enter_request = false;
  msc_disk_mode = false;
  touch_wait_release();
  dirty = true;                      // Restore MCU clock and hardware settings on the next sweep
  ui_mode_normal();                  // the form menu of the output modes stays open
  redraw_ui();
}

static UI_FUNCTION_CALLBACK(menu_usb_disk_cb) {
  (void)item;
  (void)data;
  usb_disk_mode();
#ifdef __SIGINT__
  ui_mode_menu();
#endif
}
#endif

#ifdef __SD_FIRMWARE_UPDATE__
// Firmware update from the SD card (fw_update.c), started from the file browser on a .bin file
#define FWU_DLG_W   420
#define FWU_DLG_H   160
#define FWU_DLG_X   ((LCD_WIDTH  - FWU_DLG_W) / 2)
#define FWU_DLG_Y   ((LCD_HEIGHT - FWU_DLG_H) / 2)
#define FWU_BTN_W   120
#define FWU_BTN_H   36
#define FWU_BTN_Y   (FWU_DLG_Y + FWU_DLG_H - FWU_BTN_H - 10)
#define FWU_BTN_X(i) ((i) == 0 ? FWU_DLG_X + 30 : FWU_DLG_X + FWU_DLG_W - 30 - FWU_BTN_W)

static void fw_update_draw_button(int i, bool selected) {
  ui_button_t b;
  b.bg = selected ? LCD_MENU_ACTIVE_COLOR : LCD_MENU_COLOR;
  b.fg = LCD_MENU_TEXT_COLOR;
  b.border = (selected ? BUTTON_BORDER_FALLING : BUTTON_BORDER_RISE) | 2;
  draw_button(FWU_BTN_X(i), FWU_BTN_Y, FWU_BTN_W, FWU_BTN_H, &b);
  ili9341_drawstring_7x13(i == 0 ? "UPDATE" : "CANCEL", FWU_BTN_X(i) + (FWU_BTN_W - 6 * bFONT_WIDTH) / 2,
                          FWU_BTN_Y + (FWU_BTN_H - bFONT_STR_HEIGHT) / 2);
}

// Show both versions and ask. Jog up/down selects, jog push or touch confirms. CANCEL is the default.
static bool fw_update_confirm(const fw_header_t *hdr) {
  char line[64];
#ifdef __SIGINT__
  if (sigint_portrait) {                // the dialog is 420 px wide: landscape only
    drawMessageBox("Landscape only", "Settings > Display > Layout", 2000);
    return false;
  }
#endif
  ui_button_t b;
  b.bg = LCD_MENU_COLOR;
  b.fg = LCD_MENU_TEXT_COLOR;
  b.border = BUTTON_BORDER_FLAT | 1;
  draw_button(FWU_DLG_X, FWU_DLG_Y, FWU_DLG_W, FWU_DLG_H, &b);
  int x = FWU_DLG_X + 10, y = FWU_DLG_Y + 8;
  ili9341_drawstring_7x13("UPDATE FIRMWARE?", x, y);
  y += bFONT_STR_HEIGHT + 10;
  plot_printf(line, sizeof line, "Installed: %s", fw_header.version);
  ili9341_drawstring_7x13(line, x, y);
  y += bFONT_STR_HEIGHT + 4;
  plot_printf(line, sizeof line, "New:       %s", hdr->version);
  ili9341_drawstring_7x13(line, x, y);
  y += bFONT_STR_HEIGHT + 4;
  ili9341_drawstring_7x13("Settings, calibration and presets are kept.", x, y);
  int sel = 1;
  fw_update_draw_button(0, false);
  fw_update_draw_button(1, true);
  touch_wait_release();
  systime_t start = chVTGetSystemTimeX();
  while (chVTGetSystemTimeX() - start < MS2ST(30000)) {
    int status = btn_check();
    if (status & EVT_BUTTON_SINGLE_CLICK)
      return sel == 0;
    if (status & (EVT_UP | EVT_DOWN)) {
      sel ^= 1;
      fw_update_draw_button(0, sel == 0);
      fw_update_draw_button(1, sel == 1);
    }
    if (touch_check() == EVT_TOUCH_PRESSED) {
      int tx, ty;
      touch_position(&tx, &ty);
      touch_wait_release();
      for (int i = 0; i < 2; i++)
        if (tx >= FWU_BTN_X(i) && tx < FWU_BTN_X(i) + FWU_BTN_W && ty >= FWU_BTN_Y && ty < FWU_BTN_Y + FWU_BTN_H)
          return i == 0;
    }
    chThdSleepMilliseconds(40);
  }
  return false;
}

// Check the file, ask, check the image and update. Returns only on cancel or error.
// Not inlined: its locals would otherwise enlarge the stack frame of browser_open_file() for every file type
__attribute__((noinline)) static void fw_update_ui(const char *fname) {
  fw_header_t hdr;
  int err = fwu_begin();
  if (err == FWU_OK)
    err = fwu_read_header(fname, &hdr);
  if (err == FWU_OK) {
    if (!fw_update_confirm(&hdr)) {
      fwu_end();
      return;
    }
    drawMessageBox("FIRMWARE UPDATE", "Checking file...", 0);
    err = fwu_prepare(fname, &hdr);
  }
  if (err == FWU_OK) {
    fwu_draw_screen(&hdr);
    fwu_start();
  }
  fwu_end();
  drawMessageBox("FIRMWARE UPDATE", (char *)fwu_error_text(err), 3000);
}
#endif



// Toggle the config._mode bit in data
static UI_FUNCTION_ADV_CALLBACK(menu_config_mode_acb)
{
  (void)item;
  if (b){
    b->icon = config._mode & data ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config._mode^= data;
  config_save();
}

#ifndef __SIGINT__
static UI_FUNCTION_ADV_CALLBACK(menu_sd_icon_save_capture_acb)
{
  (void)item;
  (void)data;

  if (b) {
    b->icon = config.sd_icon_save & SDIS_CAPTURE ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.sd_icon_save ^= SDIS_CAPTURE;
  config_save();
}

static UI_FUNCTION_ADV_CALLBACK(menu_sd_icon_save_traces_acb)
{
  (void)item;
  (void)data;

  if (b) {
    b->icon = config.sd_icon_save & SDIS_TRACES ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.sd_icon_save ^= SDIS_TRACES;
  config_save();
}

#endif
#ifdef __SD_FILE_BROWSER__
#ifdef __SIGINT__
static void task_heading(const char *title,int right);
static uint8_t field_help_open;
static void file_help(void);
#endif
#include "vna_browser.c"
#endif
#endif
// ===[MENU DEFINITION]=========================================================
// Back button submenu list

static const menuitem_t menu_back[] = {
  { MT_CANCEL,   0, S_LARROW" Back", NULL },
  { MT_NONE,     0, NULL, NULL } // sentinel
};

static const menuitem_t menu_store_preset[] =
{
  { MT_ADV_CALLBACK, 0,  "STORE AS\nSTARTUP",menu_store_preset_acb},
  { MT_ADV_CALLBACK |MT_REPEATS,  DATA_STARTS_REPEATS(1,4),  MT_CUSTOM_LABEL,         menu_store_preset_acb},
#ifdef TINYSA4
  { MT_CALLBACK,    FMT_PRS_FILE,   "STORE\n"S_RARROW"SD",     menu_sdcard_cb},
#endif
  { MT_ADV_CALLBACK, 100,"FACTORY\nDEFAULTS",menu_store_preset_acb},
  { MT_NONE,     0,     NULL,menu_back} // next-> menu_back
};

static const menuitem_t menu_load_preset[] =
{
  { MT_ADV_CALLBACK,            0,                          "LOAD\nSTARTUP", menu_load_preset_acb},
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(1,4),   MT_CUSTOM_LABEL, menu_load_preset_acb},
  { MT_ADV_CALLBACK,            101,                        "LOAD\nDEFAULTS",menu_store_preset_acb},
  { MT_ADV_CALLBACK,            _MODE_DONT_SAVE_STATE,      "SAVE\nSETTINGS",   menu_save_state_acb},
#ifdef __SD_FILE_BROWSER__
  { MT_CALLBACK, FMT_PRS_FILE, "LOAD FROM\n SD",            menu_sdcard_browse_cb },
#endif
  { MT_SUBMENU,                 0,                          "STORE"  ,       menu_store_preset},
  { MT_NONE,     0,     NULL, menu_back} // next-> menu_back
};
#ifdef TINYSA4
static const menuitem_t menu_mixer_drive[] = {
  { MT_ADV_CALLBACK, 4, "Auto",     menu_mixer_drive_acb},
  { MT_ADV_CALLBACK, 3, "%+ddBm",   menu_mixer_drive_acb},
  { MT_ADV_CALLBACK, 2, "%+ddBm",   menu_mixer_drive_acb},
  { MT_ADV_CALLBACK, 1, "%+ddBm",   menu_mixer_drive_acb},
  { MT_ADV_CALLBACK, 0, "%+ddBm",   menu_mixer_drive_acb},
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#else
static const menuitem_t menu_lo_drive[] = {
  { MT_ADV_CALLBACK, 15, "%+ddBm",   menu_lo_drive_acb},
  { MT_ADV_CALLBACK, 14, "%+ddBm",   menu_lo_drive_acb},
  { MT_ADV_CALLBACK, 13, "%+ddBm",   menu_lo_drive_acb},
  { MT_ADV_CALLBACK, 12, "%+ddBm",   menu_lo_drive_acb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

#ifndef __SIGINT_NO_LAB__
static const menuitem_t  menu_modulation[] = {
  { MT_FORM | MT_TITLE,    0,  "MODULATION",NULL},
  { MT_FORM | MT_ADV_CALLBACK, MO_NONE,             MT_CUSTOM_LABEL,    menu_modulation_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_LOW, MO_AM,      "AM",    menu_modulation_acb},
#ifdef TINYSA4
  { MT_FORM | MT_ADV_CALLBACK, MO_WFM,              "FM",               menu_modulation_acb},
#ifdef __BURST__
  { MT_FORM | MT_ADV_CALLBACK, MO_BURST,            "BURST",            menu_modulation_acb},
#endif
  { MT_FORM | MT_KEYPAD,   KM_MODULATION,           "FREQ: %s",         "1Hz..3.5kHz"},
  { MT_FORM | MT_KEYPAD,   KM_DEPTH,               "AM DEPTH: %s%%",         "0..100"},
  { MT_FORM | MT_KEYPAD,   KM_DEVIATION,            "FM DEVIATION: %s",         "1kHz..300kHz"},
  { MT_FORM | MT_ADV_CALLBACK, 0,                   MT_CUSTOM_LABEL,    menu_audible_harmonic},
//  { MT_FORM | MT_ADV_CALLBACK, MO_NFM2,              MT_CUSTOM_LABEL,    menu_modulation_acb},
//  { MT_FORM | MT_ADV_CALLBACK, MO_NFM3,              MT_CUSTOM_LABEL,    menu_modulation_acb},
#else
  { MT_FORM | MT_ADV_CALLBACK, MO_NFM,              MT_CUSTOM_LABEL,    menu_modulation_acb},
  { MT_FORM | MT_ADV_CALLBACK, MO_WFM,              MT_CUSTOM_LABEL,    menu_modulation_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_LOW, MO_EXTERNAL,MT_CUSTOM_LABEL,    menu_modulation_acb},
  { MT_FORM | MT_KEYPAD,   KM_MODULATION,           "FREQ: %s",         "1Hz..5kHz"},
#endif
  { MT_FORM | MT_ADV_CALLBACK, 0,                   "Level in dBuV", menu_level_in_dBuV},
  { MT_FORM | MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

#ifdef __BURST__
// In burst mode the FREQ, AM DEPTH and FM DEVIATION buttons of menu_modulation set the burst
static const menuitem_t  menu_burst_keypads[] = {
  { MT_FORM | MT_KEYPAD,   KM_BURST_PERIOD,         "PERIOD: %s",       "2us..89s"},
  { MT_FORM | MT_KEYPAD,   KM_BURST_ON,             "ON TIME: %s",      "1us..PERIOD"},
  { MT_FORM | MT_KEYPAD,   KM_BURST_COUNT,          "COUNT: %s",        "0=continuous..65535"},
};

static const menuitem_t *burst_item(const menuitem_t *m)      // m is a keypad item
{
  if (setting.modulation == MO_BURST) {
    if (m->data == KM_MODULATION) return &menu_burst_keypads[0];
    if (m->data == KM_DEPTH)      return &menu_burst_keypads[1];
    if (m->data == KM_DEVIATION)  return &menu_burst_keypads[2];
  }
  return m;
}
#endif

static const menuitem_t  menu_sweep[] = {
  { MT_FORM | MT_KEYPAD,   KM_SPAN,             "SPAN: %s",         VARIANT("0..350MHz", range_text)},
  { MT_FORM | MT_KEYPAD | MT_LOW, KM_LEVELSWEEP,"LEVEL CHANGE: %s", VARIANT("-70..70","-90..90")},
  { MT_FORM | MT_KEYPAD,   KM_SWEEP_TIME,       "SWEEP TIME: %s",   "0..600 seconds"},
  { MT_FORM | MT_SUBMENU,  0,                   "SWEEP POINTS",   menu_sweep_points_form},
  { MT_FORM | MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#ifdef TINYSA4
static const menuitem_t  menu_lowoutput_settings[] = {
  { MT_FORM | MT_ADV_CALLBACK,  0,              "Cleanest signal, max 4.4GHz",       menu_lowoutput_settings_acb},
  { MT_FORM | MT_ADV_CALLBACK,  1,              "Highest accuracy, max 5.4GHz",    menu_lowoutput_settings_acb},
  { MT_FORM | MT_SUBMENU,  255, S_RARROW"Config", menu_config},
  { MT_FORM | MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t  menu_lowoutput_settings_max[] = {
  { MT_FORM | MT_ADV_CALLBACK,  0,              "Cleanest signal, max 6.3GHz",       menu_lowoutput_settings_acb},
  { MT_FORM | MT_ADV_CALLBACK,  1,              "Highest accuracy, max 7.3GHz",    menu_lowoutput_settings_acb},
  { MT_FORM | MT_SUBMENU,  255, S_RARROW"Config", menu_config},
  { MT_FORM | MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

#endif
char low_level_help_text[12] = "-76..-6";
char center_text[18] = "FREQ: %s";

#ifndef __SIGINT_NO_LAB__
const menuitem_t  menu_lowoutputmode[] = {
  { MT_FORM | MT_ADV_CALLBACK, 0,               "LOW OUTPUT            %s", menu_outputmode_acb},
//  { MT_FORM | MT_ADV_CALLBACK,  0,              "MOD: %s",   menu_smodulation_acb},
  { MT_FORM | MT_KEYPAD,   KM_CENTER,           center_text,         VARIANT("10kHz..350MHz","10kHz..850MHz")},
  { MT_FORM | MT_KEYPAD,   KM_LOWOUTLEVEL,      "LEVEL: %s",        low_level_help_text},
  { MT_FORM | MT_ADV_CALLBACK,  0,              MT_CUSTOM_LABEL,   menu_smodulation_acb},
  { MT_FORM | MT_ADV_CALLBACK,  0,              MT_CUSTOM_LABEL,   menu_sweep_acb},
#ifdef __SWEEP_RESTART__
  { MT_FORM | MT_ADV_CALLBACK,  0,              MT_CUSTOM_LABEL,   menu_restart_acb},
#endif
  { MT_FORM | MT_KEYPAD,  KM_EXT_GAIN,            "EXTERNAL GAIN: %s",   "-100..+100"},
#ifdef TINYSA4
  { MT_FORM | MT_ADV_CALLBACK,  255, "OUTPUT: %s",     menu_lowoutput_settings_acb},
#endif
  { MT_FORM | MT_SUBMENU,  0,                   "PRESET",           menu_load_preset},
  { MT_FORM | MT_CANCEL,   0,                   "MODE",             NULL },
  { MT_FORM | MT_NONE, 0, NULL, NULL } // sentinel
};

const menuitem_t  menu_highoutputmode[] = {
  { MT_FORM | MT_ADV_CALLBACK,  0,      "HIGH OUTPUT           %s", menu_outputmode_acb},
  { MT_FORM | MT_KEYPAD,    KM_CENTER,  center_text,         VARIANT("240MHz..959MHz",range_text)},
  { MT_FORM | MT_KEYPAD,   KM_HIGHOUTLEVEL,      "LEVEL: %s",        low_level_help_text /* "-76..-6" */},
  { MT_FORM | MT_ADV_CALLBACK,   0,     MT_CUSTOM_LABEL,   menu_smodulation_acb},
  { MT_FORM | MT_ADV_CALLBACK,  0,      MT_CUSTOM_LABEL,   menu_sweep_acb},
#ifdef __SWEEP_RESTART__
  { MT_FORM | MT_ADV_CALLBACK,  0,      MT_CUSTOM_LABEL,   menu_restart_acb},
#endif
  { MT_FORM | MT_KEYPAD,  KM_EXT_GAIN,            "EXTERNAL GAIN: %s",          "-100..+100"},
#ifdef TINYSA4
  { MT_FORM | MT_SUBMENU,  255, S_RARROW" Settings", menu_settings3},
#endif
  { MT_FORM | MT_SUBMENU,   0,          "PRESET",           menu_load_preset},
  { MT_FORM | MT_CANCEL,    0,          "MODE",             NULL },
  { MT_FORM | MT_NONE, 0, NULL, NULL } // sentinel
};

#else
// Receive-only: the generator forms are gone; minimal stand-ins keep the shared menu code linked.
// Nothing can reach them (no generator mode in the menus, console, presets or restored state).
const menuitem_t  menu_lowoutputmode[] = {
  { MT_FORM | MT_CANCEL,   0,                   "MODE",             NULL },
  { MT_FORM | MT_NONE, 0, NULL, NULL } // sentinel
};
const menuitem_t  menu_highoutputmode[] = {
  { MT_FORM | MT_CANCEL,   0,                   "MODE",             NULL },
  { MT_FORM | MT_NONE, 0, NULL, NULL } // sentinel
};
#endif
static const menuitem_t  menu_average[] = {
  { MT_ADV_CALLBACK, AV_OFF,        "OFF",          menu_average_acb},
  { MT_ADV_CALLBACK, AV_MIN,        "MIN\nHOLD",    menu_average_acb},
  { MT_ADV_CALLBACK, AV_MAX_HOLD,   "MAX\nHOLD",    menu_average_acb},
  { MT_ADV_CALLBACK, AV_MAX_DECAY,  "MAX\nDECAY",   menu_average_acb},
  { MT_ADV_CALLBACK, AV_4,          "AVER 4",       menu_average_acb},
  { MT_ADV_CALLBACK, AV_16,         "AVER 16",      menu_average_acb},
#ifdef TINYSA4
  { MT_ADV_CALLBACK, AV_100,        "AVER",     menu_average_acb},
#endif
#ifdef __QUASI_PEAK__
  { MT_ADV_CALLBACK, AV_QUASI,      "QUASI\nPEAK",  menu_average_acb},
#endif
#ifdef __LIMITS__
  { MT_ADV_CALLBACK, AV_TABLE,      "Limit mask",       menu_average_acb},
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_rbw[] = {
  { MT_ADV_CALLBACK, 0, "  AUTO",   menu_rbw_acb},
#ifdef TINYSA4
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(1,9), "%sHz",   menu_rbw_acb},
#else
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(1,6), "%4dkHz",   menu_rbw_acb},
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back

};

#ifdef __VBW__
static const menuitem_t menu_vbw[] = {
  { MT_ADV_CALLBACK, 0, "     AUTO",   menu_vbw_acb},
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(1,5), "%b.2f RBW",   menu_vbw_acb},
  { MT_NONE,      0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_reffer[] = {
  { MT_FORM | MT_ADV_CALLBACK|MT_REPEATS,  DATA_STARTS_REPEATS(0,8), "%s", menu_reffer_acb},
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_atten[] = {
  { MT_ADV_CALLBACK,          0,           "%s",    menu_atten_acb},
  { MT_KEYPAD | MT_LOW,   KM_ATTENUATION,  "MANUAL\n\b%s",  "0 - 30dB"},
//  { MT_ADV_CALLBACK | MT_HIGH,0,           "0dB",     menu_atten_high_acb},
  { MT_ADV_CALLBACK | MT_HIGH,30,          "22.5 - 40dB",    menu_atten_high_acb},
  { MT_FORM | MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_reflevel[] = {
  { MT_ADV_CALLBACK,0,        "AUTO",    menu_reflevel_acb},
  { MT_KEYPAD,  KM_REFLEVEL,  "MANUAL\n\b%s",  NULL},
  { MT_CANCEL, 0,      S_LARROW" BACK", NULL },
  { MT_NONE,   0, NULL, NULL } // sentinel
};

const menuitem_t menu_marker_search[] = {
  { MT_CALLBACK, 4, "PEAK\n SEARCH",          menu_marker_search_cb },
  { MT_CALLBACK, 0, "MIN\n" S_LARROW" LEFT",  menu_marker_search_cb },
  { MT_CALLBACK, 1, "MIN\n" S_RARROW" RIGHT", menu_marker_search_cb },
  { MT_CALLBACK, 2, "MAX\n" S_LARROW" LEFT",  menu_marker_search_cb },
  { MT_CALLBACK, 3, "MAX\n" S_RARROW" RIGHT", menu_marker_search_cb },
  { MT_ADV_CALLBACK, 0, "ENTER\n%s",          menu_enter_marker_acb},
  { MT_ADV_CALLBACK, M_TRACKING,    "TRACKING",menu_marker_modify_acb },
#ifdef TINYSA4
  { MT_ADV_CALLBACK, _MODE_MARKER_ORDER, "TRACKING\nL"S_RARROW"R", menu_config_mode_acb },
  { MT_ADV_CALLBACK, 0,    "JOG JUMP\nMAX",menu_jog_jump_acb },
  { MT_KEYPAD,   KM_NOISE,      "PEAK\n\b%s",   "2..120 dB"},
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

const menuitem_t menu_marker_modify[] = {
  { MT_ADV_CALLBACK, 0,            "MARKER %s",      menu_marker_modify_acb},
  { MT_ADV_CALLBACK, M_DELTA,       "DELTA %s",    menu_marker_modify_acb},
  { MT_ADV_CALLBACK, M_NOISE,       "NOISE",    menu_marker_modify_acb},
  { MT_ADV_CALLBACK, M_TRACKING,    "TRACKING", menu_marker_modify_acb},
  { MT_ADV_CALLBACK, M_STORED,      "TRACE %s",   menu_marker_modify_acb},
  { MT_ADV_CALLBACK, M_AVER,      "TRACE\nAVERAGE",   menu_marker_modify_acb},
  { MT_SUBMENU,  0,                 "SEARCH",   menu_marker_search},
  { MT_CALLBACK, M_DELETE,          "DELETE",   menu_marker_delete_cb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#ifdef __TRIGGER_TRACE__
static const menuitem_t menu_trigger_level[] =
{
 { MT_ADV_CALLBACK, 255,                            "TRIGGER\nLEVEL",       menu_trigger_level_acb},
 { MT_ADV_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,TRACES_MAX),"TRIGGER\nTRACE %d",  menu_trigger_level_acb},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

#endif

#ifdef __LIMITS__
static const menuitem_t menu_limit_modify[] =
{
  { MT_KEYPAD,   KM_LIMIT_FREQ,   "FREQUENCY\n\b%s",          "Frequency"},
  { MT_KEYPAD,   KM_LIMIT_LEVEL,  "LEVEL\n\b%s",              "Level"},
  { MT_CALLBACK, 0,               "DISABLE",            menu_limit_disable_cb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_limit_select[] = {
  { MT_ADV_CALLBACK | MT_REPEATS,   DATA_STARTS_REPEATS(0,LIMITS_MAX), MT_CUSTOM_LABEL, menu_limit_select_acb },
#ifdef __USE_SD_CARD__
  { MT_CALLBACK,    FMT_TBL_FILE,  "TABLE"S_RARROW"\nSD",     menu_sdcard_cb},
#ifdef __SD_FILE_BROWSER__
  { MT_CALLBACK, FMT_TBL_FILE, "SD"S_RARROW"\nTABLE",            menu_sdcard_browse_cb },
#endif
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

#ifdef __BANDS__
static const menuitem_t menu_band_modify[] =
{
 { MT_KEYPAD,  KM_BAND_START,     "START\n\b%s",          "Start"},
 { MT_KEYPAD,  KM_BAND_END,       "STOP\n\b%s",           "Stop"},
 { MT_KEYPAD,  KM_BAND_CENTER,    "CENTER\n\b%s",         "Center"},
 { MT_KEYPAD,  KM_BAND_SPAN,      "SPAN\n\b%s",           "Span"},
 { MT_KEYPAD,  KM_BAND_LEVEL,     "LEVEL\n\b%s",          "Level"},
 { MT_KEYPAD,  KM_BAND_NAME,      "NAME\n\b%s",           "Name"},
  { MT_CALLBACK,0,                 "DISABLE",              menu_BAND_disable_cb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_band_select[] = {
  { MT_ADV_CALLBACK | MT_REPEATS,   DATA_STARTS_REPEATS(0,BANDS_MAX), MT_CUSTOM_LABEL,  menu_band_select_acb },
  { MT_ADV_CALLBACK,                0                               , "ALTERN",  menu_multi_trace_acb },
#ifdef __USE_SD_CARD__
  { MT_CALLBACK,    FMT_BND_FILE,  "BANDS"S_RARROW"\nSD",     menu_sdcard_cb},
#ifdef __SD_FILE_BROWSER__
  { MT_CALLBACK, FMT_BND_FILE, "SD"S_RARROW"\nBANDS",            menu_sdcard_browse_cb },
#endif
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

#if 0
const menuitem_t menu_marker_sel[] = {
  { MT_CALLBACK, 1, "MARKER %d", menu_marker_sel_cb },
  { MT_CALLBACK, 2, "MARKER %d", menu_marker_sel_cb },
  { MT_CALLBACK, 3, "MARKER %d", menu_marker_sel_cb },
  { MT_CALLBACK, 4, "MARKER %d", menu_marker_sel_cb },
//  { MT_CALLBACK, 0, "ALL OFF", menu_marker_sel_cb },
  { MT_CALLBACK, 0, "DELTA", menu_marker_sel_cb },
  { MT_CALLBACK, 0, "NOISE", menu_marker_sel_cb },
  { MT_CALLBACK, 0, "TRACKING", menu_marker_sel_cb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

const menuitem_t menu_marker_select[] = {
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(1,MARKER_COUNT), "MARKER %d", menu_marker_select_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_marker_ref_select[] = {
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(1,MARKER_COUNT), S_RARROW"MARKER %d", menu_marker_ref_select_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

const menuitem_t menu_marker_ops[] = {
  { MT_CALLBACK, ST_START,  S_RARROW" START",    menu_marker_op_cb },
  { MT_CALLBACK, ST_STOP,   S_RARROW" STOP",     menu_marker_op_cb },
  { MT_CALLBACK, ST_CENTER, S_RARROW" CENTER",   menu_marker_op_cb },
  { MT_CALLBACK, ST_SPAN,   S_RARROW" SPAN",     menu_marker_op_cb },
  { MT_CALLBACK, 4,         S_RARROW" REF LEVEL",menu_marker_op_cb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

#ifdef __SIGINT__
void sigint_handoff(void);              // SEND TO RX (with the recorder code)
static UI_FUNCTION_CALLBACK(menu_sigint_handoff_cb)
{
  (void)item;
  (void)data;
  sigint_handoff();
}
#endif

static const menuitem_t menu_marker[] = {
//  { MT_SUBMENU,  0, "SELECT\nMARKER",     menu_marker_sel},
#ifdef __SIGINT__
  { MT_CALLBACK,        0, "SEND\nTO RX",           menu_sigint_handoff_cb},
#endif
  { MT_SUBMENU,         0, "MODIFY\nMARKERS",       menu_marker_modify},
  { MT_SUBMENU,         0, "MARKER\nOPS",           menu_marker_ops},
  { MT_SUBMENU,         0, "SEARCH\nMARKER",        menu_marker_search},
  { MT_ADV_CALLBACK,    1, "RESET\nMARKERS",        menu_markers_reset_acb},
  { MT_ADV_CALLBACK,    2, "%d MARKERS",            menu_markers_reset_acb},
  { MT_ADV_CALLBACK,    4, "%d MARKERS",            menu_markers_reset_acb},
#ifdef TINYSA4
  { MT_ADV_CALLBACK,    6, "%d MARKERS",            menu_markers_reset_acb},
  { MT_ADV_CALLBACK,    8, "%d MARKERS",            menu_markers_reset_acb},
#endif
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#ifdef __HAS_DFU__
static const menuitem_t menu_dfu[] = {
  { MT_FORM | MT_CALLBACK, 0, "ENTER DFU",      menu_dfu_cb},
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

#ifdef __HARMONIC__
static const menuitem_t menu_harmonic[] =
{
  { MT_ADV_CALLBACK, 0,   "OFF",              menu_harmonic_acb},
  { MT_ADV_CALLBACK, 2,     "2",              menu_harmonic_acb},
  { MT_ADV_CALLBACK, 3,     "3",              menu_harmonic_acb},
  { MT_ADV_CALLBACK, 4,     "4",              menu_harmonic_acb},
  { MT_ADV_CALLBACK, 5,     "5",              menu_harmonic_acb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif


static const menuitem_t menu_scanning_speed[] =
{
// { MT_ADV_CALLBACK,     SD_NORMAL,  "NORMAL",           menu_scanning_speed_acb},    // order must match definition of enum
// { MT_ADV_CALLBACK,     SD_PRECISE, PRECISE",           menu_scanning_speed_acb},
// { MT_ADV_CALLBACK | MT_LOW,SD_FAST,  "FAST",           menu_scanning_speed_acb},
// { MT_KEYPAD   | MT_LOW,KM_FAST_SPEEDUP,    "FAST\nSPEEDUP",   "2..20"},
  { MT_KEYPAD, KM_SAMPLETIME,        "SDELAY\n\b%s",   "250..10000, 0=auto"},              // This must be item 4 to match highlighting
  { MT_KEYPAD, KM_OFFSET_DELAY,      "ODELAY\n\b%s",   "250..10000, 0=auto"},              // This must be item 5 to match highlighting
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_sweep_points[] = {
#ifdef TINYSA4
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(0,6), "%3d point", menu_points_acb },
#else
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(0,4), "%3d point", menu_points_acb },
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

#ifndef __SIGINT_NO_LAB__                // generator SWEEP form only
static const menuitem_t menu_sweep_points_form[] = {
#ifdef TINYSA4
  { MT_FORM|MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(0,6), "%3d point", menu_points_acb },
#else
  { MT_FORM|MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(0,4), "%3d point", menu_points_acb },
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_sweep_speed[] =
{
 { MT_ADV_CALLBACK,     SD_NORMAL,     "NORMAL",          menu_scanning_speed_acb},    // order must match definition of enum
 { MT_ADV_CALLBACK,     SD_PRECISE,    "PRECISE",         menu_scanning_speed_acb},
#ifdef TINYSA4
 { MT_ADV_CALLBACK,     SD_FAST,        "FAST",            menu_scanning_speed_acb},
#else
 { MT_ADV_CALLBACK | MT_LOW,SD_FAST,   "FAST",            menu_scanning_speed_acb},
#endif
#ifndef __SIGINT_NO_LAB__
 { MT_ADV_CALLBACK,     SD_NOISE_SOURCE,      "NOISE\nSOURCE",   menu_scanning_speed_acb},
 { MT_KEYPAD,           KM_FAST_SPEEDUP,"NSPEEDUP\n\b%s",  "2..20, 0=disable"},
 { MT_KEYPAD,           KM_FASTER_SPEEDUP,"WSPEEDUP\n\b%s",  "2..20, 0=disable"},
#endif
 { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#ifdef TINYSA4
#if 0
static const menuitem_t menu_noise_figure_confirm[] = {
  { MT_CALLBACK, 1,               "STORE\nTINYSA NF",       menu_noise_figure_confirm_cb },
  { MT_CALLBACK, 0,               "CANCEL",   menu_noise_figure_confirm_cb },
  { MT_NONE, 0, NULL, NULL } // sentinel
};
#endif
#endif

#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
static const menuitem_t menu_actual_power2[] =
{
 { MT_ADV_CALLBACK,     0,              "30MHz\nLEVEL", menu_output_level_acb},
 { MT_ADV_CALLBACK,     0,              "1GHz\nLEVEL", menu_output_level2_acb},
 { MT_ADV_CALLBACK,     0,              "1.2GHz\nLEVEL", menu_output_level3_acb},
// { MT_ADV_CALLBACK,     1,              "1.2GHz MIXER\nLEVEL", menu_output_level3_acb},       // Uses normal output level offset
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

#ifdef __CURVE_EDIT__
#ifdef TINYSA4
static const menuitem_t menu_curve3[] = {
  { MT_FORM | MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(14,6), MT_CUSTOM_LABEL, menu_curve_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_curve2[] = {
#ifdef TINYSA4
  { MT_FORM | MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(7,7), MT_CUSTOM_LABEL, menu_curve_acb },
  { MT_FORM | MT_SUBMENU,      0,  S_RARROW" MORE",     menu_curve3},
#else
  { MT_FORM | MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(5,5), MT_CUSTOM_LABEL, menu_curve_acb },
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_curve[] = {
#ifdef TINYSA4
  { MT_FORM | MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0,7), MT_CUSTOM_LABEL, menu_curve_acb },
#else
  { MT_FORM | MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0,5), MT_CUSTOM_LABEL, menu_curve_acb },
#endif
  { MT_FORM | MT_SUBMENU,      0,  S_RARROW" MORE",     menu_curve2},
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_curve_confirm[] = {
  { MT_CALLBACK, 1,               "OK",       menu_curve_confirm_cb },
  { MT_CALLBACK, 0,               "CANCEL",   menu_curve_confirm_cb },
  { MT_NONE, 0, NULL, NULL } // sentinel
};

#ifdef TINYSA4

#define CORRECTION_LOW_IN   0
#define CORRECTION_LNA      1
#define CORRECTION_LOW_ULTRA 2
#define CORRECTION_LNA_ULTRA 3
#define CORRECTION_DIRECT         4
#define CORRECTION_LNA_DIRECT     5
#define CORRECTION_HARM            6
#define CORRECTION_LNA_HARM        7


static const menuitem_t menu_actual_in_power[] =
{
 { MT_CALLBACK,     CORRECTION_LOW_IN,      "IN\nCURVE",            menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LNA,         "IN LNA\nCURVE",        menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LOW_ULTRA,   "IN ULTRA\nCURVE",      menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LNA_ULTRA,   "IN ULTRA\nLNA CURVE",  menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_DIRECT,      "IN DIRECT\nCURVE",     menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LNA_DIRECT,  "IN DIRECT\nLNA CURVE", menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_HARM,        "IN HARM\nCURVE",       menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LNA_HARM,    "IN HARM\nLNA CURVE",   menu_input_curve_prepare_cb},
 { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};


static const menuitem_t menu_actual_out_power[] =
{
 { MT_CALLBACK,     CORRECTION_LOW_OUT,         "OUT\nCURVE",       menu_output_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LOW_OUT_DIRECT,  "OUT DIR\nCURVE",   menu_output_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LOW_OUT_ADF,     "OUT ADF\nCURVE",   menu_output_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LOW_OUT_MIXER,   "OUT MIXER\nCURVE", menu_output_curve_prepare_cb},
 { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif
#endif


static const menuitem_t menu_actual_power[] =
{
 { MT_KEYPAD,           KM_ACTUALPOWER, "INPUT\nLEVEL",  "Enter actual level under marker"},
#ifdef __SIGINT_NO_LAB__
                                        // OUTPUT LEVEL corrected the generator: removed
#elif defined(TINYSA4)
 { MT_SUBMENU,      0,                  "OUTPUT\nLEVEL", menu_actual_power2},
#else
 { MT_ADV_CALLBACK,     0,              "OUTPUT\nLEVEL", menu_output_level_acb},
#endif
#ifdef __CURVE_EDIT__
#ifdef TINYSA4
 { MT_SUBMENU,      0,                  "INPUT\nCURVES", menu_actual_in_power},
 { MT_SUBMENU,      0,                  "OUTPUT\nCURVES", menu_actual_out_power},

#else
 { MT_CALLBACK,     CORRECTION_LOW_IN,  "IN LOW\nCURVE",    menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_HIGH_IN, "IN HIGH\nCURVE",   menu_input_curve_prepare_cb},
 { MT_CALLBACK,     CORRECTION_LOW_OUT, "OUT LOW\nCURVE",   menu_output_curve_prepare_cb},
// { MT_CALLBACK,     CORRECTION_HIGH_OUT,"OUT HIGH\nCURVE", menu_output_curve_prepare_cb},
#endif
#endif
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
static const menuitem_t menu_settings4[];
#endif
#endif

#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
static const menuitem_t menu_settings4[] =
{
 { MT_ADV_CALLBACK,     0,     "DEBUG\nFREQ",          menu_debug_freq_acb},
 { MT_ADV_CALLBACK,     0,     "DEBUG\nAVOID",          menu_debug_avoid_acb},
 { MT_ADV_CALLBACK,     0,     "DEBUG\nSPUR",        menu_debug_spur_acb},
 { MT_ADV_CALLBACK,     0,     "DEBUG\nLEVEL",        menu_debug_level_acb},
 { MT_ADV_CALLBACK,     0,     "HIDE\n21MHz",        menu_hide_21MHz_acb},
 { MT_KEYPAD,           KM_OVERCLOCK,  "OVERCLOCK\n\b%s", "Enter overclock amount"},

#if 0                                                                           // only used during development
  { MT_KEYPAD,   KM_COR_AM,     "COR\nAM", "Enter AM modulation correction"},
  { MT_KEYPAD,   KM_COR_WFM,     "COR\nWFM", "Enter WFM modulation correction"},
  { MT_KEYPAD,   KM_COR_NFM,     "COR\nNFM", "Enter NFM modulation correction"},
#endif
//  { MT_CALLBACK,        0 ,     "CLEAR\nCONFIG",    menu_clearconfig_cb},
//  { MT_SUBMENU,  0,             S_RARROW" MORE",     menu_settings3},
  { MT_KEYPAD,   KM_DIRECT_START,     "DSTART\n\b%s", ""},
  { MT_KEYPAD,   KM_DIRECT_STOP,     "DSTOP\n\b%s", ""},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#endif
#ifdef TINYSA4
static const menuitem_t menu_settings3[] =
{
#ifdef TINYSA4
//  { MT_KEYPAD,   KM_GRIDLINES,  "MINIMUM\nGRIDLINES", "Enter minimum horizontal grid divisions, 0 is always 10"},
#ifndef __NEW_SWITCHES__
  { MT_ADV_CALLBACK,     0,     "ADF OUT",          menu_adf_out_acb},
#endif
  { MT_KEYPAD,   KM_ULTRA_START,"ULTRASTART\n\b%s",   "10G=auto"},
  { MT_KEYPAD,   KM_HARM_START,"HARM START\n\b%s",    "0=auto"},
//  { MT_KEYPAD | MT_LOW, KM_IF2,  "IF2 FREQ",           "Set to zero for no IF2"},
#ifndef __SIGINT_NO_LAB__
  { MT_KEYPAD,  KM_R,  "R\n\b%s",           "Set R"},
  { MT_KEYPAD,  KM_MOD,  "MODULO\n\b%s",           "Set MODULO"},
  { MT_KEYPAD,  KM_CP,  "CP",             "Set CP"},
#endif
#ifdef __WAIT_CTS_WHILE_SLEEPING__
  { MT_ADV_CALLBACK,     0,     "SLEEP\nWAIT",    menu_sleep_acb},
#endif
#ifdef __HARMONIC__
  { MT_SUBMENU          ,0,               "HARMONIC",         menu_harmonic},
#endif
//  { MT_ADV_CALLBACK | MT_LOW, 0,    "ULTRA\nMODE",      menu_settings_ultra_acb},
#ifdef __SIGINT_NO_LAB__
 { MT_ADV_CALLBACK,     0,     "HIDE\n21MHz",        menu_hide_21MHz_acb},   // the one kept item of the debug page
#else
  { MT_SUBMENU,  0,             S_RARROW" MORE",     menu_settings4},
#endif
#else
#ifdef __ULTRA__
  { MT_ADV_CALLBACK,     0,     "ENABLE\nULTRA",    menu_ultra_acb},
  { MT_KEYPAD,   KM_ULTRA_START,        "ULTRA\nSTART",   "Enter ULTRA mode start freq"},
  { MT_ADV_CALLBACK,     0,     "DEBUG\nSPUR",        menu_debug_spur_acb},
#endif
#ifdef __HARMONIC__
  { MT_SUBMENU | MT_HIGH,0,               "HARMONIC",         menu_harmonic},
//  { MT_ADV_CALLBACK,0,          "SPUR\nREMOVAL",          menu_harmonic_spur_acb},
#endif
#endif  // TINYSA4
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_settings2[] =
{
  { MT_ADV_CALLBACK, 0,             "AGC",           menu_settings_agc_acb},
  { MT_ADV_CALLBACK, 0,             "LNA",           menu_settings_lna_acb},
  { MT_ADV_CALLBACK | MT_LOW, 0,    "BPF",           menu_settings_bpf_acb},
  { MT_ADV_CALLBACK | MT_LOW, 0,    "BELOW IF",      menu_settings_below_if_acb},
  { MT_KEYPAD | MT_LOW, KM_IF,  "IF FREQ\n\b%s",           "0=auto IF"},
#ifdef TINYSA4
  #ifdef __QUASI_PEAK__
  { MT_KEYPAD,   KM_DECAY,      "DECAY\n\b%s",   "0..1000000ms or sweeps"},
  { MT_KEYPAD,   KM_ATTACK,      "ATTACK\n\b%s",   "0..100000ms"},
#endif
#endif
  { MT_SUBMENU,0,               "SCAN\nSPEED",        menu_scanning_speed},
#ifdef TINYSA4
  { MT_SUBMENU | MT_LOW,0,      "MIXER\nDRIVE",      menu_mixer_drive},
  { MT_SUBMENU,  0,             S_RARROW" MORE",     menu_settings3},
#else
  { MT_SUBMENU | MT_LOW,0,      "MIXER\nDRIVE",      menu_lo_drive},
  { MT_KEYPAD,   KM_10MHZ,      "CORRECT\nFREQUENCY", "Enter actual l0MHz frequency"},
#endif
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#ifdef TINYSA4
static const menuitem_t menu_settings[] =
{
  { MT_ADV_CALLBACK,0,              "PROGRESS\nBAR",        menu_progress_bar_acb},
  { MT_ADV_CALLBACK,     0,         "DIRECT\nMODE",         menu_direct_acb},
  { MT_ADV_CALLBACK,     0,         "LINEAR\nAVERAGING",    menu_linear_averaging_acb},
  { MT_ADV_CALLBACK,     0,         "AUDIO\nAGC",           menu_audio_agc_acb},
#ifdef __HARMONIC__
  { MT_SUBMENU          ,0,         "HARMONIC",             menu_harmonic},
#endif
  { MT_KEYPAD,      KM_FREQ_CORR,   "FREQ CORR\n\b%s",      "Enter ppb correction"},
//  { MT_SUBMENU,     0,              "CALIBRATE\nHARMONIC",  menu_calibrate_harmonic},
#ifdef __NOISE_FIGURE__
  { MT_KEYPAD,      KM_NF,          "NF\n\b%s",             "Enter tinySA noise figure"},
#endif
#ifdef __SD_CARD_DUMP_FIRMWARE__
  { MT_CALLBACK,    FMT_BIN_FILE,   "DUMP\nFIRMWARE",       menu_sdcard_cb},
#endif
#ifdef __HAM_BAND__
  { MT_ADV_CALLBACK, 1,         "HAM\nBANDS",         menu_settings_ham_bands},
  { MT_ADV_CALLBACK, 2,         "SHOW\nBANDS",        menu_settings_ham_bands},
#endif
#ifdef __SD_CARD_LOAD__
  { MT_CALLBACK,    0 ,             "LOAD\nCONFIG.INI",     menu_load_config_cb},
//  { MT_CALLBACK,        1 ,       "LOAD\nSETTING.INI",    menu_load_config_cb},
#endif
  { MT_ADV_CALLBACK,     0,              "INTERNALS",            menu_internals_acb},
  { MT_NONE,        0, NULL, menu_back} // next-> menu_back
};
#endif

#ifndef __SIGINT_NO_LAB__
#ifdef __NOISE_FIGURE__
static const menuitem_t menu_measure_noise_figure[] =
{
 { MT_ADV_CALLBACK,            M_NF_TINYSA,         "MEASURE\nTINYSA NF",menu_measure_acb},
 { MT_ADV_CALLBACK,            M_NF_STORE,          "STORE\nTINYSA NF",menu_measure_acb},
 { MT_ADV_CALLBACK,            M_NF_VALIDATE,       "VALIDATE\nTINYSA NF",menu_measure_acb},
 { MT_ADV_CALLBACK,            M_NF_AMPLIFIER,      "MEASURE\nAMP NF",menu_measure_acb},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_measure2[] = {
  { MT_ADV_CALLBACK,            M_AM,           "AM",           menu_measure_acb},
  { MT_ADV_CALLBACK,            M_FM,           "FM",           menu_measure_acb},
  { MT_ADV_CALLBACK,            M_THD,          "THD",           menu_measure_acb},
#ifdef __CHANNEL_POWER__
  { MT_ADV_CALLBACK,            M_CP,           "CHANNEL\nPOWER",menu_measure_acb},
#endif
#ifdef __LINEARITY__
{ MT_ADV_CALLBACK | MT_LOW,   M_LINEARITY,  "LINEAR",         menu_measure_acb},
#endif
#ifdef __NOISE_FIGURE__
{ MT_SUBMENU | MT_LOW,          0,            "NOISE\nFIGURE",    menu_measure_noise_figure},
#endif
//#ifdef __BANDS__
//{ MT_ADV_CALLBACK,            M_BANDS,          "MULTI\nBAND",    menu_measure_acb},
//#endif
#ifdef __FFT_DECONV__
  { MT_ADV_CALLBACK,            M_DECONV,  "DECONV",         menu_measure_acb},
#endif
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_measure[] = {
  { MT_ADV_CALLBACK,            M_OFF,        "OFF",            menu_measure_acb},
  { MT_ADV_CALLBACK,            M_IMD,        "HARMONIC",       menu_measure_acb},
  { MT_ADV_CALLBACK,            M_OIP3,       "OIP3",           menu_measure_acb},
  { MT_ADV_CALLBACK,            M_PHASE_NOISE,"PHASE\nNOISE",   menu_measure_acb},
  { MT_ADV_CALLBACK,            M_SNR,        "SNR",            menu_measure_acb},
  { MT_ADV_CALLBACK,            M_PASS_BAND,  "-3dB\nWIDTH",    menu_measure_acb},
  { MT_ADV_CALLBACK,            M_WIDTH,   "OCCUPIED\nWIDTH",menu_measure_acb},
  { MT_SUBMENU,  0,             S_RARROW" MORE",                menu_measure2},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};
#endif

#ifdef __CALIBRATE__
#ifdef TINYSA4
#ifdef __SIGINT__
// Keep both start buttons below the range choices so a second tap cannot start a run.
static const menuitem_t menu_calibrate_normal[] = {
  { MT_TITLE,    0, "Connect CAL to RF", NULL},
  { MT_TITLE,    1, "100 kHz to %sHz", menu_calibrate_normal_acb},
  { MT_CALLBACK, 1, "Calibrate", menu_calibrate_cb},
  { MT_NONE,     0, NULL, menu_back}
};

static const menuitem_t menu_calibrate_harmonic[] = {
  { MT_TITLE,    1, "External signal\nat %sHz", menu_calibrate_harmonic_acb},
  { MT_TITLE,    0, "-50 to -10 dBm", NULL},
  { MT_CALLBACK, 3, "Calibrate", menu_calibrate_cb},
  { MT_NONE,     0, NULL, menu_back}
};

static const menuitem_t menu_calibrate_reset_confirm[] = {
  { MT_TITLE,    0, "Erase level\ncalibration?", NULL},
  { MT_CALLBACK, 2, "Yes, erase\ncalibration", menu_calibrate_cb},
  { MT_CANCEL,   0, "Cancel", NULL},
  { MT_NONE,     0, NULL, menu_back}
};

static const menuitem_t menu_calibrate[] = {
  { MT_ADV_CALLBACK, 0, "CAL to RF\b100 kHz to %sHz", menu_calibrate_normal_acb},
  { MT_ADV_CALLBACK, 0, "External signal\bAbove %sHz", menu_calibrate_harmonic_acb},
  { MT_SUBMENU,      0, "Reset calibration", menu_calibrate_reset_confirm},
  { MT_NONE,         0, NULL, menu_back}
};
#else
static const menuitem_t menu_calibrate_harmonic[] =
{
 { MT_FORM | MT_TITLE,      1, "Connect %sHz at -50 to -10dBm",  menu_calibrate_harmonic_acb},      // Titles can have advanced callback for title format
// { MT_FORM | MT_TITLE,      0, "Connect 5.34GHz at -50 to -10dBm",  NULL},
#ifdef TINYSA4
  { MT_FORM | MT_CALLBACK,   3, "CALIBRATE",        menu_calibrate_cb},
#endif
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

#if 0
static const menuitem_t menu_calibrate_harmonic_max[] =
{
  { MT_FORM | MT_TITLE,      0, "Connect 7.25GHz at -50 to -10dBm",  NULL},
#ifdef TINYSA4
  { MT_FORM | MT_CALLBACK,   3, "CALIBRATE",        menu_calibrate_cb},
#endif
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_calibrate_normal[] =
{
  { MT_FORM | MT_TITLE,      0, "Connect CAL and RF",  NULL},
#ifdef TINYSA4
  { MT_FORM | MT_CALLBACK,   1, "CALIBRATE",        menu_calibrate_cb},
#endif
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_calibrate[] =
{
  { MT_FORM | MT_ADV_CALLBACK,  0, "CALIBRATE 100kHz to %sHz",  menu_calibrate_normal_acb},
  { MT_FORM | MT_ADV_CALLBACK,  0, "CALIBRATE above %sHz",   menu_calibrate_harmonic_acb},
  { MT_FORM | MT_CALLBACK,      2, "RESET CALIBRATION",         menu_calibrate_cb},
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif
#if 0
static const menuitem_t menu_calibrate_max[] =
{
  { MT_FORM | MT_SUBMENU,   1, "CALIBRATE 100kHz to 7.25GHz",   menu_calibrate_normal},
  { MT_FORM | MT_SUBMENU,   1, "CALIBRATE above 7.25GHz",       menu_calibrate_harmonic_max},
  { MT_FORM | MT_CALLBACK,   2, "RESET CALIBRATION",            menu_calibrate_cb},
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

#else
static const menuitem_t menu_calibrate[] =
{
  { MT_FORM | MT_TITLE,      0, "Connect HIGH and LOW",  NULL},
  { MT_FORM | MT_CALLBACK,   1, "CALIBRATE",                 menu_calibrate_cb},
  { MT_FORM | MT_CALLBACK,   2, "RESET CALIBRATION",         menu_calibrate_cb},
  { MT_FORM | MT_NONE,     0, NULL, menu_back} // next-> menu_back
};
#endif

#endif

#ifdef __USE_SERIAL_CONSOLE__
const menuitem_t menu_serial_speed[] = {
  { MT_ADV_CALLBACK|MT_REPEATS, DATA_STARTS_REPEATS(0,10), "%u", menu_serial_speed_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_connection[] = {
  { MT_ADV_CALLBACK, _MODE_USB,    "USB",    menu_connection_acb },
  { MT_ADV_CALLBACK, _MODE_SERIAL, "SERIAL", menu_connection_acb },
  { MT_SUBMENU,  0, "SERIAL\nSPEED", menu_serial_speed },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

const menuitem_t menu_touch[] = {
  { MT_CALLBACK, CONFIG_MENUITEM_TOUCH_CAL,  "TOUCH CAL",  menu_config_cb},
#ifndef __SIGINT__                      // these two can only be left with the jog wheel or a restart
  { MT_CALLBACK, CONFIG_MENUITEM_TOUCH_TEST, "TOUCH TEST", menu_config_cb},
#ifdef TINYSA4
  { MT_CALLBACK, CONFIG_MENUITEM_NOTEPAD, "DRAWPAD", menu_config_cb},
#endif
#endif
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

#ifdef __USE_RTC__
const menuitem_t menu_date_time[] = {
  { MT_KEYPAD, KM_RTC_TIME,  "SET TIME\n\b%s",                          0 },        // MUST BE BEFORE DATE
  { MT_KEYPAD, KM_RTC_DATE,  "SET DATE\n\b%s",                          0 },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

#ifdef TINYSA4
static const menuitem_t menu_lock_display[] = {
  { MT_CALLBACK, 1, "LOCK\nDISPLAY", menu_lock_display_cb },
  { MT_CALLBACK, 0, "UNLOCK\nDISPLAY", menu_lock_display_cb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_config2[] =
{
#ifndef __SIGINT__                       // receive-only: no LO/tracking output, no pulse output
 { MT_ADV_CALLBACK,     0,     "PULSE\nHIGH",            menu_settings_pulse_acb},
 { MT_ADV_CALLBACK | MT_LOW, 0,"LO OUTPUT", menu_lo_output_acb},
#endif
#ifdef __ULTRA__
 { MT_ADV_CALLBACK,     0,     "ENABLE\nULTRA",    menu_ultra_acb},
#endif
 { MT_KEYPAD,   KM_GRIDLINES,  "MINIMUM\nGRIDLINES", "Enter minimum horizontal grid divisions, 0 is always 10"},
 { MT_KEYPAD,  KM_VAR,         "JOG STEP\n\b%s","0 = AUTO"},
#ifndef __SIGINT_NO_LAB__                // console clearconfig 1234 stays for recovery
 { MT_CALLBACK,        0 ,     "CLEAR\nCONFIG",    menu_clearconfig_cb},
#endif
#ifdef __USE_SERIAL_CONSOLE__
 { MT_SUBMENU,          0, "CONNECTION", menu_connection},
#endif
 { MT_SUBMENU,     0,              "LEVEL\nCORRECTION",    menu_actual_power},
#ifdef TINYSA4
 { MT_SUBMENU,          0, "EXPERT\nCONFIG", menu_settings},
#else
#ifdef __HAM_BAND__
  { MT_ADV_CALLBACK, 1,         "HAM\nBANDS",         menu_settings_ham_bands},
#endif
 { MT_SUBMENU,          0, "EXPERT\nCONFIG", menu_settings2},
#endif
 { MT_NONE,             0, NULL, menu_back} // next-> menu_back
};

#ifdef __SIGINT__
// Self test starts at once and takes over the screen: ask first.
static const menuitem_t menu_selftest_confirm[] = {
  { MT_TITLE,    0, "Self test needs the\ncable from CAL to RF.\nRun it now?", NULL},
  { MT_CALLBACK, CONFIG_MENUITEM_SELFTEST, "RUN\nSELF TEST", menu_config_cb},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

// Brightness as big preset tiles (the stock dialog could only be left with the jog wheel)
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_brightness_acb)
{
  (void)item;
  static const uint8_t levels[] = { 5, 15, 30, 50, 70, 100 };
  uint8_t v = levels[data < sizeof levels ? data : sizeof levels - 1];
  if (b) {
    plot_printf(b->text, sizeof b->text, "%d%%", v);
    b->icon = config._brightness == v ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  config._brightness = v;
  if (!sigint_night)                    // night mode keeps its own low backlight;
    lcd_setBrightness(v);               // this becomes the level used when it is switched off
  config_save();
}
static const menuitem_t menu_sigint_brightness[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, 6), MT_CUSTOM_LABEL, menu_sigint_brightness_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};
#endif

static const menuitem_t menu_config[] = {
  { MT_SUBMENU,  0,                        "TOUCH",     menu_touch},
#ifdef __SIGINT__
  { MT_SUBMENU,  0,                        "SELF TEST", menu_selftest_confirm},
#else
  { MT_CALLBACK, CONFIG_MENUITEM_SELFTEST, "SELF TEST", menu_config_cb},
#endif
#ifdef __CALIBRATE__
#ifdef TINYSA4
  { MT_CALLBACK, CONFIG_MENUITEM_CALIBRATE, "Level calibration", menu_config_cb},
#else
  { MT_SUBMENU,  0,                        "LEVEL CAL", menu_calibrate},
#endif
#endif
  { MT_CALLBACK, CONFIG_MENUITEM_VERSION,  "VERSION",   menu_config_cb},
#ifdef __SPUR__
  { MT_ADV_CALLBACK,0,          "%s",          menu_spur_acb},
#endif
  { MT_KEYPAD, KM_REPEAT,       "SAMPLE REP\n\b%s",    "1..10000"},
#ifdef __LCD_BRIGHTNESS__
#ifdef __SIGINT__
  { MT_SUBMENU,  0, "BRIGHTNESS",   menu_sigint_brightness},
#else
  { MT_ADV_CALLBACK, 0, "BRIGHTNESS\n \b%d%%", menu_brightness_acb},
#endif
#endif
#ifdef __USE_RTC__
  { MT_SUBMENU,  0, "DATE\nTIME", menu_date_time},
#endif
#ifdef __HAS_DFU__
  { MT_SUBMENU,  0, S_RARROW" DFU",  menu_dfu},
#endif
  { MT_SUBMENU,  0, S_RARROW"MORE", menu_config2},
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_trace[] =
{
 { MT_ADV_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,TRACES_MAX),          "TRACE %d",        menu_trace_acb},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_marker_trace[] =
{
 { MT_ADV_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,TRACES_MAX),          "TRACE %d",        menu_marker_trace_acb},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_store_trace[] =
{
 { MT_ADV_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,TRACES_MAX),          MT_CUSTOM_LABEL,        menu_store_trace_acb},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_subtract_trace[] =
{
 { MT_ADV_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,TRACES_MAX+1),          MT_CUSTOM_LABEL,        menu_subtract_trace_acb},
 { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_traces[] =
{
 { MT_ADV_CALLBACK,0,          "TRACE %d",                  menu_traces_acb},
 { MT_ADV_CALLBACK,1,          "ENABLE",                    menu_traces_acb},
 { MT_ADV_CALLBACK,2,          "FREEZE",                    menu_traces_acb},
 { MT_ADV_CALLBACK,3,          MT_CUSTOM_LABEL,             menu_traces_acb},       // Calc
 { MT_ADV_CALLBACK,4,          "Baseline",                  menu_traces_acb},
 { MT_ADV_CALLBACK,5,          MT_CUSTOM_LABEL,             menu_traces_acb},       // Trace Math
 { MT_SUBMENU,     0,          "TRACE\n"S_RARROW"TRACE",    menu_store_trace},
#ifdef TINYSA4
 { MT_ADV_CALLBACK,6,          "TRACE\n"S_RARROW"SD",       menu_traces_acb},
 { MT_CALLBACK, FMT_CSV_FILE,  "SD"S_RARROW"\nTRACE",       menu_sdcard_browse_cb },
#endif
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_display[] = {
  { MT_ADV_CALLBACK,0,             "PAUSE\nSWEEP",    menu_pause_acb},
  { MT_ADV_CALLBACK,1,             MT_CUSTOM_LABEL,   menu_waterfall_acb},
#ifdef __LEVEL_METER__
  { MT_ADV_CALLBACK,1,             "Large meter",     menu_level_meter_acb},
#endif
#ifdef __DRAW_LINE__
  { MT_ADV_CALLBACK,1,             "DRAW\nLINE",      menu_settings_draw_line_acb},
#endif
  { MT_KEYPAD,      KM_SWEEP_TIME, "SWEEP\nTIME",     "0..600s, 0=disable"},       // This must be item 3 to match highlighting
  { MT_SUBMENU,     0,             "SWEEP\nPOINTS",   menu_sweep_points},
  { MT_SUBMENU,     0,             "SWEEP\nACCURACY",  menu_sweep_speed},
  { MT_ADV_CALLBACK,0,             "ROTATE\nDISPLAY",    menu_flip_acb},
#ifdef __SIGINT__
  { MT_ADV_CALLBACK,0,             "SCREEN\n\b%s",     menu_sigint_portrait_acb},
  { MT_ADV_CALLBACK,0,             "Auto hide",       menu_sigint_hidebar_acb},
#endif
#ifdef TINYSA4
  { MT_SUBMENU,0,             "LOCK\nDISPLAY",    menu_lock_display},
#endif
//#ifdef __REMOTE_DESKTOP__
//  { MT_ADV_CALLBACK,0,          "SEND\nDISPLAY",    menu_send_display_acb},
//#endif
//  { MT_KEYPAD,  KM_SWEEP_TIME,  "SWEEP\nTIME",    NULL},
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_unit[] =
{
  { MT_ADV_CALLBACK,U_DBM,   "dBm",             menu_unit_acb},
  { MT_ADV_CALLBACK,U_DBV,   "dBV",             menu_unit_acb},
  { MT_ADV_CALLBACK,U_DBMV,  "dBmV",            menu_unit_acb},
  { MT_ADV_CALLBACK,U_DBUV,  "dB"S_MICRO"V",    menu_unit_acb},
  { MT_ADV_CALLBACK,U_VOLT,  "Vrms",            menu_unit_acb},
  { MT_ADV_CALLBACK,U_VPP,   "Vpp",             menu_unit_acb},
//{ MT_ADV_CALLBACK,U_UVOLT, S_MICRO"Volt",     menu_unit_acb},
  { MT_ADV_CALLBACK,U_WATT,  "Watt",            menu_unit_acb},
//{ MT_ADV_CALLBACK,U_UWATT, S_MICRO"Watt",     menu_unit_acb},
#ifdef TINYSA4
  { MT_ADV_CALLBACK,U_RAW,   "RAW",             menu_unit_acb},
#endif
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_trigger[] = {
  { MT_ADV_CALLBACK, T_AUTO,     "AUTO",           menu_trigger_acb},
  { MT_ADV_CALLBACK, T_NORMAL,   "NORMAL",         menu_trigger_acb},
  { MT_ADV_CALLBACK, T_SINGLE,   "SINGLE",         menu_trigger_acb},
//  { MT_ADV_CALLBACK, T_DONE,     "READY",          menu_trigger_acb},
#ifdef __TRIGGER_TRACE__
  { MT_ADV_CALLBACK, 254,        MT_CUSTOM_LABEL,    menu_trigger_level_acb},
#else
  { MT_KEYPAD,       KM_TRIGGER, "LEVEL\n\b%s", NULL},
#endif
#if 0
  { MT_ADV_CALLBACK, T_UP,       "EDGE\nUP",       menu_trigger_acb},
  { MT_ADV_CALLBACK, T_DOWN,     "EDGE\nDOWN",     menu_trigger_acb},
#else
  { MT_ADV_CALLBACK, T_UP,     "EDGE\n\b%s",     menu_trigger_acb},
#endif
  { MT_ADV_CALLBACK, T_MODE,     "TRIGGER\n\b%s",  menu_trigger_acb},
  { MT_KEYPAD,       KM_TRIGGER_GRID, "INTERVAL\n\b%ss", NULL},
#ifdef __BEEP__
  { MT_ADV_CALLBACK, T_BEEP,     "BEEP",       menu_trigger_acb},
#endif
#ifdef TINYSA4
  { MT_ADV_CALLBACK, T_AUTO_SAVE,     "AUTO SAVE",       menu_trigger_acb},
#endif
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_level[] = {
  { MT_SUBMENU, 0,              "REF LEVEL",    menu_reflevel},
//{ MT_SUBMENU, 0,              "SCALE/DIV",    menu_scale_per},
  { MT_CALLBACK,0,              "SCALE/DIV",    menu_scale_cb},
  { MT_SUBMENU, 0,              "ATTENUATE",    menu_atten},
//  { MT_SUBMENU,0,             "CALC",         menu_average},
  { MT_SUBMENU, 0,              "UNIT",         menu_unit},
  { MT_KEYPAD,  KM_EXT_GAIN,      "EXT GAIN\n\b%s",NULL},
#ifdef TINYSA4
  { MT_ADV_CALLBACK | MT_LOW ,0,"LNA",          menu_extra_lna_acb},
 #endif
  { MT_SUBMENU,  0,             "TRIGGER",      menu_trigger},
#ifdef __LISTEN__
  { MT_ADV_CALLBACK, 0,             "LISTEN",       menu_listen_acb},
#endif
  { MT_NONE,   0, NULL, menu_back} // next-> menu_back
};

static const menuitem_t menu_stimulus[] = {
  { MT_KEYPAD,  KM_START,       "START\n\b%s",       NULL},
  { MT_KEYPAD,  KM_STOP,        "STOP\n\b%s",        NULL},
  { MT_KEYPAD,  KM_CENTER,      "CENTER\n\b%s",      NULL},
  { MT_KEYPAD,  KM_SPAN,        "SPAN\n\b%s",        NULL},
  { MT_KEYPAD,  KM_CW,          "ZERO SPAN",   NULL},
#ifdef __BANDS__
  { MT_ADV_CALLBACK, 0,         "MULTI\nBAND",       menu_multi_band_acb},
#endif
  { MT_SUBMENU,0,               "RBW",         menu_rbw},
#ifdef __VBW__
  { MT_SUBMENU,     0,             "VBW",             menu_vbw},
#endif
  { MT_ADV_CALLBACK,0,          "SHIFT\nFREQ", menu_shift_acb},
  { MT_CALLBACK, ST_CENTER, "MARKER\n"S_RARROW" CENTER",   menu_marker_op_cb },
  { MT_NONE,    0, NULL, menu_back} // next-> menu_back
};

#ifdef __USE_SD_CARD__
#ifndef __SIGINT__
static const menuitem_t menu_storage_sd_icon[] = {
  { MT_ADV_CALLBACK, 0,       "SAVE\nCAPTURE",     menu_sd_icon_save_capture_acb },
  { MT_ADV_CALLBACK, 0,       "SAVE\nTRACES",      menu_sd_icon_save_traces_acb },
  { MT_KEYPAD,       KM_INTERVAL, "REPEAT\n\b%s",  "0 = single save" },
  { MT_NONE,         0,       NULL,                menu_back }
};

static const menuitem_t menu_storage_more[] = {
  { MT_ADV_CALLBACK, _MODE_AUTO_FILENAME, "AUTO NAME",    menu_config_mode_acb },
  { MT_ADV_CALLBACK, _MODE_MHZ_CSV,       "MHz\nCSV",     menu_config_mode_acb },
#ifdef __USE_USB_MSC__
  { MT_CALLBACK,     0,       "USB\nDISK",              menu_usb_disk_cb },
#endif
#ifdef __SD_FIRMWARE_UPDATE__
  { MT_CALLBACK, FMT_BIN_FILE,"UPDATE\nFIRMWARE",       menu_sdcard_browse_cb },
#endif
  { MT_NONE,         0,       NULL,                     menu_back }
};

static const menuitem_t menu_storage[] = {
#ifdef __SD_FILE_BROWSER__
  { MT_CALLBACK, FMT_BMP_FILE,      "LOAD\nCAPTURE",        menu_sdcard_browse_cb },
  { MT_CALLBACK, FMT_PRS_FILE,      "LOAD\nSETTINGS",       menu_sdcard_browse_cb },
  { MT_CALLBACK, FMT_CMD_FILE,      "LOAD\nCMD",             menu_sdcard_browse_cb },
  { MT_CALLBACK, FMT_CFG_FILE,      "LOAD\nCONFIG",          menu_sdcard_browse_cb },
#endif
  { MT_CALLBACK,    FMT_BMP_FILE,   "SAVE\nCAPTURE",        menu_sdcard_cb},
  { MT_CALLBACK,    FMT_PRS_FILE,   "SAVE\nSETTINGS",       menu_sdcard_cb},
  { MT_CALLBACK,    FMT_CFG_FILE,   "SAVE\nCONFIG",         menu_sdcard_cb},
  { MT_CALLBACK,    FMT_CSV_FILE,   "SAVE\nTRACES",         menu_save_traces_cb},
  { MT_SUBMENU,     0,              S_RARROW" MORE",        menu_storage_more },
//  { MT_KEYPAD,      KM_INTERVAL,    "INTERVAL\n\b%s",       NULL },
  { MT_NONE,    0, NULL, menu_back} // next-> menu_back
};
#endif
#endif

#if defined(TINYSA4) && defined(__SIGINT__)
// Receive-only: analyzer plus the calibration reference output, as big tiles.
const menuitem_t menu_mode[] = {
  { MT_ADV_CALLBACK,    I_LOW_INPUT+I_SA,  "SPECTRUM\nANALYZER",     menu_mode_acb},
  { MT_ADV_CALLBACK,    I_CONNECT+I_GEN,   "CAL OUTPUT\n\b%s",       menu_sreffer_acb},
  { MT_NONE,            0, NULL, menu_back} // next-> menu_back
};
#elif defined(TINYSA4)
const menuitem_t menu_mode[] = {
//  { MT_FORM | MT_TITLE,                 0,                      "tinySA MODE",           NULL},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_LOW_INPUT+I_SA,       "Spectrum Analyzer",      menu_mode_acb},
#ifndef __SIGINT__                     // receive-only build: no generator
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_LOW_OUTPUT+I_SINE,   "Signal Generator",     menu_mode_acb},
#endif
//  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_HIGH_OUTPUT+I_GEN,    "%s to HIGH out",    menu_mode_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_CONNECT+I_GEN,        "Calibration Output: %s",   menu_sreffer_acb},
#ifdef __SIGINT__
  { MT_FORM | MT_CANCEL,   0, S_LARROW" BACK", NULL },
#endif
  { MT_FORM | MT_NONE,     0, NULL, NULL } // sentinel
};
#else
const menuitem_t menu_mode[] = {
//  { MT_FORM | MT_TITLE,                 0,                      "tinySA MODE",           NULL},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_LOW_INPUT+I_SA,       "%s to LOW in",      menu_mode_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_HIGH_INPUT+I_SA,      "%s to HIGH in",     menu_mode_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_LOW_OUTPUT+I_SINE,   "%s to LOW out",     menu_mode_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_HIGH_OUTPUT+I_GEN,    "%s to HIGH out",    menu_mode_acb},
  { MT_FORM | MT_ADV_CALLBACK | MT_ICON,    I_CONNECT+I_GEN,        "Cal. output: %s",   menu_sreffer_acb},
//  { MT_SUBMENU,  0, "EXPERT\nCONFIG", menu_settings3},
//  { MT_FORM | MT_CANCEL,   0, S_RARROW" BACK", NULL },
  { MT_FORM | MT_NONE,     0, NULL, NULL } // sentinel
};
#endif

#ifdef __SIGINT__
// ===[SIGINT FIELD MENUS]=======================================================
// One-touch band presets. Frequencies in kHz so the table stays 32-bit.
typedef struct {
  const char *label;
  uint32_t start_khz;
  uint32_t stop_khz;
} sigint_band_t;

// Names use the standard US service names (2026-12-09). Three groups, each its own page:
// the main list (split over BANDS and MORE), amateur HF, amateur VHF/UHF.
static const sigint_band_t sigint_bands[] = {
  // main list, page 1 (BANDS)
  { "FULL LOW\n0.1-800M",     100,     800000 },
  { "FULL HIGH\n0.8-6G",      800000,  6000000 },
  { "AIRBAND\n108-137M",      108000,  137000 },
  { "MARINE/WX\n156-163M",    156000,  163000 },
  { "VHF LMR\n136-174M",      136000,  174000 },
  { "MURS\n151-155M",     151800,  154620 },
  { "UHF WIDE\n400-512M",     400000,  512000 },
  { "UHF LMR\n450-470M",      450000,  470000 },
  { "FRS / GMRS\n462-468M",   462000,  468000 },
  // main list, page 2 (MORE)
  { "CB\n27M",       26960,   27410 },
  { "ISM 315/433\n300-440M",  300000,  440000 },
  { "ISM 915\n902-928M",      902000,  928000 },
  { "CELLULAR\n698-894M",     698000,  894000 },
  { "2.4 GHz\n2.4-2.5G",      2400000, 2500000 },
  { "5.8 GHz\n5.65-5.95G",    5645000, 5945000 },
  { "WI-FI 6E\n5.93-7.13G",   5925000, 7125000 },   // ZS407 only (top of the others is about 6 GHz)
  // amateur HF
  { "160 m\n1.8-2.0M",        1800,    2000 },
  { "80 m\n3.5-4.0M",         3500,    4000 },
  { "60 m\n5.33-5.41M",       5330,    5410 },
  { "40 m\n7.0-7.3M",         7000,    7300 },
  { "30 m\n10.1M",     10100,   10150 },
  { "20 m\n14-14.35M",      14000,   14350 },
  { "17 m\n18.1M",     18068,   18168 },
  { "15 m\n21-21.45M",      21000,   21450 },
  { "12 m\n24.9M",     24890,   24990 },
  { "10 m\n28.0-29.7M",       28000,   29700 },
  // amateur VHF/UHF
  { "6 m\n50-54M",            50000,   54000 },
  { "2 m\n144-148M",          144000,  148000 },
  { "1.25 m\n222-225M",       222000,  225000 },
  { "70 cm\n420-450M",        420000,  450000 },
  { "33 cm\n902-928M",        902000,  928000 },
  { "23 cm\n1.24-1.3G",      1240000, 1300000 },
};
#define SIGINT_BAND_COUNT (sizeof(sigint_bands)/sizeof(sigint_bands[0]))
#define SIGINT_BANDS_PAGE1 9                  // presets on the BANDS page; the rest of the main list is on MORE
#define SIGINT_BANDS_MAIN  15                 // main list: indexes 0..14 (0..15 on the ZS407)
#define SIGINT_BAND_WIFI6E 15                 // ZS407 only
#define SIGINT_BANDS_HF    16                 // amateur HF: 16..25
#define SIGINT_BANDS_VU    26                 // amateur VHF/UHF: 26..31
#define MT_ZS407           (MT_LOW|MT_HIGH)   // see menuDisabled()

// The two full sweeps follow the hardware (2026-12-09): the Ultra+ (ZS406/ZS407) keeps its
// low-noise path to 900 MHz, so FULL LOW ends and FULL HIGH starts there; the ZS407 reaches 7.3 GHz.
static uint32_t sigint_band_khz(int i, bool stop)
{
  uint32_t v = stop ? sigint_bands[i].stop_khz : sigint_bands[i].start_khz;
  if (hw_if && ((i == 0 && stop) || (i == 1 && !stop))) v = 900000;
  if (max2871 && i == 1 && stop) v = 7300000;
  return v;
}
static const char *sigint_band_label(int i)
{
  if (i == 0 && hw_if) return "FULL LOW\n0.1-900M";
  if (i == 1 && max2871) return "FULL HIGH\n0.9-7.3G";
  if (i == 1 && hw_if) return "FULL HIGH\n0.9-6G";
  return sigint_bands[i].label;
}
#define SIGINT_BANDS_HF_N  (SIGINT_BANDS_VU - SIGINT_BANDS_HF)
#define SIGINT_BANDS_VU_N  ((int)SIGINT_BAND_COUNT - SIGINT_BANDS_VU)

extern bool sigint_watch_scanning;
static void watch_replaced(void);
#ifndef __SIGINT_NO_LAB__
static uint8_t zoom_n;
#endif
// Zoom keeps the filter at 30 kHz or wider so a zoomed view stays quick (2026-12-09);
// set only when the RBW was on auto, and handed back to auto when zooming back out.
#define ZOOM_MIN_RBW_X10   300                // 30 kHz
#define ZOOM_RBW_BELOW     10000000           // auto would pick under 30 kHz below this span
static bool zoom_rbw_forced;
static void zoom_rbw_auto(void)
{
  if (!zoom_rbw_forced) return;
  zoom_rbw_forced = false;
  set_RBW(0);
}
static void sigint_apply_band(int i)
{
  zoom_n = 0;
  zoom_rbw_auto();
  if (i < 0 || i >= (int)SIGINT_BAND_COUNT) return;
#ifdef __SIGINT_NO_LAB__
  measure_end();
#endif
  watch_replaced();                    // a preset replaces a watch-list scan
#ifdef __BANDS__
  setting.multi_band = false;
#endif
  set_sweep_frequency(ST_START, (freq_t)sigint_band_khz(i, false) * 1000);
  set_sweep_frequency(ST_STOP,  (freq_t)sigint_band_khz(i, true)  * 1000);
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

// Keep the old sweep intact until the operator accepts the extended range.
static uint8_t ultra_band;
static UI_FUNCTION_CALLBACK(enable_band_ultra)
{
  (void)item;
  (void)data;
  bool old = config.ultra;
  config.ultra = true;
  update_min_max_freq();
  if ((freq_t)sigint_band_khz(ultra_band, true) * 1000 > maxFreq) {
    config.ultra = old;
    update_min_max_freq();
    drawMessageBox("Range unavailable", "Check receiver limits", 1600);
    menu_move_back(false);
    return;
  }
  if (!old) config_save();
  spectrum_reset();
  setting.listen = false;
  sigint_apply_band(ultra_band);
  sweep_mode |= SWEEP_ENABLE;
  ui_mode_normal();
}

static const menuitem_t ultra_confirm[] = {
  { MT_TITLE,0,"Higher range\bNeeds Ultra mode",NULL },
  { MT_TITLE,0,"False peaks possible\bBrief or wide signals",NULL },
  { MT_CANCEL,0,"Cancel\bKeep current range",NULL },
  { MT_CALLBACK,0,"Enable and scan\bKeep Ultra on",enable_band_ultra },
  { MT_NONE,0,NULL,menu_back }
};

static void sigint_band_button(uint16_t data, ui_button_t *b)
{
  if (data >= SIGINT_BAND_COUNT) return;
  const freq_t start = (freq_t)sigint_band_khz(data, false) * 1000;
  const freq_t stop  = (freq_t)sigint_band_khz(data, true)  * 1000;
  if (b) {
    plot_printf(b->text, sizeof(b->text), "%s", sigint_band_label(data));
    char *nl = strchr(b->text, '\n');   // list row: the name, the range under it in grey
    if (nl) *nl = '\b';
    b->icon = (get_sweep_frequency(ST_START) == start && get_sweep_frequency(ST_STOP) == stop)
              ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  if (start < minFreq || stop > maxFreq || start >= stop) {
    if (!config.ultra && stop > NORMAL_MAX_FREQ) {
      ultra_band = data;
      menu_push_submenu(ultra_confirm);
    } else {
      drawMessageBox("Range unavailable", "Check receiver limits", 1600);
      draw_menu();
    }
    return;
  }
  sigint_apply_band(data);
  ui_mode_normal();
}
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_band_acb)    { (void)item; sigint_band_button(data, b); }
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_band_hf_acb) { (void)item; sigint_band_button(data + SIGINT_BANDS_HF, b); }
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_band_vu_acb) { (void)item; sigint_band_button(data + SIGINT_BANDS_VU, b); }

static const menuitem_t menu_sigint_bands_hf[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, SIGINT_BANDS_HF_N), MT_CUSTOM_LABEL, menu_sigint_band_hf_acb },
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};
static const menuitem_t menu_sigint_bands_vu[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, SIGINT_BANDS_VU_N), MT_CUSTOM_LABEL, menu_sigint_band_vu_acb },
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};
static const menuitem_t menu_sigint_bands_more[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(SIGINT_BANDS_PAGE1, SIGINT_BANDS_MAIN - SIGINT_BANDS_PAGE1), MT_CUSTOM_LABEL, menu_sigint_band_acb },
  { MT_ADV_CALLBACK | MT_ZS407, SIGINT_BAND_WIFI6E, MT_CUSTOM_LABEL, menu_sigint_band_acb },
  { MT_SUBMENU,      0,         "AMATEUR\nHF",      menu_sigint_bands_hf},
  { MT_SUBMENU,      0,         "AMATEUR\nVHF/UHF", menu_sigint_bands_vu},
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};
static UI_FUNCTION_CALLBACK(start_live_range)
{
  (void)item;
  (void)data;
  zoom_n=0;
  zoom_rbw_auto();
  measure_end();
  if (!(sweep_mode & SWEEP_ENABLE)) toggle_sweep();
  ui_mode_normal();
}
static const menuitem_t menu_field_limits[] = {
  { MT_KEYPAD, KM_START, "Start\n\b%s", NULL },
  { MT_KEYPAD, KM_STOP, "Stop\n\b%s", NULL },
  { MT_CALLBACK, 0, "Start scanning", start_live_range },
  { MT_NONE, 0, NULL, menu_back }
};
static const menuitem_t menu_sigint_bands[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, SIGINT_BANDS_PAGE1), MT_CUSTOM_LABEL, menu_sigint_band_acb },
  { MT_SUBMENU,      0,         S_RARROW" MORE",   menu_sigint_bands_more},
  { MT_SUBMENU,      0,         "CUSTOM\nRANGE",   menu_field_limits},
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};

// Hunt tone: a continuous tone whose pitch follows the active marker's level,
// so you can sweep a directional antenna by ear. Updated after every sweep.
static bool sigint_hunt_tone = false;
bool sigint_tone_playing = false;        // sweep() leaves the speaker alone while set

// Walk-down (hot/cold) state, see the HUNT page code: 0 = off, 1 = waiting for the first
// sweep to lock attenuation and RBW, 2 = running.
static uint8_t wd_state;
static float wd_level, wd_best;          // live peak of the last sweep, best seen (dBm)

// Called once per loop pass, before the LISTEN/sweep branch (main.c), so the tone
// also stops when LISTEN takes the speaker.
void sigint_hunt_tone_update(void)
{
  if (!sigint_hunt_tone || wd_state!=2 || wd_best < -500 || wd_level < -500 || setting.listen || active_marker == MARKER_INVALID ||
      !markers[active_marker].enabled) {
    if (sigint_tone_playing) {
      pwm_stop();
      set_audio_mode(A_DAC);
      sigint_tone_playing = false;
    }
    return;
  }
  float lvl = (wd_level - wd_best) * 3.0f - 20.0f;
  int hz = 150 + (int)((lvl + 110.0f) * 40.0f);           // -110 dBm -> 150 Hz ... -20 dBm -> 3750 Hz
  if (hz < 150)  hz = 150;
  if (hz > 4000) hz = 4000;
  set_audio_mode(A_PWM);
  pwm_start(hz);
  sigint_tone_playing = true;
}

// ---- SCREEN ORIENTATION ------------------------------------------------------------
// Landscape (480 x 320, the default) or portrait (320 x 480: SMA ports up, jog wheel on
// the right edge near the bottom). Kept in bit 1 of config.dummy, beside night mode, so
// the saved-config layout is unchanged. The switch takes effect at once.
uint16_t lcd_width = LCD_LAND_WIDTH, lcd_height = LCD_LAND_HEIGHT;
uint8_t sigint_readout_h = 54, sigint_bar_h = 56, sigint_info_h = 22;
bool sigint_portrait = false;
#define SIGINT_PORTRAIT_FLAG 2u
// HIDE BAR (bit 2 of config.dummy): the bottom bar hides after a few idle seconds
#define SIGINT_HIDEBAR_FLAG  4u
#define SIGINT_HIDEBAR_MS    5000
static bool sigint_bar_hidden = false;  // bar hidden: sigint_bar_h is 0, the waterfall uses the room
static systime_t sigint_bar_seen;       // last touch or jog (or a time the bar had to stay)

void sigint_orientation_set(bool portrait)
{
  sigint_portrait  = portrait;
  lcd_width        = portrait ? LCD_LAND_HEIGHT : LCD_LAND_WIDTH;
  lcd_height       = portrait ? LCD_LAND_WIDTH  : LCD_LAND_HEIGHT;
  sigint_readout_h = portrait ? 92 : 54;      // portrait: frequency and level on two lines
  sigint_bar_h     = portrait ? 120 : 56;     // portrait: two rows
  sigint_info_h    = portrait ? 40 : 22;      // info line(s) under the chart
  sigint_bar_hidden = false;
  sigint_bar_seen  = chVTGetSystemTimeX();
  ili9341_flip(config.flip);
}

void sigint_apply_orientation(void)
{
  sigint_orientation_set((config.dummy & SIGINT_PORTRAIT_FLAG) != 0);
  if (ui_mode == UI_NORMAL)             // at boot the cells were 6 px too wide: the last
    area_width = AREA_WIDTH_NORMAL;     // column ran past the screen edge and wrapped
}

extern bool sigint_readout_force;
static bool sigint_portrait_switch(bool portrait)
{
  if (portrait == sigint_portrait)
    return true;
  if (ui_mode != UI_NORMAL && ui_mode != UI_MENU)
    return false;                       // keypad, file browser...: they cannot repaint themselves
  if (portrait) config.dummy |= SIGINT_PORTRAIT_FLAG;
  else          config.dummy &= ~SIGINT_PORTRAIT_FLAG;
  config_save();
  sigint_apply_orientation();
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  sigint_readout_force = true;
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS | REDRAW_BATTERY;
  if (ui_mode == UI_NORMAL) {
    area_width  = AREA_WIDTH_NORMAL;
    area_height = AREA_HEIGHT_NORMAL;
    redraw_frame();
    set_level_meter_or_waterfall();     // new graph and waterfall heights
  }                                     // a menu page is redrawn by the caller
  return true;
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_portrait_acb)
{
  (void)item;
  (void)data;
  if (b) {
    b->param_1.text = sigint_portrait ? "PORTRAIT" : "LANDSCAPE";
    return;
  }
  sigint_portrait_switch(!sigint_portrait);   // menu_invoke() redraws the page
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_hidebar_acb)
{
  (void)item;
  (void)data;
  if (b) {
    b->icon = (config.dummy & SIGINT_HIDEBAR_FLAG) ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.dummy ^= SIGINT_HIDEBAR_FLAG;
  config_save();
}

// From the console: also repaints an open menu page in the new orientation
bool sigint_set_portrait(bool portrait)
{
  bool ok = sigint_portrait_switch(portrait);
  if (ok && ui_mode == UI_MENU)
    draw_menu();
  return ok;
}

// ---- NIGHT MODE ---------------------------------------------------------------
// Red-on-black palette for the main screen and tiles plus a very low backlight.
// The on/off state lives in bit 0 of config.dummy (unused by stock firmware), so
// the saved config layout does not change. The palette is rebuilt from the flag
// at boot, so a night palette written by a later config_save() is harmless.
bool sigint_night = false;
#define SIGINT_NIGHT_FLAG   1u
#define SIGINT_NIGHT_BRIGHT 4                 // default % backlight at night
// The chosen night backlight % lives in bits 8..15 of config.dummy (0 = default).
#define SIGINT_NIGHT_LVL_SHIFT 8
#define SIGINT_NIGHT_LVL_MASK  (0xFFu << SIGINT_NIGHT_LVL_SHIFT)
static const uint8_t sigint_night_levels[] = { 1, 2, 4, 8, 15, 30 };

static uint8_t sigint_night_bright(void)
{
  uint8_t v = (config.dummy & SIGINT_NIGHT_LVL_MASK) >> SIGINT_NIGHT_LVL_SHIFT;
  return (v == 0 || v > 100) ? SIGINT_NIGHT_BRIGHT : v;
}

static const uint16_t sigint_day_palette[MAX_PALETTE] = LCD_DEFAULT_PALETTE;
static const uint16_t sigint_night_palette[MAX_PALETTE] = {
  [LCD_BG_COLOR         ] = RGB565(0,0,0),
  [LCD_FG_COLOR         ] = RGB565(255,0,0),
  [LCD_GRID_COLOR       ] = RGB565(80,0,0),
  [LCD_MENU_COLOR       ] = RGB565(40,0,0),
  [LCD_MENU_TEXT_COLOR  ] = RGB565(255,0,0),
  [LCD_MENU_ACTIVE_COLOR] = RGB565(110,0,0),
  [LCD_TRACE_1_COLOR    ] = RGB565(255,0,0),
  [LCD_TRACE_2_COLOR    ] = RGB565(200,0,0),
  [LCD_TRACE_3_COLOR    ] = RGB565(170,0,0),
  [LCD_TRACE_4_COLOR    ] = RGB565(130,0,0),
  [LCD_NORMAL_BAT_COLOR ] = RGB565(170,0,0),
  [LCD_LOW_BAT_COLOR    ] = RGB565(255,0,0),
  [LCD_TRIGGER_COLOR    ] = RGB565(150,0,0),
  [LCD_RISE_EDGE_COLOR  ] = RGB565(160,0,0),
  [LCD_FALLEN_EDGE_COLOR] = RGB565(70,0,0),
  [LCD_SWEEP_LINE_COLOR ] = RGB565(140,0,0),
  [LCD_BW_TEXT_COLOR    ] = RGB565(130,0,0),
  [LCD_INPUT_TEXT_COLOR ] = RGB565(255,0,0),
  [LCD_INPUT_BG_COLOR   ] = RGB565(30,0,0),
  [LCD_BRIGHT_COLOR_BLUE] = RGB565(200,0,0),
  [LCD_BRIGHT_COLOR_RED ] = RGB565(255,0,0),
  [LCD_BRIGHT_COLOR_GREEN]= RGB565(220,0,0),
  [LCD_DARK_GREY        ] = RGB565(90,0,0),
  [LCD_LIGHT_GREY       ] = RGB565(150,0,0),
  [LCD_HAM_COLOR        ] = RGB565(30,0,0),
  [LCD_GRID_VALUE_COLOR ] = RGB565(170,0,0),
  [LCD_M_REFERENCE      ] = RGB565(255,0,0),
  [LCD_M_DELTA          ] = RGB565(255,0,0),
  [LCD_M_NOISE          ] = RGB565(200,0,0),
  [LCD_M_DEFAULT        ] = RGB565(255,0,0),
};

void sigint_apply_theme(void)
{
  sigint_night = (config.dummy & SIGINT_NIGHT_FLAG) != 0;
  memcpy(config.lcd_palette, sigint_night ? sigint_night_palette : sigint_day_palette, sizeof config.lcd_palette);
  // UI redesign: the stock palette entries take the design tokens, so stock screens
  // (forms, file browser, traces 2-4 aside) match the new look in both themes
  ui_theme(sigint_night);
  static const uint8_t map[][2] = {
    {LCD_BG_COLOR, T_BG}, {LCD_FG_COLOR, T_TEXT}, {LCD_GRID_COLOR, T_GRID}, {LCD_MENU_COLOR, T_SURFACE},
    {LCD_MENU_TEXT_COLOR, T_TEXT}, {LCD_MENU_ACTIVE_COLOR, T_SURFACE_HI}, {LCD_TRACE_1_COLOR, T_TRACE},
    {LCD_NORMAL_BAT_COLOR, T_TEXT}, {LCD_LOW_BAT_COLOR, T_ALARM}, {LCD_TRIGGER_COLOR, T_ALARM},
    {LCD_RISE_EDGE_COLOR, T_OUTLINE}, {LCD_FALLEN_EDGE_COLOR, T_OUTLINE}, {LCD_BW_TEXT_COLOR, T_TEXT2},
    {LCD_INPUT_TEXT_COLOR, T_TEXT}, {LCD_INPUT_BG_COLOR, T_SURFACE}, {LCD_BRIGHT_COLOR_BLUE, T_ACCENT},
    {LCD_BRIGHT_COLOR_RED, T_ALARM}, {LCD_BRIGHT_COLOR_GREEN, T_ACCENT}, {LCD_DARK_GREY, T_TEXT2},
    {LCD_LIGHT_GREY, T_TEXT2}, {LCD_HAM_COLOR, T_SURFACE}, {LCD_GRID_VALUE_COLOR, T_TEXT2},
    {LCD_M_REFERENCE, T_MARKER}, {LCD_M_DELTA, T_MARKER}, {LCD_M_NOISE, T_MARKER}, {LCD_M_DEFAULT, T_MARKER},
  };
  for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
    config.lcd_palette[map[i][0]] = tk[map[i][1]];
  lcd_setBrightness(sigint_night ? sigint_night_bright() : config._brightness);
}

// Boot screen: the Radio Recce logo, centred, in day colours or night reds at the night
// backlight. Drawn as soon as the settings are loaded; held for SIGINT_LOGO_MS in total.
#include "sigint_logo.h"
#define SIGINT_LOGO_MS 1500
static systime_t sigint_logo_shown;

#include "field_text.h"
// Called on the sweep thread, or synchronously at startup before the UI.
// The caller consumes bytes in spi_buffer before the next display or file job.
static unsigned read_asset(const char *name, unsigned limit, uint32_t expected)
{
  if (msc_disk_mode || msc_enter_request || !SD_Inserted())
    return 0;
  ili9341_bulk_finish();
  if (f_mount(fs_volume,"",1)!=FR_OK || f_open(fs_file,name,FA_READ)!=FR_OK)
    return 0;
  UINT n = 0;
  FSIZE_t size = f_size(fs_file);
  bool ok = size && size<=limit && f_read(fs_file,spi_buffer,size,&n)==FR_OK && n==size;
  if (f_close(fs_file)!=FR_OK || !ok || fwu_crc32(0,spi_buffer,n)!=expected)
    return 0;
  return n;
}

static const uint8_t *logo_runs(void)
{
  _Static_assert(sizeof(FATFS)+sizeof(FIL)+RR_LOGO_LEN<=sizeof spi_buffer,"Logo file");
  _Static_assert(SIGINT_LOGO_W*sizeof(pixel_t)+RR_LOGO_LEN<=sizeof spi_buffer,"Logo row");
  if (read_asset("RRSA/LOGO.RLE",RR_LOGO_LEN,RR_LOGO_CRC)!=RR_LOGO_LEN)
    return NULL;
  const uint8_t *raw=(const uint8_t *)spi_buffer;
  unsigned pixels=0;
  for (unsigned i=0;i<RR_LOGO_LEN;i++) {
    if (raw[i]>=6*32) return NULL;
    pixels+=(raw[i]&31)+1;
  }
  if (pixels!=SIGINT_LOGO_W*SIGINT_LOGO_H) return NULL;
  // File closed. Leave the display row free at the start of the buffer.
  return memmove(&spi_buffer[SIGINT_LOGO_W],raw,RR_LOGO_LEN);
}

// Separate the LCD drawing from hardware setup so the simulator can run it too.
__attribute__((noinline,noclone)) static void draw_startup(bool at_boot)
{
  static const char tagline[] = "SIGINT for Mere Mortals";
  const int x0 = (LCD_WIDTH - SIGINT_LOGO_W) / 2;
  const int y0 = (LCD_HEIGHT - SIGINT_LOGO_H) / 2;
  // Transparent runs use exactly the same background as the rest of the screen.
  const uint16_t pal[] = {tk[T_BG], tk[T_ACCENT], tk[T_TEXT], tk[T_TEXT2],
    sigint_night ? RGB565(90,0,0) : RGB565(40,120,170),
    sigint_night ? RGB565(100,0,0) : RGB565(107,77,16)};
  ui_fill(0,0,LCD_WIDTH,LCD_HEIGHT,tk[T_BG]);
  const uint8_t *p=at_boot ? logo_runs() : NULL;
  if (!p) {
    ui_text(&sfont_m22,"Radio Recce SA",x0+58,y0,tk[T_TEXT],tk[T_BG]);
  } else {
    unsigned left=0;
    pixel_t color=0;
    for (int y=0;y<SIGINT_LOGO_H;y++) {
      for (int x=0;x<SIGINT_LOGO_W;x++) {
        if (!left) {
          unsigned run=*p++;
          color=pal[run>>5];
          left=(run&31)+1;
        }
        spi_buffer[x]=color;
        left--;
      }
      ili9341_bulk(x0,y0+y,SIGINT_LOGO_W,1);
    }
  }
  ui_text(&sfont_s14, tagline, x0 + SIGINT_NAME_X,
          y0 + SIGINT_TAG_Y, tk[T_TEXT], tk[T_BG]);
}

void sigint_boot_logo(bool at_boot)
{
  sigint_apply_orientation();
  sigint_apply_theme();
  draw_startup(at_boot);
  sigint_logo_shown = chVTGetSystemTimeX();
}

void sigint_boot_logo_hold(void)
{
  systime_t gone = chVTGetSystemTimeX() - sigint_logo_shown;
  if (gone < MS2ST(SIGINT_LOGO_MS))
    chThdSleep(MS2ST(SIGINT_LOGO_MS) - gone);
}

static void sigint_night_repaint(void)
{
  request_to_redraw_grid();
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS | REDRAW_BATTERY;
  if (ui_mode == UI_NORMAL) {           // repaint everything in the new colours now
    redraw_frame();
    if (setting.waterfall || setting.level_meter)
      set_level_meter_or_waterfall();   // restart the waterfall in the new palette
  }                                     // (from the menu, closing it repaints everything)
}

// Brightness uses the saved night levels when night mode is on.
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_night_level_acb)
{
  (void)item;
  uint8_t v = sigint_night_levels[data < sizeof sigint_night_levels ? data : sizeof sigint_night_levels - 1];
  if (b) {
    plot_printf(b->text, sizeof b->text, "NIGHT\n\b%d%%", v);
    b->icon = sigint_night_bright() == v ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  bool was_night = sigint_night;
  config.dummy = (config.dummy & ~SIGINT_NIGHT_LVL_MASK) | ((uint32_t)v << SIGINT_NIGHT_LVL_SHIFT) | SIGINT_NIGHT_FLAG;
  sigint_apply_theme();
  config_save();
  if (!was_night)
    sigint_night_repaint();             // menu_invoke() then redraws the tiles
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_night_acb)
{
  (void)item;
  (void)data;
  if (b) {
    b->icon = sigint_night ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.dummy ^= SIGINT_NIGHT_FLAG;
  sigint_apply_theme();
  config_save();
  sigint_night_repaint();
}

// ---- SWEEP ALARM ----------------------------------------------------------------
// After every sweep: if any point is above the alarm level, beep (short chirp),
// colour the readout red and log an E line into a running recording. Sweeping
// never stops (the stock trigger waits instead). Level = setting.trigger_level.
// Below this the tinySA shows its own LO feedthrough spike at 0 Hz: PEAK and the
// alarm ignore it so they do not lock onto the analyzer itself.
#define SIGINT_MIN_SIGNAL_HZ 2000000
bool sigint_alarm_enabled = false;
bool sigint_alarm_active = false;
static systime_t alarm_last_event;
static bool alarm_ever = false;
void sigint_rec_alarm(freq_t f, float dbm);

// Live peak of the sweep that just finished, filled in by sweep() from the raw
// reading of each point, before HOLD, averaging or the baseline are applied, and
// ignoring the 0 Hz spike below SIGINT_MIN_SIGNAL_HZ.
float sigint_raw_peak = -1000.0f;
int16_t sigint_raw_peak_idx = -1;

// Self-contained chirp: never left running if the sweep stops afterwards.
static void alarm_beep(void)
{
  set_audio_mode(A_PWM);
  pwm_start(2400);
  chThdSleepMilliseconds(90);
  pwm_stop();
  set_audio_mode(A_DAC);
}

// The clock was never set (it starts in 2000 after the backup battery ran out)
bool sigint_clock_unset(void)
{
  return ((rtc_get_dr_bin() >> 16) & 0xFF) < 26;
}

extern bool sigint_ev_enabled;          // event log (code with the recorder further down)

// ---- STATUS CHIPS ------------------------------------------------------------------
// Small chips at the right of the readout strip (UI redesign): SD card, battery, clock not
// set, recording with elapsed time, alarm armed / firing, event log. A chip is repainted
// only when what it shows changes; a hidden chip leaves the background.
enum { CH_SD, CH_BAT, CH_CLK, CH_REC, CH_ALM, CH_LOG, CH_N };
// The status cluster opens frequency actions.
static const int16_t chip_xl[CH_N] = { 452, 418, 380, 350, 416, 448 };   // landscape x
static const int16_t chip_xp[CH_N] = { 292, 258, 220, 190, 256, 288 };   // portrait x
static const uint8_t chip_w[CH_N]  = {  24,  28,  32,  62,  28,  28 };
#define CHIP_Y(ch)  ((sigint_portrait ? 44 : 4) + ((ch) >= CH_REC ? 24 : 0))
bool sigint_chips_force = true;
extern bool sigint_rec_error, sigint_ev_on;
uint32_t sigint_rec_elapsed_s(void);
int16_t sigint_vbat = 0;                 // last battery reading (draw_battery_status)

static int battery_pct(void)
{
  int p = (sigint_vbat - 3300) * 100 / (4200 - 3300);
  return p < 0 ? 0 : (p > 100 ? 100 : p);
}

// Never scan the FAT from the live drawing loop.
// Zero means unknown, otherwise store the percentage free plus one.
static uint8_t card_space;
static bool card_checked;
static bool rrh_enabled, rrh_error;
static uint8_t simple_header;
static void cache_space(void)
{
  FATFS *fs=fs_volume;
  DWORD total=fs->n_fatent-2;
  if (fs->fs_type && fs->fs_type<=FS_FAT32 && fs->n_fatent>2 && fs->free_clst<=total) card_space=1+fs->free_clst*100ull/total;
}

// Called at boot, on idle Home after insertion, or explicitly from Storage.
// FatFs returns its cached count when valid and scans only if necessary.
static void read_card_space(void)
{
  DWORD count;
  FATFS *volume;
  card_space=0;
  card_checked=SD_Inserted();
  if (card_checked && f_mount(fs_volume,"",1)==FR_OK &&
      f_getfree("",&count,&volume)==FR_OK) cache_space();
  rrh_enabled=card_space && f_stat("RRH.ON",NULL)==FR_OK;
  sigint_chips_force=true;
}

static void draw_status(int left,int top)
{
  bool menu=left>=0;
  static uint32_t last[CH_N];
  if (menu) sigint_vbat=adc_vbat_read();
  for (int ch=0;ch<(menu?2:CH_N);ch++) {
    char t[8];
    t[0] = 0;
    int icon = -1;
    bool show = true, filled = false;
    uint16_t col = tk[T_TEXT];
    switch (ch) {
    case CH_SD:
      icon = SI_SD;
      if (!SD_Inserted()) { card_checked=false; card_space=0; col=tk[T_TEXT2]; }
      else if (rrh_error || sigint_rec_error || (sigint_ev_enabled && !sigint_ev_on))
        { col=tk[T_ALARM]; filled=true; }
      else if (!card_space) { filled=card_checked; col=tk[filled?T_ALARM:T_TEXT]; }
      else col=tk[card_space<=11?T_ALARM:card_space<=51?T_ACCENT:T_OK];
      break;
    case CH_BAT: {
      icon = SI_BATT;
      if (sigint_vbat <= 0) { show = false; break; }
      int pc = battery_pct();
      // green when healthy, gold from half down, red at 20 % (filled below 10 %)
      if (pc < 10)      { col = tk[T_ALARM]; filled = true; }
      else if (pc <= 20) col = tk[T_ALARM];
      else if (pc <= 50) col = tk[T_ACCENT];
      else              col = tk[T_OK];
      break;
    }
    case CH_CLK:
      show = sigint_clock_unset();
      strcpy(t, "UTC?");
      col = tk[T_WARNING];
      break;
    case CH_REC:
      show = sigint_rec;
      if (show) {
        uint32_t e = sigint_rec_elapsed_s();
        if (e >= 3600) e /= 60;  // Show hours and minutes from one hour on.
        plot_printf(t, sizeof t, "%u:%02u", (unsigned)(e / 60), (unsigned)(e % 60));
      }
      icon = SI_REC16; col = tk[T_REC]; filled = true;
      break;
    case CH_ALM:
      show = sigint_alarm_enabled;
      icon = SI_BELL;
      if (sigint_alarm_active) { col = tk[T_ALARM]; filled = true; }
      else col = tk[T_ACCENT];
      break;
    case CH_LOG:
      show = sigint_ev_enabled;
      icon = SI_LOG;
      if (sigint_ev_on) col = tk[T_ACCENT];
      else { col = tk[T_ALARM]; filled = true; }       // logging asked for, but no card
      break;
    }
    // what the chip shows, as a number: repaint only when it changes
    uint32_t key = show ? (0x9E3779B1u ^ col ^ (filled << 17) ^ (icon << 20)) : 0;
    for (char *c = t; *c; c++) key = key * 31 + *c;
    if (ch == CH_BAT) key = key * 31 + battery_pct() * 8 / 100;
    if (!menu) {
      if (key != last[ch]) {
        // UTC? shares the marker label's space even if the signal is unchanged.
        if (ch == CH_CLK) sigint_readout_force = true;
        last[ch] = key;
      } else if (!sigint_chips_force) continue;
    }
    int x = sigint_portrait ? chip_xp[ch] : chip_xl[ch], y = CHIP_Y(ch), w = chip_w[ch];
    if (menu) { x=left+(ch==CH_SD?36:0); y=top; }
    else if (simple_header && ch<=CH_BAT) { x=ch==CH_SD?42:6; y=4; }
    else if (simple_header && ch==CH_CLK) { x=6; y=28; }
    else if (simple_header==4 && !sigint_portrait) {
      // Leave the right column free for the meter and its caption.
      x=ch==CH_REC?74:ch==CH_LOG?124:94;
      y=ch==CH_REC?28:4;
    }
    if (!show) { ui_fill(x, y, w, 20, tk[T_BG]); continue; }
    ui_chip(x, y, w, icon, t[0] ? t : NULL, col, filled);
    if (ch == CH_BAT) {                              // the level inside the battery icon
      int cx = x + (w - 16) / 2;
      int lw = (battery_pct() * 8 + 50) / 100;
      ui_fill(cx + 3, y + 2 + 6, lw, 4, filled ? tk[T_ON_ACCENT] : col);
    }
  }
}

void sigint_draw_status(void)
{
  if (UI_OFF || ui_mode!=UI_NORMAL || isFullScreenMode()) return;
  draw_status(-1,0);
  sigint_chips_force=false;
}

static void draw_alarm_tag(void)
{
  sigint_draw_status();
}

void sigint_alarm_update(void)
{
  if (!sigint_alarm_enabled) {
    sigint_alarm_active = false;
    draw_alarm_tag();                   // clears the tag once the alarm is switched off
    return;
  }
  systime_t now = chVTGetSystemTimeX();
  bool hit = sigint_raw_peak_idx >= 0 && sigint_raw_peak >= setting.trigger_level;
  if (hit && (!alarm_ever || now - alarm_last_event > S2ST(2))) {   // at most one event per 2 s
    alarm_ever = true;
    alarm_last_event = now;
    if (!sigint_tone_playing && !setting.listen)
      alarm_beep();
    sigint_rec_alarm(getFrequency(sigint_raw_peak_idx), sigint_raw_peak);
  }
  sigint_alarm_active = hit;
  draw_alarm_tag();
}

#define WATCH_DEFAULT_DBM (-80.0f)
static UI_FUNCTION_CALLBACK(watch_default)
{
  (void)item; (void)data;
  if (sigint_watch_scanning) drawMessageBox("Watch","Stop scan to change level",1600);
  else set_trigger_level(WATCH_DEFAULT_DBM);
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_alarm_acb)
{
  (void)item;
  (void)data;
  if (b) {
    b->icon = sigint_alarm_enabled ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  sigint_alarm_enabled = !sigint_alarm_enabled;
  sigint_alarm_active = false;
  // The level is shared with the stock trigger, whose default is -160 dBm: with that
  // the alarm would fire on every sweep. Start from a sensible level instead.
  if (sigint_alarm_enabled && setting.trigger_level <= MIN_RSSI_VALUE)
    set_trigger_level(WATCH_DEFAULT_DBM);
  redraw_request |= REDRAW_CAL_STATUS;
}

// ---- BIG READOUT -----------------------------------------------------------------
// Active marker frequency and level in double-size digits, in a strip between the
// spectrum and the waterfall. Red background while the alarm is active.
bool sigint_readout_force = true;        // set when the strip was cleared (plot.c)

static freq_t wd_center;

// The readout strip across the top of the main screen (rows 0 .. OFFSETY-1), UI redesign:
// one marker: its frequency and level in the 32 px readout font, units in the 14 px label
// font on the same baseline (portrait: two lines). Two markers: one line each in 22 px.
// The status chips own the right end (landscape) or the lower right (portrait).
// The level turns red while the alarm fires.

// Split "-72.4" / "12.3m" into the number and a prefix that goes in front of the unit
static void ro_split(const char *v, char *num, int nn, char *unit, int un, const char *u)
{
  int i = 0;
  for (; v[i] && i < nn - 1 && (strchr("0123456789.-+ ", v[i])); i++) num[i] = v[i];
  num[i] = 0;
  plot_printf(unit, un, "%s%s", v + i, u);
}

// Number + 4 px + unit on the number's baseline; fills the unit's column above and below.
static int ro_item(int x, int y, const sfont_t *nf, const char *num, const char *unit,
                   uint16_t fg, uint16_t ufg, int xmax)
{
  const uint16_t bg = tk[T_BG];
  x = ui_text_clip(nf, num, x, y, fg, bg, xmax);
  if (!unit || !*unit) return x;
  int uw = ui_text_w(&sfont_s14, unit);
  if (x + 4 + uw > xmax) return x;
  int uy = y + nf->base - sfont_s14.base;
  ui_fill(x, y, 4, nf->height, bg);
  x += 4;
  ui_fill(x, y, uw, uy - y, bg);
  ui_text(&sfont_s14, unit, x, uy, ufg, bg);
  ui_fill(x, uy + 16, uw, y + nf->height - uy - 16, bg);
  return x + uw;
}

// Use the same nearest kHz on the live readout, Watch and Survey.
// Only the display is rounded. Measurements and stored channels retain Hz.
static void format_mhz(char *buffer, int size, const char *format, freq_t hz)
{
  unsigned khz=(hz+500)/1000;
  plot_printf(buffer,size,format,khz/1000,khz%1000);
}

static void ro_marker(int m, char *f, int fn, char *lv, int ln, char *lu, int lun)
{
  freq_t fr = markers[m].frequency + (setting.frequency_offset - FREQUENCY_SHIFT);
  format_mhz(f,fn,"%u.%03u",fr);
  char v[16];
  plot_printf(v, sizeof v, UNIT_IS_LINEAR(setting.unit) ? "%.3F" : "%.1f", marker_to_value(m));
  // SET BASELINE: the trace is dB above the baseline, not an absolute level
  ro_split(v, lv, ln, lu, lun, setting.normalized[markers[m].trace] ? "dB" : unit_string[setting.unit]);
}

// ---- SIMPLE MODE (plain language first, 2026-12-09) ---------------------------
// Simple (the default) shows the band name and strength in words and bars; Expert shows
// the numbers as before. Same data, display only. A tap on the readout shows the numbers
// for eight seconds or until the next meter tap. Bit 3 of config.dummy: set = Expert, so a
// device that never chose starts in Simple and the saved config layout does not change.
// Band names describe the frequency, never the device ("Key fob / sensor band").
#define SIGINT_EXPERT_FLAG   8u
#define SIMPLE_REVEAL        S2ST(8)
bool sigint_simple(void) { return !(config.dummy & SIGINT_EXPERT_FLAG); }
static systime_t simple_reveal_t;
static bool simple_reveal_on;
static bool simple_revealed(void)
{
  if (simple_reveal_on && chVTGetSystemTimeX() - simple_reveal_t > SIMPLE_REVEAL)
    simple_reveal_on = false;
  return simple_reveal_on;
}

// Edges checked against the FCC Table of Frequency Allocations (47 CFR 2.106, rev. 2026-09-11).
// sigint_band_names.csv is ordered. Use the first match, upper limit excluded.
// Only use FT for one immediate UI message at a time. The next call
// reuses this buffer. Never retain its address in survey or menu state.
static char field_line[260] __attribute__((section(".ram4.survey")));
static const char *field_decode(const char *packed)
{
  const unsigned char *in=(const unsigned char *)packed;
  unsigned char pending[12];
  int n=0;
  char *out=field_line;
  // The generator verifies every expansion, length and maximum depth.
  do {
    unsigned c=n?pending[--n]:*in++;
    while (c>=128) {
      const unsigned char *pair=field_pairs[c-128];
      pending[n++]=pair[1];
      c=pair[0];
    }
    *out++=c;
  } while (n || *in);
  *out=0;
  return field_line;
}
#define GUIDE(key, literal) FT_##key
#define FT(key, literal) field_decode(FT_##key)

// Service names only: FRS, GMRS, MURS (2026-12-09). FRS/GMRS channel number when the
// frequency is on one of the 22 channels (within 8 kHz); 8-14 are FRS-only (low power, 2017 rules).
static int frs_channel(freq_t f)
{
  for (int ch = 1; ch <= 22; ch++) {
    uint32_t c = ch <= 7  ? 462562500u + 25000u * (ch - 1)
               : ch <= 14 ? 467562500u + 25000u * (ch - 8)
               :            462550000u + 25000u * (ch - 15);
    if (f + 8000 >= c && f <= (freq_t)c + 8000) return ch;
  }
  return 0;
}

// MURS channel 1-5 within 8 kHz, else 0
static int murs_channel(freq_t f)
{
  static const uint32_t murs_khz[5] = { 151820, 151880, 151940, 154570, 154600 };
  for (int ch = 1; ch <= 5; ch++) {
    freq_t c = (freq_t)murs_khz[ch - 1] * 1000;
    if (f + 8000 >= c && f <= c + 8000) return ch;
  }
  return 0;
}

static void simple_band(freq_t f, char *t, int tn)
{
  int ch = murs_channel(f);
  if (ch) { plot_printf(t, tn, "MURS ch %d", ch); return; }
  ch = frs_channel(f);
  if (ch) { plot_printf(t, tn, ch >= 8 && ch <= 14 ? "FRS ch %d" : "FRS/GMRS ch %d", ch); return; }
  uint32_t k = (uint32_t)(f / 1000);
  for (unsigned i = 0; i < sizeof sigint_band_names / sizeof sigint_band_names[0]; i++)
    if (k >= sigint_band_names[i].lo && k < sigint_band_names[i].hi) {
      plot_printf(t, tn, "%s", field_decode(band_labels+sigint_band_names[i].name));
      return;
    }
  plot_printf(t, tn, "Unlisted band");
}

// The background level near point idx: the median of the points within a quarter of the
// screen either side, from a 2 dB histogram (no copy of the trace). Local, because the
// noise floor slopes across a wide span.
static float simple_floor(int t, int idx)
{
  uint16_t h[64];
  memset(h, 0, sizeof h);
  int w = sweep_points / 4, a = idx - w, e = idx + w;
  if (a < 0) { e -= a; a = 0; }
  if (e > sweep_points) { a -= e - sweep_points; e = sweep_points; if (a < 0) a = 0; }
  for (int i = a; i < e; i++) {
    int k = (int)((measured[t][i] + 140.0f) / 2.0f);
    h[k < 0 ? 0 : (k > 63 ? 63 : k)]++;
  }
  int acc = 0, k = 0;
  for (; k < 63 && (acc += h[k]) < (e - a) / 2; k++) ;
  return -140.0f + 2.0f * k + 1.0f;
}

// 0..5 bars and a word. rel: dB above the baseline (SET BASELINE) instead of dBm.
// A peak less than 10 dB over the background is "Quiet": only noise, whatever its level
// (a wide RBW lifts the noise to -75 dBm, which must not read as a signal).
static int simple_strength(float v, float nf, bool rel, const char **word)
{
  static const char *const w[]  = { "Quiet", "Faint", "Weak", "Moderate", "Strong", "Very strong" };
  static const char *const wr[] = { "Normal", "Slightly up", "Above normal", "Well above", "Far above", "Far above" };
  int b = rel ? (v >= 30 ? 5 : v >= 20 ? 4 : v >= 10 ? 3 : v >= 5 ? 2 : v >= 2 ? 1 : 0)
              : (v >= -50 ? 5 : v >= -62 ? 4 : v >= -75 ? 3 : v >= -88 ? 2 : 1);
  if (!rel && v - nf < 10) b = 0;
  *word = rel ? wr[b] : w[b];
  return b;
}

// Keep the band and frequency on one fixed center line as the peak moves.
// Strength stays right-aligned below the fifth bar, even as the word changes.
static void readout_label(const char *s,int left,int right,int y,bool center,uint16_t color)
{
  int width=right-left;
  const sfont_t *font=center?&sfont_m22:&sfont_s14;
  if (ui_text_w(font,s)>width) font=&sfont_s14;
  if (ui_text_w(font,s)>width) font=&sfont_s10;
  int gap=width-ui_text_w(font,s);
  int x=left+(gap>0?(center?gap/2:gap):0);
  uint16_t bg=tk[T_BG];
  if (font!=&sfont_m22) ui_fill(left,y,width,24,bg);
  else if (x>left) ui_fill(left,y,x-left,24,bg);
  int end=ui_text_clip(font,s,x,y+(24-font->height)/2,color,bg,right);
  if (end<right) ui_fill(end,y,right-end,24,bg);
}

static bool pinned(void);
static void draw_marker_mode(bool lock)
{
  const char *mode = setting.listen ? "LISTEN" : history_row >= 0 ? (jog_freq ? "FREQ" : "TIME") : (lock ? "LOCKED" : "AUTO");
  ui_fill(6,28,64,24,tk[T_BG]);
  ui_text(&sfont_s14,mode,6,33,tk[lock ? T_ACCENT : T_OK],tk[T_BG]);
}

static void speaker_icon(void)
{
  int x=sigint_portrait?71:72;
  uint16_t col=tk[setting.listen ? T_ACCENT : T_TEXT2];
  ui_fill(x,4,22,20,tk[T_BG]);
  ui_fill(x,10,5,8,col);
  for (int i=0;i<6;i++) ui_fill(x+5+i,10-i,1,8+2*i,col);
  for (int k=0;k<=(int)setting.listen;k++) {
    int n=4+3*k;
    for (int j=-n;j<=n;j++) ui_fill(x+14+4*k-j*j/(10+4*k),14+j,2,1,col);
  }
}

// The large numeric font has no MHz glyphs. Measure both fonts together.
static void large_reading(const char *freq,const char *level,int span)
{
  char number[20];
  plot_printf(number,sizeof number,"%s",freq);
  char *space=strchr(number,' ');
  if (space) *space=0;
  int mid=LCD_WIDTH/2, unit=ui_text_w(&sfont_m22,"MHz");
  int width=ui_text_w(&sfont_m32,number)+6+unit;
  uint16_t bg=tk[T_BG];
  ui_fill(mid-span,0,span*2,54,bg);
  if (width<=span*2) {
    int end=ui_text(&sfont_m32,number,mid-width/2,0,tk[T_TEXT],bg);
    ui_text(&sfont_m22,"MHz",end+6,7,tk[T_TEXT],bg);
  } else readout_label(freq,mid-span,mid+span,3,true,tk[T_TEXT]);
  readout_label(level,mid-span,mid+span,30,true,tk[T_ACCENT]);
}

static void simple_readout(const char *band,const char *freq,const char *word,int bars,const char *level)
{
  bool portrait=sigint_portrait;
  int mid=LCD_WIDTH/2,half=portrait?63:88;
  int pitch=portrait?5:9, x=LCD_WIDTH-6-5*pitch+(portrait?1:3);
  uint16_t fg=tk[sigint_alarm_active?T_ALARM:T_TEXT],bg=tk[T_BG];
  speaker_icon();
  int span=portrait?66:100;
  bool lock=pinned();
  if (history_row>=0 || !sigint_clock_unset())
    draw_marker_mode(lock);
  if (simple_reveal_on) large_reading(freq,level,portrait?66:sigint_ev_enabled?88:100);
  else {
    readout_label(band,mid-half,mid+half,2,true,tk[T_TEXT]);
    readout_label(freq,mid-span,mid+span,28,true,tk[lock?T_ACCENT:T_TEXT2]);
  }
  readout_label(word,mid+span+2,LCD_WIDTH-4,28,false,fg);
  for (int i=0;i<5 && bars>=0;i++,x+=pitch) {
    int h=3*(i+3),w=pitch-(portrait?1:3);
    if (h<21) ui_fill(x,3,w,21-h,bg);
    ui_fill(x,24-h,w,h,fg);
    if (i>=bars) ui_fill(x+1,25-h,w-2,h-2,bg);
  }
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_simple_acb)
{
  (void)item;
  (void)data;
  if (b) {
    b->icon = sigint_simple() ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    return;
  }
  config.dummy ^= SIGINT_EXPERT_FLAG;
  simple_reveal_on = false;
  sigint_readout_force = true;
  config_save();
}

void sigint_draw_readout(void)
{
  if (UI_OFF || ui_mode != UI_NORMAL || isFullScreenMode())
    return;
  static char last[96];
  static uint8_t last_mode = 0xFF;
  static bool last_alarm, last_night;
  char f[2][12], lv[2][12], lu[2][12], key[96];
  int mk[2], n = 0;
  for (int i = 0; i < MARKER_COUNT && n < 2; i++)
    if (markers[i].enabled)
      mk[n++] = i;
  uint8_t mode = n == 2 ? 2 : 1;
  if (wd_state) {
    if (sigint_readout_force || last_mode!=3 || last_night!=sigint_night) {
      sigint_readout_force=false;
      last_mode=simple_header=3;
      last_night=sigint_night;
      ui_fill(0,0,LCD_WIDTH,OFFSETY,tk[T_BG]);
      sigint_chips_force=true;
      sigint_draw_status();
      readout_label("Hunt",70,LCD_WIDTH-70,2,true,tk[T_TEXT]);
      format_mhz(key,sizeof key,"%u.%03u MHz",wd_center);
      readout_label(key,70,LCD_WIDTH-70,28,true,tk[T_ACCENT]);
    }
    return;
  }
    for (int k = 0; k < n; k++)
      ro_marker(mk[k], f[k], sizeof f[k], lv[k], sizeof lv[k], lu[k], sizeof lu[k]);
  if (n == 0) {
    mode=setting.measurement==M_CP?5:0;
    f[0][0]=lv[0][0]=lu[0][0]=0;
  }
  freq_t sf = 0; float sv = 0; bool srel = false;       // Simple: what the words describe
  int strace = 0, sidx = 0;
  if (mode == 1) {
    int m = mk[0];
    strace = markers[m].trace;
    sidx = markers[m].index;
    sf = markers[m].frequency + (setting.frequency_offset - FREQUENCY_SHIFT);
    sv = measured[markers[m].trace][markers[m].index];
    srel = setting.normalized[markers[m].trace];
  }
  if (sigint_alarm_active && sigint_raw_peak_idx >= 0) {   // what tripped the alarm
    freq_t fr = getFrequency(sigint_raw_peak_idx) + (setting.frequency_offset - FREQUENCY_SHIFT);
    format_mhz(f[0],sizeof f[0],"%u.%03u",fr);
    plot_printf(lv[0], sizeof lv[0], "%.1f", sigint_raw_peak);
    strcpy(lu[0], "dBm");
    mode = 1;
    n = 1;
    sf = fr; sv = sigint_raw_peak; srel = false; sidx = sigint_raw_peak_idx;
  }
  char band[34] = "Hint ", sfq[16] = "";
  const char *sword = "";
  int sbars = 0;
  if (mode == 1 && sigint_simple()) {
    if (!setting.multi_band) {
      const char *state=setting.listen?"LISTEN":is_paused()?"PAUSED":setting.average[strace]==AV_MAX_HOLD?"HELD":"LIVE";
      plot_printf(key,sizeof key,srel?"%s  %.0f dB":"%s  %.0f dBm",state,sv);
      spectrum_caption(setting.listen?"LISTENING":key,setting.listen?T_ACCENT:T_OK);
    }
    mode = 4;
    simple_band(sf, band+5, sizeof band-5);
    sbars = simple_strength(sv, srel ? 0 : simple_floor(strace, sidx), srel, &sword);
    plot_printf(sfq, sizeof sfq, "%s MHz", f[0]);
    plot_printf(f[0], sizeof f[0], "%d", sbars+10*pinned()+20*setting.listen);           // in the key, so a change repaints
    plot_printf(lv[0], sizeof lv[0], "%s", band);
    plot_printf(lu[0], sizeof lu[0], "%s", sword);
  }
  plot_printf(key, sizeof key, "%d|%s|%s|%s|%s|%s|%s", mode, f[0], lv[0], lu[0], n > 1 ? f[1] : (mode == 4 ? sfq : ""), n > 1 ? lv[1] : "", n > 1 ? lu[1] : "");
  if (simple_reveal_on && !simple_revealed()) sigint_readout_force=true;
  if (!simple_reveal_on && last_mode==mode && !sigint_readout_force && last_alarm == sigint_alarm_active && last_night == sigint_night &&
      strcmp(last, key) == 0)
    return;
  bool clear = sigint_readout_force || mode != last_mode || last_night != sigint_night;
  sigint_readout_force = false;
  last_alarm = sigint_alarm_active;
  last_night = sigint_night;
  last_mode = mode;
  simple_header=mode==4 || mode==5 ? mode : 0;
  strcpy(last, key);
  const uint16_t bg = tk[T_BG], fg = tk[T_TEXT], uc = tk[T_TEXT2];
  const uint16_t lc = sigint_alarm_active ? tk[T_ALARM] : fg;
  const bool P = sigint_portrait;
  const int xr = P ? LCD_WIDTH : 346;            // landscape: the chips start at 350
  if (clear) {
    ui_fill(0, 0, LCD_WIDTH, OFFSETY, bg);
    sigint_chips_force = true;
    sigint_draw_status();
  }
  if (mode == 0 || mode == 5) {
    if (mode==5) ui_text(&sfont_m22,"Channel power",77,5,fg,bg);
    return;
  }
  if (mode == 4) {
    char value[20];
    plot_printf(value,sizeof value,srel?"%.0f dB":"%.0f dBm",sv);
    simple_readout(band,sfq,sword,sbars,value);
    return;
  }
  if (mode == 2) {                               // two markers, a line each
    for (int k = 0; k < 2; k++) {
      int y = P ? 20 * k : 3 + 24 * k, x = 6;
      char tag[3] = { (char)('1' + mk[k]), ' ', 0 };
      x = ui_text(&sfont_m22, tag, x, y, uc, bg);
      x = ro_item(x, y, &sfont_m22, f[k], "MHz", fg, uc, xr);
      int x2 = P ? x + 12 : (x + 12 > 200 ? x + 12 : 200);
      ui_fill(x, y, x2 - x, 24, bg);
      x = ro_item(x2, y, &sfont_m22, lv[k], lu[k], lc, uc, xr);
      ui_fill(x, y, xr - x, 24, bg);
    }
    return;
  }
  int y1 = P ? 2 : 6, x = ro_item(6, y1, &sfont_m32, f[0], "MHz", fg, uc, xr);
  if (P) {
    ui_fill(x, y1, xr - x, 36, bg);
    int x2 = ro_item(6, 44, &sfont_m32, lv[0], lu[0], lc, uc, 186);
    ui_fill(x2, 44, 186 - x2, 36, bg);
  } else {
    int x2 = x + 14 > 194 ? x + 14 : 194;
    ui_fill(x, y1, x2 - x, 36, bg);
    x2 = ro_item(x2, y1, &sfont_m32, lv[0], lu[0], lc, uc, xr);
    ui_fill(x2, y1, xr - x2, 36, bg);
  }
}

// ---- WATCH LIST ------------------------------------------------------------------
// Up to BANDS_MAX frequencies of interest. ADD PEAK stores the marker frequency;
// SCAN LIST sweeps all of them at once as narrow multi-band segments, so the
// sweep alarm covers every channel. Saved on the SD card as WATCH.CSV (Hz,name).
#include "watch_core.h"
#define WATCH_MAX   BANDS_MAX
#define WATCH_SPAN  100000                   // Hz around each frequency
freq_t sigint_watch_f[WATCH_MAX];
uint8_t sigint_watch_n = 0;
bool sigint_watch_scanning = false;
uint16_t sigint_layout_gen = 0;              // bumped when the frequency layout changes (recorder)
// Count a channel once per completed sweep, exclusively inside its own
// window. Coarse receiver resolution cannot distinguish adjacent users.
typedef struct {
  uint32_t checks, hits;
  systime_t last;
  int16_t peak, latest; // completed checks only, even during an interrupted sweep
  float current;
  systime_t checked, gap, first;
  // Per-second peak relative to the fixed cutoff. 0 = unchecked,
  // 1..50 = below level and 51..101 = active, clipped at +/-50 dB.
  uint8_t history[20];
} watch_total;
static watch_total watched[WATCH_MAX];
static uint8_t watch_seen;
static systime_t watch_since, watch_end;
static float watch_level;
static bool watch_coarse, watch_gap, watch_graph;
static systime_t watch_stopped;
// 0 = menu, 1 = Help, 2 and up = live Watch channel detail.

static void watch_details(unsigned channel);
static void identify_watch(unsigned channel);
static void watch_clear(void)
{
  memset(watched,0,sizeof watched);
  watch_seen=0;
  watch_since=watch_end=chVTGetSystemTimeX();
  watch_level=setting.trigger_level;
  watch_coarse=watch_gap=watch_graph=false;
}
void watch_point(int i,float level)
{
  if (!i) watch_seen=0;
  unsigned b=getBand(i);
  if (b>=sigint_watch_n || level<=-174) return;
  if (!watch_owns(sigint_watch_f,sigint_watch_n,b,getFrequency(i))) return;
  if (!(watch_seen&(1<<b)) || level>watched[b].current) watched[b].current=level;
  watch_seen|=1<<b;
}
// Watch has a saved opt-out. The manual Activity log owns the logger
// outside Watch. Never start a log by simply visiting either menu.
#define WATCH_LOG_OFF 32u
static bool manual_log, run_log;
static void set_log(bool enabled);
static bool watch_logging(void) { return !(config.dummy & WATCH_LOG_OFF); }
static void sync_log(void)
{
  set_log(sigint_watch_scanning ? run_log : manual_log);
}
// A preset or zoom already supplied a new range. Do not restore the old one.
static void watch_replaced(void)
{
  if (!sigint_watch_scanning) return;
  set_log(false);
  sigint_watch_scanning=false;
  sync_log();
}
static void watch_check_stale(void);
static void refresh_watch(void);
void watch_commit(void)
{
  watch_check_stale();
  if (!sigint_watch_scanning) return;
  unsigned prev=(watch_end-watch_since)/CH_CFG_ST_FREQUENCY;
  watch_end=chVTGetSystemTimeX();
  unsigned shift=(watch_end-watch_since)/CH_CFG_ST_FREQUENCY-prev;
  if (actual_rbw_x10>160) watch_coarse=true;
  for (unsigned b=0;b<sigint_watch_n;b++) {
    watch_total *t=&watched[b];
    if (shift) {
      unsigned n=shift<20?shift:20;
      memmove(t->history,t->history+n,20-n);
      memset(t->history+20-n,0,n);
    }
    if (!(watch_seen&(1<<b))) continue;
    // Zero is unchecked. Store the peak relative to the cutoff, clipped to +/-50 dB.
    float delta=t->current-watch_level;
    int bar=51+(int)delta-(delta<(int)delta);
    if (bar<1) bar=1;
    if (bar>101) bar=101;
    if (bar>t->history[19]) t->history[19]=bar;
    systime_t gap=watch_end-(t->checks?t->checked:watch_since);
    if (gap>t->gap) t->gap=gap;
    t->checked=watch_end;
    int db=(int)t->current;
    if (db>t->current) db--;
    t->latest=db;
    if (!t->checks || db>t->peak) t->peak=db;
    if (bar>=51) {
      if (!t->hits) t->first=watch_end;
      t->hits++;
      t->last=watch_end;
    }
    t->checks++;
  }
  refresh_watch();
}
static UI_FUNCTION_CALLBACK(watch_summary)
{
  (void)item;
  watch_details(data);
}
static bool watch_export(void);
static UI_FUNCTION_CALLBACK(watch_discard)
{
  (void)item; (void)data;
  if (sigint_watch_scanning) return;
  watch_clear();
  // Skip the cleared results and use their normal Back route, back to Watch.
  menu_current_level--;
  menu_move_back(false);
}
static const menuitem_t watch_confirm[] = {
  { MT_CANCEL,0,"Cancel",NULL },
  { MT_CALLBACK,0,"Discard run\bKeep channels and files",watch_discard },
  { MT_NONE,0,NULL,menu_back }
};
// Both views share the same samples. The two footer keys also have the
// same jog order after stopping. Ignore a second press during the transition.
static UI_FUNCTION_CALLBACK(watch_action)
{
  (void)item;
  if (sigint_watch_scanning) {
    if (data) { watch_scan_stop(); selection=-1; }
    else watch_graph=!watch_graph;
  } else if (chVTGetSystemTimeX()-watch_stopped>=MS2ST(500)) {
    if (data) menu_push_submenu(watch_confirm);
    else watch_export();
  }
}
static const menuitem_t menu_summary[] = {
  { MT_CALLBACK|MT_REPEATS,DATA_STARTS_REPEATS(0,WATCH_MAX),NULL,watch_summary },
  { MT_CALLBACK,0,NULL,watch_action },
  { MT_CALLBACK,1,NULL,watch_action },
  { MT_NONE,0,NULL,menu_back }
};
static bool watch_loaded = false;
static int8_t watch_pending_delete = -1;     // first tap arms, second tap deletes
static freq_t watch_saved_start, watch_saved_stop;
static band_t watch_saved_bands[BANDS_MAX];  // the user's MULTI BAND table, restored after a scan
static bool watch_saved_mb, watch_saved_mt;
int sigint_watch_load(void);                 // with the SD code below: 0 = ok (or no file), -1 = card error
__attribute__((noinline)) int sigint_watch_save(void);

// Load WATCH.CSV once. Only a successful read (or "no file yet") counts, so a list
// that could not be read is never overwritten by a later save.
static bool watch_ensure_loaded(void)
{
  if (!watch_loaded && sigint_watch_load() == 0)
    watch_loaded = true;
  return watch_loaded;
}

// A preset, LOAD DEFAULTS or the MULTI BAND tile can switch multi-band off under a scan
static void watch_check_stale(void)
{
  if (!setting.multi_band) watch_replaced();
}

static void watch_scan_stop(void)
{
  if (!sigint_watch_scanning) return;
  set_log(false);
  sigint_watch_scanning=false;
  memcpy(setting.bands, watch_saved_bands, sizeof setting.bands);
  setting.multi_band = watch_saved_mb;
  setting.multi_trace = watch_saved_mt;
  if (!watch_saved_mb) {
    set_sweep_frequency(ST_START, watch_saved_start);
    set_sweep_frequency(ST_STOP,  watch_saved_stop);
  }
  sigint_layout_gen++;
  dirty = true;
  update_bands();
  update_frequencies();
  update_grid();
  sync_log();
  watch_stopped=chVTGetSystemTimeX();
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

static void watch_scan_start(void)
{
  if (sigint_watch_n == 0) return;
  field_input(setting.auto_attenuation);
  set_log(false);  // Finish the preceding log before replacing its sweep settings.
  if (!sigint_watch_scanning) run_log=watch_logging();
  watch_clear();
  if (setting.trigger_level<=MIN_RSSI_VALUE) {
    set_trigger_level(WATCH_DEFAULT_DBM);
    watch_level=setting.trigger_level;
  }
  if (!sigint_watch_scanning) {
    watch_saved_start = get_sweep_frequency(ST_START);
    watch_saved_stop  = get_sweep_frequency(ST_STOP);
    memcpy(watch_saved_bands, setting.bands, sizeof watch_saved_bands);
    watch_saved_mb = setting.multi_band;
    watch_saved_mt = setting.multi_trace;
  }
  sigint_layout_gen++;
  for (int i = 0; i < BANDS_MAX; i++) {
    band_t *bd = &setting.bands[i];
    if (i < sigint_watch_n) {
      freq_t f = sigint_watch_f[i];
      bd->start = f > minFreq+WATCH_SPAN/2 ? f-WATCH_SPAN/2 : minFreq;
      bd->end = f+WATCH_SPAN/2 < maxFreq ? f+WATCH_SPAN/2 : maxFreq;
      bd->level = setting.trigger_level;
      bd->enabled = true;
      format_mhz(bd->name,BAND_NAME_SIZE,"%u.%03u",f);
    } else {
      bd->enabled = false;
      bd->name[0] = 0;
    }
  }
  setting.multi_band = true;
  setting.multi_trace = false;
  sigint_watch_scanning=true;
  dirty = true;
  update_bands();
  update_frequencies();
  update_grid();
  sync_log();
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

// A list edit invalidates channel-indexed results. Commit it only after
// the requested export and the replacement list have both been written.
static freq_t watch_new;
static uint8_t watch_index;
static void watch_apply(void)
{
  int i=watch_index;
  bool add=i==sigint_watch_n;
  freq_t old=add?0:sigint_watch_f[i];
  if (add) sigint_watch_f[sigint_watch_n++]=watch_new;
  else {
    --sigint_watch_n;
    for (int j=i;j<sigint_watch_n;j++) sigint_watch_f[j]=sigint_watch_f[j+1];
  }
  if (sigint_watch_save()!=0) {
    if (add) --sigint_watch_n;
    else {
      for (int j=sigint_watch_n++;j>i;j--) sigint_watch_f[j]=sigint_watch_f[j-1];
      sigint_watch_f[i]=old;
    }
    drawMessageBox("Watch list","Save failed. No changes.",1500);
    return;
  }
  selection=-1;
  watch_clear();
  if (sigint_watch_scanning) {
    if (sigint_watch_n) watch_scan_start();
    else watch_scan_stop();
  } else if (add && ui_mode==UI_NORMAL) drawMessageBox("Watch list","Added to Watch",750);
}
static UI_FUNCTION_CALLBACK(watch_replace)
{
  (void)item;
  if (data && !watch_export()) return;
  watch_apply();
  menu_move_back(false);
}
static const menuitem_t watch_edit[] = {
  { MT_CANCEL,0,"Cancel",NULL },
  { MT_CALLBACK,1,"Save CSV\nand change",watch_replace },
  { MT_CALLBACK,0,"Change and\nclear results",watch_replace },
  { MT_NONE,0,NULL,menu_back }
};
static void watch_change(unsigned index,freq_t f)
{
  watch_index=index;
  watch_new=f;
  for (int i=0;i<sigint_watch_n;i++) if (watched[i].checks) {
    if (sigint_watch_scanning) drawMessageBox("Watch","End Watch before editing",1400);
    else {
      if (ui_mode==UI_NORMAL) {
        menu_current_level=0;
        sigint_bands_from_bar=true;
      }
      menu_push_submenu(watch_edit);
    }
    return;
  }
  watch_apply();
}

static void watch_add(freq_t f)
{
  watch_pending_delete=-1;
  if (f<minFreq || f>maxFreq || setting.frequency_offset!=FREQUENCY_SHIFT) {
    drawMessageBox("Watch list","Check range and offset",1300);
    return;
  }
  if (!watch_ensure_loaded()) {
    drawMessageBox("Watch list","Card error. No changes.",1500);
    return;
  }
  if (!watch_distinct(sigint_watch_f,sigint_watch_n,f)) {
    drawMessageBox("Watch list","Already in the list",1500);
    return;
  }
  if (sigint_watch_n >= WATCH_MAX) {
    drawMessageBox("Watch list", "List full (8): delete one first", 1500);
    return;
  }
  watch_change(sigint_watch_n,f);
}

static UI_FUNCTION_CALLBACK(menu_sigint_watch_add_cb)
{
  (void)item; (void)data;
  if (active_marker==MARKER_INVALID || !markers[active_marker].enabled)
    drawMessageBox("Watch list","Select a peak first",1500);
  else watch_add(markers[active_marker].frequency);
}

static void open_watch_results(int item, uint16_t data);
static void menu_sigint_watchlist_open_cb(int item, uint16_t data);
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_watch_scan_acb)
{
  (void)item;
  (void)data;
  if (b) {
    watch_check_stale();
    strcpy(b->text,sigint_watch_scanning?"End watch\bShow results":"Start watch\bAll channels");
    if (sigint_watch_scanning) b->bg=LCD_MENU_ACTIVE_COLOR;
    return;
  }
  watch_check_stale();
  if (sigint_watch_scanning) { watch_scan_stop(); open_watch_results(0,0); }
  else if (!watch_ensure_loaded()) drawMessageBox("Watch list","SD card not readable",1500);
  else if (!sigint_watch_n) {
    menu_sigint_watchlist_open_cb(0,0);
  } else if (wd_state || setting.listen || !(sweep_mode&SWEEP_ENABLE))
    drawMessageBox("Watch","Stop Hunt or audio and resume sweeps",1700);
  else { watch_scan_start(); menu_push_submenu(menu_summary); }
}

// First tap arms removal. Another action cancels the confirmation.
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_watch_item_acb)
{
  (void)item;
  if (data>=sigint_watch_n) return;
  if (b) {
    bool remove=watch_pending_delete==(int8_t)data;
    format_mhz(b->text,sizeof b->text,remove?"Remove?\b%u.%03u":"%u.%03u\bMHz",sigint_watch_f[data]);
    if (remove) b->bg=LCD_MENU_ACTIVE_COLOR;
    return;
  }
  if (watch_pending_delete != (int8_t)data) {   // first tap: arm
    watch_pending_delete = data;
    return;
  }
  watch_pending_delete = -1;
  watch_change(data,0);
}

// The WATCH LIST tile: read the card here (not while drawing the page)
static const menuitem_t menu_sigint_watchlist[];
static UI_FUNCTION_CALLBACK(menu_sigint_watchlist_open_cb)
{
  (void)item;
  (void)data;
  if (!watch_ensure_loaded())
    drawMessageBox("Watch list", "SD card not readable", 1500);
  menu_push_submenu(menu_sigint_watchlist);
}

static const menuitem_t menu_sigint_watchlist[] = {
  { MT_KEYPAD,KM_WATCH,"Type frequency","Enter number, tap unit"},
  { MT_CALLBACK,0,"Add from\nSpectrum",menu_sigint_watch_add_cb },
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,menu_sigint_watch_scan_acb },
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, WATCH_MAX), MT_CUSTOM_LABEL, menu_sigint_watch_item_acb },
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};

// ---- WALK-DOWN (hot/cold) ----------------------------------------------------------
// Centres a span of at most 1 MHz on the marker, then after the first sweep locks the
// attenuation and RBW at what they were, so levels stay comparable while you walk. The
// level is the live peak of each sweep (not the HOLD trace); the readout shows how far
// it is below the best level seen, and the hunt tone rises toward the best.
#define WD_SPAN 1000000
static bool wd_auto_att, wd_atten_step, wd_from_reading;
static uint8_t wd_att_x2;
static uint16_t wd_mode;
static uint32_t wd_rbw_x10;
static freq_t wd_lo, wd_hi, wd_peak;
static int8_t wd_marker;
static marker_t wd_saved;
static bool wd_multi, wd_trace;

void sigint_walk_update(void)
{
  if (wd_state == 1) {                  // first sweep at the new span: lock what auto chose
    setting.auto_attenuation = false;
    set_RBW(actual_rbw_x10);
    dirty = true;
    wd_state = 2;
    wd_best = -1000.0f;
    return;
  }
  if (wd_state != 2) return;
  int peak=sigint_raw_peak_idx;
  if (peak < 0 || peak >= sweep_points) {
    wd_level=-1000.0f;
    return;
  }
  wd_level=sigint_raw_peak;
  wd_peak=getFrequency(peak);
  if (wd_level > wd_best) wd_best = wd_level;
}

// Borrow the current view. Stop restores the range and the original marker,
// including a previously pinned marker, even during the settling sweep.
static void walk_start(bool reading, freq_t f)
{
  wd_from_reading=reading;
  wd_lo=setting.frequency0;
  wd_hi=setting.frequency1;
  wd_mode=setting.freq_mode;
  wd_multi=setting.multi_band;
  wd_trace=setting.multi_trace;
  wd_marker=active_marker;
  if (active_marker==MARKER_INVALID) active_marker=0;
  wd_saved=markers[active_marker];
  wd_center=f;
  freq_t span=reading ? 50000 : get_sweep_frequency(ST_SPAN);
  if (!reading && (setting.multi_band || !span || span>WD_SPAN)) span=WD_SPAN;
  setting.multi_band=setting.multi_trace=false;
  markers[active_marker].enabled=true;
  markers[active_marker].mtype |= M_TRACKING;
  // Hunt freezes the first sweep's attenuation. Keep the current pad unless amplified.
  field_input(false);
  wd_auto_att = setting.auto_attenuation;
  wd_att_x2 = setting.attenuate_x2;
  wd_atten_step = setting.atten_step;
  wd_rbw_x10 = setting.rbw_x10;
  set_sweep_frequency(ST_SPAN, span);
  set_sweep_frequency(ST_CENTER, f);
  // At 50 kHz / 450 points Auto selects 200 Hz, slow enough to leave the
  // meter blank for two long sweeps. Use 3 kHz on fine grids in Hunt only.
  if (!wd_rbw_x10 && setting.frequency_step < 1500)
    set_RBW(30);
  set_marker_frequency(active_marker,f);
  sigint_readout_force=true;
  sigint_hunt_tone = true;
  wd_state = 1;
  set_level_meter_or_waterfall();       // the walk-down panel takes the room under a short spectrum
}

static void walk_stop(void)
{
  if (wd_state) {
    setting.frequency0=wd_lo;
    setting.frequency1=wd_hi;
    setting.freq_mode=wd_mode;
    setting.multi_band=wd_multi;
    setting.multi_trace=wd_trace;
    markers[wd_marker==MARKER_INVALID?0:wd_marker]=wd_saved;
    active_marker=wd_marker;
    update_frequencies();
    if (wd_auto_att) set_auto_attenuation();
    else { setting.attenuate_x2 = wd_att_x2; setting.atten_step = wd_atten_step; }
    set_RBW(wd_rbw_x10);
  }
  sigint_hunt_tone = false;
  wd_state = 0;
  set_level_meter_or_waterfall();
  sigint_readout_force = true;
  dirty = true;
}

bool sigint_walk_active(void) { return wd_state != 0; }

void sigint_walk_cancel(void)
{
  if (!wd_state) return;
  sigint_hunt_tone = false;
  wd_state = 0;
}

// A value under a small label: m22 when it fits the column, else s14; the rest is cleared
static void walk_value(const char *label, const char *v, int x, int y, int xmax)
{
  ui_text_clip(&sfont_s10, label, x, y, tk[T_TEXT2], tk[T_BG], xmax);
  const sfont_t *f = ui_text_w(&sfont_m22, v) <= xmax - x ? &sfont_m22 : &sfont_s14;
  int e = ui_text_clip(f, v, x, y + 12, tk[T_TEXT], tk[T_BG], xmax);
  if (f != &sfont_m22) ui_fill(x, y + 12 + f->height, e - x, sfont_m22.height - f->height, tk[T_BG]);
  if (e < xmax) ui_fill(e, y + 12, xmax - e, sfont_m22.height, tk[T_BG]);
}

// Walk-down panel (design "WalkDown" boards) under a short spectrum strip: how far the
// live level is below the best one seen, as a huge number and a segment bar that fills
// toward the best (right end, outlined). Day: the segments run blue > cyan > yellow >
// orange > red; night: red in brightness steps. Then the live level and frequency.
// Every part paints its own background, so the per-sweep update does not flicker.
void sigint_walk_panel(void)
{
  const bool P = sigint_portrait;
  const int x0 = OFFSETX, xr = OFFSETX + WIDTH, y0 = OFFSETY + graph_bottom + 2;
  const uint16_t bg = tk[T_BG];
  const bool ok = wd_state == 2 && wd_best > -500.0f && wd_level > -500.0f;
  const float d = ok ? wd_level - wd_best : 0.0f;
  char t[24];
  // ---- the number, right aligned to nx, with its unit after it
  const int nx = x0 + (P ? 156 : 200);
  if (ok) plot_printf(t, sizeof t, "%.1f", d);
  else    strcpy(t, "--");
  int w = 2 * ui_text_w(&sfont_m32, t);
  if (w <= nx-x0) {
    ui_fill(x0, y0, nx - w - x0, 72, bg);
    ui_text2x(&sfont_m32, t, nx - w, y0, tk[T_TEXT], bg, nx);
  } else {
    ui_fill(x0,y0,nx-x0,72,bg);
    ui_text_clip(&sfont_m32,t,nx-w/2,y0+18,tk[T_TEXT],bg,nx);
  }
  ui_text(&sfont_s14, "dB", nx + 6, y0 + 44, tk[T_TEXT2], bg);
  ui_text(&sfont_s10, "FROM BEST", nx + 6, y0 + 60, tk[T_TEXT2], bg);
  // ---- best level: top right (landscape), under the number (portrait)
  if (wd_state==2 && wd_best > -500.0f) plot_printf(t, sizeof t, "BEST %.1f dBm", wd_best);
  else strcpy(t, wd_state == 1 ? "Setting level" : "Waiting for sweep");
  int bx = P ? x0 + 4 : xr - 4 - ui_text_w(&sfont_s14, t), by = P ? y0 + 74 : y0 + 4;
  int bl = P ? x0 : nx + 80;
  ui_fill(bl, by, bx - bl, 16, bg);
  int e = ui_text(&sfont_s14, t, bx, by, tk[T_TEXT2], bg);
  if (P && e < xr) ui_fill(e, by, xr - e, 16, bg);
  // ---- segment bar
  const int N = P ? 14 : 24, sy = y0 + (P ? 92 : 76), sh = P ? 18 : 16;
  const int pitch = (xr - x0 - 8) / N, sw = pitch - 3;
  int lit = 0;
  if (ok) lit = d >= 0.0f ? N : (int)(N * (1.0f + d / 40.0f) + 0.5f);
  if (lit < 0) lit = 0;
  if (lit > N) lit = N;
  static const uint8_t night_step[5] = {T_WF2, T_WF2, T_WF3, T_WF4, T_WF5};
  for (int i = 0; i < N; i++) {
    int g = i * 5 / N;
    uint16_t c = tk[sigint_night ? night_step[g] : T_WF1 + g];
    bool best = i == N - 1;
    uint16_t edge = best ? tk[T_TEXT] : (i < lit ? c : tk[T_OUTLINE]);
    ui_box(x0 + 4 + i * pitch, sy, sw, sh, 0, best ? 2 : 1, edge, i < lit ? c : bg, bg);
  }
  int ly = sy + sh + 2;
  if (P) {                                       // COLDER ... HOTTER under the bar
    ui_text(&sfont_s10, "COLDER", x0 + 4, ly, tk[T_TEXT2], bg);
    ui_text(&sfont_s10, "HOTTER", xr - 4 - ui_text_w(&sfont_s10, "HOTTER"), ly, tk[T_TEXT2], bg);
    ly += 14;
  } else
    ly += 2;
  // ---- live level and frequency
  if (ok) plot_printf(t, sizeof t, "%.1f dBm", wd_level);
  else strcpy(t, "--");
  const int mid = x0 + (xr - x0) / 2;
  walk_value("Current level", t, x0 + 4, ly, mid - 4);
  if (ok) format_mhz(t,sizeof t,"%u.%03u MHz",wd_peak);
  else strcpy(t,"--");
  walk_value("Current peak", t, mid, ly, xr - 2);
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_walk_acb)
{
  (void)item; (void)data;
  if (b) {
    format_mhz(b->text,sizeof b->text,"Start hunt\b%u.%03u MHz",wd_center);
    return;
  }
  if (field_running() || !(sweep_mode&SWEEP_ENABLE)) {
    drawMessageBox("Hunt","End other tasks and resume sweeps",1400);
    return;
  }
  walk_start(false,wd_center);
  ui_mode_normal();
}

// HUNT: find the strongest emitter, centre on it, then listen / fox-hunt.
// ZOOM IN: centre on the marker and show a tenth of the span (down to 100 kHz).
// ZOOM OUT: back to the view before the last ZOOM IN, else ten times wider.
#define ZOOM_LEVELS 6
static freq_t zoom_start[ZOOM_LEVELS], zoom_stop[ZOOM_LEVELS];

static void zoom_leave_scan(void)
{
  watch_replaced();                    // a zoom replaces a watch-list scan
#ifdef __BANDS__
  setting.multi_band = false;
#endif
}

// Zoom in around c. False (with a message) when already at the narrowest view.
static bool sigint_zoom_in_at(freq_t c)
{
  freq_t span = get_sweep_frequency(ST_SPAN);
  if (span <= 100000) {
    drawMessageBox("ZOOM", "Zoomed in as far as it goes", 1500);
    return false;
  }
  if (zoom_n == ZOOM_LEVELS) {               // keep the newest levels
    memmove(zoom_start, zoom_start + 1, sizeof zoom_start - sizeof zoom_start[0]);
    memmove(zoom_stop, zoom_stop + 1, sizeof zoom_stop - sizeof zoom_stop[0]);
    zoom_n--;
  }
  zoom_start[zoom_n] = get_sweep_frequency(ST_START);
  zoom_stop[zoom_n++] = get_sweep_frequency(ST_STOP);
  zoom_leave_scan();
  freq_t ns = span / 10 < 100000 ? 100000 : span / 10;
  set_sweep_frequency(ST_CENTER, c);
  set_sweep_frequency(ST_SPAN, ns);
  if (ns < ZOOM_RBW_BELOW && (setting.rbw_x10 == 0 || zoom_rbw_forced)) {
    if (!zoom_rbw_forced) set_RBW(ZOOM_MIN_RBW_X10);
    zoom_rbw_forced = true;
  }
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
  return true;
}

static UI_FUNCTION_CALLBACK(menu_sigint_zoom_in_cb)
{
  (void)item;
  (void)data;
  int m = active_marker;
  if (m == MARKER_INVALID || !markers[m].enabled)
    for (m = 0; m < MARKER_COUNT && !markers[m].enabled; m++) ;
  sigint_zoom_in_at(m < MARKER_COUNT ? markers[m].frequency : get_sweep_frequency(ST_CENTER));
  ui_mode_normal();
}

static void sigint_zoom_out(void)
{
  zoom_leave_scan();
  if (zoom_n) {
    zoom_n--;
    set_sweep_frequency(ST_START, zoom_start[zoom_n]);
    set_sweep_frequency(ST_STOP, zoom_stop[zoom_n]);
  } else
    set_sweep_frequency(ST_SPAN, get_sweep_frequency(ST_SPAN) * 10);
  if (zoom_n == 0 || get_sweep_frequency(ST_SPAN) >= ZOOM_RBW_BELOW)
    zoom_rbw_auto();
  redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
}

static UI_FUNCTION_CALLBACK(menu_sigint_zoom_out_cb)
{
  (void)item;
  (void)data;
  sigint_zoom_out();
  ui_mode_normal();
}

// Hunt and Spectrum use the same search, skipping LO feedthrough when possible.
static void mark_strongest(void)
{
  if (active_marker == MARKER_INVALID) active_marker=0;
  markers[active_marker].enabled=true;
  int best=-1;
  float high=-1000.0f;
  for (int i=0;i<sweep_points;i++)
    if (getFrequency(i)>=SIGINT_MIN_SIGNAL_HZ && actual_t[i]>high) {
      high=actual_t[i];
      best=i;
    }
  if (best<0) menu_marker_search_cb(0,4);
  else {
    markers[active_marker].mtype &= ~M_TRACKING;
    set_marker_index(active_marker,best);
    interpolate_maximum(active_marker);
    redraw_marker(active_marker);
  }
}

static UI_FUNCTION_CALLBACK(hunt_mark)
{
  (void)item;
  (void)data;
  mark_strongest();
  ui_mode_normal();
}

static const menuitem_t menu_hunt_options[] = {
  { MT_CALLBACK,0,"Mark strongest\bIn Spectrum",hunt_mark },
  { MT_ADV_CALLBACK, M_TRACKING,"Follow\nstrongest",menu_marker_modify_acb },
  { MT_CALLBACK,     0,         "Narrow view\n\bAt marker", menu_sigint_zoom_in_cb },
  { MT_CALLBACK,     0,         "Widen view",    menu_sigint_zoom_out_cb },
#ifdef __LISTEN__
  { MT_ADV_CALLBACK, 0,         "Listen",          menu_listen_acb},
#endif
  { MT_CALLBACK,     0,         "Send to\nreceiver",     menu_sigint_handoff_cb},
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};

static void rec_toggle(void);
static void rec_pause(bool paused);

// Persist only the interval index. Default and unknown values mean every sweep.
static const uint8_t rec_rates[] = {0,1,5,30,60};
static unsigned rec_index(void)
{
  unsigned i=(config.dummy >> 16)&7u;
  return i<sizeof rec_rates ? i : 0;
}

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_rec_rate_acb)
{
  (void)item; (void)data;
  unsigned i=rec_index();
  if (b) {
    if (i) plot_printf(b->text,sizeof b->text,"Record interval\bEvery %ds",rec_rates[i]);
    else strcpy(b->text,"Record interval\bEach sweep");
    return;
  }
  if (sigint_rec) {
    drawMessageBox("Recording","Stop recording first",1000);
    return;
  }
  config.dummy=(config.dummy & ~(7u<<16)) | (((i+1)%sizeof rec_rates)<<16);
  config_save();
}

// Automatic logging is a preference. A manual log and a Watch run
// temporarily own the same writer, but never change each other's settings.
enum { LOG_MANUAL, LOG_AUTO, LOG_RUN };
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_evlog_acb)
{
  (void)item;
  bool automatic=data==LOG_AUTO, run=data==LOG_RUN;
  bool on=automatic ? watch_logging() : run ? run_log : manual_log;
  if (b) {
    if (data==LOG_MANUAL && sigint_watch_scanning) {
      strcpy(b->text,"Watch log\bSee Watch");
      return;
    }
    b->icon=on ? BUTTON_ICON_CHECK : BUTTON_ICON_NOCHECK;
    const char *label=automatic?"Log new watches":run?"Log this run":"Manual log";
    if (on && !automatic && !sigint_ev_on)
      plot_printf(b->text,sizeof b->text,"%s\bSD ERROR",label);
    else strcpy(b->text,label);
    return;
  }
  if (automatic) {
    config.dummy ^= WATCH_LOG_OFF;
    config_save();
    return;
  }
  if (run!=sigint_watch_scanning) return;
  if (run) run_log=!run_log;
  else manual_log=!manual_log;
  sync_log();
}
static void menu_sigint_close_cb(int item,uint16_t data);
// WATCH: leave it running and get told when something new shows up.
static const menuitem_t menu_watch_options[] = {
  { MT_KEYPAD,KM_TRIGGER,"Activity cutoff\n\b%s","Cutoff for active checks" },
  { MT_CALLBACK,0,"Reset level\b-80 dBm",watch_default },
  { MT_ADV_CALLBACK,0,"Alarm beep",menu_sigint_alarm_acb },
  { MT_ADV_CALLBACK,LOG_AUTO,MT_CUSTOM_LABEL,menu_sigint_evlog_acb },
  { MT_NONE,         0, NULL, menu_back} // next-> menu_back
};

static void field_open(int item, uint16_t data);
static const menuitem_t menu_sigint_hunt[] = {
  { MT_CALLBACK,2,"Find in range\bPick a signal",field_open },
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,menu_sigint_walk_acb },
  { MT_SUBMENU,0,"Marker tools\bView and listen",menu_hunt_options },
  { MT_NONE,0,NULL,menu_back }
};
static const menuitem_t watch_empty[] = {
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,menu_sigint_watch_scan_acb },
  { MT_CALLBACK,0,"My channels\bAdd or remove",menu_sigint_watchlist_open_cb },
  { MT_NONE,0,NULL,menu_back }
};
static UI_FUNCTION_CALLBACK(open_watch_results)
{
  (void)item;
  (void)data;
  for (int i=0;i<sigint_watch_n;i++)
    if (sigint_watch_scanning || watched[i].checks) { menu_push_submenu(menu_summary); return; }
  menu_push_submenu(watch_empty);
}
static const menuitem_t menu_sigint_watch[] = {
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,menu_sigint_watch_scan_acb },
  { MT_CALLBACK,0,"My channels\bAdd or remove",menu_sigint_watchlist_open_cb },
  { MT_CALLBACK,0,"Watch results",open_watch_results },
  { MT_CALLBACK,1,"Find in range\bPick a reading",field_open },
  { MT_ADV_CALLBACK,LOG_RUN,MT_CUSTOM_LABEL,menu_sigint_evlog_acb },
  { MT_NONE,0,NULL,menu_back }
};

// Receiver status and controls.
enum { INFO_RBW, INFO_ATTEN, INFO_SCAN, INFO_REF, INFO_SPUR, INFO_BATTERY };
extern const char *month[];

static UI_FUNCTION_ADV_CALLBACK(menu_sigint_info_acb)
{
  (void)item;
  if (b) {
    b->icon = BUTTON_ICON_NONE;
    switch (data) {
    case INFO_RBW:
      if (dirty) update_rbw();
      plot_printf(b->text, sizeof b->text, "Resolution%s\b%.1FHz",setting.rbw_x10?"":" Auto", actual_rbw_x10 * 100.0);
      break;
    case INFO_ATTEN:
      plot_printf(b->text, sizeof b->text, "Attenuation\n%s\b%.1fdB", setting.auto_attenuation ? "AUTO" : "", get_attenuation());
      break;
    case INFO_SCAN:
      plot_printf(b->text, sizeof b->text, "Sweep speed\n\b%.3Fs", (float)setting.actual_sweep_time_us / ONE_SECOND_TIME);
      break;
    case INFO_REF:
      plot_printf(b->text, sizeof b->text, "Top %+d%s\n\b%.0F/div", (int)setting.reflevel, unit_string[setting.unit], setting.scale);
      break;
    case INFO_SPUR:
      if (setting.mode==M_LOW)
        plot_printf(b->text,sizeof b->text,"Spur filter\b%s",S_IS_AUTO(setting.spur_removal)?"AUTO":setting.spur_removal==S_OFF?"OFF":"ON");
      else plot_printf(b->text,sizeof b->text,"Mirror filter\b%s",setting.mirror_masking?"ON":"OFF");
      break;
    case INFO_BATTERY: {
      int16_t v = sigint_vbat = adc_vbat_read();
      plot_printf(b->text, sizeof b->text, "Battery\n\b%d %%  %.2f V", battery_pct(), v / 1000.0);
      break;
    }
    }
    return;
  }
  const menuitem_t *page = NULL;
  switch (data) {
  case INFO_RBW:   page = menu_rbw; break;
  case INFO_ATTEN: page = menu_atten; break;
  case INFO_SCAN:  page = menu_sweep_speed; break;
  case INFO_REF:   page = menu_reflevel; break;
  case INFO_SPUR: menu_spur_acb(item,0,NULL); break;
  default: break;
  }
  if (page)
    menu_push_submenu(page);
}

static const menuitem_t menu_sigint_info[] = {
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(INFO_RBW, INFO_BATTERY), MT_CUSTOM_LABEL, menu_sigint_info_acb },
  { MT_TITLE, INFO_BATTERY, MT_CUSTOM_LABEL, menu_sigint_info_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

// One brightness page for day and night: the level tiles set whichever mode is on.
static UI_FUNCTION_ADV_CALLBACK(menu_sigint_light_acb)
{
  if (sigint_night) { menu_sigint_night_level_acb(item, data, b); return; }
  menu_sigint_brightness_acb(item, data, b);
  if (b) {
    char v[8];
    plot_printf(v, sizeof v, "%s", b->text);
    plot_printf(b->text, sizeof b->text, "DAY\n\b%s", v);
  }
}

static const menuitem_t menu_sigint_light[] = {
  { MT_ADV_CALLBACK, 0, "Night mode", menu_sigint_night_acb},
  { MT_ADV_CALLBACK | MT_REPEATS, DATA_STARTS_REPEATS(0, 6), MT_CUSTOM_LABEL, menu_sigint_light_acb },
  { MT_NONE, 0, NULL, menu_back} // next-> menu_back
};

// VIEW: how the screen looks (the old TOOLS > DISPLAY, minus the sweep settings).
// The graph is one mutually exclusive choice, even when paused.
static UI_FUNCTION_ADV_CALLBACK(graph_style)
{
  (void)item;
  static const char *const names[]={"Trace only","Small\nwaterfall","Medium\nwaterfall","Large\nwaterfall","Large meter"};
  if (b) {
    strcpy(b->text,names[data]);
    b->icon=(setting.level_meter?4:setting.waterfall)==data ? BUTTON_ICON_GROUP_CHECKED : BUTTON_ICON_GROUP;
    return;
  }
  setting.level_meter=data==4;
  setting.waterfall=data==4 ? W_OFF : data;
}
static const menuitem_t menu_graph[] = {
  { MT_ADV_CALLBACK | MT_REPEATS,DATA_STARTS_REPEATS(0,5),MT_CUSTOM_LABEL,graph_style },
  { MT_NONE,0,NULL,menu_back }
};
static const menuitem_t menu_sigint_view[] = {
  { MT_SUBMENU,0,"Day / Night\bBrightness",menu_sigint_light },
  { MT_SUBMENU,0,"Graph style\bView options",menu_graph },
  { MT_ADV_CALLBACK,0,"Simple mode",menu_sigint_simple_acb },
  { MT_ADV_CALLBACK,0,"Layout\n\b%s",menu_sigint_portrait_acb },
  { MT_ADV_CALLBACK,0,"Flip screen",menu_flip_acb },
  { MT_ADV_CALLBACK,0,"Auto hide",menu_sigint_hidebar_acb },
  { MT_ADV_CALLBACK,1,"Level line",menu_settings_draw_line_acb },
  { MT_KEYPAD,KM_GRIDLINES,"Grid lines","3 to 20 divisions. 0 sets 10" },
  { MT_CALLBACK,CONFIG_MENUITEM_TOUCH_CAL,"Touch\ncalibration",menu_config_cb },
  { MT_NONE,0,NULL,menu_back }
};

static UI_FUNCTION_ADV_CALLBACK(check_space)
{
  (void)item; (void)data;
  if (b) {
    if (card_space) plot_printf(b->text,sizeof b->text,"Check space\b%d%% free",card_space-1);
    else strcpy(b->text,"Check space");
    return;
  }
  if (field_running()) {
    drawMessageBox("Receiver busy","End the active task first",1300);
    return;
  }
  read_card_space();
  if (!card_space) drawMessageBox("SD card","Cannot read space",1300);
}

static const menuitem_t data_files[];
static const menuitem_t menu_sigint_sd[] = {
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,check_space },
  { MT_CALLBACK,FMT_ACTIVITY_FILE,"Manage CSV files",menu_sdcard_browse_cb },
#ifdef __USE_USB_MSC__
  { MT_CALLBACK,0,"USB file\ntransfer",menu_usb_disk_cb },
#endif
  { MT_ADV_CALLBACK,0,MT_CUSTOM_LABEL,menu_sigint_rec_rate_acb },
  { MT_ADV_CALLBACK,LOG_MANUAL,MT_CUSTOM_LABEL,menu_sigint_evlog_acb },
  { MT_SUBMENU,0,"Data files\bRead only",data_files },
  { MT_NONE,0,NULL,menu_back }
};
static const menuitem_t menu_backup[] = {
  { MT_CALLBACK,FMT_CFG_FILE,"Save backup",menu_sdcard_cb },
  { MT_CALLBACK,FMT_CFG_FILE,"Restore\nbackup",menu_sdcard_browse_cb },
  { MT_NONE,0,NULL,menu_back }
};

static const menuitem_t menu_sigint_expert[] = {
  { MT_SUBMENU,  0, "Self test",menu_selftest_confirm},
#ifdef __CALIBRATE__
  { MT_CALLBACK, CONFIG_MENUITEM_CALIBRATE, "Level calibration", menu_config_cb},
#endif
  { MT_SUBMENU,  0, "Level\ncorrection", menu_actual_power},
#ifdef TINYSA4
  { MT_KEYPAD, KM_FREQ_CORR, "Freq correction", "Enter ppb correction"},
#endif
#ifdef __ULTRA__
  { MT_ADV_CALLBACK, 0, "Ultra mode",  menu_ultra_acb},
#endif
  { MT_TITLE,0,"Warning\nChanges affect readings",NULL },
  { MT_NONE,     0, NULL, menu_back} // next-> menu_back
};

static UI_FUNCTION_CALLBACK(menu_sigint_close_cb)
{
  (void)item;
  // Resume from the task conflict prompt must return to the Watch meters.
  if (data && sigint_watch_scanning) {
    menu_current_level=0;
    selection=-1;
    sigint_bands_from_bar=false;
    menu_push_submenu(menu_sigint_watch);
    return;
  }
  ui_mode_normal();
}

static const menuitem_t data_files[] = {
  { MT_CALLBACK,FMT_RECORDINGS,"Recordings",menu_sdcard_browse_cb },
  { MT_CALLBACK,FMT_ACTIVITY_FILE,"All CSV files\bCard root",menu_sdcard_browse_cb },
  { MT_CALLBACK,FMT_LOG_FILE,"Activity logs",menu_sdcard_browse_cb },
  { MT_NONE,0,NULL,menu_back }
};
static void sigint_bar_hide(bool hide);
static bool manual_hide;
static UI_FUNCTION_CALLBACK(hide_controls)
{
  (void)item; (void)data;
  ui_mode_normal();
  manual_hide=true;
  sigint_bar_hide(true);
}
static UI_FUNCTION_ADV_CALLBACK(spectrum_hold)
{
  (void)item; (void)data;
  bool held=setting.average[0]==AV_MAX_HOLD;
  if (b) {
    b->icon=held?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK;
    return;
  }
  set_average(0,held?AV_OFF:AV_MAX_HOLD);
  redraw_request |= REDRAW_AREA | REDRAW_CAL_STATUS;
  ui_mode_normal();
}
static const menuitem_t menu_tools[] = {
  { MT_ADV_CALLBACK,0,"Keep peaks",spectrum_hold },
  { MT_CALLBACK,0,"Hide controls",hide_controls },
  { MT_CALLBACK,1,"Lock touch\bJog unlocks",menu_lock_display_cb },
  { MT_CALLBACK,FMT_RECORDINGS,"Recordings",menu_sdcard_browse_cb },
  { MT_NONE,0,NULL,menu_back }
};
#define SIGINT_OPEN_SPECTRUM 16u
static UI_FUNCTION_ADV_CALLBACK(menu_start_page)
{
  (void)item; (void)data;
  if (b) {
    b->icon=(config.dummy & SIGINT_OPEN_SPECTRUM)?BUTTON_ICON_CHECK:BUTTON_ICON_NOCHECK;
    return;
  }
  config.dummy^=SIGINT_OPEN_SPECTRUM;
  config_save();
}
static const menuitem_t menu_sigint_setup[] = {
  { MT_SUBMENU,0,"Date and time\bUTC",menu_date_time },
  { MT_ADV_CALLBACK,0,"Boot to\nSpectrum",menu_start_page },
  { MT_SUBMENU,0,"Backup and\nrecovery",menu_backup },
#ifdef __SD_FIRMWARE_UPDATE__
  { MT_CALLBACK,FMT_BIN_FILE,"Firmware\nupdate",menu_sdcard_browse_cb },
#endif
  { MT_CALLBACK,CONFIG_MENUITEM_VERSION,"About device",menu_config_cb },
  { MT_NONE,0,NULL,menu_back }
};
static const menuitem_t menu_device[] = {
  { MT_SUBMENU,0,"Display\bDay / Night",menu_sigint_view },
  { MT_SUBMENU,0,"Receiver Info\bSweep controls",menu_sigint_info },
  { MT_SUBMENU,0,"Watch & alerts\bCutoff and log",menu_watch_options },
  { MT_SUBMENU,0,"Storage\bSD and USB",menu_sigint_sd },
  { MT_SUBMENU,0,"Device\bUTC and boot",menu_sigint_setup },
  { MT_SUBMENU,0,"RF calibration\bTest and adjust",menu_sigint_expert },
  { MT_NONE,0,NULL,menu_back }
};

static const menuitem_t menu_custom[] = {
  { MT_KEYPAD, KM_START,"Start frequency\n\b%s",NULL },
  { MT_KEYPAD, KM_STOP,"Stop frequency\n\b%s",NULL },
  { MT_CALLBACK, 9,"Choose duration\n\bHow long?",field_open },
  { MT_NONE,0,NULL,menu_back }
};
static const menuitem_t menu_top[] = {
  { MT_CALLBACK,0,"Survey",field_open },
  { MT_SUBMENU,0,"Watch",menu_sigint_watch },
  { MT_SUBMENU,0,"Hunt",menu_sigint_hunt },
  { MT_CALLBACK,3,"Compare",field_open },
  { MT_CALLBACK,0,"Spectrum",menu_sigint_close_cb },
  { MT_SUBMENU,0,"Settings",menu_device },
  { MT_NONE,0,NULL,NULL }
};
static bool field_shelved, field_return;
static void field_reading_back(void);
static bool field_menu_back(void);
static const char *field_running(void)
{
  if (field_shelved) return "Survey paused";
  if (sigint_rec) return "Recording";
  if (sigint_watch_scanning) return sigint_ev_enabled && !sigint_ev_on?"SD ERROR":"Watching";
  if (sigint_walk_active() || sigint_hunt_tone) return "Hunt";
  if (setting.listen) return "Audio";
  if (sigint_ev_enabled) return "Activity log";
  if (sigint_alarm_enabled) return "Alarm on";
  return NULL;
}
#else
static const menuitem_t menu_top[] = {
  { MT_ADV_CALLBACK,0,             "PAUSE",    menu_pause_acb},
  { MT_SUBMENU,  0, "PRESET",       menu_load_preset},
  { MT_SUBMENU,  0, "FREQUENCY",    menu_stimulus},
  { MT_SUBMENU,  0, "LEVEL",        menu_level},
  { MT_SUBMENU,  0, "TRACE",        menu_traces},
  { MT_SUBMENU,  0, "DISPLAY",      menu_display},
  { MT_SUBMENU,  0, "MARKER",       menu_marker},
  { MT_SUBMENU,  0, "MEASURE",      menu_measure},
#ifdef __USE_SD_CARD__
  { MT_SUBMENU,  0, "STORAGE",      menu_storage},
#endif
  { MT_SUBMENU,  0, "CONFIG",       menu_config},
  { MT_SUBMENU,  0, "MODE",         menu_mode},
  { MT_NONE,     0, NULL, NULL } // sentinel,
 // MENUITEM_CLOSE,
};
#endif

// ===[MENU DEFINITION END]======================================================

#define ACTIVE_COLOR RGBHEX(0x007FFF)

static void menu_item_modify_attribute(                     // To modify menu buttons with keypad modes
    const menuitem_t *menu, int item, ui_button_t *button)
{
#ifndef __SIGINT_NO_LAB__
  if (menu == menu_display) {
    if (item == 5)
      button->icon = setting.sweep_time_us != 0 ? BUTTON_ICON_CHECK_MANUAL : BUTTON_ICON_CHECK_AUTO;
//  } else if (menu == menu_sweep_speed) {
//    if (item == 3)
//    button->icon = setting.fast_speedup != 0 ? BUTTON_ICON_CHECK_MANUAL : BUTTON_ICON_CHECK_AUTO;
  } else
#endif
  if (menu == menu_reflevel) {
    if (item == 1)
      button->icon = setting.auto_reflevel ? BUTTON_ICON_GROUP: BUTTON_ICON_GROUP_CHECKED;
  } else if (menu == menu_atten) {
    if (item == 1)
      button->icon = setting.auto_attenuation ? BUTTON_ICON_GROUP: BUTTON_ICON_GROUP_CHECKED;
  }
}

static void fetch_numeric_target(uint8_t mode)
{
  char *out_format = "%.3QHz";
  switch (mode) {
  case KM_START:
    uistat.freq_value = get_sweep_frequency(ST_START) + (setting.frequency_offset - FREQUENCY_SHIFT);
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_STOP:
    uistat.freq_value = get_sweep_frequency(ST_STOP) + (setting.frequency_offset - FREQUENCY_SHIFT);
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_CENTER:
    uistat.freq_value = get_sweep_frequency(ST_CENTER) + (setting.frequency_offset - FREQUENCY_SHIFT);
#ifdef TINYSA4
    if (MODE_OUTPUT(setting.mode)) {
      if (uistat.freq_value > 990000000UL)
        out_format = "%.9QHz";
      else if (uistat.freq_value > 990000UL)
        out_format = "%.6Q";
    } else
      if (uistat.freq_value >= 1e9)
        out_format = "%.6Q";

#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_SPAN:
    uistat.freq_value = get_sweep_frequency(ST_SPAN);
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_CW:
    uistat.freq_value = get_sweep_frequency(ST_CW) + (setting.frequency_offset - FREQUENCY_SHIFT);
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_SCALE:
  case KM_LINEAR_SCALE:
    uistat.value = setting.scale;
    plot_printf(uistat.text, sizeof uistat.text, "%f/", uistat.value);
    break;
  case KM_REFLEVEL:
    uistat.value = setting.reflevel;
    plot_printf(uistat.text, sizeof uistat.text, "%.3F", uistat.value);
    break;
  case KM_ATTENUATION:
    uistat.value = get_attenuation();
    plot_printf(uistat.text, sizeof uistat.text, "%ddB", ((int32_t)uistat.value));
     break;
  case KM_ACTUALPOWER:
    uistat.value = get_level_offset();
    plot_printf(uistat.text, sizeof uistat.text, "%ddB", ((int32_t)uistat.value));
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_IF:
    uistat.freq_value = setting.frequency_IF;
    if (!setting.auto_IF)
      plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    else
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");
    break;
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
  case KM_IF2:
    uistat.freq_value = config.frequency_IF2;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_R:
    uistat.value = setting.R;
    if (setting.R)
      plot_printf(uistat.text, sizeof uistat.text, "%d", setting.R);
    else
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");
    break;
  case KM_MOD:
    if (local_modulo)
      plot_printf(uistat.text, sizeof uistat.text, "%d", local_modulo);
    else
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");
   break;
  case KM_CP:
    uistat.value = ADF4351_get_CP();
    plot_printf(uistat.text, sizeof uistat.text, "%d",  ((int32_t)uistat.value));
    break;
#endif
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_SAMPLETIME:
    uistat.value = setting.step_delay;
    if (uistat.value)
      plot_printf(uistat.text, sizeof uistat.text, "%dus", ((int32_t)uistat.value));
    else
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_FAST_SPEEDUP:
    uistat.value = setting.fast_speedup;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
  case KM_FASTER_SPEEDUP:
    uistat.value = setting.faster_speedup;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
#endif
  case KM_REPEAT:
    uistat.value = setting.repeat;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_LOWOUTLEVEL:
    uistat.value = get_level();           // compensation for dB offset during low output mode
    float end_level =  ((int32_t)uistat.value)+setting.level_sweep;
    if (end_level < level_min())
      end_level = level_min();
    if (end_level > level_max())
      end_level = level_max();
    uistat.value += setting.external_gain;
    end_level += setting.external_gain;
    char *u = "m";
    float el = end_level;
    if (setting.dBuV) {
      u = "uV";
      uistat.value += 107;
      el += 107;
    }
    if (setting.level_sweep != 0)
      plot_printf(uistat.text, sizeof uistat.text, "%.1f to %.1fdBm", uistat.value, el);
    else
#ifdef TINYSA4
      plot_printf(uistat.text, sizeof uistat.text, "%+.1fdB%s %s", uistat.value, u, (setting.disable_correction?"Uncorrected":""));
#else
      plot_printf(uistat.text, sizeof uistat.text, "%+.1fdB%s", uistat.value, u);
#endif
    break;
  case KM_HIGHOUTLEVEL:
    uistat.value = get_level();           // compensation for dB offset during low output mode
    uistat.value += setting.external_gain;
    char *unit = "m";
    if (setting.dBuV) {
      unit = "uV";
      uistat.value += 107;
    }
    plot_printf(uistat.text, sizeof uistat.text, "%+.1fdB%s", uistat.value, unit);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_DECAY:
    uistat.value = setting.decay;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
#endif
#ifdef __QUASI_PEAK__
  case KM_ATTACK:
    uistat.value = setting.attack;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
#endif
#ifdef __ULTRA__
#ifndef __SIGINT_NO_LAB__
  case KM_ULTRA_START:
    uistat.freq_value = config.ultra_start;
    if (config.ultra_start == ULTRA_AUTO)
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");
    else
      plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value );
    break;
  case KM_HARM_START:
    uistat.freq_value = config.harmonic_start;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz",(config.harmonic_start?config.harmonic_start:ULTRA_MAX_FREQ) );
    break;
  case KM_DIRECT_START:
    uistat.freq_value = config.direct_start;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
  case KM_DIRECT_STOP:
    uistat.freq_value = config.direct_stop;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
  case KM_OVERCLOCK:
    uistat.freq_value = config.overclock;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
#endif
#endif
#ifdef __LIMITS__
#ifndef __SIGINT_NO_LAB__
  case KM_LIMIT_FREQ:
    uistat.freq_value = setting.limits[current_trace][active_limit].frequency;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
  case KM_LIMIT_LEVEL:
    uistat.value = value(setting.limits[current_trace][active_limit].level);
    plot_printf(uistat.text, sizeof uistat.text, "%.1f", uistat.value);
    break;
#endif
#endif
#ifdef __BANDS__
#ifndef __SIGINT_NO_LAB__
  case KM_BAND_START:
    uistat.freq_value = setting.bands[active_band].start + (setting.frequency_offset - FREQUENCY_SHIFT);;
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_BAND_END:
    uistat.freq_value = setting.bands[active_band].end + (setting.frequency_offset - FREQUENCY_SHIFT);;
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_BAND_CENTER:
    uistat.freq_value = (setting.bands[active_band].end + setting.bands[active_band].start)/2 + (setting.frequency_offset - FREQUENCY_SHIFT);
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_BAND_SPAN:
    uistat.freq_value = setting.bands[active_band].end - setting.bands[active_band].start;
#ifdef TINYSA4
    if (uistat.freq_value > 990000000UL)
      out_format = "%.6Q";
#endif
    plot_printf(uistat.text, sizeof uistat.text, out_format, uistat.freq_value);
    break;
  case KM_BAND_LEVEL:
    uistat.value = value(setting.bands[active_band].level);
    plot_printf(uistat.text, sizeof uistat.text, "%.1f", uistat.value);
    break;
  case KM_BAND_NAME:
    plot_printf(uistat.text, sizeof uistat.text, "%s", setting.bands[active_band].name);
    break;
#endif
  case KM_PRESET_NAME:
    plot_printf(uistat.text, sizeof uistat.text, "%s", setting.preset_name);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_NOISE:
    uistat.value = setting.noise;
    plot_printf(uistat.text, sizeof uistat.text, "%d", ((int32_t)uistat.value));
    break;
#endif
#ifdef TINYSA4
  case KM_FREQ_CORR:
    if (config.setting_frequency_30mhz >= 3000000000ULL)
      uistat.value = (config.setting_frequency_30mhz - 3000000000ULL)/3;
    else
      uistat.value = - ((int)(3000000000ULL - config.setting_frequency_30mhz))/3;

    plot_printf(uistat.text, sizeof uistat.text, "%d", (int32_t)uistat.value);
    break;
#else
  case KM_10MHZ:
    uistat.freq_value = config.setting_frequency_10mhz;
    plot_printf(uistat.text, sizeof uistat.text, "%3.6fMHz", uistat.freq_value);
    break;
#endif
  case KM_EXT_GAIN:
    uistat.value = setting.external_gain;
    plot_printf(uistat.text, sizeof uistat.text, "%.1fdB", uistat.value);
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_LEVELSWEEP:
    uistat.value = setting.level_sweep;
    plot_printf(uistat.text, sizeof uistat.text, "%.1fdB", uistat.value);
    break;
#endif
  case KM_SWEEP_TIME:
//    if (setting.sweep_time_us < calc_min_sweep_time_us())
//      uistat.value = calc_min_sweep_time_us();
//    else
      uistat.value = setting.sweep_time_us;
    uistat.value /= (float)ONE_SECOND_TIME;
    plot_printf(uistat.text, sizeof uistat.text, "%.3Fs", uistat.value);
    break;
  case KM_TRIGGER:
    uistat.value = value(setting.trigger_level);
    char *format;
    if (UNIT_IS_LINEAR(setting.unit))
      format = "%.3F%s"; // 5 characters incl u, m, etc...
    else
      format = "%.1f%s";
    plot_printf(uistat.text, sizeof uistat.text, format, uistat.value,unit_string[setting.unit]);
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_TRIGGER_GRID:
    uistat.value =  ((float)setting.trigger_grid) / CH_CFG_ST_FREQUENCY; // ((float)ST2US(setting.trigger_grid))/1000000.0;
    plot_printf(uistat.text, sizeof uistat.text, "%.3F", uistat.value);
    break;
#endif

#ifdef __SIGINT__
  case KM_WATCH:
    uistat.freq_value=0;
    uistat.text[0]=0;
    break;
#endif
  case KM_MARKER:
    if (active_marker >=0) {
      uistat.freq_value = markers[active_marker].frequency;
      plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    }
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_MODULATION:
    if (active_marker >=0) {
      uistat.value = setting.modulation_frequency;
      plot_printf(uistat.text, sizeof uistat.text, "%8.4FHz", uistat.value);
    }
    break;
#ifdef TINYSA4
  case KM_DEVIATION:
    uistat.freq_value = setting.modulation_deviation_div100 * 100;
    plot_printf(uistat.text, sizeof uistat.text, "%.3QHz", uistat.freq_value);
    break;
  case KM_DEPTH:
    uistat.value = setting.modulation_depth_x100;
    plot_printf(uistat.text, sizeof uistat.text, "%3d", (int)uistat.value);
    break;
#endif
#endif
#ifdef __BURST__
  case KM_BURST_PERIOD:
    uistat.value = setting.burst_period;
    plot_printf(uistat.text, sizeof uistat.text, "%.3Fs", uistat.value);
    break;
  case KM_BURST_ON:
    uistat.value = setting.burst_on_time;
    plot_printf(uistat.text, sizeof uistat.text, "%.3Fs", uistat.value);
    break;
  case KM_BURST_COUNT:
    uistat.value = setting.burst_count;
    if (setting.burst_count)
      plot_printf(uistat.text, sizeof uistat.text, "%d", setting.burst_count);
    else
      plot_printf(uistat.text, sizeof uistat.text, "CONTINUOUS");
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_VAR:
    uistat.freq_value = setting.frequency_var;
    if ( setting.frequency_var)
      plot_printf(uistat.text, sizeof uistat.text, "%.4QHz", setting.frequency_var);
    else
      plot_printf(uistat.text, sizeof uistat.text, "AUTO");

    break;
#endif
#ifdef __NOISE_FIGURE__
  case KM_NF:
    uistat.value = config.noise_figure;
    plot_printf(uistat.text, sizeof uistat.text, "%.1fdB", uistat.value);
    break;
#endif
#ifdef __USE_RTC__
#ifndef __SIGINT_NO_LAB__
  case KM_INTERVAL:
  {
    uint32_t interv = setting.interval;
    plot_printf(uistat.text, sizeof uistat.text, "%02d:%02d:%02d",
      interv / (60*60),
      (interv / 60) % 60,
      interv % 60);
  }
  break;
#endif
  case KM_RTC_TIME:
  {
    uint32_t tr = rtc_get_tr_bin(); // TR read first
    plot_printf(uistat.text, sizeof uistat.text, "%02d:%02d:%02d",
      RTC_TR_HOUR(tr),
      RTC_TR_MIN(tr),
      RTC_TR_SEC(tr));
  }
  break;
  case KM_RTC_DATE:
  {
    uint32_t dr = rtc_get_dr_bin(); // DR read second
    plot_printf(uistat.text, sizeof uistat.text, "20%02d/%02d/%02d",
      RTC_DR_YEAR(dr),
      RTC_DR_MONTH(dr),
      RTC_DR_DAY(dr));
  }
    break;
#endif
  }
}

void
set_numeric_value(void)
{
#ifdef __SIGINT_NO_LAB__
  if (pending_number) {
    pending_number=false;
    return;
  }
#endif
  switch (keypad_mode) {
  case KM_START:
    set_sweep_frequency(ST_START, uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT));
    break;
  case KM_STOP:
    set_sweep_frequency(ST_STOP, (freq_t)(uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT)));
    break;
  case KM_CENTER:
    set_sweep_frequency(ST_CENTER, uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT));
    break;
  case KM_SPAN:
    setting.modulation = MO_NONE;
    set_sweep_frequency(ST_SPAN, uistat.freq_value);
    break;
  case KM_CW:
    set_sweep_frequency(ST_CW, uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT));
    break;
  case KM_LINEAR_SCALE:
  case KM_SCALE:
    user_set_scale(uistat.value);
    break;
  case KM_REFLEVEL:
    user_set_reflevel(uistat.value);
    break;
  case KM_ATTENUATION:
    setting.auto_attenuation = false;
    set_attenuation(uistat.value);
    break;
  case KM_ACTUALPOWER:
    set_actual_power(uistat.value);
    config_save();
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_IF:
    set_IF(uistat.freq_value);
//    config_save();
    break;
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
  case KM_IF2:
    set_IF2(uistat.freq_value);
//    config_save();
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_R:
    set_R(uistat.value);
//    config_save();
    break;
  case KM_MOD:
    set_modulo(uistat.value);
    break;
  case KM_CP:
    ADF4351_CP((int)uistat.value);
//    config_save();
    break;
#endif
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_SAMPLETIME:
    set_step_delay(uistat.value);
    break;
  case KM_OFFSET_DELAY:
    set_offset_delay(uistat.value);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_FAST_SPEEDUP:
    set_fast_speedup(uistat.value);
    break;
  case KM_FASTER_SPEEDUP:
    set_faster_speedup(uistat.value);
    break;
#endif
  case KM_REPEAT:
    set_repeat(uistat.value);
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_LOWOUTLEVEL:
    if (setting.dBuV)
      uistat.value -= 107;
    set_level(uistat.value - setting.external_gain);
    break;
  case KM_HIGHOUTLEVEL:
    if (setting.dBuV)
      uistat.value -= 107;
    set_level(uistat.value - setting.external_gain);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_DECAY:
    set_decay(uistat.value);
    break;
#endif
#ifdef __QUASI_PEAK__
  case KM_ATTACK:
    set_attack(uistat.value);
    break;
#endif
#ifdef __ULTRA__
#ifndef __SIGINT_NO_LAB__
  case KM_ULTRA_START:
    config.ultra_start = uistat.freq_value;
    reset_settings(setting.mode);
//    config_save(); // TODO not now
    //ultra_start = config.ultra_start;
    break;
  case KM_HARM_START:
    config.harmonic_start = uistat.freq_value;
    config_save();
    set_freq_boundaries();
    break;
  case KM_DIRECT_START:
    config.direct_start = uistat.freq_value;
    config_save();
    break;
  case KM_DIRECT_STOP:
    config.direct_stop = uistat.freq_value;
    config_save();
    break;
  case KM_OVERCLOCK:
    config.overclock = uistat.freq_value;
    config_save();
    break;
#endif
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
  case KM_EXP_AVER:
    setting.exp_aver = uistat.value;
    dirty = true;
#endif
#endif
  case KM_LEVEL:
    break;
#ifdef __LIMITS__
#ifndef __SIGINT_NO_LAB__
  case KM_LIMIT_FREQ:
    setting.limits[current_trace][active_limit].frequency = uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT);
    dirty = true;
    limits_update();
    break;
  case KM_LIMIT_LEVEL:
    setting.limits[current_trace][active_limit].level = to_dBm(uistat.value);
    dirty = true;
    limits_update();
    break;
#endif
#endif
#ifdef __BANDS__
#ifndef __SIGINT_NO_LAB__
  case KM_BAND_START:
    setting.bands[active_band].start = uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT);
    if (setting.bands[active_band].end < setting.bands[active_band].start)
      setting.bands[active_band].end = setting.bands[active_band].start;
    update_frequencies();
    dirty = true;
    update_grid();
//    BANDs_update();
    break;
  case KM_BAND_END:
    setting.bands[active_band].end = uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT);
    if (setting.bands[active_band].start > setting.bands[active_band].end)
      setting.bands[active_band].start = setting.bands[active_band].end;
    update_frequencies();
    dirty = true;
    update_grid();
//    BANDs_update();
    break;
  case KM_BAND_CENTER:
  case KM_BAND_SPAN:
  {
    band_t *b = &setting.bands[active_band];
    freq_t center = (b->end + b->start)/2;
    freq_t span = b->end - b->start;            // START and STOP keep start <= end
    if (keypad_mode == KM_BAND_CENTER)
      center = uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT);
    else
      span = uistat.freq_value;
    b->start = center > span/2 ? center - span/2 : 0;   // unsigned, a new band (0..0) with a span went "below 0 Hz"
    b->end = b->start + span;
    update_frequencies();
    dirty = true;
    update_grid();
  }
    break;
  case KM_BAND_LEVEL:
    setting.bands[active_band].level = to_dBm(uistat.value);
    update_frequencies();
    dirty = true;
    update_grid();
//    BANDs_update();
    break;
  case KM_BAND_NAME:
    plot_printf(setting.bands[active_band].name, sizeof setting.bands[active_band].name, "%s", kp_buf);
    dirty = true;
//    BANDs_update();
    break;
#endif
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_NOISE:
    set_noise(uistat.value);
    break;
#endif
#ifdef TINYSA4
  case KM_FREQ_CORR:
    if (uistat.value < -100000 || uistat.value > 100000 || (int)uistat.value!=uistat.value)
      drawMessageBox("Invalid ppb","Use whole ppb, +/-100000",1800);
    else set_freq_corr(uistat.value);
    break;
#else
  case KM_10MHZ:
    set_10mhz(uistat.freq_value);
    break;
#endif
  case KM_EXT_GAIN:
    set_external_gain(uistat.value);
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_LEVELSWEEP:
    setting.modulation = MO_NONE;
    set_level_sweep(uistat.value);
    break;
#endif
  case KM_SWEEP_TIME:
    set_sweep_time_us(uistat.value*ONE_SECOND_TIME);
    update_grid();
    break;
  case KM_TRIGGER:
//    if (setting.trigger == T_AUTO)
//      set_trigger(T_NORMAL);
#ifdef __SIGINT__
    if (sigint_watch_scanning) {
      drawMessageBox("Watch","Stop scan to change level",1600);
      break;
    }
#endif
    set_trigger_level(to_dBm(uistat.value));
    completed = true;
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_TRIGGER_GRID:
    setting.trigger_grid = (uistat.value + 0.5/(float)CH_CFG_ST_FREQUENCY)* CH_CFG_ST_FREQUENCY; // US2ST(uistat.value*1000000.0) ;
    completed = true;
    break;
#endif
  case KM_GRIDLINES:
    set_gridlines(uistat.value);
    break;
#ifdef __SIGINT__
  case KM_WATCH:
    watch_add(uistat.freq_value);
    break;
#endif
  case KM_MARKER:
    set_marker_frequency(active_marker, uistat.freq_value - (setting.frequency_offset - FREQUENCY_SHIFT));
    break;
  case KM_MARKER_TIME:
    set_marker_time(active_marker, uistat.value);
    break;
#ifndef __SIGINT_NO_LAB__
  case KM_MODULATION:
    set_modulation_frequency(uistat.value);
    break;
#endif
#ifdef TINYSA4
#ifndef __SIGINT_NO_LAB__
  case KM_COR_AM:
    config.cor_am = -(int)uistat.value;
    config_save();
    dirty = true;
    break;
  case KM_COR_WFM:
    config.cor_wfm = -(int)uistat.value;
    config_save();
    dirty = true;
    break;
  case KM_COR_NFM:
    config.cor_nfm = -(int)uistat.value;
    config_save();
    dirty = true;
    break;
  case KM_DEVIATION:
    set_deviation((int)uistat.freq_value);
    break;
  case KM_DEPTH:
    set_depth((int)uistat.value);
    break;
#endif
#ifdef __BURST__
  case KM_BURST_PERIOD:
    set_burst_period(uistat.value);
    break;
  case KM_BURST_ON:
    set_burst_on_time(uistat.value);
    break;
  case KM_BURST_COUNT:
    set_burst_count((int)uistat.value);
    break;
#endif
  case KM_PRESET_NAME:
    plot_printf(setting.preset_name, sizeof setting.preset_name, "%s", kp_buf);
    break;
#endif
#ifndef __SIGINT_NO_LAB__
  case KM_VAR:
    setting.frequency_var = uistat.freq_value;
    break;
#endif
#ifdef __NOISE_FIGURE__
  case KM_NF:
    config.noise_figure = uistat.value;
    config_save();
    dirty = true;
    break;
#endif
#ifdef __USE_RTC__
#ifndef __SIGINT_NO_LAB__
  case KM_INTERVAL:
  {
    int i=0;
    for (; i < 6 && kp_buf[i]!=0; i++) kp_buf[i]-= '0';
    for (; i < 6                ; i++) kp_buf[i] =   0;
    setting.interval = (60*60)*(kp_buf[0]*10+kp_buf[1]) + 60*(kp_buf[2]*10+kp_buf[3]) + (kp_buf[4]*10+kp_buf[5]);
//    set_autosave();
  }
    break;
#endif
  case KM_RTC_DATE:
  case KM_RTC_TIME:
    {
      int i = 0;
      uint32_t  dt_buf[2];
      dt_buf[0] = rtc_get_tr_bcd(); // TR should be read first for sync
      dt_buf[1] = rtc_get_dr_bcd(); // DR should be read second
      //            0    1   2       4      5     6
      // time[] ={sec, min, hr, 0, day, month, year, 0}
      uint8_t   *time = (uint8_t*)dt_buf;
      for (; i < 6 && kp_buf[i]!=0; i++) kp_buf[i]-= '0';
      for (; i < 6                ; i++) kp_buf[i] =   0;
      for (i = 0; i < 3; i++) kp_buf[i] = (kp_buf[2*i]<<4) | kp_buf[2*i+1]; // BCD format
      if (keypad_mode == KM_RTC_DATE) {
        // Month limit 1 - 12 (in BCD)
             if (kp_buf[1] <    1) kp_buf[1] =    1;
        else if (kp_buf[1] > 0x12) kp_buf[1] = 0x12;
        // Day limit (depend from month):
        uint8_t day_max = 28 + ((0b11101100000000000010111110111011001100>>(kp_buf[1]<<1))&3);
        day_max = ((day_max/10)<<4)|(day_max%10); // to BCD
             if (kp_buf[2] <  1)      kp_buf[2] = 1;
        else if (kp_buf[2] > day_max) kp_buf[2] = day_max;
        time[6] = kp_buf[0]; // year
        time[5] = kp_buf[1]; // month
        time[4] = kp_buf[2]; // day
      }
      else {
        // Hour limit 0 - 23, min limit 0 - 59, sec limit 0 - 59 (in BCD)
        if (kp_buf[0] > 0x23) kp_buf[0] = 0x23;
        if (kp_buf[1] > 0x59) kp_buf[1] = 0x59;
        if (kp_buf[2] > 0x59) kp_buf[2] = 0x59;
        time[2] = kp_buf[0]; // hour
        time[1] = kp_buf[1]; // min
        time[0] = kp_buf[2]; // sec
      }
      rtc_set_time(dt_buf[1], dt_buf[0]);
    }
    break;
#endif

  }
}

void
menu_move_top(void)
{
  while (menu_current_level > 0)
    menu_move_back(false);
}


// -------------------------- CAL STATUS ---------------------------------------------
const char * const dBText[] = { "1dB/", "2dB/", "5dB/", "10dB/", "20dB/"};
const int refMHz[] = { 30, 15, 10, 4, 3, 2, 1 };

float my_round(float v)
{
  float m = 1;
  int sign = 1;
  if (v < 0) {
    sign = -1;
    v = -v;
  }
  while (v < 100) {
    v = v * 10;
    m = m / 10;
  }
  while (v > 1000) {
    v = v / 10;
    m = m * 10;
  }
  v = (int)(v+0.5);
  v = v * m;
  if (sign == -1) {
    v = -v;
  }
  return v;
}
const char * const unit_string[MAX_UNIT_TYPE*2] = { "dBm", "dBmV", "dB"S_MICRO"V", "RAW", "Vrms", "Vpp", "W", "dBV",
                                                    "dB",  "dB",   "dB",           "RAW", "Vrms", "Vpp", "W", "dB" }; // unit + MAX_UNIT_TYPE is delta unit

//static const float scale_value[]={50000, 20000, 10000, 5000, 2000, 1000, 500, 200, 100, 50, 20,10,5,2,1,0.5,0.2,0.1,0.05,0.02,0.01,0.005,0.002, 0.001,0.0005,0.0002, 0.0001};
//static const char * const scale_vtext[]= {"50000", "20000", "10000", "5000", "2000", "1000", "500", "200", "100", "50", "20","10","5","2","1","0.5","0.2","0.1","0.05","0.02","0.01", "0.005","0.002","0.001", "0.0005","0.0002","0.0001"};

// Quick menu
#define MAX_QUICK_MENU  20
#define MAX_ITEM_SPACE   2
static uint16_t    quick_menu_y[MAX_QUICK_MENU];
static menuitem_t  *quick_menu[MAX_QUICK_MENU];
static uint8_t max_quick_menu = 0;
static uint8_t item_space = 0; //

int invoke_quick_menu(int y)
{
  int i;
  for (i = 0; i < max_quick_menu;i++) {
    if (y < quick_menu_y[i]) {
      if ((uint32_t)quick_menu[i] < KM_NONE) {
        ui_mode_keypad((int)quick_menu[i]);
      } else {
        selection = -1;
        menu_current_level = 0;
        menu_push_submenu(quick_menu[i]);
      }
      return TRUE;
    }
  }
  return FALSE;
}
#define YSTEP   8

int add_quick_menu(int y, menuitem_t *menu)
{
  y += YSTEP*item_space/2 + YSTEP;
  if (max_quick_menu<MAX_QUICK_MENU-1) {
    quick_menu_y[max_quick_menu] = y;
    quick_menu[max_quick_menu++] = menu;
  }
  return y;
}

const char *month[] = { "Jan", "Feb", "Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };

void draw_cal_status(void)
{
  if (UI_OFF) return;
#ifdef __SIGINT__
  if (isFullScreenMode()) return;       // tile menu on screen
  // No left info column in Radio Recce SA (its details are on the INFO page). Keep the
  // calculations the column used to do: draw_frequencies() needs the sweep time.
  if (!MODE_OUTPUT(setting.mode)) {
    if (dirty) {
      update_rbw();
      calculate_step_delay();
      setting.actual_sweep_time_us = calc_min_sweep_time_us();
    }
    redraw_request |= REDRAW_BATTERY;
  }
  return;
#endif
#define BLEN    7
  char buf[BLEN+1];
  buf[6]=0;
  int x = 0;
  int y = OFFSETY;
  unsigned int color;
  const bool rounding = !UNIT_IS_LINEAR(setting.unit);
  const char * const unit = unit_string[setting.unit];
redraw_cal_status:
  buf[6]=0;
  x = 0;
  y = OFFSETY;
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_fill(0, 0, OFFSETX, SCREEN_BOTTOM);
  max_quick_menu = 0;
  if (MODE_OUTPUT(setting.mode)) {     // No cal status during output
#ifdef TINYSA4
    if (level_error) {
      ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
      ili9341_drawstring("LEVEL\nERROR", 0 , 80);
    }
    if (depth_error) {
      ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
      ili9341_drawstring("DEPTH\nERROR", 0 , 140);
    }
#endif
    return;
  }
  redraw_request |= REDRAW_BATTERY;    // the fill erased it, while paused no completed sweep redraws it

    //  if (current_menu_is_form() && !in_selftest)
//    return;

//ili9341_set_background(LCD_BG_COLOR);

  float yMax = setting.reflevel;

  if (level_is_calibrated())
    color = setting.auto_reflevel ? LCD_FG_COLOR : LCD_BRIGHT_COLOR_GREEN;
  else
    color = LCD_BRIGHT_COLOR_RED;
  ili9341_set_foreground(color);
  // Ref level
  if (rounding)
    lcd_printf(x, y, "%+4d", (int)yMax);
  else
    lcd_printf(x, y, "%+4.3F", (yMax/setting.unit_scale));
  y = add_quick_menu(y, (menuitem_t *)menu_reflevel);

  // Unit
#if 0
  color = LCD_FG_COLOR;
  ili9341_set_foreground(color);
  if (setting.auto_reflevel){
    y += YSTEP + YSTEP/2 ;
    ili9341_drawstring("AUTO", x, y);
  }
#endif
  lcd_printf(x, y, "%c%s", unit_scale_text[setting.unit_scale_index], unit);
  y = add_quick_menu(y, (menuitem_t *)menu_unit);

  // Scale
  ili9341_set_foreground(LCD_FG_COLOR);
#if 0
  unsigned int i = 0;
  while (i < ARRAY_COUNT(scale_value)) {
    float t = (setting.scale/setting.unit_scale) / scale_value[i];
    if (t > 0.9 && t < 1.1){
      lcd_printf(x, y, "%s%c/",scale_vtext[i],unit_scale_text[setting.unit_scale_index]);
      break;
    }
    i++;
  }
#else
  lcd_printf(x, y, "%.2F/",setting.scale);
#endif
  y = add_quick_menu(y, (menuitem_t *)KM_SCALE);

  // Trigger status
  if (is_paused()) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    ili9341_drawstring("PAUSED", x, y);
    y += YSTEP + YSTEP/2 ;
  }
  if (setting.trigger == T_SINGLE || setting.trigger == T_NORMAL ) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    ili9341_drawstring("ARMED", x, y);
    y += YSTEP + YSTEP/2 ;
  }
  // AM warning
  if (signal_is_AM) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
    ili9341_drawstring("AM", x, y);
    y += YSTEP + YSTEP/2 ;
  }
  quick_menu_y[max_quick_menu] = y;
  quick_menu[max_quick_menu++] = (menuitem_t *)NULL;
#ifdef __BANDS__
  if (setting.multi_band){
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "MULTI");
    y = add_quick_menu(y+= YSTEP, (menuitem_t *)menu_band_select);
  }
#endif
#if defined(TINYSA4) && !defined(__SIGINT_NO_LAB__)
  const uint8_t measurement = setting.measurement;
  if (measurement != M_OFF) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, measurement_text[measurement]);
    const menuitem_t *measurement_menuitem = measurement < M_LINEARITY
      ? menu_measure 
      : (measurement < M_NF_TINYSA 
        ? menu_measure2 
        : menu_measure_noise_figure);
    y = add_quick_menu(y += YSTEP, (menuitem_t *)measurement_menuitem);
  }

#endif
//  if (setting.mode == M_LOW) {
    // Attenuation
    const float attenuation = get_attenuation();
    ili9341_set_foreground(setting.auto_attenuation ? (attenuation > 0.f ? LCD_BRIGHT_COLOR_RED : LCD_FG_COLOR) : LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Atten:\n%4.2FdB", attenuation);
    y = add_quick_menu(y+= YSTEP, (menuitem_t *)menu_atten);
//  }

  // Calc
  if (setting.average[0]>0) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Calc:\n%s", averageText[setting.average[0]]);
    y = add_quick_menu(y+= YSTEP, (menuitem_t *)menu_average);
  }
#ifdef __SPUR__  // Spur
#ifdef TINYSA3
  if (setting.spur_removal != S_OFF) {
#endif
    ili9341_set_foreground(setting.spur_removal == S_ON ? LCD_BRIGHT_COLOR_GREEN : (setting.spur_removal == S_OFF ? LCD_BRIGHT_COLOR_RED : LCD_FG_COLOR));
    lcd_printf(x, y, "Spur:\n%s", S_IS_AUTO(setting.spur_removal) ? "AUTO" : (setting.spur_removal == S_OFF ?"OFF" : "ON"));
    y = add_quick_menu(y += YSTEP, (menuitem_t *)menu_config);
#ifdef TINYSA3
  }
#endif
  if (setting.mirror_masking) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    ili9341_drawstring("Mask:\nON", x, y);
    y = add_quick_menu(y+=YSTEP, (menuitem_t *)menu_stimulus);
  }
#endif

  if (setting.subtract[0]) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    ili9341_drawstring("Norm.", x, y);
    y = add_quick_menu(y, (menuitem_t *)menu_display);
  }

  // RBW
  ili9341_set_foreground(setting.rbw_x10 ? LCD_BRIGHT_COLOR_GREEN : LCD_FG_COLOR);
  if (dirty) update_rbw();
  lcd_printf(x, y, "RBW:\n%.1FHz", actual_rbw_x10*100.0);
  y = add_quick_menu(y+=YSTEP, (menuitem_t *)menu_rbw);

#ifdef __VBW__
  // VBW
  if (setting.frequency_step > 0) {
    int vbw = setting.vbw_x100;
    if (vbw != 0)
      color = LCD_BRIGHT_COLOR_GREEN;
    else {
      color = LCD_FG_COLOR;
      vbw = 1;
    }
    ili9341_set_foreground(color);
    lcd_printf(x, y, "VBW:\n%.1FHz", actual_rbw_x10*100.0 / vbw);
    y = add_quick_menu(y+=YSTEP, (menuitem_t *)menu_vbw);
  }
#endif
  // Sweep time: SD_NORMAL, SD_PRECISE, SD_FAST, SD_MANUAL
  static const char fscan[]={0, 'P', 'F', 'N', 'M'};
  if (dirty) {
    calculate_step_delay();
    setting.actual_sweep_time_us = calc_min_sweep_time_us();
  }
#if 0                   // Activate for sweep time debugging
  lcd_printf(x, y, "%cScan:\n%5.3Fs", fscan[setting.step_delay_mode&7], (float)setting.sweep_time_us/ONE_SECOND_TIME);
#endif
  ili9341_set_foreground((setting.step_delay_mode&7) != 0 ? (setting.step_delay_mode == SD_FAST ? LCD_BRIGHT_COLOR_RED : LCD_BRIGHT_COLOR_GREEN) : LCD_FG_COLOR);
  lcd_printf(x, y, "%cScan:", fscan[setting.step_delay_mode&7]);
  ili9341_set_foreground((setting.step_delay || setting.sweep_time_us ) ? LCD_BRIGHT_COLOR_GREEN : LCD_FG_COLOR);
  lcd_printf(x, y+YSTEP, "%5.3Fs",(float)setting.actual_sweep_time_us/ONE_SECOND_TIME);
  y = add_quick_menu(y+=YSTEP, (menuitem_t *)menu_sweep_speed);


  #if 0                   // Activate for sweep time debugging
  y += YSTEP;
  update_rbw();             // To ensure the calc_min_sweep time shown takes the latest delay into account
  calculate_step_delay();
  uint32_t t = calc_min_sweep_time_us();
  lcd_printf(x, y, "%5.3Fs", (float)t/ONE_SECOND_TIME);
  y += YSTEP;
  lcd_printf(x, y, "%5.3Fs", (float)setting.additional_step_delay_us/ONE_SECOND_TIME);
  y += YSTEP + YSTEP/2 ;
#endif
#ifdef TINYSA4
  if (setting.extra_lna){
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "LNA:ON");
    y = add_quick_menu(y, (menuitem_t *)menu_level);
    y += YSTEP;
  }

  if (config.ultra_start != ULTRA_AUTO){
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Ultra:\n%3QHz", ultra_start);
    y = add_quick_menu(y += YSTEP, (menuitem_t *)menu_config);
  }

  if (setting.disable_correction){
    ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
    lcd_printf(x, y, "Corr:\nOFF");
    y += 2*YSTEP + YSTEP/2;
  }

  if (force_signal_path){
    ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
    lcd_printf(x, y, "Path:\n%s", path_text[signal_path+(LO_harmonic?1:0)]);
    y += 2*YSTEP + YSTEP/2;
  }

#endif
  // Cal output
  if (setting.refer >= 0) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Ref:\n%dMHz",reffer_freq[setting.refer]/1000000);
    y = add_quick_menu(y+=YSTEP, (menuitem_t *)menu_reffer);
  }

  // Offset
  if (setting.external_gain != 0.0) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Gain:\n%4.1fdB",setting.external_gain);
    y = add_quick_menu(y+=YSTEP, (menuitem_t *)KM_EXT_GAIN);
  }

  // Repeat
  if (setting.repeat != 1) {
    ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    lcd_printf(x, y, "Repeat\n x%d", setting.repeat);
    y = add_quick_menu(y+=YSTEP,( menuitem_t *)KM_REPEAT);
  }

  // Trigger
  if (setting.trigger != T_AUTO) {
    if (is_paused() || setting.trigger == T_NORMAL) {
      ili9341_set_foreground(LCD_BRIGHT_COLOR_GREEN);
    } else {
      ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
    }
    ili9341_drawstring("TRIG:", x, y);

    y += YSTEP;
    if (rounding)
      lcd_printf(x, y, "%6.1f", value(setting.trigger_level));
    else
      lcd_printf(x, y, "%6.4F", value(setting.trigger_level));
//    lcd_printf(x, y, "%4f", value(setting.trigger_level)/setting.unit_scale);
    y = add_quick_menu(y,(menuitem_t *)menu_trigger);
  }
#ifndef TINYSA4
  // Mode
  ili9341_set_foreground(level_is_calibrated() ? LCD_BRIGHT_COLOR_GREEN : LCD_BRIGHT_COLOR_RED);
  ili9341_drawstring_7x13(MODE_LOW(setting.mode) ? "LOW" : "HIGH", x, y);
  y += YSTEP + YSTEP/2 ;
#endif
  // Compact status string
//  ili9341_set_background(LCD_FG_COLOR);
  ili9341_set_foreground(LCD_FG_COLOR);
  strncpy(buf,"     ",BLEN-1);
  if (setting.auto_IF)
    buf[0] = 'f';
  else
    buf[0] = 'F';
  if (S_IS_AUTO(setting.agc))
    buf[1] = 'g';
  else if (S_STATE(setting.agc))
    buf[1] = 'G';
  if (S_IS_AUTO(setting.lna))
    buf[2] = 'n';
  else if (S_STATE(setting.lna))
    buf[2] = 'N';
  if (S_IS_AUTO(setting.below_IF))
    buf[3] = 'b';
  else if (S_STATE(setting.below_IF))
    buf[3] = 'B';
#ifdef TINYSA4
  if (S_IS_AUTO(setting.spur_removal))
    buf[4] = 's';
  else if (S_STATE(setting.spur_removal))
    buf[4] = 'S';
  if (LO_harmonic)
    buf[5] = 'H';
#endif
  ili9341_drawstring(buf, x, y);

  // Version
  y += YSTEP + YSTEP/2 ;
#ifdef TINYSA4 // 'tinySA4_v1.2-[0-9]*-gxxxxxxx'
  strncpy(buf,&TINYSA_VERSION[9], BLEN+1); // '1.2-...'
#else // 'tinySA_v1.2-[0-9]*-gxxxxxxx'
  strncpy(buf,&TINYSA_VERSION[8], BLEN+1); // '1.2-...'
#endif
  if (buf[5]=='-' ) { // '1.2-n-g...'
    if (buf[4]=='0')  // '1.2-0-g...'
      buf[3] = 0;  // -> '1.2'
    else {
      buf[5] = buf[4]; // -> '1.200n'
      buf[4] = '0';
      buf[3] = '0';
    }
  } else if (buf[6]=='-' ) { // 1.2-nn-g...
    buf[3] = '0'; // -> '1.20nn'
  } else { // 1.2-345-g... (or 1.2-3456...)
    buf[3] = buf[4]; // -> '1.2345'
    buf[4] = buf[5];
    buf[5] = buf[6];
  }
  buf[6] = 0;
  ili9341_drawstring(buf, x, y);

#ifdef TINYSA4
  y += YSTEP;
  ili9341_drawstring(&(get_hw_version_text()[3]),x, y);
#endif

#ifdef __USE_RTC__
  y += YSTEP + YSTEP/2 ;
  uint32_t dr = rtc_get_dr_bin(); // DR read second
  lcd_printf(x, y,  "20%02d/\n%s/%02d", RTC_DR_YEAR(dr), month[RTC_DR_MONTH(dr)-1], RTC_DR_DAY(dr));
  y += YSTEP*2;
  uint32_t tr = rtc_get_tr_bin(); // TR read first
#ifdef __SIGINT__
  lcd_printf(x, y,  "%02d:%02dZ", RTC_TR_HOUR(tr), RTC_TR_MIN(tr));   // the clock runs in UTC
#else
  lcd_printf(x, y,  "%02d:%02d", RTC_TR_HOUR(tr), RTC_TR_MIN(tr));
#endif
  y = add_quick_menu(y, (menuitem_t *)menu_date_time);
#endif


  if (y >= BATTERY_START && item_space > 0) {
    item_space--;                       // Reduce item spacing
    goto redraw_cal_status;
  }
  if ((y + (max_quick_menu+1) * YSTEP/2) < BATTERY_START && item_space < MAX_ITEM_SPACE) {
    item_space++;                       // Increase item spacing
    goto redraw_cal_status;
  }

//  ili9341_set_background(LCD_BG_COLOR);
  if (!setting.waterfall) {               // Do not draw bottom level if in waterfall mode
    // Bottom level
    y = area_height + OFFSETY;
    if (level_is_calibrated())
      if (setting.auto_reflevel)
        color = LCD_FG_COLOR;
      else
        color = LCD_BRIGHT_COLOR_GREEN;
    else
      color = LCD_BRIGHT_COLOR_RED;
    ili9341_set_foreground(color);
    if (rounding)
      lcd_printf(x, y, "%4d", (int)(yMax - setting.scale * NGRIDY));
    else
      lcd_printf(x, y, "%+4.3F", ((yMax - setting.scale * NGRIDY)/setting.unit_scale));
    y = add_quick_menu(y,(menuitem_t *)menu_average);
  }
}

//----------------------------

#define MENU_STACK_DEPTH_MAX 7
const menuitem_t *menu_stack[MENU_STACK_DEPTH_MAX] = {
  menu_top, NULL, NULL, NULL, NULL, NULL, NULL
};

int current_menu_is_form(void)
{
  return menu_stack[menu_current_level]->type & MT_FORM;
}

static bool menuDisabled(uint8_t type){
#ifdef __SIGINT__
  if ((type & (MT_LOW|MT_HIGH)) == (MT_LOW|MT_HIGH))   // MT_ZS407: only on the ZS407 (MAX2871)
    return !max2871;
#endif
  if ((type & MT_LOW) && !MODE_LOW(setting.mode))
    return true;
  if ((type & MT_HIGH) && !MODE_HIGH(setting.mode))
    return true;
//  if (type == MT_BLANK)
//    return true;
  return false;
}

static const menuitem_t *menu_next_item(const menuitem_t *m, int *sub_item){
  do{
    if (m->type & MT_REPEATS) {
      (*sub_item)++;
      int count=(m->data>>4)&0x0f;
#ifdef __SIGINT__
      // Both lists show only populated channels.
      if (m==menu_summary || m==&menu_sigint_watchlist[3]) count=sigint_watch_n;
#endif
      if (*sub_item<count) return m;
      *sub_item = 0;
    }
#ifdef __SIGINT__
    if (m==&menu_sigint_watch[3] && !sigint_watch_scanning) return menu_back;
    // No Start action or channel tiles until the first frequency is added.
    if (m==&menu_sigint_watchlist[1] && !sigint_watch_n) return menu_back;
#endif
    m++;
    m = MT_MASK(m->type) == MT_NONE ? (menuitem_t *)m->reference : m;
  } while(m!=NULL && menuDisabled(m->type));
  return m;
}

static const menuitem_t *current_menu_item(int i, int *sub_item){
  if (i < 0)
    return NULL;
  *sub_item = 0;
  const menuitem_t * m = menu_stack[menu_current_level];
  while (i-- && m != NULL) m = menu_next_item(m,sub_item);
  return m;
}

static int current_menu_get_count(void){
  int i = 0,sub_item = 0;
  const menuitem_t *m = menu_stack[menu_current_level];
  while (m){m = menu_next_item(m, &sub_item); i++;}
  return i;
}

static void
ensure_selection(void)
{
  const menuitem_t *menu = menu_stack[menu_current_level];
  int i = current_menu_get_count();
  if (selection <  0) selection =  -1;
  if (selection >= i) selection = i-1;
  while (selection>=0 && selection<i-1 && MT_MASK(current_menu_item(selection, &(int){0})->type)==MT_TITLE) selection++;
  if (i <  MENU_BUTTON_MIN) i = MENU_BUTTON_MIN;
  if (i >= MENU_BUTTON_MAX) i = MENU_BUTTON_MAX;
#ifdef MENU_USE_AUTOHEIGHT
  menu_button_height = MENU_BUTTON_HEIGHT_N(i);
#endif
}

static int8_t parent_focus[MENU_STACK_DEPTH_MAX];
static void
menu_move_back(bool leave_ui)
{
  if (menu_current_level == 0)
    return;
#ifdef __SIGINT__
  if (menu_current_level==1 && field_menu_back()) return;
  if (menu_stack[menu_current_level]==menu_custom) {
    menu_current_level=0;
    field_open(0,0);
    return;
  }
  extern bool sigint_bands_from_bar;
  if (sigint_bands_from_bar && menu_current_level == 1) {   // band list opened from the bar
    sigint_bands_from_bar = false;
    menu_current_level = 0;
    selection = -1;
    ui_mode_normal();
    return;
  }
#endif
#ifdef __SIGINT__
  if (ui_mode!=UI_MENU)
#endif
    erase_menu_buttons();
  bool form = current_menu_is_form();
  menu_current_level--;

  // redraw all if switch from form to normal menu mode or back
  if (form != current_menu_is_form())
    redraw_request|=REDRAW_AREA|REDRAW_BATTERY|REDRAW_FREQUENCY|REDRAW_CAL_STATUS;

  selection = parent_focus[menu_current_level];
  if (leave_ui)
    ui_mode_normal();
  else
    ui_mode_menu();
}

void
menu_push_submenu(const menuitem_t *submenu)
{
  // Full-screen tiles cover the parent. Repainting the Spectrum frequency
  // strip first causes a visible flash when adding a reading to Watch.
#ifdef __SIGINT__
  if (ui_mode!=UI_MENU)
#endif
    erase_menu_buttons();
  if (menu_current_level >= MENU_STACK_DEPTH_MAX-1) return;
  parent_focus[menu_current_level++]=selection;
  selection=-1;
  menu_stack[menu_current_level] = submenu;
#ifdef __SIGINT__
  // Auto tracking continues behind tiles. Hold the offered frequency until
  // this menu closes so repeated paints and presses agree with its label.
  if (submenu==menu_sigint_hunt) {
    if (active_marker!=MARKER_INVALID && markers[active_marker].enabled)
      wd_center=markers[active_marker].frequency;
    else if (sigint_raw_peak_idx>=0 && sigint_raw_peak_idx<sweep_points)
      wd_center=getFrequency(sigint_raw_peak_idx);
    else wd_center=get_sweep_frequency(ST_CENTER);
  }
  // Reopen the running meters directly. Back still reaches Watch controls.
  if (ui_mode==UI_MENU && menu_current_level==1 && submenu==menu_sigint_watch && sigint_watch_scanning) {
    menu_push_submenu(menu_summary);
    return;
  }
#endif
  ui_mode_menu();
}

void
menu_push_lowoutput(void)
{
  menu_push_submenu(menu_lowoutputmode);
}

void
menu_push_highoutput(void)
{
  menu_push_submenu(menu_highoutputmode);
}

/*
static void
menu_move_top(void)
{
  if (menu_current_level == 0)
    return;
  menu_current_level = 0;
  ensure_selection();
  erase_menu_buttons();
  draw_menu();
}
*/

void
menu_invoke(int item)
{
  int sub_item;
  const menuitem_t *menu = current_menu_item(item, &sub_item);
  if (menu == NULL) return;
#ifdef __SIGINT__
  if (menu!=&menu_sigint_watchlist[3]) watch_pending_delete=-1;
  if ((menu->reference==menu_backup || menu->reference==menu_sigint_expert ||
       menu->reference==data_files ||
       (menu->reference==menu_sdcard_browse_cb &&
        (menu->data==FMT_ACTIVITY_FILE || menu->data==FMT_RECORDINGS)) ||
       (menu->reference==menu_sdcard_browse_cb && menu->data==FMT_BIN_FILE)) && field_running()) {
    drawMessageBox("Receiver busy","End the active task first",1300);
    draw_menu();
    return;
  }
  if (wd_state && menu->reference==menu_sigint_hunt) {
    ui_mode_normal();
    return;
  }
#endif
  switch (MT_MASK(menu->type)) {
//  case MT_NONE:
//  case MT_BLANK:
//    ui_mode_normal();
//    break;

  case MT_CANCEL:
    menu_move_back(false);
#ifdef __SIGINT__
    return;                             // the page is already drawn; a second draw flickers
#endif
    break;

  case MT_CALLBACK: {
    uistat.auto_center_marker = false;
    menuaction_cb_t cb = (menuaction_cb_t)menu->reference;
    if (cb) (*cb)(item, (menu->type & MT_REPEATS) ? (menu->data & 0x0f)+sub_item : menu->data);
#ifdef __SIGINT__
    if (field_help_open) return;
#endif
//    if (!(menu->type & MT_FORM))
    redraw_request |= REDRAW_CAL_STATUS;
    break;
  }
  case MT_ADV_CALLBACK: {
    uistat.auto_center_marker = false;
    menuaction_acb_t cb = (menuaction_acb_t)menu->reference;
#ifdef __SIGINT__
    const int level_before = menu_current_level;
#endif
    if (cb) (*cb)(item, (menu->type & MT_REPEATS) ? (menu->data & 0x0f)+sub_item : menu->data, NULL);
#ifdef __SIGINT__
    if (field_help_open) return;
#endif
//    if (!(menu->type & MT_FORM))
    redraw_request |= REDRAW_CAL_STATUS | REDRAW_BATTERY;
#ifdef __SIGINT__
    if (menu_current_level > level_before)
      return;                           // the callback opened a page, already drawn
#endif
    break;
  }
  case MT_SUBMENU:
    menu_push_submenu((const menuitem_t*)menu->reference);
#ifdef __SIGINT__
    return;                             // the page is already drawn; a second draw flickers
#endif
    break;

  case MT_KEYPAD:
#ifdef __BURST__
    menu = burst_item(menu);
#endif
    uistat.auto_center_marker = false;
    if (current_menu_is_form()) {
      redraw_frame();         // Remove form numbers
    }
    kp_help_text = (char *)menu->reference;
    if (menu->data <= KM_CW) {      // One of the frequency input keypads
      if (MODE_LOW(setting.mode))
        kp_help_text = VARIANT("0..350MHz",range_text);
      else if (menu->data == KM_SPAN)
        kp_help_text = VARIANT("0..720Mhz",range_text);
      else
        kp_help_text = VARIANT("240..960Mhz",range_text);
    }
#ifdef __SIGINT__
    bool from_bar=sigint_bands_from_bar;
#endif
    ui_mode_keypad(menu->data);
#ifdef __SIGINT__
    sigint_bands_from_bar=from_bar;
    if (ui_mode==UI_NORMAL && !current_menu_is_form()) {
      selection=item;
      ui_mode_menu();
      return;
    }
#endif
    redraw_request |= REDRAW_CAL_STATUS;
    break;
  }
  // Redraw menu after if UI in menu mode
  if (ui_mode == UI_MENU)
    draw_menu();
}

static const char * const keypad_scale_text[] = {"0", "1", "2", "5", "10", "20" , "50", "100", "200", "500"};
//static const int  keypad_scale_value[] = { 1, 2, 5, 10, 20 , 50, 100, 200, 500};

static void
draw_button(uint16_t x, uint16_t y, uint16_t w, uint16_t h, ui_button_t *b)
{
  uint16_t bw = b->border&BUTTON_BORDER_WIDTH_MASK;
  ili9341_set_foreground(b->fg);
  ili9341_set_background(b->bg);
  if (bw==0) return;
  uint16_t br = LCD_RISE_EDGE_COLOR;
  uint16_t bd = LCD_FALLEN_EDGE_COLOR;
  uint16_t type = b->border;
  ili9341_set_background(type&BUTTON_BORDER_TOP    ? br : bd);ili9341_fill(x,          y,           w, bw); // top
  ili9341_set_background(type&BUTTON_BORDER_RIGHT  ? br : bd);ili9341_fill(x + w - bw, y,          bw,  h); // right
  ili9341_set_background(type&BUTTON_BORDER_LEFT   ? br : bd);ili9341_fill(x,          y,          bw,  h); // left
  ili9341_set_background(type&BUTTON_BORDER_BOTTOM ? br : bd);ili9341_fill(x,          y + h - bw,  w, bw); // bottom
  // Set colors for button text after
  ili9341_set_background(b->bg);
  if (type & BUTTON_BORDER_NO_FILL) return;
  ili9341_fill(x + bw, y + bw, w - (bw * 2), h - (bw * 2));
}

void drawMessageBox(const char *header, char *text, uint32_t delay){
#ifdef __UI_OFF__
  if (ui_off) {                         // the PC in control gets the message, without the delay
    shell_printf("%s: %s\r\n", header, text);
    return;
  }
#endif
#ifdef __SIGINT__
  {
    if(history_row>=0 || quick>=0){
      ui_fill(0,SCREEN_BOTTOM,LCD_WIDTH,SIGINT_BAR_H,tk[T_BG]);
      readout_label(text,4,LCD_WIDTH-4,SCREEN_BOTTOM+10,true,tk[T_TEXT]);
      chThdSleepMilliseconds(delay);
      return;
    }
    // design pop-up; amber "warning" style when the message reports a failure
    static const char * const bad[] = {"error", "warning", "fail", "no card", "not readable",
                                       "no marker", "full", "incorrect", "out of range", "first"};
    bool warn = false;
    for (int k = 0; k < 2 && !warn; k++) {
      const char *s = k ? text : header;
      for (; s && *s && !warn; s++)
        for (unsigned j = 0; j < sizeof bad / sizeof bad[0] && !warn; j++) {
          const char *a = s, *p = bad[j];
          while (*p && *a && (*a | 0x20) == *p) { a++; p++; }
          warn = *p == 0;
        }
    }
    ui_popup(header, text, warn);
    chThdSleepMilliseconds(delay);
    if (ui_mode == UI_NORMAL) {         // main screen: no pop-up outline left on the waterfall
      ui_popup_clear();
      redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS;
    }
    return;
  }
#endif
  ui_button_t b;
  b.bg = LCD_MENU_COLOR;
  b.fg = LCD_MENU_TEXT_COLOR;
  b.border = BUTTON_BORDER_FLAT|1;
  // Draw header
  draw_button((LCD_WIDTH-MESSAGE_BOX_WIDTH)/2, LCD_HEIGHT/2-40, MESSAGE_BOX_WIDTH, 60, &b);
  ili9341_drawstring_7x13(header, (LCD_WIDTH-MESSAGE_BOX_WIDTH)/2 + 10, LCD_HEIGHT/2-40 + 5);
  // Draw window
  ili9341_set_background(LCD_FG_COLOR);
  ili9341_fill((LCD_WIDTH-MESSAGE_BOX_WIDTH)/2+3, LCD_HEIGHT/2-40+bFONT_STR_HEIGHT+8, MESSAGE_BOX_WIDTH-6, 60-bFONT_STR_HEIGHT-8-3);
  ili9341_drawstring_7x13(text, (LCD_WIDTH-MESSAGE_BOX_WIDTH)/2 + 20, LCD_HEIGHT/2-40 + bFONT_STR_HEIGHT + 8 + 14);
  chThdSleepMilliseconds(delay);
}

#ifndef __SIGINT__
static void
draw_keypad_button(int id) {
  if (id < 0) return;
  ui_button_t button;
  button.fg = LCD_MENU_TEXT_COLOR;

  if (id == selection) {
    button.bg = LCD_MENU_ACTIVE_COLOR;
    button.border = KEYBOARD_BUTTON_BORDER|BUTTON_BORDER_FALLING;
  } else{
    button.bg = LCD_MENU_COLOR;
    button.border = KEYBOARD_BUTTON_BORDER|BUTTON_BORDER_RISE;
  }

  const keypad_pos_t *p = &key_pos[keypads[0].c];
  char  txt[2] = {0,0};
  int x = p->x_offs + (keypads[id+1].pos>> 4) * p->width;
  int y = p->y_offs + (keypads[id+1].pos&0xF) * p->height;
  draw_button(x, y, p->width, p->height, &button);
  if (keypads[id+1].c == KP_EMPTY)
    return;
  if (keypads[0].c == NUM_KEYBOARD) {
    if (keypads[id+1].c < KP_0) { // KP_0
      ili9341_drawfont(keypads[id+1].c,
                     x + (KP_WIDTH - NUM_FONT_GET_WIDTH) / 2,
                     y + (KP_HEIGHT - NUM_FONT_GET_HEIGHT) / 2);
    } else {
      const char *t = keypad_scale_text[keypads[id+1].c - KP_0];
      ili9341_drawstring_10x14(t,
                     x + (KP_WIDTH  - wFONT_MAX_WIDTH*strlen(t)) / 2,
                     y + (KP_HEIGHT - wFONT_GET_HEIGHT) / 2);
    }
  } else {
    txt[0] = keypads[id+1].c;
    ili9341_drawstring_10x14(txt,
                     x + KPF_WIDTH/2 - FONT_WIDTH + 1,
                     y + KPF_HEIGHT/2 - FONT_GET_HEIGHT);
  }
}

static void
draw_keypad(void)
{
  int i;
  for(i = 0; i < keypads[0].pos; i++)
    draw_keypad_button(i);
}

#else
// ===[SIGINT KEYPAD]============================================================
// Design "Keypad" boards: the entry field on top (label, big number), the keys below in
// the design's key style. The stock key tables are kept. A numeric keypad gets two more
// keys, CANCEL and ENTER (landscape: a fifth column, portrait: a fifth row): CANCEL does
// what backspace on an empty entry always did, ENTER what the "x1" key does.
#define KP_TOP    62
#define KP_BOX_Y  16
#define KP_BOX_H  42
static int kp_extra(void) { return keypads[0].c == NUM_KEYBOARD ? 2 : 0; }

static bool kp_is_freq(void)
{
#ifdef TINYSA4
  if (keypads == keypads_plusmin_freq) return true;
#endif
  return keypads == keypads_freq;
}

// The drawn key and touch target share the same rectangle.
static void kp_rect(int id, int *x, int *y, int *w, int *h)
{
  const keypad_pos_t *p = &key_pos[keypads[0].c];
  int n = keypads[0].pos;
  if (id < n) {
    *x = p->x_offs + (keypads[id+1].pos >> 4) * p->width;
    *y = p->y_offs + (keypads[id+1].pos & 0xF) * p->height;
    *w = p->width - 6; *h = p->height - 6;
  } else if (sigint_portrait) {          // row 4: CANCEL | ENTER, two columns each
    *x = p->x_offs + (id - n) * 2 * p->width; *y = p->y_offs + 4 * p->height;
    *w = 2 * p->width - 6; *h = p->height - 6;
  } else {                               // column 4: CANCEL over ENTER, two rows each
    *x = p->x_offs + 4 * p->width; *y = p->y_offs + (id - n) * 2 * p->height;
    *w = p->width - 6; *h = 2 * p->height - 6;
  }
}

static void
draw_keypad_button(int id) {
  if (id < 0) return;
  int x, y, w, h;
  kp_rect(id, &x, &y, &w, &h);
  const int n = keypads[0].pos;
  const bool focus = id == selection;
  if (id >= n) {
    if (id == n) ui_button(x, y, w, h, SI_CLOSE, "Cancel", &sfont_s14, UB_BACK, focus);
    else         ui_button(x, y, w, h, SI_CHECK, keypad_mode==KM_WATCH?"Apply Hz":"Apply",  &sfont_s14, UB_ON,   focus);
    return;
  }
  const int c = keypads[id+1].c;
  char t[2] = {0, 0};
  const char *label = t;
  const sfont_t *f = &sfont_s14;
  int icon = -1, style = UB_NORMAL;
  if (keypads[0].c == TXT_KEYBOARD) {
    if (c == C_LARROW)     { icon = SI_BKSP;  label = NULL; }
    else if (c == C_ENTER) { icon = SI_CHECK; label = NULL; style = UB_ON; }
    else t[0] = c;
  } else if (c <= 9)  { t[0] = '0' + c; f = &sfont_m22; }
  else if (c >= KP_0 && c != KP_EMPTY) { label = keypad_scale_text[c - KP_0]; f = &sfont_m22; }
  else {
    const bool fq = kp_is_freq();
    switch (c) {
    case KP_PERIOD: label = ".";   f = &sfont_m22; break;
    case KP_MINUS:  label = "+/-"; f = &sfont_m22; break;
    case KP_X1:     label = fq ? "Hz" : "x1"; break;
    case KP_K:      label = fq ? "kHz" : "k"; break;
    case KP_M:      label = fq ? "MHz" : "M"; break;
    case KP_G:      label = fq ? "GHz" : "G"; break;
    case KP_m:      label = "m";  break;
    case KP_u:      label = "u";  break;
    case KP_n:      label = "n";  break;
    case KP_p:      label = "p";  break;
    case KP_INF:    label = "INF"; break;
    case KP_DB:     label = "dB"; break;
    case KP_BS:     icon = SI_BKSP; label = NULL; break;
    default:        label = NULL; style = UB_DIM; break;      // KP_EMPTY: a blank key
    }
  }
  ui_button(x, y, w, h, icon, label, f, style, focus);
}

static void
draw_keypad(void)
{
  ui_fill(0, KP_TOP - 4, LCD_WIDTH, LCD_HEIGHT - KP_TOP + 4, tk[T_BG]);
  for (int i = 0; i < keypads[0].pos + kp_extra(); i++)
    draw_keypad_button(i);
}
#endif

static int
menu_is_multiline(const char *label)
{
  int n = 1;
  if (label)
    while (*label)
      if (*label++ == '\n')
        n++;
  return n;
}

static int period_pos(void) {int j; for (j = 0; kp_buf[j] && kp_buf[j] != '.'; j++); return j;}

#ifndef __SIGINT__
static void
draw_numeric_input(const char *buf)
{
  uint16_t i;
  uint16_t x = 10 + 10 * FONT_WIDTH + 4;
  uint16_t xsim;
#ifdef __USE_RTC__
  if (keypad_mode == KM_RTC_DATE || keypad_mode == KM_RTC_TIME)
    xsim = 0b01010100;
  else
#endif
  xsim = (0b00100100100100100 >>(2-(period_pos()%3)))&(~1);
  ili9341_set_foreground(LCD_INPUT_TEXT_COLOR);
  ili9341_set_background(LCD_INPUT_BG_COLOR);
  for (i = 0; buf[i]; i++) {
    int c = buf[i];
         if (c == '.'){c = KP_PERIOD;xsim<<=4;}
    else if (c == '-'){c = KP_MINUS; xsim&=~3;}
    else// if (c >= '0' && c <= '9')
      c = c - '0';
    if (c < 0) c = 0;
    // Add space before char
    int16_t space = xsim&1 ? 2 + 10 : 2;
    xsim>>=1;
    ili9341_fill(x, LCD_HEIGHT-NUM_INPUT_HEIGHT+4, space, NUM_INPUT_HEIGHT);
    x+=space;
    if (c >= 0) // c is number
      ili9341_drawfont(c, x, LCD_HEIGHT-NUM_INPUT_HEIGHT+4);
    else
      break;
    x+=NUM_FONT_GET_WIDTH;
  }

  ili9341_fill(x, LCD_HEIGHT-NUM_INPUT_HEIGHT+4, LCD_WIDTH - 1 - x, NUM_INPUT_HEIGHT);
  if (buf[0] == 0 && kp_help_text != NULL) {
    int  lines = menu_is_multiline(kp_help_text);
    ili9341_set_foreground(LCD_INPUT_TEXT_COLOR);
    ili9341_drawstring_7x13(kp_help_text, 64+NUM_FONT_GET_WIDTH+2, LCD_HEIGHT-(lines*bFONT_GET_HEIGHT+NUM_INPUT_HEIGHT)/2);
  }
}

#define TXT_INPUT_X     (14 + 10 * FONT_WIDTH)
#define TXT_CURSOR_OUT  4           // the cursor sticks out above and below the letters, so it is no I

static uint8_t kp_cursor;   // text keypad: characters are inserted and deleted here

// Text with the cursor as a blue 2 pixel bar in its own gap (the glyphs are only 1 pixel apart)
static void
draw_text_input(const char *buf)
{
  ili9341_set_foreground(LCD_INPUT_TEXT_COLOR);
  ili9341_set_background(LCD_INPUT_BG_COLOR);
  int x = TXT_INPUT_X;
  uint16_t y = LCD_HEIGHT-(wFONT_GET_HEIGHT + NUM_INPUT_HEIGHT)/2;
  ili9341_fill(x, y - TXT_CURSOR_OUT, LCD_WIDTH - x, wFONT_GET_HEIGHT + 2 * TXT_CURSOR_OUT);
  char txt[2] = {0, 0};
  for (int i = 0; ; i++) {
    if (i == kp_cursor) {
      ili9341_set_background(LCD_BRIGHT_COLOR_BLUE);
      ili9341_fill(x, y - TXT_CURSOR_OUT, 2, wFONT_GET_HEIGHT + 2 * TXT_CURSOR_OUT);
      ili9341_set_background(LCD_INPUT_BG_COLOR);
      x += 3;
    }
    if ((txt[0] = buf[i]) == 0) break;
    ili9341_drawstring_10x14(txt, x, y);
    x += wFONT_GET_WIDTH(txt[0]);
  }
}

// Touch on the text: the cursor goes to the character boundary nearest to touch_x
static void
text_cursor_touch(int touch_x)
{
  int x = TXT_INPUT_X, i;
  for (i = 0; kp_buf[i]; i++) {
    int w = wFONT_GET_WIDTH(kp_buf[i]);
    if (touch_x < x + w / 2) break;
    x += w;
  }
  if (i == kp_cursor) return;
  kp_cursor = i;
  draw_text_input(kp_buf);
}

static void
draw_numeric_area_frame(void)
{
  ili9341_set_foreground(LCD_INPUT_TEXT_COLOR);
  ili9341_set_background(LCD_INPUT_BG_COLOR);

  ili9341_fill(0, LCD_HEIGHT-NUM_INPUT_HEIGHT, LCD_WIDTH, NUM_INPUT_HEIGHT);
  char *name = keypads_mode_tbl[keypad_mode].name;
  int lines = menu_is_multiline(name);
  ili9341_drawstring_7x13(name, 10, LCD_HEIGHT-NUM_INPUT_HEIGHT + (NUM_INPUT_HEIGHT-lines*bFONT_STR_HEIGHT)/2);
  //ili9341_drawfont(KP_KEYPAD, 300, 216);
  draw_numeric_input("");
}

#else
// SIGINT entry field: a rounded box under a small label, the number big and right aligned
// with an accent cursor after it; empty, it shows the allowed range (kp_help_text).
// Digit groups get a 6 px gap like the stock entry (thousands; date and time in pairs).
static int kp_num_layout(const char *buf, int x, int y, bool draw)
{
  uint32_t xsim;
#ifdef __USE_RTC__
  if (keypad_mode == KM_RTC_DATE || keypad_mode == KM_RTC_TIME)
    xsim = 0b01010100;
  else
#endif
  xsim = (0b00100100100100100 >>(2-(period_pos()%3)))&(~1);
  int x0 = x;
  char s[2] = {0, 0};
  for (int i = 0; (s[0] = buf[i]) != 0; i++) {
    if (s[0] == '.') xsim <<= 4;
    else if (s[0] == '-') xsim &= ~3;
    if (xsim & 1) x += 6;
    xsim >>= 1;
    if (draw) ui_text(&sfont_m32, s, x, y, tk[T_TEXT], tk[T_SURFACE]);
    x += ui_char_w(&sfont_m32, s[0]);
  }
  return x - x0;
}

static void
draw_numeric_input(const char *buf)
{
  const int x0 = 12, x1 = LCD_WIDTH - 12, y = KP_BOX_Y + 3;
  ui_fill(x0, y, x1 - x0, KP_BOX_H - 6, tk[T_SURFACE]);
  if (*buf && keypads==keypads_db)
    ui_text(&sfont_s14,keypad_mode==KM_FREQ_CORR?"ppb":keypad_mode==KM_ACTUALPOWER?"dBm":unit_string[setting.unit],x0,y+10,tk[T_TEXT2],tk[T_SURFACE]);
  if (buf[0] == 0 && kp_help_text != NULL) {      // empty: the allowed range
    int lines = menu_is_multiline(kp_help_text);
    const char *p = kp_help_text;
    int ty = KP_BOX_Y + (KP_BOX_H - lines * 16) / 2;
    for (int l = 0; l < lines; l++) {
      ui_text_clip(&sfont_s14, p, x0 + 2, ty, tk[T_TEXT2], tk[T_SURFACE], x1 - 24);
      ty += 16;
      while (*p && *p != '\n') p++;
      if (*p) p++;
    }
  }
  int w = kp_num_layout(buf, 0, 0, false);
  int xe = x1 - 22;                                 // the cursor sits after the number
  int xs = xe - w;
  if (xs < x0) xs = x0;
  kp_num_layout(buf, xs, KP_BOX_Y + 3, true);
  ui_fill(xs + w + 4, KP_BOX_Y + 3 + 27, 14, 4, tk[T_ACCENT]);
}

#define TXT_INPUT_X     14
static uint8_t kp_cursor;   // text keypad: characters are inserted and deleted here

// Text in the entry box with the cursor as an accent bar between characters
static void
draw_text_input(const char *buf)
{
  ui_fill(12, KP_BOX_Y + 3, LCD_WIDTH - 24, KP_BOX_H - 6, tk[T_SURFACE]);
  int x = TXT_INPUT_X, y = KP_BOX_Y + (KP_BOX_H - sfont_m22.height) / 2;
  char s[2] = {0, 0};
  for (int i = 0; ; i++) {
    if (i == kp_cursor) {
      ui_fill(x, y - 2, 2, sfont_m22.height + 4, tk[T_ACCENT]);
      x += 3;
    }
    if ((s[0] = buf[i]) == 0) break;
    int a = ui_char_w(&sfont_m22, s[0]);
    if (x + a > LCD_WIDTH - 14) break;
    ui_text(&sfont_m22, s, x, y, tk[T_TEXT], tk[T_SURFACE]);
    x += a;
  }
}

// Touch on the text: the cursor goes to the character boundary nearest to touch_x
static void
text_cursor_touch(int touch_x)
{
  int x = TXT_INPUT_X, i;
  for (i = 0; kp_buf[i]; i++) {
    int w = ui_char_w(&sfont_m22, kp_buf[i]);
    if (touch_x < x + w / 2) break;
    x += w;
  }
  if (i == kp_cursor) return;
  kp_cursor = i;
  draw_text_input(kp_buf);
}

// The stock trigger has an unset value. Show the effective field cutoff
// consistently on the tile and keypad, without changing it on Cancel.
static const char *field_numeric_label(uint8_t mode)
{
  const menuitem_t *m=menu_stack[menu_current_level];
  if (mode==KM_TRIGGER && m==menu_watch_options &&
      setting.trigger_level<=MIN_RSSI_VALUE) return "-80 dBm";
  fetch_numeric_target(mode);
  return uistat.text;
}

static void
draw_numeric_area_frame(void)
{
  char t[32];
  const char *s = keypads_mode_tbl[keypad_mode].name;
  int k = 0;
  for (; s && *s && k < (int)sizeof t - 1; s++)
    t[k++] = *s == '\n' ? ' ' : *s;
  t[k] = 0;
  if (keypad_mode==KM_TRIGGER || keypad_mode==KM_START || keypad_mode==KM_STOP ||
      keypad_mode==KM_CENTER || keypad_mode==KM_SPAN || keypad_mode==KM_MARKER) {
    plot_printf(t+k,sizeof t-k,"  /  Now %s",field_numeric_label(keypad_mode));
  }
  ui_fill(0, 0, LCD_WIDTH, KP_TOP - 4, tk[T_BG]);
  ui_text_clip(&sfont_s10, t, 8, 3, tk[T_TEXT2], tk[T_BG], LCD_WIDTH - 8);
  ui_box(6, KP_BOX_Y, LCD_WIDTH - 12, KP_BOX_H, 6, 1, tk[T_OUTLINE], tk[T_SURFACE], tk[T_BG]);
  draw_numeric_input("");
}
#endif

#define ICON_WIDTH        16
#define ICON_HEIGHT       11

static const uint8_t check_box[] = {
  _BMP16(0b0011111111110000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0011111111110000),

  _BMP16(0b0011111111110000),
  _BMP16(0b0010000000001000),
  _BMP16(0b0010000000011000),
  _BMP16(0b0010000000110000),
  _BMP16(0b0010000001100000),
  _BMP16(0b0010100011010000),
  _BMP16(0b0010110110010000),
  _BMP16(0b0010011100010000),
  _BMP16(0b0010001000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0011111111110000),

  _BMP16(0b0011111111111000),
  _BMP16(0b0010000000001000),
  _BMP16(0b0010001111101000),
  _BMP16(0b0010011001101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010111111101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010000000001000),
  _BMP16(0b0011111111111000),

  _BMP16(0b0011111111111000),
  _BMP16(0b0010000000001000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010111011101000),
  _BMP16(0b0010111111101000),
  _BMP16(0b0010110101101000),
  _BMP16(0b0010110101101000),
  _BMP16(0b0010110001101000),
  _BMP16(0b0010000000001000),
  _BMP16(0b0011111111111000),

  _BMP16(0b0000000000000000),
  _BMP16(0b0000011110000000),
  _BMP16(0b0000100001000000),
  _BMP16(0b0001000000100000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0010000000010000),
  _BMP16(0b0001000000100000),
  _BMP16(0b0000100001000000),
  _BMP16(0b0000011110000000),

  _BMP16(0b0000000000000000),
  _BMP16(0b0000011110000000),
  _BMP16(0b0000100001000000),
  _BMP16(0b0001001100100000),
  _BMP16(0b0010011110010000),
  _BMP16(0b0010111111010000),
  _BMP16(0b0010111111010000),
  _BMP16(0b0010011110010000),
  _BMP16(0b0001001100100000),
  _BMP16(0b0000100001000000),
  _BMP16(0b0000011110000000),
};

#ifndef MENU_USE_AUTOHEIGHT
#ifdef TINYSA4
#define menu_button_height  ((menu[i].type & MT_FORM) || menu_is_multiline(menu[i].label) == 2 ? LCD_HEIGHT/10 : LCD_HEIGHT/12 )
#else
#define menu_button_height  ((menu[i].type & MT_FORM) || menu_is_multiline(menu[i].label) == 2 ? LCD_HEIGHT/8 : LCD_HEIGHT/10 )
#endif
#endif

#ifdef __SIGINT__
// ===[SIGINT TILE MENUS]========================================================
// Every non-form menu is a full-screen page of big touch tiles (design "Menu" boards):
// a header line with the page path ("MENU / HUNT"), then a grid of tiles with 6 px gaps.
//   landscape: 4x3 (112x90), 4x4 for 13..16 items, 5 columns above
//   portrait : 2x6 (151x69), 3 columns above 12 items
// Watch and Spectrum pin navigation above the grid. Other menus put Back in the last cell.
// Exactly one jog ring, on the selected tile. Callbacks, keypads and submenus are the
// stock engine; only the drawing and the touch geometry are ours.
#include "field_nav.h"
#define TILE_TOP   56
#define TILE_GAP   6

static void menu_select_touch(const menuitem_t * m, int i, int pos);

static void tile_grid(int n, int *cols, int *rows)
{
  if (n<=9) {
    *cols=(sigint_portrait || n==4)?2:3;
    *rows=(n+*cols-1)/ *cols;
    if (*rows<2) *rows=2;
    return;
  }
  if (sigint_portrait) {
    if (n <= 14) { *cols = 2; *rows = n <= 12 ? 6 : 7; }
    else         { *cols = 3; *rows = (n + 2) / 3; }
    return;
  }
  if      (n <= 12) { *cols = 4; *rows = 3; }
  else if (n <= 16) { *cols = 4; *rows = 4; }
  else              { *cols = 5; *rows = (n + 4) / 5; }
}

static int tile_x0(void) { return sigint_portrait ? 6 : 7; }
static int tile_px(int cols) { return (LCD_WIDTH - 2 * tile_x0() + TILE_GAP) / cols; }
static int tile_py(int rows,int top) { return (HOME_Y - top - (sigint_portrait ? 0 : 2)) / rows; }

#define TILE_BACK_X (LCD_WIDTH-72)
// Use the same two footer targets for live and completed Watch.
#define WATCH_ACTION_X 82
#define WATCH_ACTION_W (LCD_WIDTH/2-WATCH_ACTION_X-3)
#define WATCH_RIGHT_X (LCD_WIDTH/2+3)
static const menuitem_t task_conflict[];
static bool spectrum_ranges(const menuitem_t *m)
{
  return m==menu_sigint_bands || m==menu_sigint_bands_more ||
         m==menu_sigint_bands_hf || m==menu_sigint_bands_vu;
}
// A non-null heading reserves the same top row for drawing and input.
static const char *tile_heading(const menuitem_t *menu)
{
  if (menu==menu_summary) return sigint_watch_scanning?"Watching":"Watch results";
  static const struct { const menuitem_t *menu; const char *title; } titles[]={
    {ultra_confirm,"Enable Ultra?"},{task_conflict,"Receiver busy"},
    {menu_marker_select,"Marker"},{menu_marker_ref_select,"Reference marker"},{menu_marker_trace,"Marker trace"},
    {menu_tools,"Spectrum tools"},{menu_sigint_bands,"Spectrum ranges"},
    {menu_sigint_bands_more,"More ranges"},{menu_sigint_bands_hf,"Amateur HF"},
    {menu_sigint_bands_vu,"Amateur VHF/UHF"},{menu_sigint_watchlist,"My channels"},
    {menu_watch_options,"Watch & alerts"},{watch_confirm,"Discard run?"},{watch_edit,"Keep results?"},
    {watch_empty,"No watch results"},{menu_sigint_watch,"Watch"},
    {menu_sigint_view,"Display"},{menu_sigint_light,"Day / Night"},
    {data_files,"Data files"},
    {menu_device,"Settings"},{menu_rbw,"Resolution"},{menu_atten,"Attenuation"},{menu_sweep_speed,"Sweep speed"},
    {menu_reflevel,"Top level"},{menu_sigint_setup,"Device"},{menu_date_time,"UTC - stop logging first"},
    {menu_calibrate,"Level calibration"},{menu_selftest_confirm,"Self test"},
    {menu_calibrate_normal,"CAL to RF"},{menu_calibrate_harmonic,"External signal"},
    {menu_calibrate_reset_confirm,"Reset calibration"},{menu_actual_power,"Level correction"},
    {menu_custom,"Custom range"},{menu_field_limits,"Custom range"},
    {menu_sigint_info,"Receiver Info"},
    {menu_sigint_sd,"Storage"},{menu_backup,"Backup and recovery"},{menu_graph,"Graph style"},{menu_sigint_expert,"RF calibration"},
    {menu_sigint_hunt,"Hunt"},{menu_hunt_options,"Marker tools"}
  };
  for (unsigned i=0;i<sizeof titles/sizeof titles[0];i++)
    if (titles[i].menu==menu) return titles[i].title;
  return NULL;
}

static void tile_back(bool focus)
{
  ui_button(TILE_BACK_X,0,66,HOME_H,-1,"Back",&sfont_s14,UB_BACK,focus);
}
static bool tile_back_hit(int x,int y)
{
  return y<HOME_H && x>=TILE_BACK_X && x<LCD_WIDTH-6;
}

static bool tile_is_back(const menuitem_t *m)
{
  return MT_MASK(m->type) == MT_CANCEL;
}

// Item count, and whether the last item is BACK / CLOSE (it then moves to the last cell)
static int tile_menu_count(const menuitem_t *menu, bool *back_last)
{
  int n = 0, sub = 0;
  const menuitem_t *last = NULL;
  for (const menuitem_t *c = menu; c; c = menu_next_item(c, &sub)) { n++; last = c; }
  *back_last = last && tile_is_back(last);
  return n;
}

static bool home_visible(void)
{
  return !UI_OFF && ui_mode==UI_MENU && !field_help_open && menu_stack[menu_current_level]==menu_top;
}

// Update only elapsed time and the channel rows after a complete sweep.
// Keep the controls and an open Help page undisturbed.
static bool watch_refreshing;
static void refresh_watch(void)
{
  static systime_t last;
  static bool error;
  bool failed=sigint_ev_enabled && !sigint_ev_on;
  if (error!=failed) {
    error=failed;
    if (home_visible())
      draw_menu_mask(1u<<HOME_WATCH_TILE); // Refresh the card error on the Watch tile.
  }
  if (!UI_OFF && ui_mode==UI_MENU && menu_stack[menu_current_level]==menu_summary &&
      field_help_open!=1 && watch_end-last>=MS2ST(750)) {
    last=watch_end;
    watch_refreshing=true;
    if (field_help_open) watch_details(field_help_open-2);
    else draw_menu_mask((1u<<sigint_watch_n)-1);
    watch_refreshing=false;
  }
}

// Each bar spans one second. Keep the cutoff visible even on a quiet run.
static void watch_history(const watch_total *t,int x,int y,int w,int h,int bg)
{
  for (int i=0;i<20;i++) {
    int v=t->history[i], a=i*w/20, b=(i+1)*w/20;
    int size=v?2+(v-1)*(h-2)/100:0;
    if (size<h) ui_fill(x+a,y,b-a-1,h-size,tk[bg]);
    if (size) ui_fill(x+a,y+h-size,b-a-1,size,tk[v>=51?T_ACCENT:T_TEXT2]);
  }
  ui_fill(x,y+(h-1)/2-1,w,1,tk[T_OUTLINE]);
}

static void watch_line(int y,const char *s)
{
  int end=ui_text(&sfont_s14,s,10,y,tk[T_TEXT],tk[T_BG]);
  if (end<LCD_WIDTH) ui_fill(end,y,LCD_WIDTH-end,16,tk[T_BG]);
}

// Returns the width reserved on the second line of the header.
static int watch_log_status(void)
{
  if (!sigint_watch_scanning) {
    if (!watch_gap) return 0;
    ui_text(&sfont_s14,"Log incomplete",6,30,tk[T_ALARM],tk[T_BG]);
    return 122;
  }
  const char *status=!sigint_ev_enabled?"Log off":sigint_ev_on?"Logging":"SD ERROR";
  int color=!sigint_ev_enabled?T_TEXT2:sigint_ev_on?T_ACCENT:T_ALARM;
  ui_fill(6,30,68,16,tk[T_BG]);
  ui_text(&sfont_s14,status,6,30,tk[color],tk[T_BG]);
  return 78;
}

static void menu_home_button(void)
{
  ui_button(HOME_X,HOME_Y,HOME_W,HOME_H,-1,"Home",&sfont_s14,UB_NORMAL,false);
}

static void watch_details(unsigned channel)
{
  if (channel>=sigint_watch_n) return;
  watch_total *t=&watched[channel];
  char line[56];
  int gap=sigint_portrait?40:26, y=60;
  if (!watch_refreshing) {
    field_help_open=channel+2;
    ui_fill(0,0,LCD_WIDTH,LCD_HEIGHT,tk[T_BG]);
    plot_printf(line,sizeof line,"%.6QHz",sigint_watch_f[channel]);
    task_heading(line,TILE_BACK_X-4);
    tile_back(false);
    menu_home_button();
    ui_text(&sfont_s14,sigint_watch_scanning?"Channel details":"Watch results",LCD_WIDTH/2-32,30,tk[T_TEXT2],tk[T_BG]);
    watch_line(y+4*gap,"Last 20 s   Peak each second   Newest right");
    plot_printf(line,sizeof line,"Line %.0f dBm    Blank = no check",watch_level);
    watch_line(y+7*gap,line);
  }
  watch_log_status();
  if (!sigint_watch_scanning && !field_running())
    ui_button(LCD_WIDTH-140,HOME_Y,134,HOME_H,SI_PEAK,"Identify",&sfont_s14,UB_NORMAL,false);
  plot_printf(line,sizeof line,"%u of %u checks active",t->hits,t->checks);
  watch_line(y,t->checks?line:"No checks yet");
  if (t->checks) {
    plot_printf(line,sizeof line,"Strongest reading   %d dBm",t->peak);
    watch_line(y+gap,line);
    if (t->hits)
      plot_printf(line,sizeof line,"First   %us     Last   %us",
        (unsigned)((t->first-watch_since)/CH_CFG_ST_FREQUENCY),
        (unsigned)((t->last-watch_since)/CH_CFG_ST_FREQUENCY));
    watch_line(y+2*gap,t->hits?line:"No activity observed");
    systime_t wait=watch_end-t->checked;
    if (wait<t->gap) wait=t->gap;
    plot_printf(line,sizeof line,"Longest wait   %us",(unsigned)(wait/CH_CFG_ST_FREQUENCY));
    watch_line(y+3*gap,line);
  }
  watch_history(t,10,y+5*gap,LCD_WIDTH-20,2*gap-8,T_BG);
}
// Keep the cutoff centered. The numbers retain readings beyond the meter ends.
static int watch_position(int db,int width)
{
  int v=db-(int)watch_level+30;
  return v<=0?0:v>=60?width:v*width/60;
}

static void watch_db(int right,int y,int db,int color)
{
  char buf[8];
  plot_printf(buf,sizeof buf,"%d",db);
  int start=right-ui_text_w(&sfont_s14,buf);
  ui_fill(right-34,y,start-right+34,16,tk[T_SURFACE]);
  ui_text(&sfont_s14,buf,start,y,tk[color],tk[T_SURFACE]);
}

static void watch_tile(int x,int y,int w,int h,int index,bool focus)
{
  watch_total *t=&watched[index];
  char text[40];
  int right=x+w-8;
  if (!watch_refreshing) {
    ui_button(x,y,w,h,-1,NULL,&sfont_s14,UB_NORMAL,focus);
    format_mhz(text,sizeof text,"%u.%03u MHz",sigint_watch_f[index]);
    const sfont_t *font=ui_text_w(&sfont_s14,text)>w-54?&sfont_s10:&sfont_s14;
    ui_text(font,text,x+8,y+6,tk[T_TEXT],tk[T_SURFACE]);
  }
  const char *share="No data";
  if (t->checks) {
    unsigned pct=(unsigned)(100.0f*t->hits/t->checks+0.5f);
    if (t->hits && !pct) share="<1%";
    else if (pct==100 && t->hits<t->checks) share=">99%";
    else { plot_printf(text,sizeof text,"%u%%",pct); share=text; }
    watch_db(right,y+6,t->peak,T_ACCENT);
  }
  int end=ui_text(&sfont_s14,share,x+8,y+23,tk[T_TEXT2],tk[T_SURFACE]);
  ui_fill(end,y+23,right-34-end,16,tk[T_SURFACE]);
  x+=9;
  w-=18;
  if (!sigint_watch_scanning || watch_graph) {
    watch_history(t,x,y+44,w,h-52,T_SURFACE);
    return;
  }
  if (!t->checks) return;
  int color=t->hits && t->last==t->checked?T_ACCENT:T_TEXT2;
  watch_db(right,y+23,t->latest,color);
  int pos=watch_position(t->latest,w), peak=1+watch_position(t->peak,w-4);
  int height=h<80?10:24, top=y+(h+36-height)/2;
  ui_fill(x,top,pos,height,tk[color]);
  ui_fill(x+pos,top,w-pos,height,tk[T_SURFACE_HI]);
  ui_fill(x+w/2-2,top,4,height,tk[T_BG]);
  ui_fill(x+w/2-1,top-2,2,height+4,tk[T_TEXT]);
  // Cap the center tick when peak and cutoff coincide.
  if (peak==w/2-1) ui_fill(x+peak-2,top,6,3,tk[T_ACCENT]);
  else {
    ui_fill(x+peak-1,top,4,height,tk[T_BG]);
    ui_fill(x+peak,top,2,height,tk[T_ACCENT]);
    ui_fill(x+peak-1,top,4,3,tk[T_ACCENT]);
  }
}

static int field_body(const char *lines,int y);

// Reserve equal side margins for the status icons and navigation.
// A second paging key may narrow the available title area.
static void task_heading(const char *title,int right)
{
  int width=right-74;
  const sfont_t *font=&sfont_m22;
  if (ui_text_w(font,title)>width) font=&sfont_s14;
  if (ui_text_w(font,title)>width) font=&sfont_s10;
  int w=ui_text_w(font,title);
  int x=(LCD_WIDTH-w)/2;
  if (x+w>right) x=right-w;
  draw_status(6,4);
  ui_text_clip(font,title,x<74?74:x,2+(24-font->height)/2,tk[T_TEXT],tk[T_BG],right);
}

// On-demand only. Never keep a FatFs object across a draw or a sweep.
// The decoded tip already occupies field_line. Replace it only on success.
static const char *card_help(unsigned slot, uint32_t expected, const char *tip)
{
  _Static_assert(sizeof(FATFS)+sizeof(FIL)+sizeof field_line <= sizeof spi_buffer,
                 "Help page overlaps FatFs");
  if (field_running()) return tip;
  char name[] = "RRSA/HELP/00.TXT";
  name[10] += slot/10;
  name[11] += slot%10;
  unsigned n=read_asset(name,sizeof field_line-1,expected);
  if (!n) return tip;
  const unsigned char *page=(const unsigned char *)spi_buffer;
  for (unsigned i=0;i<n;i++)
    if (page[i]!='\n' && (page[i]<32 || page[i]>126)) return tip;
  memcpy(field_line,page,n);
  field_line[n]=0;
  return field_line;
}

static void field_page(const char *title,const char *body)
{
  field_help_open=true;
  ui_fill(0,0,LCD_WIDTH,LCD_HEIGHT,tk[T_BG]);
  task_heading(title,TILE_BACK_X-4);
  field_body(body,56);
  tile_back(false);
  menu_home_button();
}

static void file_help(void)
{
  field_page("Files",browse_only ?
    FT(read_files,"Tap for date and size. Read files on a computer.") :
    keypad_mode==FMT_CFG_FILE ? FT(restore_files,"Tap twice to restore this unit only. Restart after restore.") :
#ifdef __SD_FIRMWARE_UPDATE__
    keypad_mode==FMT_BIN_FILE ? FT(update_files,"Check the version before confirming.") :
#endif
    FT(manage_files,"Choose Delete or Rename, then a CSV. Tap twice to delete. Back cancels."));
}

static void field_about(void)
{
  plot_printf(field_line,sizeof field_line,"%s%s\n%s\n%s\n%s\n%s\n%s",info_about[0],hw_text,
              TINYSA_VERSION,get_hw_version_text(),info_about[1],info_about[2],info_about[3]);
  field_page("Radio Recce SA",field_line);
}

static void field_help(const menuitem_t *m)
{
  watch_pending_delete=-1;
  // Resolve shared pages before looking up the compressed Help text.
  if (spectrum_ranges(m)) m=menu_sigint_bands;
  if (m==watch_empty) m=menu_sigint_watch;
  if (m==menu_calibrate_normal || m==menu_calibrate_harmonic) m=menu_calibrate;
  if (m==menu_summary && !sigint_watch_scanning) m=watch_confirm;
  static const struct { const menuitem_t *menu; const char *text; } local[]={
    {menu_backup, GUIDE(backup, "Backup and recovery\nBack up settings and calibration. Only restore this unit. Tap twice to replace settings. Restart after restore.")},
    {menu_sigint_setup, GUIDE(hardware, "Device\nCheck UTC first. Boot to Spectrum skips Home. Update in landscape.")},
    {ultra_confirm, GUIDE(ultra_range, "Ultra mode\nEnable keeps Ultra on. Brief or wide signals may show false peaks. Recheck a narrower range.\nTurn Ultra off in Settings > RF calibration.")},
    {menu_sigint_expert, GUIDE(rfcal, "RF calibration\nBack up first. Ultra resets receiver settings. Touch calibration is in Settings > Display.")},
    {menu_sigint_sd, GUIDE(sd, "Storage\nRecord interval sets how often Spectrum saves sweeps. Manual log tracks events outside Watch.\nUSB transfer pauses measurements. Eject on the PC before leaving.")},
    {watch_edit, GUIDE(edit, "Change channels\nSave totals or lose this run. Back cancels.")},
    {menu_summary, GUIDE(history, "Reading Watch\n14 of 32 checks hit cutoff = 44%. Airtime is unknown.\nTop = peak dBm. Below = latest. Line = cutoff.\nLast 20 s = peak per second. Blank = no check. Tap for details.\nLogging saves events. Coarse channels may overlap.")},
    {menu_top, GUIDE(home, "Tasks and settings\nSurvey finds activity. Watch checks a list.\nHunt tracks power. Compare shows changes.\nSpectrum plots signals. Back closes Help.\nHome pauses Survey. Watch continues.\nUTC? Saved times may be wrong.\nSettings > Device > Date and time")},
    {menu_rbw, GUIDE(resolution, "Resolution\nLower separates close peaks but slows sweeps. Auto follows the range.")},
    {menu_atten, GUIDE(atten, "Attenuation\nAuto or fixed input reduction in dB.")},
    {menu_reflevel, GUIDE(top, "Top level\nTop of graph in dBm. Auto adjusts it. Manual fixes it. Watch cutoff stays the same.")},
    {menu_date_time, GUIDE(utc, "UTC\nEnd Watch first. Z is UTC.")},
    {menu_selftest_confirm, GUIDE(test, "Self test\nConnect CAL to RF before testing. Back cancels.")},
    {menu_actual_power, GUIDE(power, "Level correction\nEnter known dBm. Back cancels.")},
    {menu_calibrate_reset_confirm, GUIDE(erase, "Reset calibration\nReset erases calibration. Back up first.")},
    {menu_calibrate, GUIDE(level, "Level calibration\nBack up first. Use the source shown for the range. Back cancels.")},
    {task_conflict, GUIDE(busy, "Receiver busy\nBack keeps tasks running. Switching stops recording, logs, audio, Hunt and alarms. Watch totals stay available.")},
    {NULL, GUIDE(marker, "Marker\nChoose marker or trace.")},
  };
  static const struct { const menuitem_t *menu; const char *text; unsigned slot; uint32_t crc; } optional[]={
    {menu_device, GUIDE(device, "Settings\nDisplay controls the screen. Receiver Info adjusts the sweep. Watch & alerts sets the cutoff.\nStorage manages files. For UTC use Device > Date and time. Device also handles startup and backups. RF calibration affects readings."), HELP_device},
    {menu_graph, GUIDE(graph, "Graph style\nThe waterfall shows recent sweeps. Large meter replaces it with a level display. Trace only gives the graph more space."), HELP_graph},
    {menu_sigint_view, GUIDE(display, "Display\nGraph style selects the waterfall or meter. Level line shows the Watch cutoff without changing it. Grid lines set the number of divisions. Touch calibration aligns taps."), HELP_display},
    {menu_sigint_light, GUIDE(light, "Day / Night\nSwitch Night mode on for red or off for Day. Choose brightness for that mode. Each keeps its own setting."), HELP_light},
    {data_files, GUIDE(files, "Data files\nRecordings lists Spectrum files by last change. All CSV files includes renamed files on the card root.\nTap for date and size. Manage files in Settings under Storage."), HELP_files},
    {menu_hunt_options, GUIDE(hunt_options, "Marker tools\nPrepare a marker before Hunt. Follow strongest moves the marker. Narrow and Widen change the view. Send queues a frequency without confirming reception."), HELP_hunt_options},
    {menu_sweep_speed, GUIDE(speed, "Sweep speed\nNormal is the usual choice. Fast checks the range sooner. Precise gives the receiver more time to settle.\nSweep time shows the measured duration of one pass."), HELP_speed},
    {menu_sigint_info, GUIDE(info, "Receiver Info\nResolution separates close peaks. Attenuation reduces input level. Top sets the graph ceiling. Sweep speed sets the pace. The filter can reduce false peaks. Leave it on Auto if unsure. Battery is read only."), HELP_info},
    {menu_field_limits, GUIDE(limits, "Custom range\nSet Start and Stop. Tap MHz after each frequency. Start scanning opens the live view. Back keeps edited limits."), HELP_limits},
    {menu_custom, GUIDE(custom, "Custom range\nStart and Stop set the lowest and highest frequencies in Spectrum.\nChoose duration sets how long to check this range."), HELP_custom},
    {menu_sigint_hunt, GUIDE(hunt, "Hunt one signal\nPick a survey reading or start at the frequency shown.\nZero is your best level. A nearby signal can take over. Strength gives no distance or direction.\nHome keeps Hunt running. Stop hunt restores the view."), HELP_hunt},
    {menu_sigint_watch, GUIDE(watch, "Using Watch\nUse Find in range to run a survey. Tap a reading, then Add to list. Or type a frequency in My channels.\nCompare % to see which channel reached the cutoff most often. Set it in Settings under Watch & alerts. End watch keeps results."), HELP_watch},
    {menu_sigint_watchlist, GUIDE(channels, "My channels\nType a frequency or use the marker from Spectrum. The list is saved to SD.\nStart watch checks the whole list. Tap a channel twice to remove it. Changing the list clears Watch results."), HELP_channels},
    {menu_tools, GUIDE(tools, "Spectrum tools\nRecordings shows file details. Read sweep data on a computer. Keep peaks holds the strongest trace. Hide controls gives you more room. Tap to bring them back.\nLock touch blocks taps. Press the jog wheel once to unlock."), HELP_tools},
    {menu_sigint_bands, GUIDE(spectrum, "Spectrum ranges\nTap a preset or use Custom range to set both limits. The band name is a frequency clue. It cannot identify a source.\nTap a waterfall point to pause at its time and frequency."), HELP_spectrum},
    {menu_watch_options, GUIDE(alarms, "Watch & alerts\nAlarm beep sounds when a peak reaches the cutoff. Reset restores -80 dBm. Survey uses its own cutoff.\nLog new watches sets the default. Log this run affects only the current Watch."), HELP_alarms},
    {watch_confirm, GUIDE(csv, "Watch results\n% shows how often checks reached the cutoff. Top right holds peak dBm. Bars show the last 20 seconds. Tap for exact counts.\nSave CSV saves totals only in SUMMARY.CSV. Back keeps results. Discard clears only this run."), HELP_csv},
  };
  const char *guide=NULL;
  for (unsigned i=0;i<sizeof optional/sizeof optional[0];i++) {
    if (optional[i].menu!=m) continue;
    guide=card_help(optional[i].slot,optional[i].crc,field_decode(optional[i].text));
    break;
  }
  if (!guide) {
    unsigned i=0;
    while (local[i].menu && local[i].menu!=m) i++;
    guide=field_decode(local[i].text);
  }
  field_page(guide,strchr(guide,'\n')+1);
}

// Home can stay open across midnight or a clock correction. Read TR then DR
// together and cache only what is visible, including the unset-date warning.
static void home_clock(bool full)
{
  static int shown;
  int now=rtc_get_tr_bin();
  int value=sigint_clock_unset()?-1:now>>8;
  if (!full && value==shown) return;
  shown=value;
  char text[8];
  const char *clock="Set UTC in Settings";
  if (value>=0) {
    plot_printf(text,sizeof text,"%02d:%02dZ",RTC_TR_HOUR(now),RTC_TR_MIN(now));
    clock=text;
  }
  if (!full) ui_fill(LCD_WIDTH/2-80,29,160,sfont_s14.height,tk[T_BG]);
  ui_text(&sfont_s14,clock,(LCD_WIDTH-ui_text_w(&sfont_s14,clock))/2U,29,tk[T_ACCENT],tk[T_BG]);
}

static void field_nav(const menuitem_t *m)
{
  int y=m==menu_top?0:HOME_Y;
  ui_fill(0,y,LCD_WIDTH,TILE_TOP,tk[T_BG]);
  if ((m==menu_top || m==menu_sigint_sd) && !field_running() && !card_checked && SD_Inserted())
    read_card_space();
  if (m==menu_top) {
    task_heading("Radio Recce SA",TILE_BACK_X-4);
    home_clock(true);
  } else {
    menu_home_button();
  }
  ui_button(LCD_WIDTH-70,y,64,52,-1,"Help",&sfont_s14,UB_NORMAL,false);
}

static void home_draw(uint32_t mask)
{
  static const char *const hints[]={"What's active?","Check channels","Find a source",
    "What changed?","Live view","Device"};
  static const uint8_t icons[]={SI_BANDS,SI_BELL,SI_CHEV,SI_PREV,SI_PEAK,SI_MENU};
  _Static_assert(sizeof menu_top / sizeof menu_top[0]==HOME_TILES+1 && sizeof hints / sizeof hints[0]==HOME_TILES &&
                 sizeof icons / sizeof icons[0]==HOME_TILES, "Home tiles must match the menu");
  const char *run=field_running();
  if (mask==UINT32_MAX) {
    ui_fill(0,TILE_TOP,LCD_WIDTH,LCD_HEIGHT-TILE_TOP,tk[T_BG]);
    field_nav(menu_top);
  }
  for (int i=0;i<HOME_TILES;i++) {
    if (!(mask & (1u<<i))) continue;
    home_rect box=home_bounds(i);
    int x=box.x,y=box.y,w=box.w+6,h=box.h+6;
    int cx=x+(w-6)/2,cy=y+(h-6)/2;
    const char *s=menu_top[i].label,*hint=NULL;
    if (i==HOME_SURVEY_TILE && field_shelved) {
      s="Continue survey";
      hint="Paused";
    } else if (i==HOME_WATCH_TILE && sigint_watch_scanning) {
      s="Back to Watch";
      hint=sigint_ev_enabled && !sigint_ev_on?"SD ERROR":"Watching";
    } else if (i==HOME_HUNT_TILE && wd_state) {
      s="Back to Hunt";
      hint="Running";
    } else if (i==HOME_SPECTRUM_TILE) {
      if (sigint_rec_error) hint="SD ERROR";
      else if (sigint_rec) hint="Recording";
      else if (!field_shelved && !sigint_watch_scanning && !wd_state) hint=run;
    }
    uint16_t fill=tk[T_SURFACE],fg=tk[hint?T_ACCENT:T_TEXT];
    if (!hint) hint=hints[i];
    ui_box(x,y,w-6,h-6,6,i==selection?3:1,tk[i==selection?T_FOCUS:T_OUTLINE],fill,tk[T_BG]);
    int id=icons[i],size=ui_icon_size(id);
    ui_icon(id,cx-size/2,cy-22-size/2,tk[T_ACCENT],fill);
    const sfont_t *font=sigint_portrait || ui_text_w(&sfont_m22,s)>w-14?&sfont_s14:&sfont_m22;
    ui_text(font,s,cx-ui_text_w(font,s)/2,cy-8,fg,fill);
    font=ui_text_w(&sfont_s14,hint)>w-14?&sfont_s10:&sfont_s14;
    ui_text(font,hint,cx-ui_text_w(font,hint)/2,cy+17,tk[T_TEXT2],fill);
  }
}

// Keep header controls in the menu order for the jog wheel. Drawing and
// hit testing use the same grid size even as the channel list changes.
static int tile_layout(const menuitem_t *menu, bool *back_last,int *cols,int *rows,int *top)
{
  int n=tile_menu_count(menu,back_last);
  *top=tile_heading(menu)?TILE_TOP:0;
  if (*top) {
    *back_last=false;
    n=menu==menu_summary?sigint_watch_n:n-1;
  }
  tile_grid(n,cols,rows);
  if (*top && n<=3) {
    *cols=sigint_portrait?1:n;
    *rows=sigint_portrait?n:1;
  }
  return n;
}

// Put Cancel last on screen while retaining its earlier, safer jog position.
// This same swap maps a touched cell back to its original menu item.
static int confirmation_cell(const menuitem_t *menu,int i)
{
  if ((menu==watch_confirm && i<2) || (menu==ultra_confirm && i>=2 && i<4))
    return i^1;
  return i;
}

static void tile_header(const menuitem_t *menu)
{
  char line[48];
  const char *title=tile_heading(menu);
  if (menu==task_conflict) {
    const char *task=sigint_watch_scanning?"Watch":field_running();
    if (task) title=task;
  }
  int mid=sigint_portrait?TILE_BACK_X/2:LCD_WIDTH/2;
  if (menu==menu_summary) {
    // A channel without a usable sample can miss an otherwise complete sweep.
    unsigned n=watched[0].checks;
    char total[20];
    plot_printf(total,sizeof total,n==1?"1 check":"%u checks",n);
    for (int i=1;i<sigint_watch_n;i++)
      if (watched[i].checks!=n) { strcpy(total,"Checks vary"); break; }
    plot_printf(line,sizeof line,"%us  %s  Cutoff %.0fdBm%s",
      (unsigned)((watch_end-watch_since)/CH_CFG_ST_FREQUENCY),total,watch_level,
      watch_coarse?"  Coarse":"");

  } else if (menu==menu_sigint_watchlist)
    plot_printf(line,sizeof line,"%d of %d   %s",sigint_watch_n,WATCH_MAX,
                sigint_watch_n?"Tap twice to remove":"Add a channel");
  else line[0]=0;
  if (!watch_refreshing) task_heading(title,TILE_BACK_X-4);
  else draw_status(6,4);
  if (*line) {
    int left=menu==menu_summary?watch_log_status():0;
    if (left>78 && sigint_portrait)
      plot_printf(line,sizeof line,"%us  %.0fdBm",(unsigned)((watch_end-watch_since)/CH_CFG_ST_FREQUENCY),watch_level);
    ui_fill(left,30,TILE_BACK_X-left,20,tk[T_BG]);
    const sfont_t *font=ui_text_w(&sfont_s14,line)>TILE_BACK_X-left?&sfont_s10:&sfont_s14;
    int x=(left? (TILE_BACK_X+left)/2:mid)-ui_text_w(font,line)/2;
    ui_text_clip(font,line,x>left?x:left,30,tk[T_TEXT2],tk[T_BG],TILE_BACK_X);
  }
}

static void draw_menu_tiles(const menuitem_t *menu, uint32_t mask)
{
  bool back_last;
  if (menu==menu_top) { home_draw(mask); return; }
  int cols, rows, top;
  int n=tile_layout(menu,&back_last,&cols,&rows,&top);
  const int cells = cols * rows, x0 = tile_x0(), px = tile_px(cols), py = tile_py(rows,top);
  if (top) {
    int back=current_menu_get_count()-1;
    if (mask==UINT32_MAX) { field_nav(menu); ui_fill(0,0,LCD_WIDTH,top,tk[T_BG]); }
    if (mask==UINT32_MAX || watch_refreshing) tile_header(menu);
    if (mask&(1u<<back)) tile_back(selection==back);
    if (menu==menu_summary && !watch_refreshing) {
      const char *left=sigint_watch_scanning?(watch_graph?"Meters":"Last 20 s"):"Save CSV";
      const char *right=sigint_watch_scanning?"End watch":"Discard";
      for (int i=0;i<2;i++)
        ui_button(i?WATCH_RIGHT_X:WATCH_ACTION_X,HOME_Y,WATCH_ACTION_W,HOME_H,-1,
                  i?right:left,&sfont_s14,UB_NORMAL,selection==n+i);
    }
  }
  const int tw = px - TILE_GAP, th = py - TILE_GAP;
  if (mask == (uint32_t)-1) {
    // Footer and gaps only: tiles are drawn straight over whatever was there
    // (clearing the whole screen first made every tap flash).
    if (!top) field_nav(menu);
    uint16_t bg = tk[T_BG];
    ui_fill(0, top, x0, HOME_Y - top, bg);
    for (int c = 0; c < cols; c++) {
      int gx = x0 + c * px + tw;
      ui_fill(gx, top, c == cols - 1 ? LCD_WIDTH - gx : TILE_GAP, HOME_Y - top, bg);
    }
    for (int r = 0; r < rows; r++) {
      int gy = top + r * py + th;
      ui_fill(0, gy, LCD_WIDTH, r == rows - 1 ? HOME_Y - gy : TILE_GAP, bg);
    }
    int first_free = back_last ? n - 1 : n, last_free = back_last ? cells - 1 : cells;
    for (int e = first_free; e < last_free; e++)                       // unused cells
      ui_fill(x0 + (e % cols) * px, top + (e / cols) * py, tw, th, bg);
    if (menu==menu_summary && cells>n) {
      int x=x0+(cols-1)*px+12,y=top+(rows-1)*py+(th-54)/2;
      ui_text(&sfont_s14,"Peak (top)",x,y,tk[T_ACCENT],bg);
      ui_text(&sfont_s14,sigint_watch_scanning && !watch_graph?"Latest (below)":"Last 20 s",x,y+19,tk[T_TEXT2],bg);
      ui_text(&sfont_s14,"Line = cutoff",x,y+38,tk[T_TEXT],bg);
    }
  }
  ui_button_t button;
  char buf[40];
  const menuitem_t *m = menu;
  int sub_item = 0;
  for (int i = 0; m && i < n; m = menu_next_item(m, &sub_item), i++) {
    if (i < 32 && (mask & (1u << i)) == 0)
      continue;
    button.icon = BUTTON_ICON_NONE;
    button.border = 0;
    button.bg = LCD_MENU_COLOR;
    button.fg = LCD_MENU_TEXT_COLOR;
    menu_item_modify_attribute(menu, i, &button);
    const char *text;
    if (MT_MASK(m->type) == MT_ADV_CALLBACK || (MT_MASK(m->type) == MT_TITLE && m->reference != 0)) {
      menuaction_acb_t cb = (menuaction_acb_t)m->reference;
      if (cb) (*cb)(i, (m->type & MT_REPEATS) ? (m->data & 0x0f) + sub_item : m->data, &button);
      if (m->label != MT_CUSTOM_LABEL)
        plot_printf(button.text, sizeof(button.text), m->label, button.param_1.u);
      text = button.text;
    } else
      text = m->label;
    if (MT_MASK(m->type) == MT_KEYPAD) {
      const menuitem_t *k = m;
#ifdef __BURST__
      k = burst_item(k);
#endif
      plot_printf(button.text, sizeof button.text, k->label, field_numeric_label(k->data));
      text = button.text;
    }
    // ---- kind and state
    bool back = tile_is_back(m);
    int kind = UT_PLAIN;
    bool on = button.bg == LCD_MENU_ACTIVE_COLOR;
    switch (button.icon) {
    case BUTTON_ICON_CHECK: case BUTTON_ICON_CHECK_AUTO: case BUTTON_ICON_CHECK_MANUAL:
      on = true;
      kind = UT_TOGGLE; break;
    case BUTTON_ICON_NOCHECK:
      kind = UT_TOGGLE; break;
    case BUTTON_ICON_GROUP_CHECKED:
      on = true;
      kind = UT_RADIO; break;
    case BUTTON_ICON_GROUP:
      kind = UT_RADIO; break;
    }
    if (menu==menu_sigint_sd && m->reference==menu_sigint_evlog_acb && sigint_watch_scanning) kind=UT_TITLE;
    if (kind == UT_PLAIN && (MT_MASK(m->type) == MT_SUBMENU || MT_MASK(m->type) == MT_KEYPAD || m->reference==menu_sigint_watchlist_open_cb || m->reference==open_watch_results || m->reference==field_open))
      kind = UT_SUB;
    if (menu==menu_sigint_info)
      kind=i==INFO_BATTERY ? UT_TITLE : i==INFO_SPUR ? UT_PLAIN : UT_SUB;
    if (MT_MASK(m->type) == MT_TITLE) kind = UT_TITLE;
    if (back) { kind = UT_BACK; on = false; }
    if (text == NULL) text = "";
    while (*text == ' ' || (back && *text && (uint8_t)*text < 0x20)) text++;   // the back icon replaces the arrow
    if (kind == UT_TOGGLE && strchr(text, '\b') == NULL) {   // a switch says ON / OFF under its label
      const char *st = !on ? "OFF" : (button.icon == BUTTON_ICON_CHECK_AUTO ? "AUTO" :
                                     (button.icon == BUTTON_ICON_CHECK_MANUAL ? "MANUAL" : "ON"));
      plot_printf(buf, sizeof buf, "%s\b%s", text, st);
      text = buf;
    }
    bool dim = button.fg == LCD_DARK_GREY;
    // a trace colour from the callback (trace pages): a swatch in the top right corner
    bool swatch = button.bg != LCD_MENU_COLOR && button.bg != LCD_MENU_ACTIVE_COLOR;

    bool focus = i == selection && kind != UT_TITLE;
    int cell = (back_last && i == n - 1) ? cells - 1 : confirmation_cell(menu,i);
    int x = x0 + (cell % cols) * px, y = top + (cell / cols) * py;
    if (m==menu_summary) watch_tile(x,y,tw,th,sub_item,focus);
    else if (m->reference==open_watch_results ||
             (m->reference==menu_sdcard_browse_cb && m->data==FMT_RECORDINGS))
      ui_button(x,y,tw,th,SI_CLOCK,text,
                &sfont_s14,UB_NORMAL,focus);
    else ui_tile(x, y, tw, th, text, kind, on, focus, dim);
    if (swatch) {
      int in = focus ? 4 : 0;
      ui_fill(x + tw - in - 7 - 14, y + in + 8, 14, 8, GET_PALTETTE_COLOR(button.bg));
    }
  }
}

__attribute__((noinline,noclone)) static void menu_apply_touch_tiles(int touch_x, int touch_y)
{
  bool back_last;
  int cols, rows, top;
  const menuitem_t *page=menu_stack[menu_current_level];
  int n=tile_layout(page,&back_last,&cols,&rows,&top);
  if (field_help_open) {
    if (!touch_confirmed()) return;
    if (!tile_back_hit(touch_x,touch_y)) {
      if (field_help_open>1 && !field_running() && touch_y>=HOME_Y &&
          touch_y<HOME_Y+HOME_H && touch_x>=LCD_WIDTH-140 && touch_x<LCD_WIDTH-6) {
        identify_watch(field_help_open-2);
        return;
      }
      if (touch_y>=HOME_Y && touch_y<HOME_Y+HOME_H && touch_x>=HOME_X && touch_x<HOME_X+HOME_W) {
        field_help_open=0;
        survey_home();
      }
      return;
    }
    field_help_open=false;
    draw_menu();
    return;
  }
  int nav_y=page==menu_top?0:HOME_Y;
  if (touch_y>=nav_y && touch_y<nav_y+TILE_TOP) {
    if (!touch_confirmed() || touch_y>=nav_y+HOME_H) return;
    if (page==menu_summary && touch_x>=WATCH_ACTION_X && touch_x<LCD_WIDTH-WATCH_ACTION_X) {
      if (touch_x<WATCH_ACTION_X+WATCH_ACTION_W) menu_invoke(n);
      else if (touch_x>=WATCH_RIGHT_X) menu_invoke(n+1);
    }
    else if (touch_x>=LCD_WIDTH-70 && touch_x<LCD_WIDTH-6) field_help(page);
    else if (page!=menu_top && touch_x>=HOME_X && touch_x<HOME_X+HOME_W) survey_home();
    return;
  }
  if (page==menu_top) {
    int x=touch_x,y=touch_y;
    if (!touch_confirmed()) return;
    for (int i=0;i<HOME_TILES;i++) {
      home_rect box=home_bounds(i);
      if (x>=box.x && x<box.x+box.w && y>=box.y && y<box.y+box.h) {
        selection=i;
        menu_invoke(i);
        break;
      }
    }
    return;
  }
  if (touch_y<top) {
    if (touch_confirmed() && tile_back_hit(touch_x,touch_y)) menu_invoke(current_menu_get_count()-1);
    return;
  }
  int x=touch_x-tile_x0(), y=touch_y-top;
  int w=tile_px(cols),h=tile_py(rows,top);
  if (x<0 || x>=w*cols || y>=h*rows || x%w>=w-TILE_GAP || y%h>=h-TILE_GAP) return;
  int col=x/w,row=y/h;
  int cell = row * cols + col, i = confirmation_cell(page,cell);
  if (back_last) {
    if (cell == cols * rows - 1) i = n - 1;
    else if (cell >= n - 1) i = n;      // an empty cell
  }
  if (i >= n) return;                 // blank space is inert
  int sub_item;
  const menuitem_t *m = current_menu_item(i, &sub_item);
  if (m == NULL || MT_MASK(m->type) == MT_TITLE)
    return;
  menu_select_touch(m, i, 0);
}

// ===[SIGINT BOTTOM BAR]========================================================
// Live and history share the first four actions.
enum { BAR_HOME, BAR_PAUSE, BAR_PEAK, BAR_ZOOM, OLDER, NEWER,
       BAR_BACK, BAR_TOOLS, BAR_BAND, AUDIO_TOGGLE, ADD, CANCEL, HUNT_TONE, HUNT_RESET, HUNT_STOP, BAR_RECORD };
bool sigint_bands_from_bar = false;

// Keep the peak sample and its time aligned with each displayed waterfall row.
// The LCD already holds the relative trace. Never copy it into measured[].
typedef struct {
  uint16_t bin;
  int16_t level;
  systime_t stamp;
} sweep_peak;
static sweep_peak peaks[128];
static int16_t rows, cursor, picked_bin;
static freq_t picked;
// Leftmost source column of a 4x history view, or -1 for the full span.
static int16_t zoom_left = -1;
static bool clear_waterfall;
bool spectrum_clear_pending(void)
{
  bool pending=clear_waterfall;
  clear_waterfall=false;
  return pending;
}
#define WF_TOP (OFFSETY + graph_bottom)
void spectrum_reset(void)
{
  rows = 0;
  clear_waterfall = true;
  zoom_left = -1;
  history_row = quick = -1;
  jog_freq = axis_click = false;
}
void spectrum_row(int trace)
{
  if (!sigint_main_screen() || setting.normalized[trace] || setting.subtract[trace]) {
    rows = 0;
    return;
  }
  int n = CHART_BOTTOM - WF_TOP;
  if (n > 128)
    n = 128;
  if (n <= 0)
    return;
  if (rows < n)
    rows++;
  if (rows > n)
    rows = n;
  memmove(peaks + 1, peaks, (rows - 1) * sizeof *peaks);
  int b = 0;
  for (int i = 1; i < sweep_points; i++)
    if (measured[trace][i] > measured[trace][b])
      b = i;
  // Use the high bit of the sample index for the same quiet test as the live header.
  float v=measured[trace][b];
  peaks[0] = (sweep_peak){b | (v-simple_floor(trace,b)<10 ? 0x8000 : 0),(int)v,chVTGetSystemTimeX()};
}
static bool pinned(void)
{
  return active_marker != MARKER_INVALID && !(markers[active_marker].mtype & M_TRACKING);
}
static void select_bin(int i)
{
  if (active_marker == MARKER_INVALID)
    active_marker = 0;
  markers[active_marker].enabled = true;
  markers[active_marker].mtype &= ~M_TRACKING;
  set_marker_index(active_marker, i);
  if (history_row < 0)
    redraw_marker(active_marker);
}
// The waterfall uses 32 colours plus the blank background. Keep the two
// strips under the cursor outside spi_buffer, which is shared by all drawing.

// A row uses only the front of the SPI buffer. Cache the reverse palette
// behind it for this read, so large windows need no per-pixel colour search.
static unsigned history_hash(uint16_t c)
{
  return ((uint32_t)c*2654435761u)>>24;
}
// There is no second framebuffer. Each paused pixel carries its original
// 5-bit palette index in the low RGB bits of the expanded view. Read the
// entire source row before overwriting it. No SD writes or cumulative loss.
static int source_x(int x)
{
  return zoom_left<0 ? x : zoom_left+x/4;
}
static int display_x(int x)
{
  return zoom_left<0 ? x : (x-zoom_left)*4;
}
static void read_history(int row)
{
  ili9341_read_memory(OFFSETX,WF_TOP+row,WIDTH,1,spi_buffer);
  uint8_t *lookup=(uint8_t *)(spi_buffer+LCD_WIDTH_MAX);
  if (zoom_left<0) {
    memset(lookup,32,256);
    for (int q=0; q<32; q++) {
      uint8_t h=history_hash(sigint_wf_color(q*8));
      while (lookup[h]!=32) h++;
      lookup[h]=q;
    }
  }
  for (int i=0; i<WIDTH; i++) {
    uint16_t c=spi_buffer[i];
    if (zoom_left<0) {
      uint8_t h=history_hash(c);
      while (lookup[h]!=32 && sigint_wf_color(lookup[h]*8)!=c) h++;
      field_scratch.crosshair.row[i]=lookup[h];
    } else {
      field_scratch.crosshair.row[i]=(!sigint_night && c==tk[T_BG]) ? 32 : ((c>>3)&1) | ((c>>12)&6) | ((c>>5)&24);
    }
  }
}
static void paint_history(int row,int left)
{
  const uint8_t *q=field_scratch.crosshair.row;
  for (int i=0; i<WIDTH; i++) {
    int v=left<0 ? q[i] : q[left+i/4];
    uint16_t c=v==32 ? tk[T_BG] : sigint_wf_color(v*8);
    if (left>=0) {
      unsigned code=q[i]&31;
      c=(c & ~RGB565(8,12,24)) | ((code&1)<<3) | ((code&6)<<12) | ((code&24)<<5);
    }
    spi_buffer[i]=c;
  }
  ili9341_bulk(OFFSETX,WF_TOP+row,WIDTH,1);
}
static void history_window(int left)
{
  if (left==zoom_left) return;
  // Only the newest 128 rows have timestamps. Older visible rows still
  // share the same horizontal scale, including on the large waterfall.
  int height=rows<128 ? rows : CHART_BOTTOM-WF_TOP;
  for (int i=0; i<height; i++) {
    read_history(i);
    // On a tall waterfall older rows may not have filled yet.
    if (i<rows || field_scratch.crosshair.row[0]!=32)
      paint_history(i,left);
  }
  zoom_left=left;
}
static void erase_crosshair(void)
{
  int h=CHART_BOTTOM-WF_TOP;
  memcpy(spi_buffer,field_scratch.crosshair.col,h*sizeof(uint16_t));
  ili9341_bulk(OFFSETX+display_x(cursor*WIDTH/sweep_points),WF_TOP,1,h);
  paint_history(history_row,zoom_left);
}
static void leave_history(void)
{
  erase_crosshair();
  history_window(-1);
  history_row=-1;
}
static void draw_crosshair(int x)
{
  int height=CHART_BOTTOM-WF_TOP;
  int y=WF_TOP+history_row;
  ili9341_read_memory(OFFSETX+x,WF_TOP,1,height,spi_buffer);
  memcpy(field_scratch.crosshair.col,spi_buffer,height*sizeof(uint16_t));
  uint16_t line=sigint_night ? RGB565(180,0,0) : RGB565(255,255,255);
  ui_fill(OFFSETX,y,WIDTH,1,line);
  ui_fill(OFFSETX+x,WF_TOP,1,height,line);
  // Highlight only pixels on the saved strips, including at chart edges.
  int left=x<4 ? 0 : x-4, right=x+4<WIDTH ? x+4 : WIDTH-1;
  int top=y-4<WF_TOP ? WF_TOP : y-4, bottom=y+4<CHART_BOTTOM ? y+4 : CHART_BOTTOM-1;
  ui_fill(OFFSETX+left,y,right-left+1,1,tk[T_ACCENT]);
  ui_fill(OFFSETX+x,top,1,bottom-top+1,tk[T_ACCENT]);
}
static void browse(int r)
{
  if (history_row >= 0)
    erase_crosshair();
  if (r < 0)
    r = 0;
  if (r >= rows)
    r = rows - 1;
  history_row = r;
  sweep_peak p = peaks[r];
  bool quiet=p.bin&0x8000;
  p.bin&=0x7fff;
  cursor = pinned() ? markers[active_marker].index : p.bin;
  int x = cursor * WIDTH / sweep_points;
  if (zoom_left>=0 && (x<zoom_left || x>source_x(WIDTH-1))) {
    int left=x-WIDTH/8, max=(WIDTH-1)-(WIDTH-1)/4;
    history_window(left<0 ? 0 : left>max ? max : left);
  }
  uint16_t bg = tk[T_BG];
  char buf[40];
  ui_fill(0, 0, LCD_WIDTH, WF_TOP, bg);
  unsigned elapsed = (peaks[0].stamp - p.stamp) / (CH_CFG_ST_FREQUENCY / 100);
  char freq[20];
  plot_printf(buf, sizeof buf, "%u.%02u s back", elapsed / 100, elapsed % 100);
  format_mhz(freq, sizeof freq, "%u.%03u MHz",
             getFrequency(cursor) + setting.frequency_offset - FREQUENCY_SHIFT);
  const char *word="--";
  int bars=cursor==p.bin ? simple_strength(p.level,quiet?p.level:-200,false,&word) : -1;
  draw_status(6,4);
  char level[16]="--";
  if (cursor==p.bin) plot_printf(level,sizeof level,"%d dBm",p.level);
  simple_readout(buf,freq,word,bars,level);
  if (zoom_left<0)
    sigint_draw_info_line();
  else {
    ui_fill(0,CHART_BOTTOM+1,LCD_WIDTH,SCREEN_BOTTOM-CHART_BOTTOM-1,tk[T_BG]);
    for (int side=0; side<2; side++) {
      int bin=(source_x(side ? WIDTH-1 : 0)*sweep_points+WIDTH-1)/WIDTH;
      if (bin>=sweep_points) bin=sweep_points-1;
      sigint_hz(buf,sizeof buf,getFrequency(bin)+setting.frequency_offset-FREQUENCY_SHIFT,3);
      ui_text(&sfont_s14,buf,side ? LCD_WIDTH-6-ui_text_w(&sfont_s14,buf) : 6,
              CHART_BOTTOM+3,tk[T_TEXT2],tk[T_BG]);
    }
  }
  if (cursor==p.bin) plot_printf(buf,sizeof buf,"PAUSED   %d dBm",p.level);
  else strcpy(buf,"PAUSED");
  spectrum_caption(buf,T_ACCENT);
  read_history(r);
  int scale=zoom_left<0 ? 1 : 4;
  // The color scale is relative. Only the saved maximum has a measured dBm value.
  int prev = WF_TOP - 1;
  for (int i = 0; i < WIDTH; i += scale) {
    int q = field_scratch.crosshair.row[source_x(i)];
    if (q==32) q=0;
    int y = WF_TOP - 1 - q * (graph_bottom - 3) / 31;
    ui_fill(OFFSETX + i, y < prev ? y : prev, i+scale>WIDTH ? WIDTH-i : scale, abs(prev - y) + 1, tk[T_ACCENT]);
    prev = y;
  }
  ui_fill(OFFSETX + display_x(x), OFFSETY, 1, graph_bottom, tk[T_TEXT]);
  draw_crosshair(display_x(x));
}
static const uint8_t quick_keys[] = {AUDIO_TOGGLE, ADD, BAR_PEAK, BAR_ZOOM, BAR_TOOLS, CANCEL};
static int key_count(void)
{
  if (quick>=0) return sizeof quick_keys;
  if (history_row>=0) return 6;
  return wd_state || sigint_watch_scanning || setting.listen ? 4 : 5;
}
// In portrait keep Home and Pause in the bottom row, with three above.
static int bottom_keys(void)
{
  if (!sigint_portrait) return key_count();
  return quick>=0 || history_row>=0 ? 3 : 2;
}
static int bar_action(int i)
{
  if (wd_state) {
    static const uint8_t hunt_keys[]={BAR_HOME,HUNT_TONE,HUNT_RESET,HUNT_STOP};
    return hunt_keys[i];
  }
  if (quick >= 0)
    return quick_keys[i];
  // Keep Stop reachable while paused. History zoom remains in the jog menu.
  if ((history_row<0 && i==4) || (history_row>=0 && sigint_rec && i==BAR_ZOOM))
    return BAR_RECORD;
  if (i == BAR_HOME && field_return)
    return BAR_BACK;
  if (i == BAR_ZOOM && sigint_watch_scanning)
    return BAR_BAND;
  return i;
}
static void draw_sigint_bar_button(int i)
{
  if (sigint_bar_hidden || i >= key_count())
    return;
  int bottom=bottom_keys(), row=i>=bottom;
  int pitch=(LCD_WIDTH-4)/(row ? key_count()-bottom : bottom);
  const char *t = "";
  int style = UB_NORMAL;
  if (setting.lock_display) {
    if (!i) ui_button(6,HOME_Y,LCD_WIDTH-12,HOME_H,-1,"Touch locked. Press jog",&sfont_s14,UB_WARN,false);
    return;
  }
  switch (bar_action(i)) {
  case BAR_HOME:
    t = "Home";
    break;
  case BAR_BACK:
  case CANCEL:
    t = "Back";
    break;
  case BAR_PAUSE:
    t = setting.listen ? "Stop listening" : (sweep_mode & SWEEP_ENABLE) ? "Pause" : "Resume";
    if (setting.listen || !(sweep_mode & SWEEP_ENABLE))
      style = UB_WARN;
    break;
  case BAR_PEAK:
    if (key_count()==4)
      t = pinned() ? "Unlock marker" : "Lock marker";
    else
      t = pinned() ? "Unlock\nmarker" : "Lock\nmarker";
    if (pinned())
      style = UB_ON;
    break;
  case BAR_ZOOM:
    if (history_row >= 0)
      t = zoom_left>=0 ? "Full\nrange" : "Zoom\nin";
    else
      t = zoom_n ? "Full range" : "Zoom in";
    break;
  case BAR_RECORD:
    t = sigint_rec ? "Stop rec" : "Record";
    if (sigint_rec) style=UB_WARN;
    break;
  case BAR_TOOLS:
    t = "Tools";
    break;
  case BAR_BAND:
    t = "Watch";
    break;
  case HUNT_TONE:
    t = sigint_hunt_tone ? "Mute tone" : "Turn tone on";
    break;
  case HUNT_RESET:
    t = "Reset best";
    break;
  case HUNT_STOP:
    t = "Stop hunt";
    style = UB_WARN;
    break;
  case AUDIO_TOGGLE:
    t = setting.listen ? "Stop\nlistening" : "Listen";
    if (setting.listen) style=UB_WARN;
    break;
  case ADD:
    t = "Add to\nWatch";
    break;
  case OLDER:
    t = "Older";
    break;
  case NEWER:
    t = "Newer";
    break;
  }
  ui_button(6 + (i-row*bottom)*pitch, HOME_Y - 58*row, pitch - 4, HOME_H, -1, t, &sfont_s14,
            style, i == quick);
}
void sigint_rec_redraw(void)
{
  if (sigint_main_screen())
    sigint_draw_status();
}
void draw_sigint_bar(void)
{
  if (!sigint_main_screen() || sigint_bar_hidden)
    return;
  ui_fill(0, SCREEN_BOTTOM, LCD_WIDTH, SIGINT_BAR_H, tk[T_BG]);
  for (int i = 0; i < key_count(); i++)
    draw_sigint_bar_button(i);
}
static freq_t selected_frequency(void)
{
  return history_row >= 0                  ? getFrequency(cursor)
         : active_marker == MARKER_INVALID ? 0
                                           : markers[active_marker].frequency;
}
static void quick_open(void)
{
  picked = selected_frequency();
  picked_bin = history_row>=0 ? cursor : active_marker==MARKER_INVALID ? -1 : markers[active_marker].index;
  quick = 0;
  draw_sigint_bar();
}
static void sigint_bar_activate(int action)
{
  bool popup = quick >= 0;
  if (setting.listen && (action==BAR_PEAK || action==BAR_ZOOM || action==BAR_BAND || action==BAR_TOOLS)) {
    drawMessageBox("Listening","Stop listening first",900);
    draw_sigint_bar();
    return;
  }
  if (action == ADD)
    watch_add(picked);
  quick = -1;
  switch (action) {
  case BAR_RECORD:
    rec_toggle();
    sigint_rec_redraw();
    break;
  case AUDIO_TOGGLE:
    if (!setting.listen && (field_running() || picked_bin<0 || picked_bin>=sweep_points)) {
      drawMessageBox("Listen","Check task or marker",1000);
      break;
    }
    if (!setting.listen) {
      if (history_row>=0) {
        leave_history();
        spectrum_reset();
      }
      sweep_mode |= SWEEP_ENABLE;
      select_bin(picked_bin);
      set_audio_mode(A_DAC);
    }
    setting.listen=!setting.listen;
    simple_reveal_on=false;
    sigint_readout_force=true;
    redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY;
    sigint_draw_readout();
    break;
  case OLDER:
    browse(history_row + 4);
    break;
  case NEWER:
    browse(history_row - 4);
    break;
  case BAR_PAUSE:
    if (setting.listen) {
      setting.listen=false;
      sigint_readout_force=true;
      redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY;
      break;
    }
    if (history_row >= 0) {
      leave_history();
      sigint_readout_force = true;
      redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY;
    } else if (rows && CHART_BOTTOM-WF_TOP <= (int)(sizeof field_scratch.crosshair.col / sizeof(uint16_t)) && (sweep_mode & SWEEP_ENABLE) && !sigint_watch_scanning && !wd_state &&
               setting.waterfall && !setting.level_meter) {
      jog_freq = axis_click = false;
      browse(0);
    }
    toggle_sweep();
    rec_pause(!(sweep_mode & SWEEP_ENABLE));
    break;
  case BAR_BACK:
  case BAR_HOME:
    setting.listen=false;
    if (history_row >= 0) {
      spectrum_reset();
      toggle_sweep();
      rec_pause(false);
    }
    if (action == BAR_BACK) field_reading_back();
    else survey_home();
    return;
  case HUNT_TONE:
    sigint_hunt_tone=!sigint_hunt_tone;
    break;
  case HUNT_RESET:
    wd_best=-1000.0f;
    sigint_walk_panel();
    break;
  case HUNT_STOP:
    walk_stop();
    if (wd_from_reading && !field_running()) field_reading_back();
    else {
      survey_home();
      menu_push_submenu(menu_sigint_hunt);
    }
    return;
  case BAR_BAND:
  case BAR_TOOLS:
    selection = -1;
    menu_current_level = 0;
    menu_push_submenu(action == BAR_TOOLS     ? menu_tools
                      : sigint_watch_scanning ? menu_sigint_watch
                                              : menu_sigint_bands);
    sigint_bands_from_bar = true;
    return;
  case BAR_PEAK:
    if (pinned())
      markers[active_marker].mtype |= M_TRACKING;
    else if (history_row >= 0)
      select_bin(cursor);
    else if (active_marker != MARKER_INVALID) {
      markers[active_marker].mtype &= ~M_TRACKING;
      if (popup) {
        markers[active_marker].index = picked_bin;
        markers[active_marker].frequency = picked;
      }
    } else
      mark_strongest();
    if (history_row >= 0)
      browse(history_row);
    break;
  case BAR_ZOOM:
    if (history_row >= 0) {
      int row=history_row, left=cursor*WIDTH/sweep_points-WIDTH/8;
      int max=(WIDTH-1)-(WIDTH-1)/4;
      erase_crosshair();
      history_row=-1;
      history_window(zoom_left>=0 ? -1 : left<0 ? 0 : left>max ? max : left);
      browse(row);
    } else if (zoom_n) {
      zoom_n = 1;
      sigint_zoom_out();
    } else
      sigint_zoom_in_at(popup ? picked : selected_frequency());
    break;
  }
  draw_sigint_bar();
}
static bool sigint_bar_wake(void);
__attribute__((noinline, noclone)) static bool sigint_bar_touch(int x, int y)
{
  axis_click = false;
  bool woke=sigint_bar_wake();
  bool on_waterfall=x>=OFFSETX && x<OFFSETX+WIDTH && y>=WF_TOP && y<CHART_BOTTOM &&
                    rows>0 && setting.waterfall && !setting.level_meter && !wd_state && !sigint_watch_scanning;
  // Wake and pick a visible row together. Never invoke a newly exposed button.
  if (woke && (!on_waterfall || y-WF_TOP>=rows)) {
    touch_wait_release();
    return true;
  }
  if (y >= SCREEN_BOTTOM) {
    int bottom=bottom_keys();
    bool upper=sigint_portrait && y<HOME_Y+HOME_H-58;
    int cols=upper ? key_count()-bottom : bottom;
    int col=(x-6)/((LCD_WIDTH-4)/cols);
    int i=(upper ? bottom : 0)+col;
    if (!touch_confirmed()) return true;
    if (x>=6 && col<cols)
      sigint_bar_activate(bar_action(i));
    return true;
  }
  if (quick >= 0) {
    if (!touch_confirmed()) return true;
    quick = -1;
    draw_sigint_bar();
    return true;
  }
  // A title or meter tap must never retune the receiver or end Hunt.
  if (wd_state) { touch_wait_release(); return true; }
  if (y < OFFSETY) {
    if (!touch_confirmed()) return true;
    int side=sigint_portrait?92:100;
    if (x<side && history_row>=0) {
      jog_freq=!jog_freq;
      draw_marker_mode(pinned());
    } else if (x>=LCD_WIDTH-side) {
      simple_reveal_on=!simple_revealed();
      simple_reveal_t=chVTGetSystemTimeX();
      sigint_readout_force=true;
      if (history_row>=0) browse(history_row);
      else sigint_draw_readout();
    } else if (x<side || history_row>=0)
      quick_open();
    else {
      watch_check_stale();
      sigint_bar_activate(BAR_BAND);
    }
    return true;
  }
  if (setting.listen) {
    touch_wait_release();
    return true;
  }
  if (history_row < 0 && y >= CHART_BOTTOM) {
    if (!touch_confirmed()) return true;
    sigint_bar_activate(BAR_TOOLS);
    return true;
  }
  if (on_waterfall) {
    if (history_row < 0 && (sweep_mode & SWEEP_ENABLE))
      sigint_bar_activate(BAR_PAUSE);
    if (history_row >= 0) {
      // Use the actual press before polling again. USB clicks may already
      // have been released.
      int last_x=-1, last_row=-1;
      for (;;) {
        if (x>=OFFSETX && x<OFFSETX+WIDTH && y>=WF_TOP && y<CHART_BOTTOM) {
          int row=y-WF_TOP;
          if (row>=rows) row=rows-1;
          if (last_x<0 || abs(x-last_x)>2) {
            last_x=x;
            int column=source_x(x-OFFSETX);
            int bin=(column*sweep_points+WIDTH-1)/WIDTH;
            int peak=peaks[row].bin & 0x7fff;
            if (peak*WIDTH/sweep_points==column) bin=peak;
            select_bin(bin<sweep_points?bin:sweep_points-1);
            last_row=-1;
          }
          if (last_row!=row) {
            browse(row);
            last_row=row;
          }
        }
        if (touch_check()!=EVT_TOUCH_DOWN) break;
        touch_position(&x,&y);
      }
      draw_sigint_bar();
      return true;
    }
  }
  if (history_row >= 0) {
    if (!touch_confirmed()) return true;
    if (y >= OFFSETY && y < WF_TOP && x >= OFFSETX && x < OFFSETX + WIDTH) {
      int bin=(source_x(x-OFFSETX)*sweep_points+WIDTH-1)/WIDTH;
      select_bin(bin<sweep_points ? bin : sweep_points-1);
      browse(history_row);
      draw_sigint_bar();
    }
    return true;
  }
  return false;
}
static void lever_move_marker(int status);
static void sigint_bar_lever(int status)
{
  if (status & EVT_BUTTON_SINGLE_CLICK) {
    systime_t down = chVTGetSystemTimeX();
    bool held = btn_wait_release() == EVT_BUTTON_DOWN_LONG;
    bool twice = axis_click && down-axis_time <= BUTTON_DOUBLE_TICKS;
    axis_click = false;
    if (wd_state)
      sigint_bar_activate(held ? BAR_HOME : HUNT_TONE);
    else if (quick >= 0)
      sigint_bar_activate(held ? CANCEL : bar_action(quick));
    else if (held)
      quick_open();
    else if (history_row >= 0 && !twice) {
      // Switch immediately. A second press without movement resumes live.
      axis_time = chVTGetSystemTimeX();
      axis_click = true;
      jog_freq = !jog_freq;
      draw_marker_mode(pinned());
    } else
      sigint_bar_activate(BAR_PAUSE);
  } else if (quick >= 0) {
    quick = (quick + (status & EVT_UP ? 1 : sizeof quick_keys-1)) % sizeof quick_keys;
    draw_sigint_bar();
  } else if (history_row >= 0) {
    axis_click = false;
    do {
      int step = (status & EVT_UP) ? 1 : -1;
      if (jog_freq) {
        int next = cursor + step;
        if (next >= 0 && next < sweep_points) {
          bool was_pinned = pinned();
          select_bin(next);
          browse(history_row);
          if (!was_pinned) draw_sigint_bar();
        }
      } else
        browse(history_row - step);
    } while ((status = btn_wait_release()) & (EVT_UP | EVT_DOWN));
  } else if (!setting.listen && !wd_state) {
    lever_move_marker(status);
    draw_sigint_bar();
  }
}

// HIDE BAR: hide or bring back the bar (the start/stop row moves down with it). The
// waterfall keeps its history: hiding clears only the rows it gains (they fill as it
// scrolls), showing paints the row and the bar over its last rows. The scroll stops at
// CHART_BOTTOM, so the bar is never scrolled into it. With neither waterfall nor big
// number on, the spectrum takes the room instead.
static void sigint_bar_hide(bool hide)
{
  if (!hide) manual_hide=false;
  if (hide == sigint_bar_hidden) return;
  const int old_chart = CHART_BOTTOM;
  sigint_bar_hidden = hide;
  sigint_bar_h = hide ? 0 : (sigint_portrait ? 120 : 56);
  if (UI_OFF || ui_mode != UI_NORMAL) return;      // closing the menu repaints everything
  ili9341_set_background(LCD_BG_COLOR);
  // The toolbar and scale now cover the oldest rows. Browsing must
  // never read those pixels as samples or draw the cursor over a key.
  if (!hide && rows>0) {
    int visible=(int)CHART_BOTTOM-(int)WF_TOP;
    if (rows>visible) rows=visible>0 ? visible : 0;
  }
  if (hide)                                        // from x 0: the bar's focus ring reaches x 5
    ili9341_fill(0, old_chart + 1, LCD_WIDTH, CHART_BOTTOM - old_chart);
  if (!setting.waterfall && !setting.level_meter)
    set_level_meter_or_waterfall();
  redraw_request |= REDRAW_FREQUENCY;
  sigint_draw_wf_scale();
  draw_sigint_bar();
}

// A touch or a jog on the main screen: restart the timer. True when the bar was hidden,
// so the caller can suppress hits on newly exposed controls.
static bool sigint_bar_wake(void)
{
  sigint_bar_seen = chVTGetSystemTimeX();
  if (!sigint_bar_hidden) return false;
  sigint_bar_hide(false);
  return true;
}

// Called from ui_process() on every pass of the main loop: no timer, no extra wake-ups.
// The bar stays while a menu, keypad or browser is open, the alarm fires, REC runs, or
// LISTEN or PAUSE holds the screen still (its MENU button says why).
// PEAK hands the marker to the jog; 10 s without a nudge, or a menu, gives tracking back.
static void sigint_bar_tick(void)
{
  systime_t now = chVTGetSystemTimeX();
  if(quick>=0)return;
  if (simple_reveal_on && !simple_revealed() && sigint_main_screen()) {
    sigint_readout_force=true;
    if (history_row>=0) browse(history_row);
    else sigint_draw_readout();
  }
  if (home_visible()) {
    home_clock(false);
    if (card_checked!=SD_Inserted() && !field_running()) {
      read_card_space();
      draw_status(6,4);
    }
  }
  if (manual_hide && !wd_state && ui_mode==UI_NORMAL && !UI_OFF && !sigint_alarm_active) return;
  if (!(config.dummy & SIGINT_HIDEBAR_FLAG) || UI_OFF || ui_mode != UI_NORMAL ||
      sigint_alarm_active || sigint_rec || setting.listen || !(sweep_mode & SWEEP_ENABLE) ||
      zoom_n || field_return || wd_state || setting.lock_display) {         // keep Full range and Back in reach
    sigint_bar_seen = now;
    sigint_bar_hide(false);
  } else if (!sigint_bar_hidden && now - sigint_bar_seen >= MS2ST(SIGINT_HIDEBAR_MS))
    sigint_bar_hide(true);
}
#endif // __SIGINT__

static void
draw_menu_buttons(const menuitem_t *menu, uint32_t mask)
{
  if (UI_OFF) return;
#ifdef __SIGINT__
  if (!(menu->type & MT_FORM)) {
    draw_menu_tiles(menu, mask);
    return;
  }
#endif
  int i, y;
  ui_button_t button;
  const menuitem_t *m = menu;
  int sub_item = 0;
//  while (menuDisabled(m->type))
//    m = menu_next_item(m, &sub_item);       // Just in case the first item is disabled
  for (i = 0, y = 0; m; m = menu_next_item(m, &sub_item), i++, y += menu_button_height) {
    if ((mask&(1<<i)) == 0)
      continue;
    button.icon = BUTTON_ICON_NONE;
    // Border width
    button.border = MENU_BUTTON_BORDER;

    if (MT_MASK(m->type) == MT_TITLE) {
      button.fg = LCD_FG_COLOR;
      button.bg = LCD_BG_COLOR;
      button.border = 0; // no border for title
    } else {
      button.bg = LCD_MENU_COLOR;
      button.fg = LCD_MENU_TEXT_COLOR;
    }

    if (i == selection){
      button.bg = LCD_MENU_ACTIVE_COLOR;
      button.border|= BUTTON_BORDER_FALLING;
    }
    else
      button.border|= BUTTON_BORDER_RISE;

    // Need replace this obsolete bad function on new MT_ADV_CALLBACK variant
    menu_item_modify_attribute(menu, i, &button);      // before plot_printf to create status text
    char *text;
    // MT_ADV_CALLBACK - allow change button data in callback, more easy and correct
    if (MT_MASK(m->type) == MT_ADV_CALLBACK
#ifdef TINYSA4
        || (MT_MASK(m->type) == MT_TITLE && m->reference != 0 )     // Only for tinySA4
#endif
        ){
      menuaction_acb_t cb = (menuaction_acb_t)m->reference;
      if (cb) (*cb)(i, (m->type & MT_REPEATS) ? (m->data & 0x0f)+sub_item : m->data, &button);
      // Apply custom text, from button label and
      if (m->label != MT_CUSTOM_LABEL)
        plot_printf(button.text, sizeof(button.text), m->label, button.param_1.u);
      text = button.text;
    }
    else
      text = (char *)m->label;
    // Only keypad retrieves value
    if (MT_MASK(m->type) == MT_KEYPAD) {
      const menuitem_t *k = m;
#ifdef __BURST__
      k = burst_item(k);
#endif
      fetch_numeric_target(k->data);
      plot_printf(button.text, sizeof button.text, k->label, uistat.text);
      text = button.text;
    }

    int button_height = menu_button_height;
    if (current_menu_is_form()) {
      int button_width = MENU_FORM_WIDTH;
      int button_start = (LCD_WIDTH - MENU_FORM_WIDTH)/2; // At center of screen
      draw_button(button_start, y, button_width, button_height, &button);
      uint16_t text_offs = button_start + 6;
      if (button.icon >=0){
        ili9341_blitBitmap(button_start+3, y+(button_height-ICON_HEIGHT)/2, ICON_WIDTH, ICON_HEIGHT, &check_box[button.icon*2*ICON_HEIGHT]);
        text_offs = button_start+6+ICON_WIDTH+1;
      }
#ifdef __ICONS__
      if (m->type & MT_ICON) {
        ili9341_blitBitmap(button_start+MENU_FORM_WIDTH-2*FORM_ICON_WIDTH-8,y+(button_height-FORM_ICON_HEIGHT)/2,FORM_ICON_WIDTH,FORM_ICON_HEIGHT,& left_icons[((menu[i].data >>4)&0xf)*2*FORM_ICON_HEIGHT]);
        ili9341_blitBitmap(button_start+MENU_FORM_WIDTH-  FORM_ICON_WIDTH-8,y+(button_height-FORM_ICON_HEIGHT)/2,FORM_ICON_WIDTH,FORM_ICON_HEIGHT,&right_icons[((menu[i].data >>0)&0xf)*2*FORM_ICON_HEIGHT]);
      }
#endif
      int local_text_shift = 0;
      if (MT_MASK(m->type) == MT_KEYPAD) {
        int local_slider_positions = 0;
        if (m->data == KM_CENTER) {
          local_slider_positions =  LCD_WIDTH/2+setting.slider_position;
          lcd_printf(button_start+12 + 0 * MENU_FORM_WIDTH/5, y+button_height-9, "%+3.0FHz", -(float)setting.slider_span);
          lcd_printf(button_start+12 + 1 * MENU_FORM_WIDTH/5, y+button_height-9, "%+3.0FHz", -(float)setting.slider_span/10);
          lcd_printf(button_start+12 + 2 * MENU_FORM_WIDTH/5, y+button_height-9, "Set");
          lcd_printf(button_start+12 + 3 * MENU_FORM_WIDTH/5, y+button_height-9, "%+3.0FHz",  (float)setting.slider_span/10);
          lcd_printf(button_start+12 + 4 * MENU_FORM_WIDTH/5, y+button_height-9, "%+3.0FHz",  (float)setting.slider_span);
        } else if (m->data == KM_LOWOUTLEVEL) {
          local_slider_positions = ((get_level() - level_min()) * (MENU_FORM_WIDTH-8)) / level_range() + OFFSETX+4;
          lcd_printf(button_start+12 + 0 * MENU_FORM_WIDTH/5, y+button_height-9, "%+ddB", -10);
          lcd_printf(button_start+12 + 1 * MENU_FORM_WIDTH/5, y+button_height-9, "%+ddB",  -1);
          lcd_printf(button_start+12 + 2 * MENU_FORM_WIDTH/5, y+button_height-9, "Set");
          lcd_printf(button_start+12 + 3 * MENU_FORM_WIDTH/5, y+button_height-9, "%+ddB",   1);
          lcd_printf(button_start+12 + 4 * MENU_FORM_WIDTH/5, y+button_height-9, "%+ddB",  10);
        } else if (m->data == KM_HIGHOUTLEVEL) {
          local_slider_positions = ((get_level() - level_min() ) * (MENU_FORM_WIDTH-8)) / level_range() + OFFSETX+4;
        }
        if (local_slider_positions){
          if (local_slider_positions < button_start)
            local_slider_positions = button_start;
          // Shift down text if slider present
          local_text_shift = 2;
          ili9341_blitBitmap(local_slider_positions - 4, y, 7, 5, slider_bitmap);
          // Draw divider for sliders
          for (int i = 1; i <= 4; i++)
            ili9341_line(button_start + i * MENU_FORM_WIDTH/5, y+button_height-9, button_start + i * MENU_FORM_WIDTH/5, y+button_height);
        }
      }
//      ili9341_drawstring_size(text, text_offs, y+(button_height-2*FONT_GET_HEIGHT)/2-local_text_shift, 2);
      ili9341_drawstring_10x14(text, text_offs, y+(button_height-wFONT_GET_HEIGHT)/2-local_text_shift);
    } else {
      int button_width = MENU_BUTTON_WIDTH;
      int button_start = LCD_WIDTH - MENU_BUTTON_WIDTH;
      draw_button(button_start, y, button_width, button_height, &button);
      uint16_t text_offs = button_start + 7;
      if (button.icon >=0){
        ili9341_blitBitmap(button_start+2, y+(button_height-ICON_HEIGHT)/2, ICON_WIDTH, ICON_HEIGHT, &check_box[button.icon*2*ICON_HEIGHT]);
        text_offs = button_start+2+ICON_WIDTH;
      }
      int lines = menu_is_multiline(text);
#define BIG_BUTTON_FONT 1
#ifdef BIG_BUTTON_FONT
      ili9341_drawstring_7x13(text, text_offs, y+(button_height-lines*bFONT_GET_HEIGHT)/2);
#else
      ili9341_drawstring(text, text_offs, y+(button_height-linesFONT_GET_HEIGHT)/2);
#endif
      if (MT_MASK(m->type) == MT_SUBMENU) {   // Opens a submenu: small arrow in the top right corner
        ili9341_set_background(LCD_MENU_TEXT_COLOR);
        for (int r = -2; r <= 2; r++)
          ili9341_fill(LCD_WIDTH - 6, y + 4 + r, 3 - (r < 0 ? -r : r), 1);
      }
    }
  }
  // Cleanup other buttons (less flicker)
  // Erase empty buttons
  if (NO_WATERFALL - y > 0){
    ili9341_set_background(LCD_BG_COLOR);
    ili9341_fill(LCD_WIDTH-MENU_BUTTON_WIDTH, y, MENU_BUTTON_WIDTH, NO_WATERFALL - y);
  }
//  if (current_menu_is_form())
//    draw_battery_status();
}

enum { SL_UNKNOWN, SL_SPAN, SL_MOVE};

void set_keypad_value(int v)
{
  keypad_mode = v;
  set_numeric_value();
}

void check_frequency_slider(freq_t slider_freq)
{

  if ( (maxFreq - minFreq) < (freq_t)setting.slider_span) {
    setting.slider_span = maxFreq - minFreq;                         // absolute mode with max step size
  }
  freq_t half_span = setting.slider_span >> 1;
  int temp = (setting.slider_span / (MENU_FORM_WIDTH-8));
  if (minFreq + half_span > slider_freq) {
    setting.slider_position -= (minFreq + half_span - slider_freq) / temp;            // reposition if needed
  }
  if (maxFreq < slider_freq + half_span) {
    setting.slider_position += (slider_freq + half_span - maxFreq) / temp;            // reposition if needed
  }
}

#define TOUCH_DEAD_ZONE 40
static void
menu_select_touch(const menuitem_t * m, int i, int pos)
{
  uint32_t mask = (1u<<i)|((unsigned)selection<32?1u<<selection:0);
  selection = i;
  draw_menu_mask(mask);
#if 1               // drag values
  int keypad = m->data;
  int touch_x, touch_y,  prev_touch_x = 0;
  systime_t dt = 0;
  int mode = SL_UNKNOWN;

  systime_t ticks = chVTGetSystemTimeX();
  while (touch_check() != EVT_TOUCH_NONE){
    dt = chVTGetSystemTimeX() - ticks;
    if (dt > BUTTON_DOWN_LONG_TICKS) break;
  }

#ifdef __REMOTE_DESKTOP__
  if (remote_mouse_down == REMOTE_CANCEL) {
    selection = -1;
    draw_menu_mask(mask);
    return;
  }
#endif
  if (current_menu_is_form() && MT_MASK(m->type) == MT_KEYPAD && dt >= BUTTON_DOWN_LONG_TICKS){
    // Wait release touch and process it
    while (touch_check() != EVT_TOUCH_NONE){
      touch_position(&touch_x, &touch_y);
      if (abs(touch_x -  prev_touch_x) < 2) continue;
      fetch_numeric_target(keypad);
      int new_slider = touch_x - LCD_WIDTH/2;   // Can have negative outcome
      if (new_slider < - (MENU_FORM_WIDTH-8)/2 - 1)
        new_slider = -(MENU_FORM_WIDTH-8)/2 - 1;
      if (new_slider > (MENU_FORM_WIDTH-8)/2 + 1)
        new_slider = (MENU_FORM_WIDTH-8)/2 + 1;
      if (keypad == KM_CENTER) {
        if (mode == SL_UNKNOWN ) {
          if (abs(setting.slider_position - new_slider) < TOUCH_DEAD_ZONE) // Pick up slider
            mode = SL_MOVE;
          else
            mode = SL_SPAN;
        }
        if (mode == SL_MOVE ) {
          long_t freq_delta = (setting.slider_span/(MENU_FORM_WIDTH-8))*(new_slider - setting.slider_position);
          if (freq_delta < 0 && uistat.freq_value < (freq_t)(-freq_delta))
            uistat.freq_value = 0;
          else
            uistat.freq_value+= freq_delta;
          if (uistat.freq_value < minFreq)
            uistat.freq_value = minFreq;
          if (uistat.freq_value > maxFreq)
            uistat.freq_value = maxFreq;
          setting.slider_position = new_slider;
          set_keypad_value(keypad);
          dirty = false;
          perform(false, 0, uistat.freq_value, false);
          draw_menu_mask(1<<i);
        }
        else if (mode == SL_SPAN ){
          freq_t slider_freq;
          slider_freq = uistat.freq_value;
          int pw=new_slider + LCD_WIDTH/2;
          setting.slider_position = pw - LCD_WIDTH/2;   // Show delta on slider
          setting.slider_span = 10;
          while (pw>0) {
            setting.slider_span += setting.slider_span;
            pw -= 12;
            if (pw <=0)
              break;
            setting.slider_span += setting.slider_span + (setting.slider_span >>1);
            pw -= 12;
            if (pw<=0)
              break;
            setting.slider_span *= 2;
            pw -= 12;
          }
          if ((freq_t)setting.slider_span > (maxFreq - minFreq))
            setting.slider_span = (maxFreq - minFreq);
          freq_t old_minFreq = minFreq;           // Save when in high mode
          minFreq = 0;                              // And set minFreq to 0 for span display
          uistat.freq_value = setting.slider_span;
          set_keypad_value(keypad);
          plot_printf(center_text, sizeof center_text, "RANGE: %%s");
          draw_menu_mask(1<<i);                      // Show slider span
          minFreq = old_minFreq;                     // and restore minFreq
          uistat.freq_value = slider_freq;        // and restore current slider freq
          set_keypad_value(keypad);
          plot_printf(center_text, sizeof center_text, "FREQ: %%s");
          setting.slider_position = 0;                         // reset slider after span change
          check_frequency_slider(slider_freq);
        }
        chThdSleepMilliseconds(100);
      } else if (keypad == KM_LOWOUTLEVEL) {
        uistat.value =  setting.external_gain + ((touch_x - OFFSETX+4) * level_range() ) / (MENU_FORM_WIDTH-8) + level_min() ;
        bool old_dBuV = setting.dBuV;
        setting.dBuV = false;
        set_keypad_value(keypad);
        setting.dBuV = old_dBuV;;
        draw_menu_mask(1<<i);
        perform(false, 0, get_sweep_frequency(ST_CENTER), false);
      } else if (keypad == KM_HIGHOUTLEVEL) {
        set_level( (touch_x - OFFSETX+4) *(level_range()) / (MENU_FORM_WIDTH-8) + level_min() );
        draw_menu_mask(1<<i);
        perform(false, 0, get_sweep_frequency(ST_CENTER), false);
      }
      prev_touch_x = touch_x;

    }
    selection = -1;
    draw_menu_mask(1<<i);
    return;
  }
  if (current_menu_is_form() && MT_MASK(m->type) == MT_KEYPAD){
    bool do_exit = false;
    long_t step = 0;
    if (keypad == KM_LOWOUTLEVEL) {
      switch (pos) {
        case 0:step = -10;break;
        case 1:step =  -1;break;
        case 2:goto nogo;
        case 3:step =  +1;break;
        case 4:step = +10;break;
      }
      uistat.value = setting.external_gain + get_level() + step;
      do_exit = true;
    }
    else if (keypad == KM_CENTER) {
      switch (pos) {
        case 0: step = setting.slider_span;   step=-step; break;
        case 1: step = setting.slider_span/10;step=-step; break;
        case 2: goto nogo;
        case 3: step = setting.slider_span/10;break;
        case 4: step = setting.slider_span;   break;
      }
      if (step < 0 && get_sweep_frequency(ST_CENTER) < (freq_t)(-step))
        uistat.freq_value = 0;
      else
        uistat.freq_value = get_sweep_frequency(ST_CENTER) + step;
      do_exit = true;
      setting.slider_position = 0;                         // reset slider after step
      check_frequency_slider(uistat.freq_value);
    }
    if (do_exit){
      bool old_dBuV = setting.dBuV;
      setting.dBuV = false;
      set_keypad_value(keypad);
      setting.dBuV = old_dBuV;;
      selection = -1;
      draw_menu_mask(1<<i);
      perform(false, 0, get_sweep_frequency(ST_CENTER), false);
      return;
    }
  }
nogo:
  setting.slider_position = 0;            // Reset slider when entering frequency
#endif
//  touch_wait_release();
  selection = i;
  menu_invoke(i);
}


static void
menu_apply_touch(int touch_x, int touch_y)
{
#ifdef __SIGINT__
  if (!current_menu_is_form()) {
    menu_apply_touch_tiles(touch_x, touch_y);
    return;
  }
#endif
  const menuitem_t *m = menu_stack[menu_current_level];
  int i;
  int y = 0;
  int active_button_start;
  if (current_menu_is_form()) {
    active_button_start = (LCD_WIDTH - MENU_FORM_WIDTH)/2;
//  active_button_stop = LCD_WIDTH - active_button_start;
  } else {
    active_button_start = LCD_WIDTH - MENU_BUTTON_WIDTH;
//  active_button_stop = LCD_WIDTH;
  }
  int sub_item = 0;
//  while (menuDisabled(m->type))
//    m = menu_next_item(m, &sub_item);       // Just in case the first item is disabled
  for (i = 0; m; m = menu_next_item(m,&sub_item), i++, y+= menu_button_height) {
    if (MT_MASK(m->type) == MT_TITLE) continue;
    if (y < touch_y && touch_y < y+menu_button_height && touch_x > active_button_start) {
      menu_select_touch(m, i, (( touch_x - active_button_start) * 5 ) / MENU_FORM_WIDTH);
      return;
    }
  }
  if (current_menu_is_form())
    return;
  touch_wait_release();
  ui_mode_normal();
}

void
draw_menu(void)
{
  draw_menu_buttons(menu_stack[menu_current_level], -1);
}

void
draw_menu_mask(uint32_t mask)
{
  draw_menu_buttons(menu_stack[menu_current_level], mask);
}

#ifdef __SWEEP_RESTART__
systime_t old_sweep_time;

void
refresh_sweep_menu(int i)
{
  current_index = i;
  systime_t new_sweep_time = chVTGetSystemTimeX();
  if (new_sweep_time - old_sweep_time > ONE_SECOND_TIME/200 && i >= 0) {
    old_sweep_time = new_sweep_time;
    if (menu_stack[menu_current_level] == menu_lowoutputmode)
      draw_menu_buttons(menu_stack[menu_current_level], 1 << 5);
    if (menu_stack[menu_current_level] == menu_highoutputmode)
      draw_menu_buttons(menu_stack[menu_current_level], 1 << 5);
  }
}
#endif

static void
erase_menu_buttons(void)
{
// Not need, screen redraw in all cases
//  ili9341_fill(area_width, 0, LCD_WIDTH - area_width, area_height, LCD_BG_COLOR);
 // if (current_menu_is_form())
 //   ili9341_fill(OFFSETX, 0,LCD_WIDTH-OFFSETX, menu_button_height*MENU_BUTTON_MAX, LCD_BG_COLOR);
 // else
 //   ili9341_fill(LCD_WIDTH-MENU_BUTTON_WIDTH, 0, MENU_BUTTON_WIDTH, menu_button_height*MENU_BUTTON_MAX, LCD_BG_COLOR);
  draw_frequencies();
}

#if 0
static void
erase_numeric_input(void)
{
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_fill(0, LCD_HEIGHT-NUM_INPUT_HEIGHT, LCD_WIDTH, NUM_INPUT_HEIGHT);
}
#endif

#ifdef __SIGINT_UIDEMO__
// "uidemo text": the text keypad drawn with a sample name (no input loop, nothing saved)
void sigint_kbd_demo(void)
{
  keypad_mode = KM_FILENAME;
  keypads = keypads_mode_tbl[KM_FILENAME].keypad_type;
  key_pos_update();
  selection = -1;
  draw_keypad();
  draw_numeric_area_frame();
  strcpy(kp_buf, "RADIO_01");
  kp_cursor = 8;
  draw_text_input(kp_buf);
  kp_buf[0] = 0;
}
#endif

static void
leave_ui_mode()
{
//  if (ui_mode == UI_MENU) {
//    request_to_draw_cells_behind_menu();
//    erase_menu_buttons();
//  }
  ili9341_set_background(LCD_BG_COLOR);
  // Erase bottom area (not redraw on area update)
//  if (menu_button_height*MENU_BUTTON_MAX - area_height > 0)
//    ili9341_fill(LCD_WIDTH-MENU_BUTTON_WIDTH, area_height, MENU_BUTTON_WIDTH, menu_button_height*MENU_BUTTON_MAX - area_height);
  if (setting.waterfall)
    set_level_meter_or_waterfall();
#ifdef __LEVEL_METER__
  if (setting.level_meter && !UI_OFF)
    ili9341_fill(LCD_WIDTH-MENU_BUTTON_WIDTH, area_height, MENU_BUTTON_WIDTH, menu_button_height*MENU_BUTTON_MAX - area_height);
#endif
  redraw_request|=REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS | REDRAW_BATTERY;
}

void
ui_mode_menu(void)
{
//  if (ui_mode == UI_MENU)
//    return;
  ui_mode = UI_MENU;
  ensure_selection();
  if (current_menu_is_form()) {
    redraw_frame();
    area_width = 0;
    area_height = 0;
  } else {
#ifdef __SIGINT__
    area_width = 0;                     // tiles cover the screen; draw_menu() clears it
    area_height = 0;
#else
    area_width = AREA_WIDTH_NORMAL - MENU_BUTTON_WIDTH;
    area_height = AREA_HEIGHT_NORMAL;
#endif
  }
  draw_menu();
  redraw_request|=REDRAW_BATTERY|REDRAW_CAL_STATUS;
}

static void
ui_mode_keypad(int _keypad_mode)
{
  if (ui_mode == UI_KEYPAD && keypad_mode == _keypad_mode )
    return;

  // Retired lab controls have no entry in the field table.
  if ((unsigned)_keypad_mode>=KM_NONE || !keypads_mode_tbl[_keypad_mode].keypad_type) return;
  keypad_mode = _keypad_mode;
  keypads = keypads_mode_tbl[_keypad_mode].keypad_type;
#ifdef __SIGINT__
  if ((_keypad_mode==KM_TRIGGER || _keypad_mode==KM_REFLEVEL) && UNIT_IS_LOG(setting.unit))
    keypads=keypads_db;
  if (_keypad_mode==KM_RTC_DATE) kp_help_text="YYMMDD";
  if (_keypad_mode==KM_RTC_TIME) kp_help_text="HHMMSS";
#endif

  ui_mode = UI_KEYPAD;
#ifdef __SIGINT__
  key_pos_update();
#endif
#ifndef __SIGINT__                      // the keypad covers the screen; no side column to keep
  if (!current_menu_is_form())
    draw_menu();
#endif
  draw_keypad();
  draw_numeric_area_frame();
  ui_process_keypad();
}

void
ui_mode_normal(void)
{
  if (ui_mode == UI_NORMAL)
    return;
  if (current_menu_is_form())
    return;
#ifdef __SIGINT__
  field_help_open=false;
  bool from_tiles = (ui_mode == UI_MENU);
  extern bool sigint_bands_from_bar;
  sigint_bands_from_bar = false;
#endif
  leave_ui_mode();
  area_width  = AREA_WIDTH_NORMAL;
  area_height = AREA_HEIGHT_NORMAL;
  ui_mode = UI_NORMAL;
#ifdef __SIGINT__
  if (from_tiles) {                     // tiles covered everything: repaint the whole screen
    redraw_frame();
    set_level_meter_or_waterfall();    // also restore the full graph after switching both off
    request_to_redraw_grid();
    redraw_request |= REDRAW_AREA | REDRAW_FREQUENCY | REDRAW_CAL_STATUS | REDRAW_BATTERY;
  }
#endif
}

static void
lever_move_marker(int status)
{
  uint16_t step = 1<<2;
  do {
    if (active_marker != MARKER_INVALID && markers[active_marker].enabled) {
      int idx = (int)markers[active_marker].index;
      if (status & EVT_DOWN) {
        idx -= step>>2;
        if (idx < 0) idx = 0 ;
      }
      if (status & EVT_UP) {
        idx += step>>2;
        if (idx  > sweep_points-1) idx = sweep_points-1 ;
      }
      markers[active_marker].index = idx;
      markers[active_marker].frequency = getFrequency(idx);
      redraw_marker(active_marker);
      markers[active_marker].mtype &= ~M_TRACKING;    // Disable tracking when dragging marker
      step++;
    }
    status = btn_wait_release();
  } while (status != 0);
}

static void
lever_search_marker(int status)
{
  int i = -1;
  int wait_count = 0;
  do {
    if (active_marker != MARKER_INVALID) {
#define WAIT_COUNT 4
      if (wait_count == 0)
        wait_count = WAIT_COUNT;
      if (wait_count == WAIT_COUNT) {
        if (status & EVT_DOWN)
          i = marker_search_left_max(active_marker);
        else if (status & EVT_UP)
          i = marker_search_right_max(active_marker);
        if (i != -1) {
          markers[active_marker].index = i;
          interpolate_maximum(active_marker);
          markers[active_marker].mtype &= ~M_TRACKING;
        }
        redraw_marker(active_marker);
      }
      wait_count --;
    }
    status = btn_wait_release();
  } while (status != 0);
}

#if 0
void lever_trigger(int status) {
  static uint16_t lever_band = 0;
  float *level = &setting.trigger_level;
#ifdef __BANDS__
  if (is_multiband_trigger()) level = &setting.bands[lever_band].level;
#endif
  do {
    if (status & EVT_DOWN) *level+= 0.5f;
    if (status & EVT_UP  ) *level-= 0.5f;
    redraw_trigger(lever_band);
    lcd_printf(180, 312, "%02x %.2f %.2f",  lever_band, setting.bands[lever_band].level, setting.trigger_level);
    status = btn_wait_release();
  } while (status != 0);
}
#endif

// ex. 10942 -> 10000
//      6791 ->  5000
//       341 ->   200
static freq_t
step_round(freq_t v)
{
  // decade step
  freq_t x = 1;
  for (x = 1; x*10 <= v; x*= 10)
    ;

  // 1-2-5 step
  if (x * 2 > v)
    return x;
  else if (x * 5 > v)
    return x * 2;
  else
    return x * 5;
}

static void
lever_zoom_time(int status)
{
  uint32_t time = setting.sweep_time_us; // in uS
  if (time < MINIMUM_SWEEP_TIME)
    time = MINIMUM_SWEEP_TIME;
  if (status & EVT_UP) {
    time = time*10/25;
  } else if (status & EVT_DOWN) {
    time = time*25/10;
  }
  time = step_round(time);
  set_sweep_time_us(time);
}

static void
lever_move(int status, int mode)
{
  freq_t freq = get_sweep_frequency(mode);
  if (mode == ST_SPAN){
    if (uistat.auto_center_marker) {
      freq_t new_freq = get_marker_frequency(active_marker);
      search_maximum(active_marker, new_freq, 10 );
      if (new_freq == 0) return;
      set_sweep_frequency(ST_CENTER, new_freq);
//      return;
    }
    if (status & EVT_UP  ) freq = setting.frequency_var ? (freq + setting.frequency_var) : step_round(freq*4 + 1);
    if (status & EVT_DOWN) freq = setting.frequency_var ? (freq - setting.frequency_var) : step_round(freq   - 1);
  }
  else {
    freq_t span = setting.frequency_var ? setting.frequency_var : step_round(get_sweep_frequency(ST_SPAN) / 4);
    if (status & EVT_UP  ) freq+= span;
    if (status & EVT_DOWN) freq-= span;
  }
  if (freq > STOP_MAX || freq < START_MIN) return;
  set_sweep_frequency(mode, freq);
}

#define STEPRATIO 0.2
static void
ui_process_normal_lever(void)
{
  int status = btn_check();
#ifdef __SIGINT__
  if (status != 0) {
    if (setting.lock_display) {
      if (status & EVT_BUTTON_SINGLE_CLICK) {
        btn_wait_release();
        setting.lock_display=false;
        draw_sigint_bar();
      }
      return;
    }
    if (!sigint_bar_wake())             // hidden bar: the jog only brings it back
      sigint_bar_lever(status);         // jog drives the bottom button bar
    sigint_bar_seen = chVTGetSystemTimeX();
  }
#else
  if (status != 0) {
#ifdef TINYSA
    if (status & EVT_BUTTON_LONG_DOWN) {
      setting.jog_jump != setting.jog_jump;
    }
    else
#endif
    if (status & EVT_BUTTON_SINGLE_CLICK) {
      ui_mode_menu();
    } else {
      switch (uistat.lever_mode) {
      case LM_MARKER:
      {
#ifdef TINYSA4
        if (setting.jog_jump) lever_search_marker(status); else
#endif
          lever_move_marker(status);
      }
        break;
      case LM_SEARCH: lever_search_marker(status); break;
      case LM_CENTER: lever_move(status, FREQ_IS_STARTSTOP() ? ST_START : ST_CENTER); break;
      case LM_SPAN:
        if (FREQ_IS_CW()) 
          lever_zoom_time(status);
        else
          lever_move(status, FREQ_IS_STARTSTOP() ? ST_STOP : ST_SPAN);
        break;
//    case LM_TRIGGER: lever_trigger(status); break;
      }
    }
  }
#endif // __SIGINT__
}

#ifdef __LISTEN__
bool
ui_process_listen_lever(void)
{
  int status = btn_check();
  if (status != 0) {
    if (status & EVT_BUTTON_SINGLE_CLICK) {
      return false;
    } else {
      lever_move_marker(status);
    }
  }
  return true;
}
#endif

static void
ui_process_menu_lever(void)
{
  // Flag show, can close menu if user come out from it
  // if false user must select some thing
  const menuitem_t *menu = menu_stack[menu_current_level];
  int status = btn_check();
  if (status == 0) return;
  uint16_t count = current_menu_get_count();
#ifdef __SIGINT__
  if (field_help_open) {
    btn_wait_release();
    field_help_open=false;
    draw_menu();
    return;
  }
  // Short press: press the highlighted tile (or highlight the first one).
  // Long press: BACK, or close the menu at the top level.
  // Up/down wrap around instead of silently closing the menu at either end.
  if (status & EVT_BUTTON_SINGLE_CLICK) {
    if (btn_wait_release() == EVT_BUTTON_DOWN_LONG) {
      selection = -1;
      if (menu_current_level == 0) ui_mode_normal();
      else menu_move_back(false);
      return;
    }
    if ((uint16_t)selection >= count) {
      selection = 0;
      ensure_selection();
      draw_menu_mask(1u << selection);
      return;
    }
    menu_invoke(selection);
    return;
  }
  do {
    uint32_t mask = (selection >= 0 && selection < 32) ? (1u << selection) : 0;
    if (status & EVT_UP  ) selection++;
    if (status & EVT_DOWN) selection--;
    if (selection >= (int)count) selection = 0;
    if (selection < 0)           selection = count - 1;
    while (MT_MASK(current_menu_item(selection, &(int){0})->type) == MT_TITLE)   // skip consecutive status tiles
      selection = (status & EVT_DOWN) ? (selection > 0 ? selection - 1 : count - 1) : (selection + 1) % count;
    draw_menu_mask(mask | (1u << selection));
    chThdSleepMilliseconds(100);
  } while ((status = btn_wait_release()) != 0 && status != EVT_BUTTON_SINGLE_CLICK && status != EVT_BUTTON_DOWN_LONG);
  return;
#endif
  if (status & EVT_BUTTON_SINGLE_CLICK) {
    if ((uint16_t)selection >= count)
      ui_mode_normal();
    else
      menu_invoke(selection);
    return;
  }
  do {
    uint32_t mask = 1<<selection;
    if (status & EVT_UP  ) selection++;
    if (status & EVT_DOWN) selection--;
    // not close if type = form menu
    if ((uint16_t)selection >= count && !(menu[0].type & MT_FORM)){
      ui_mode_normal();
      return;
    }
    ensure_selection();
    draw_menu_mask(mask|(1<<selection));
    chThdSleepMilliseconds(100); // Add delay for not move so fast in menu
  } while ((status = btn_wait_release()) != 0);
  return;
}

static int
num_keypad_click(int c, int kp_index)
{
  if (c == KP_EMPTY) return KP_CONTINUE;
  if (c == KP_ENTER) c = KP_X1;
#ifdef __SIGINT__
  if ((c>=KP_X1 && c<=KP_G) || c==KP_m || c==KP_u || c==KP_n) {
    int i=0;
    while (i<kp_index && (kp_buf[i]<'0' || kp_buf[i]>'9')) i++;
    if (i==kp_index) return KP_CONTINUE;
  }
#endif
  if ((c >= KP_X1 && c <= KP_G) || c == KP_m || c == KP_u || c == KP_n) {
#if 0
    float scale = 1.0;
    if (c >= KP_X1 && c <= KP_G) {
      int n = c - KP_X1;
      while (n-- > 0)
        scale *= 1000.0;
    } else if (c == KP_m) {
      scale /= 1000.0;
    } else if (c == KP_u) {
      scale /= 1000000.0;
    } else if (c == KP_n) {
      scale /= 1000000000.0;
    }
    /* numeric input done */
    uistat.value = my_atof(kp_buf) * scale;
#else
    char modifier = 0;
    if (c == KP_K) modifier = 'k';
    else if (c == KP_M) modifier = 'M';
    else if (c == KP_G) modifier = 'G';
    else if (c == KP_m) modifier = 'm';
    else if (c == KP_u) modifier = 'u';
    else if (c == KP_n) modifier = 'n';
    if (modifier) kp_buf[kp_index++] = modifier;
    kp_buf[kp_index++] = 0;
    uistat.value = my_atof(kp_buf);
    uistat.freq_value = my_atoui(kp_buf);
#endif
    set_numeric_value();
    return KP_DONE;
  } else if (c <= 9 && kp_index < NUMINPUT_LEN) {
    kp_buf[kp_index++] = '0' + c;
  } else if (c>=KP_0) {
    kp_buf[kp_index++] = keypad_scale_text[c-KP_0][0];
    if (c >=KP_10)
      kp_buf[kp_index++] = '0';
    if (c >=KP_100)
      kp_buf[kp_index++] = '0';
  } else if (c == KP_PERIOD && kp_index < NUMINPUT_LEN) {
    // check period in former input
    int j;
    for (j = 0; j < kp_index && kp_buf[j] != '.'; j++)
      ;
    // append period if there are no period
    if (kp_index == j)
      kp_buf[kp_index++] = '.';
  } else if (c == KP_MINUS && kp_index < NUMINPUT_LEN) {
    if (kp_index == 0)
      kp_buf[kp_index++] = '-';
    else {
      // always allow sign change, even when not on first position
      if (kp_buf[0] == '-') {
        kp_index = 0;
        do {
          kp_buf[kp_index] = kp_buf[kp_index+1];
          kp_index++;
        } while (kp_buf[kp_index]);
      } else {
        int j = kp_index;
        do {
          kp_buf[j+1] = kp_buf[j];
          j--;
        } while (j >= 0);
        kp_buf[0] = '-';
        kp_index++;
      }

    }
  } else if (c == KP_BS) {
    if (kp_index == 0) {
      return KP_CANCEL;
    }
    --kp_index;
  }
  kp_buf[kp_index] = '\0';
  draw_numeric_input(kp_buf);
  return KP_CONTINUE;
}

static int
full_keypad_click(int c, int kp_index)
{
  if (c == S_ENTER[0]) { // Enter
    if (kp_index == 0)
      return KP_CANCEL;
    set_numeric_value();            // Also for text values
    return KP_DONE;
  }
  if (kp_cursor > kp_index)         // kp_buf replaced by the text command
    kp_cursor = kp_index;
  if (c == S_LARROW[0]) { // Backspace: the character before the cursor
    if (kp_index == 0)
      return KP_CANCEL;
    if (keypad_long_press)          // long press erases the whole input, stay in the keypad
      kp_index = kp_cursor = 0;
    else if (kp_cursor > 0) {
      memmove(&kp_buf[kp_cursor - 1], &kp_buf[kp_cursor], kp_index - kp_cursor);
      kp_cursor--, kp_index--;
    }
  } else if (kp_index < TXTINPUT_LEN) { // any other text input, inserted at the cursor
    memmove(&kp_buf[kp_cursor + 1], &kp_buf[kp_cursor], kp_index - kp_cursor);
    kp_buf[kp_cursor++] = c;
    kp_index++;
  }
  kp_buf[kp_index] = '\0';
  draw_text_input(kp_buf);
  return KP_CONTINUE;
}

static int
keypad_click(int key) {
#ifdef __SIGINT__
  if (key >= keypads[0].pos)            // CANCEL, ENTER
    return key == keypads[0].pos ? KP_CANCEL : num_keypad_click(KP_ENTER, strlen(kp_buf));
#endif
  int c = keypads[key+1].c;  // !!! Use key + 1 (zero key index used or size define)
  int index = strlen(kp_buf);
  int result = IS_TXT_KEYBOARD ? full_keypad_click(c, index) : num_keypad_click(c, index);
  return result;
}

static int
keypad_apply_touch(void)
{
  int touch_x, touch_y;
  touch_position(&touch_x, &touch_y);
#ifdef __SIGINT__
  if (IS_TXT_KEYBOARD && touch_y < KP_TOP) {
#else
  if (IS_TXT_KEYBOARD && touch_y >= LCD_HEIGHT - NUM_INPUT_HEIGHT) {
#endif
    do {                            // touch on the text moves the cursor, follow the finger
      touch_position(&touch_x, &touch_y);
      text_cursor_touch(touch_x);
    } while (touch_check() != EVT_TOUCH_RELEASED);
    return -1;
  }
#ifdef __SIGINT__
  for (int i=0;i<keypads[0].pos+kp_extra();i++) {
    int x,y,w,h;
    kp_rect(i,&x,&y,&w,&h);
    if (touch_x<x || touch_y<y || touch_x>=x+w || touch_y>=y+h) continue;
#else
  const keypad_pos_t *p = &key_pos[keypads[0].c];
  if (touch_x < p->x_offs || touch_y < p->y_offs) return -1;
  // Calculate key position from touch x and y
  touch_x-= p->x_offs; touch_x/= p->width;
  touch_y-= p->y_offs; touch_y/= p->height;
  uint8_t pos = (touch_y & 0x0F) | (touch_x<<4);
  for (int i = 0; i < keypads[0].pos; i++) {
    if (keypads[i+1].pos != pos) continue;
#endif
    int old = selection;
    draw_keypad_button(selection = i);  // draw new focus
    draw_keypad_button(old);            // Erase old focus
    systime_t ticks = chVTGetSystemTimeX();
    touch_wait_release();
    keypad_long_press = (chVTGetSystemTimeX() - ticks) >= BUTTON_DOWN_LONG_TICKS;
    selection = -1;
    draw_keypad_button(i);              // erase new focus
#ifdef __SIGINT__
    if (remote_mouse_down == REMOTE_CANCEL) return -1;
#endif
    return i;                           // Process input;
  }
  return -1;
}

extern uint8_t in_menu_command;
extern uint8_t remote_text;
extern uint8_t keypad_open;

static void
ui_process_keypad(void)
{
  int status;
  int keypads_last_index = keypads[0].pos - 1;
#ifdef __SIGINT__
  keypads_last_index += kp_extra();
#endif
  // Keep a preset default only when the keypad is really shown, a remote menu
  // invoke must not silently accept it
  bool preset_text = keypad_text_preset && !in_menu_command;
  keypad_text_preset = false;
  keypad_long_press = false;
  if (!preset_text)
    kp_buf[0] = 0;
  kp_cursor = strlen(kp_buf);
  if (in_menu_command) return;
  if (preset_text) {                          // show the default, ENTER accepts it as is
    if (IS_TXT_KEYBOARD)
      draw_text_input(kp_buf);
    else
      draw_numeric_input(kp_buf);
  }
  keypad_open = true;                         // shell commands for the sweep thread are refused now
  while (TRUE) {
    status = btn_check();
    if (status & (EVT_UP|EVT_DOWN)) {
      do {
        int old = selection;
        if ((status & EVT_DOWN) && --selection < 0)
          selection = keypads_last_index;
        if ((status & EVT_UP)   && ++selection > keypads_last_index)
          selection = 0;
        draw_keypad_button(old);
        draw_keypad_button(selection);
        chThdSleepMilliseconds(100);
      } while ((status = btn_wait_release()) != 0);
    }

    if (status == EVT_BUTTON_SINGLE_CLICK) {
      keypad_long_press = false;        // lever click is never a long press
      if (selection >= 0 && keypad_click(selection))
        /* exit loop on done or cancel */
        break;
    }

    if (touch_check() == EVT_TOUCH_PRESSED) {
      int key = keypad_apply_touch();
      if (key >= 0 && keypad_click(key))
        /* exit loop on done or cancel */
        break;
    }
    if (remote_text) {
      remote_text = false;
      break;
    }
  }
  keypad_open = false;
  kp_help_text = NULL;
  redraw_frame();
  if (current_menu_is_form()) {
    ui_mode_menu(); //Reactivate menu after keypad
    selection = -1;
  } else {
    ui_mode_normal();
  }
  //redraw_all();
}

#ifdef __SIGINT__
static void survey_press(int x, int y, int key);
#endif

static void
ui_process_lever(void)
{
  switch (ui_mode) {
#ifdef __SIGINT__
  case UI_SURVEY:
    survey_press(-1, -1, btn_check());
    break;
#endif
  case UI_NORMAL:
    ui_process_normal_lever();
    break;
  case UI_MENU:
    ui_process_menu_lever();
    break;
//  case UI_KEYPAD:
//    ui_process_keypad();
//    break;
#ifdef __SD_FILE_BROWSER__
  case UI_BROWSER:
    ui_process_browser_lever();
    break;
#endif
  }
}

static void
drag_marker(int t, int m)
{
  /* wait touch release */
  do {
    int touch_x, touch_y;
    int index;
    touch_position(&touch_x, &touch_y);
    touch_x -= OFFSETX;
    touch_y -= OFFSETY;
    index = search_nearest_index(touch_x, touch_y, t);
    if (index >= 0) {
      markers[m].index = index;
      markers[m].frequency = getFrequency(index);
      redraw_marker(m);
    }
  } while (touch_check()!= EVT_TOUCH_RELEASED);
}

static int
touch_pickup_marker(int touch_x, int touch_y)
{
  int m, t;
  touch_x -= OFFSETX;
  touch_y -= OFFSETY;

  int i = MARKER_INVALID, mt;
  int min_dist = MARKER_PICKUP_DISTANCE * MARKER_PICKUP_DISTANCE;
  // Search closest marker to touch position
  for (t = 0; t < TRACES_MAX; t++) {
    if (IS_TRACE_DISABLE(t))
      continue;
    for (m = 0; m < MARKERS_MAX; m++) {
      if (!markers[m].enabled)
        continue;
      // Get distance to marker from touch point
      int dist = distance_to_index(t, markers[m].index, touch_x, touch_y);
      if (dist < min_dist) {
        min_dist = dist;
        i  = m;
        mt = t;
      }
    }
  }
  // Marker not found
  if (i == MARKER_INVALID)
    return FALSE;
  // Marker found, set as active and start drag it
  if (active_marker != i) {
    previous_marker = active_marker;
    active_marker = i;
  }
  // Disable tracking
  markers[i].mtype &= ~M_TRACKING;    // Disable tracking when dragging marker
  // Leveler mode = marker move
  select_lever_mode(LM_MARKER);
  // select trace
  uistat.current_trace = mt;
  // drag marker until release
  drag_marker(mt, i);
  return TRUE;
}

static int touch_pickup_trigger(int touch_x, int touch_y) {
  touch_x -= OFFSETX;
  touch_y -= OFFSETY;

  int band = search_nearest_trigger(touch_x, touch_y);
  if (band < 0) return FALSE;
  float *level = &setting.trigger_level;
#ifdef __BANDS__
  if (is_multiband_trigger()) level = &setting.bands[band].level;
#endif
  do { // wait touch release
    touch_position(&touch_x, &touch_y);
    *level = pos_to_trigger_value(touch_y - OFFSETY);
    redraw_trigger(band);
  } while (touch_check()!= EVT_TOUCH_RELEASED);
  return TRUE;
}

static int touch_quick_menu(int touch_x, int touch_y)
{
#ifdef __SIGINT__
  (void)touch_x; (void)touch_y;
  return FALSE;                       // the 6 px margin left of the graph is not a menu
#endif
  if (touch_x <OFFSETX)
  {
    touch_wait_release();
    return invoke_quick_menu(touch_y);
  }
  return FALSE;
}

#ifdef __USE_SD_CARD__
// Create file name from current time
static FRESULT sa_create_file(char *fs_filename)
{
//  shell_printf("S file\r\n");
  FRESULT res = f_mount(fs_volume, "", 1);
//  shell_printf("Mount = %d\r\n", res);
  if (res != FR_OK)
    return res;
  res = f_open(fs_file, fs_filename, FA_CREATE_NEW | FA_READ | FA_WRITE);
//  shell_printf("Open %s, = %d\r\n", fs_filename, res);
  return res;
}

// FatFs returns FR_OK with a short byte count when a card fills.
static FRESULT write_checked(const void *data, UINT len) {
  UINT n;
  FRESULT res = f_write(fs_file, data, len, &n);
  return res == FR_OK && n != len ? FR_DENIED : res;
}

#ifndef __SIGINT__
static FRESULT save_bitmap(void)
{
  uint16_t *buf_16 = spi_buffer;
  FRESULT res;
  int y;
#ifdef __SIGINT__
      {                                 // header with the current width and height
        const uint32_t wh[2] = {LCD_WIDTH, LCD_HEIGHT};
        res = write_checked(bmp_header_v4, 18);
        if (res == FR_OK) res = write_checked(wh, sizeof wh);
        if (res == FR_OK) res = write_checked(bmp_header_v4 + 26, BMP_HEAD_SIZE - 26);
      }
#else
      res = write_checked(bmp_header_v4, BMP_HEAD_SIZE); // Write header struct
#endif
//      total_size+=size;
      ili9341_set_background(LCD_SWEEP_LINE_COLOR);
      for (y = LCD_HEIGHT-1; y >= 0 && res == FR_OK; y--) {
        ili9341_read_memory(0, y, LCD_WIDTH, 1, buf_16);
        swap_bytes(buf_16, LCD_WIDTH);
        res = write_checked(buf_16, LCD_WIDTH*sizeof(uint16_t));
//        total_size+=size;
        ili9341_fill(LCD_WIDTH-1, y, 1, 1);
      }
  return res;
}

#endif
static void sa_save_file(uint8_t format) {
#ifdef __SIGINT__
  // Reject retired formats before prompting for a name or creating a file.
  if (format!=FMT_CSV_FILE && format!=FMT_CFG_FILE) return;
#endif
  int i;
  char fs_filename[FF_LFN_BUF];
#ifdef __DISABLE_HOT_INSERT__
  if (!sd_card_inserted_at_boot) {
    drawMessageBox("Warning:", "Restart tinySA to use SD card", 2000);
    return;
  }
#endif

  // Prepare filename and open for write
  if ((config._mode & _MODE_AUTO_FILENAME)
#ifndef __SIGINT__
      || sd_repeat
#endif
  ) {   // Auto name, use date / time
#if FF_USE_LFN >= 1
    uint32_t tr = rtc_get_tr_bcd(); // TR read first
    uint32_t dr = rtc_get_dr_bcd(); // DR read second
    plot_printf(fs_filename, FF_LFN_BUF, "SA_%06x_%06x.%s", dr, tr, file_ext[format]);
#else
    plot_printf(fs_filename, FF_LFN_BUF, "%08x.%s", rtc_get_FAT(), file_ext[format]);
#endif
#ifdef __WATCHDOG__
    wdgReset(&WDGD1);
#endif
  }
  else {
#if defined(__SD_FILE_BROWSER__) && !defined(__SIGINT__)
    // Storing a preset: offer the SD preset it was loaded from as default name,
    // so a single ENTER writes back to that same file
    if (format == FMT_PRS_FILE && sd_preset_path[0]) {
      int len = strlen(sd_preset_path);
      int ext = strlen(file_ext[format]) + 1;             // ".prs"
      if (len > ext && sd_preset_path[len - ext] == '.')  // keypad adds the extension back
        len -= ext;
      ui_preset_keypad_text(sd_preset_path, len);
    }
#endif
    ui_mode_keypad(KM_FILENAME);
    if (kp_buf[0] == 0) return;
    plot_printf(fs_filename, FF_LFN_BUF, "%s.%s", kp_buf, file_ext[format]);
  }

#ifndef __SIGINT__
  // For screenshot need back to normal mode and redraw screen before capture!!
  // Redraw use spi_buffer so need do it before any file ops.
  // Always redraw for BMP (including auto-filename path) to ensure:
  //   1. trace_index_y is synced with measured[] so marker triangle position,
  //      frequency text, and level text are all from the same data epoch.
  //   2. If the sweep was aborted mid-way (e.g. interrupted by the screen-capture
  //      touch), the previously completed sweep's marker indices (which may point
  //      to a stale no-signal peak by coincidence) are not mixed with partially
  //      updated measured[] values from the new in-progress sweep.
  if (format == FMT_BMP_FILE) {
    ui_mode_normal();
    plot_into_index(measured);
    draw_all(false);
  }
//  UINT total_size = 0;
//  systime_t time = chVTGetSystemTimeX();
#endif
  FRESULT res = sa_create_file(fs_filename);
  if (res == FR_OK) {
    switch(format) {
#ifndef __SIGINT__
      /*
       *  Save bitmap file (use v4 format allow set RGB mask)
       */
      case FMT_BMP_FILE:
        res=save_bitmap();
      break;
#endif
      case FMT_CSV_FILE:
        for (i = 0; i < sweep_points && res == FR_OK; i++) {
          char *buf = (char *)spi_buffer;
          if (file_mask & 1) {
            if (config._mode & _MODE_MHZ_CSV)
              buf += plot_printf(buf, 100, "%.6f,", ((float)getFrequency(i))/1000000);
            else
              buf += plot_printf(buf, 100, "%U,", getFrequency(i));
          }
          if (file_mask & 2)  buf += plot_printf(buf, 100, "%.3f", value(measured[TRACE_ACTUAL][i]));
          if (file_mask & 4)  buf += plot_printf(buf, 100, " %.3f", value(measured[TRACE_STORED][i]));
          if (file_mask & 8)  buf += plot_printf(buf, 100, " %.3f", value(measured[TRACE_STORED2][i]));
          if (file_mask & 16) buf += plot_printf(buf, 100, " %.3f", value(measured[TRACE_TEMP][i]));
          buf += plot_printf(buf, 100, "\r\n");
          res = write_checked((char *)spi_buffer, buf - (char *)spi_buffer);
        }
      break;
#ifndef __SIGINT__
      case FMT_TBL_FILE:
        for (i = 0; i < LIMITS_MAX && res == FR_OK; i++) {
          if (setting.limits[current_trace][i].enabled) {
            char *buf = (char *)spi_buffer;
            buf += plot_printf(buf, 100, "%U, ", setting.limits[current_trace][i].frequency);
            buf += plot_printf(buf, 100, "%f ", setting.limits[current_trace][i].level);
            buf += plot_printf(buf, 100, "\r\n");
            res = write_checked((char *)spi_buffer, buf - (char *)spi_buffer);
          }
        }
      break;
#ifdef __BANDS__
      case FMT_BND_FILE:
        for (i = 0; i < BANDS_MAX && res == FR_OK; i++) {
          if (setting.bands[i].enabled) {
            char *buf = (char *)spi_buffer;
            buf += plot_printf(buf, 100, "%U, ", setting.bands[i].start);
            buf += plot_printf(buf, 100, "%U, ", setting.bands[i].end);
            buf += plot_printf(buf, 100, "%f, \"%s\"\r\n", setting.bands[i].level, setting.bands[i].name);  // name: older firmware ignores it
            res = write_checked((char *)spi_buffer, buf - (char *)spi_buffer);
          }
        }
      break;
#endif
#ifdef __SD_CARD_DUMP_FIRMWARE__
      /*
       * Dump firmware to SD card as bin file image
       */
      case FMT_BIN_FILE:
      {
        const char *src = (const char*)FLASH_START_ADDRESS;
        const uint32_t total = FLASH_TOTAL_SIZE;
        res = write_checked(src, total);
      }
      break;
#endif
      /*
       * Dump preset to SD card as prs file
       */
      case FMT_PRS_FILE:
      {
        uint16_t *src = (uint16_t*)&setting;
        int total = sizeof(setting_t);
        setting.magic = SETTING_MAGIC;
        setting.checksum = 0x12345678;
        setting.checksum = checksum(
            &setting,
      //      (sizeof (setting)) - sizeof setting.checksum
            (void *)&setting.checksum - (void *) &setting
            );
        res = write_checked(src, total);
      }
      break;
#endif
      case FMT_CFG_FILE:
      {
        uint16_t *src = (uint16_t*)&config;
        int total = sizeof(config_t);
        config.magic = CONFIG_MAGIC;
        config.checksum = 0x12345678;
        config.checksum = checksum(
            &config,
      //      (sizeof (config)) - sizeof setting.config
            (void *)&config.checksum - (void *) &config
            );
        res = write_checked(src, total);
      }
      break;
    }
    FRESULT closed = f_close(fs_file);
    if (res == FR_OK) res = closed;
//    shell_printf("Close = %d\r\n", res);
//    testLog();
//    time = chVTGetSystemTimeX() - time;
//    shell_printf("Total time: %dms (write %d byte/sec)\r\n", time/10, total_size*10000/time);
  }

  drawMessageBox("SD CARD SAVE", res==FR_OK?fs_filename:res==FR_EXIST?"Exists. Choose another name":"Save failed", 2000);
  redraw_request|= REDRAW_AREA|REDRAW_FREQUENCY;
  ui_mode_normal();
}

void save_csv(uint8_t mask) {
  file_mask = mask;
  menu_sdcard_cb(0, FMT_CSV_FILE);
}

#ifndef __SIGINT__
bool sd_repeat;                     // SD icon saves every setting.interval seconds
static systime_t sd_repeat_start;

#endif
#ifdef __SIGINT__
// ===[SIGINT RECORDER]==========================================================
// REC writes one CSV per session, appending a line per recorded sweep:
//   # header comment
//   F,<utc>,<points>,<f0 Hz>,<f1 Hz>,...     frequencies (at start and on any change)
//   S,<utc>,<ms since start>,<dBm>,<dBm>,... one sweep
//   E,<utc>,<ms since start>,<text>         event (start/stop/settings)
// The file is opened, appended and closed for every write: the FatFs work area
// lives in spi_buffer (shared with the display), so nothing may stay open across
// sweeps. A power loss costs at most the line being written. Times are UTC.
// Everything here runs in the sweep thread (UI, console SD commands and sweeping
// share it), so no locking is needed.
bool sigint_rec = false;
bool sigint_rec_error = false;
static systime_t sigint_rec_t0;
static char rec_name[24]; // REC_YYMMDD_HHMMSS.csv
static bool rec_has_sweep;
static systime_t rec_last;
static freq_t rec_f0, rec_f1;
static uint16_t rec_pts, rec_gen, rec_rbw;
static bool rec_mb, rec_hold, rec_base, rec_host_gap;
extern uint16_t sigint_layout_gen;

// Lines are staged and written in ~100-byte pieces instead of one f_write per value.
// A short write (card full) is treated as an error, never as success.
static char rec_stage[176];
static int rec_stage_n;
static FRESULT rec_res;

static void rec_flush(void)
{
  if (rec_res == FR_OK && rec_stage_n > 0) {
    rec_res = write_checked(rec_stage, rec_stage_n);
  }
  rec_stage_n = 0;
}

// Keep one bounded formatter for every event, sweep and summary field.
static void REC_OUT(const char *fmt, ...)
{
  if (rec_stage_n > (int)sizeof rec_stage - 128) rec_flush();
  if (rec_res != FR_OK) return;
  va_list ap;
  va_start(ap, fmt);
  rec_stage_n += plot_vprintf(rec_stage + rec_stage_n, sizeof rec_stage - rec_stage_n, fmt, ap);
  va_end(ap);
}

static FRESULT rec_open(const char *name, BYTE mode)
{
  rec_stage_n = 0;
  rec_res = f_mount(fs_volume, "", 1);
  if (rec_res == FR_OK)
    rec_res = f_open(fs_file, name, mode);
  return rec_res;
}

static FRESULT rec_close(void)          // only after a successful rec_open
{
  rec_flush();
  FRESULT c = f_close(fs_file);
  if (c==FR_OK) cache_space();
  if (rec_res == FR_OK) rec_res = c;
  return rec_res;
}

static void rec_utc(char *b, int n)
{
  uint32_t tr = rtc_get_tr_bin(), dr = rtc_get_dr_bin();
  plot_printf(b, n, "20%02d-%02d-%02dT%02d:%02d:%02dZ", (int)((dr >> 16) & 0xFF), (int)((dr >> 8) & 0xFF),
              (int)(dr & 0xFF), (int)((tr >> 16) & 0xFF), (int)((tr >> 8) & 0xFF), (int)(tr & 0xFF));
}

// First line of every log and recording: firmware, battery and whether the clock is set,
// so the times and the evidence can be trusted later.
bool sigint_clock_unset(void);
static void rec_info(const char *ts, unsigned ms)
{
  REC_OUT("E,%s,%u,info,fw=%s,bat=%.2fV,clock=%s\r\n", ts, ms, VERSION, adc_vbat_read() / 1000.0f,
          sigint_clock_unset() ? "unset" : "ok");
}

// Elapsed time by division: ST2MS() multiplies first and overflows after 429 s at 10 kHz
static uint32_t rec_elapsed_ms(void) { return (chVTGetSystemTimeX() - sigint_rec_t0) / (CH_CFG_ST_FREQUENCY / 1000); }
uint32_t sigint_rec_elapsed_s(void)  { return (chVTGetSystemTimeX() - sigint_rec_t0) / CH_CFG_ST_FREQUENCY; }

// The bundled FatFs combines seek-to-end with create-if-missing. Only
// the initial header may create a file, even after a card is replaced.
#define REC_CONTINUE (FA_WRITE | (FA_OPEN_APPEND & ~FA_OPEN_ALWAYS))
#include "sa_history.inc"
enum { REC_HEADER=1, REC_SETTINGS=2, REC_FREQS=4, REC_SWEEP=8 };
static FRESULT rec_append(unsigned rows_to_write, const char *event)
{
  bool header=rows_to_write & REC_HEADER;
  if (rec_open(rec_name,header ? FA_CREATE_NEW | FA_WRITE : REC_CONTINUE) != FR_OK)
    return rec_res;
  char ts[24];
  rec_utc(ts, sizeof ts);
  unsigned ms = rec_elapsed_ms();
  if (header) {
    REC_OUT("# tinySA SIGINT recording, %s\r\n", VERSION);
    REC_OUT("# F=frequencies Hz, S=display trace, E=event, H=hand-off; times UTC\r\n");
    rec_info(ts, ms);
    REC_OUT("E,%s,%u,interval_ms,%u\r\n",ts,ms,rec_rates[rec_index()]*1000u);
  }
  if (rows_to_write & REC_SETTINGS)
    REC_OUT("E,%s,%u,settings,hold=%d,baseline=%d,units=%s,rbw_Hz=%u,offset_Hz=%d\r\n", ts, ms,
            rec_hold, rec_base, rec_base ? "dB" : "dBm", rec_rbw*100u,(int)(setting.frequency_offset-FREQUENCY_SHIFT));
  if (event)
    REC_OUT("E,%s,%u,%s\r\n", ts, ms, event);
  if (rows_to_write & REC_FREQS) {
    REC_OUT("F,%s,%d", ts, sweep_points);
    for (int i = 0; i < sweep_points; i++)
      REC_OUT(",%U", getFrequency(i));
    REC_OUT("\r\n");
  }
  if (rows_to_write & REC_SWEEP) {
    REC_OUT("S,%s,%u", ts, ms);
    for (int i = 0; i < sweep_points; i++)
      REC_OUT(",%.1f", actual_t[i]);
    REC_OUT("\r\n");
  }
  return rec_close();
}

static void rec_snapshot_settings(void)
{
  rec_f0 = get_sweep_frequency(ST_START);
  rec_f1 = get_sweep_frequency(ST_STOP);
  rec_pts = sweep_points;
  rec_mb = setting.multi_band;
  rec_gen = sigint_layout_gen;
  rec_rbw = actual_rbw_x10;
  rec_hold = setting.average[0] != AV_OFF;
  rec_base = setting.normalized[0] || setting.subtract[0];
}

static void rec_fail(void)
{
  sigint_rec = false;
  sigint_rec_error = true;
  if (home_visible())
    draw_menu_mask(1u<<HOME_SPECTRUM_TILE);
  if (sigint_main_screen()) {
    drawMessageBox("Recording incomplete","Check SD card",1400);
    draw_sigint_bar();
  }
}

static void rec_pause(bool paused)
{
  if (sigint_rec && rec_append(0,paused?"pause":"resume")!=FR_OK)
    rec_fail();
}

static void sigint_rec_start(void)
{
  uint32_t tr = rtc_get_tr_bcd(), dr = rtc_get_dr_bcd();
  plot_printf(rec_name, sizeof rec_name, "REC_%06x_%06x.csv", dr, tr);
  rec_has_sweep=rec_host_gap=false;
  sigint_rec_t0 = rec_last = chVTGetSystemTimeX();
  rec_snapshot_settings();
  FRESULT res = rec_append(REC_HEADER | REC_SETTINGS | REC_FREQS, "start");
  sigint_rec_error = (res != FR_OK);
  sigint_rec = !sigint_rec_error;
}

void sigint_rec_stop(void)
{
  if (!sigint_rec) return;
  sigint_rec = false;
  if (rec_append(0, "stop") != FR_OK)
    sigint_rec_error = true;
}

static void rec_toggle(void)
{
  if (sigint_rec) {
    sigint_rec_stop();
    if (!sigint_rec_error)
      drawMessageBox(rec_has_sweep?"Recording saved":"Recording ended",
                     rec_has_sweep?rec_name:"No complete sweeps",1600);
  } else if (!(sweep_mode&SWEEP_ENABLE) || setting.listen || setting.trigger!=T_AUTO) {
    drawMessageBox("Record","Resume live auto sweep first",1400);
    return;
  } else {
    sigint_rec_start();
  }
  if (sigint_rec_error) drawMessageBox("Recording failed",rec_res==FR_EXIST?"Filename in use":"Check SD card",1400);
}

// Alarm from the sweep alarm: an E line while recording (sweep thread)
// Not recording: the alarm goes to ALARMS.CSV instead, same E line format.
// Event logging has its own start/end lines. The alarm also keeps its own record.
extern bool sigint_ev_on;
void sigint_rec_alarm(freq_t f, float dbm)
{
  static char evt[40];
  static bool info_done;                 // ALARMS.CSV: an info line before the first alarm after power-on
  plot_printf(evt, sizeof evt, "alarm,%U,%.1f", f, dbm);
  if (sigint_rec) {
    if (rec_append(0, evt) != FR_OK)
      rec_fail();
  } else {
    if (rec_open("ALARMS.CSV", FA_OPEN_APPEND | FA_WRITE)!=FR_OK) {
      sigint_rec_error=true;
      sigint_rec_redraw();
      return;
    }
    char ts[24];
    rec_utc(ts, sizeof ts);
    if (!info_done) rec_info(ts, 0);
    REC_OUT("E,%s,0,%s\r\n", ts, evt);
    info_done = rec_close() == FR_OK;
    if (!info_done) { sigint_rec_error=true; sigint_rec_redraw(); }
  }
}

// ---- SIGNAL EVENT LOG ---------------------------------------------------------------------
// After every sweep the peaks above the alarm level (or EV_BASE_DB above the baseline while
// SET BASELINE is on) are matched to the signals already tracked. A new signal writes a start
// line; one not seen for two sweeps and EV_HOLD_S seconds writes an end line. File:
// RRSA/LOGS/EV<yyyymmdd>.CSV (UTC date), folders made when missing:
//   E,<utc>,<ms since power-on>,start|end,<id>,<Hz>,<peak dBm>,<-6 dB width Hz>,<duration ms>,<hits>
//   E,<utc>,<ms>,info,fw=..,bat=..V,clock=ok|unset    E,<utc>,<ms>,log,on|off
//   H,<utc>,<Hz>,<width Hz>                            SEND TO RX
//   E,<utc>,<ms>,settings,start=<Hz>,stop=<Hz>,rbw=<Hz>,points=<n>   before the first start/end
//     line of a file and whenever the sweep changed, so a reader knows how coarse a width is
//     (it is never narrower than the RBW or the point spacing).
// The end line's <ms> is when the signal was last seen; its UTC is when the end was decided.
// Peaks come from the live level of each point (sweep() calls sigint_ev_point() before HOLD,
// averaging or the baseline are applied), so HOLD cannot keep a signal "on"; the width is
// measured on the displayed trace. Without a card nothing is tracked: the tile says NO CARD and
// the status tag NO SD; the card is tried again every EV_RETRY_S seconds.
#define EV_MAX      24
#define EV_CAND     12           // peaks kept per sweep (the strongest)
#define EV_HYST     3.0f         // a tracked signal may drop this far below the start level
#define EV_BASE_DB  10.0f        // start level above the baseline, while SET BASELINE is on
#define EV_HOLD_S   3
#define EV_RETRY_S  30

typedef struct {
  uint32_t f10;                  // frequency / 10 at the strongest hit, 0 = free slot
  uint32_t width;                // -6 dB width (Hz) at the strongest hit
  systime_t t0, last;            // first and last sweep it was seen in
  int16_t peak;                  // dBm x 10
  uint8_t band;
  uint32_t hits;                 // sweeps it was seen in
} ev_track_t;

static ev_track_t ev_t[EV_MAX];
static int16_t ev_ci[EV_CAND], ev_cl[EV_CAND];   // per-sweep peaks: point index, live dBm x 10
static uint16_t ev_cstrong;                       // bit k: peak k reached the start level
static uint8_t ev_cn;
static int16_t ev_ri = -1, ev_rl;                 // peak of the run of points being scanned
static bool ev_rstrong;
static float ev_lo;                               // level a point must pass: start level - EV_HYST
static systime_t ev_prev, ev_retry;
static bool ev_incomplete;
void sigint_host_gap(void)
{
  // Recording and Watch resume when the host releases the receiver. Avoid
  // writing to the card from the binary stream or joining activity across it.
  if (sigint_ev_on) {
    ev_incomplete=true;
    memset(ev_t,0,sizeof ev_t);
  }
  if (sigint_rec) rec_host_gap=true;
}
static uint16_t ev_gen;
static freq_t ev_set_start, ev_set_stop;          // sweep last written in a settings line
static uint16_t ev_set_rbw, ev_set_pts;           // (rbw 0 = none written yet)
bool sigint_ev_enabled;                           // the EVENT LOG tile
bool sigint_ev_on;                                // tracking: tile on and the card works

#ifdef SIGINT_TEST_NOCARD                         // test build: behave as if the card were out
#define ev_card() false
#else
#define ev_card() SD_Inserted()
#endif

static void ev_run_end(void)
{
  if (ev_ri < 0) return;
  int k = ev_cn;
  if (k == EV_CAND) {                             // full: replace the weakest if this is stronger
    ev_incomplete=true;
    k = 0;
    for (int j = 1; j < EV_CAND; j++)
      if (ev_cl[j] < ev_cl[k]) k = j;
    if (ev_cl[k] >= ev_rl) k = -1;
  } else
    ev_cn++;
  if (k >= 0) {
    ev_ci[k] = ev_ri;
    ev_cl[k] = ev_rl;
    if (ev_rstrong) ev_cstrong |= 1u << k; else ev_cstrong &= ~(1u << k);
  }
  ev_ri = -1;
  ev_rstrong = false;
}

void sigint_ev_sweep_start(void)
{
  ev_cn = 0;
  ev_cstrong = 0;
  ev_ri = -1;
  ev_rstrong = false;
  ev_lo = (sigint_watch_scanning ? watch_level : setting.normalized[0] ? EV_BASE_DB : setting.trigger_level) - EV_HYST;
}

// Every point of every sweep while the log runs: keep the peak of each run above ev_lo.
void sigint_ev_point(int i, float rssi)
{
  if (i && getBand(i)!=getBand(i-1)) ev_run_end();
  // A Watch event must qualify for the same channel and cutoff as its tile.
  // Manual Record retains its relative baseline, hysteresis and low-end filter.
  float v = !sigint_watch_scanning && setting.normalized[0] ? rssi - temp_t[i] : rssi;
  if (sigint_watch_scanning ?
      (rssi>=watch_level && rssi>-174 && watch_owns(sigint_watch_f,sigint_watch_n,getBand(i),getFrequency(i))) :
      (v > ev_lo && getFrequency(i) >= SIGINT_MIN_SIGNAL_HZ)) {
    int16_t l = (int16_t)(rssi * 10.0f);
    if (ev_ri < 0 || l > ev_rl) { ev_ri = i; ev_rl = l; }
    if (v >= ev_lo + EV_HYST) ev_rstrong = true;
    return;
  }
  ev_run_end();
}

// -6 dB width (Hz) around point i of the displayed trace; *step = the point spacing there.
static uint32_t ev_width6(int i, uint32_t *step)
{
  *step = 0;
  if (i < 0 || i >= sweep_points) return 0;
  int band=getBand(i);
  int last=sweep_points-1;
  int j=i<last && getBand(i+1)==band?i+1:i-1;
  if (j<0 || getBand(j)!=band) return 0;
  freq_t a=getFrequency(i), b=getFrequency(j);
  *step=a>b?a-b:b-a;
  if (!*step || setting.average[0]==AV_MAX_HOLD || setting.normalized[0]) return 0;
  float lim=actual_t[i]-6.0f;
  int l=i,r=i;
  while (l>0 && getBand(l-1)==band && actual_t[l-1]>=lim) l--;
  while (r<last && getBand(r+1)==band && actual_t[r+1]>=lim) r++;
  // Both crossings must be observed in the same window.
  if (!l || r==last || getBand(l-1)!=band || getBand(r+1)!=band) return 0;
  freq_t fl=getFrequency(l),fr=getFrequency(r);
  if (fr<fl || fr-fl>UINT32_MAX-*step) return 0;
  return fr-fl+*step;
}

static unsigned ev_ms(systime_t t) { return t / (CH_CFG_ST_FREQUENCY / 1000); }

// Opens today's file for appending: folders made when missing, the header and an info line
// on a new file (or always with info). Returns false on a card error.
static bool ev_open(bool info)
{
  char name[28], ts[24];
  uint32_t dr = rtc_get_dr_bin();
  plot_printf(name, sizeof name, "RRSA/LOGS/EV20%02d%02d%02d.CSV",
              (int)((dr >> 16) & 0xFF), (int)((dr >> 8) & 0xFF), (int)(dr & 0xFF));
  if (rec_open(name, FA_OPEN_APPEND | FA_WRITE) == FR_NO_PATH) {
    f_mkdir("RRSA");
    f_mkdir("RRSA/LOGS");
    rec_open(name, FA_OPEN_APPEND | FA_WRITE);
  }
  if (rec_res != FR_OK) return false;
  if (f_size(fs_file) == 0) {
    REC_OUT("# Radio Recce SA event log; times UTC, ms since power-on\r\n");
    REC_OUT("# E,<utc>,<ms>,start|end,<id>,<Hz>,<peak dBm>,<-6dB width Hz>,<duration ms>,<hits>\r\n");
    REC_OUT("# H,<utc>,<Hz>,<width Hz> = hand-off to the receiver\r\n");
    info = true;
  }
  if (info) {
    rec_utc(ts, sizeof ts);
    rec_info(ts, ev_ms(chVTGetSystemTimeX()));
    ev_set_rbw = 0;                // a new file or session: repeat the settings line
  }
  return true;
}

static void ev_line(const char *kind, int id, const ev_track_t *t, systime_t when)
{
  char ts[24];
  rec_utc(ts, sizeof ts);
  freq_t s = get_sweep_frequency(ST_START), e = get_sweep_frequency(ST_STOP);
  if (s != ev_set_start || e != ev_set_stop || actual_rbw_x10 != ev_set_rbw || sweep_points != ev_set_pts) {
    ev_set_start = s; ev_set_stop = e; ev_set_rbw = actual_rbw_x10; ev_set_pts = sweep_points;
    REC_OUT("E,%s,%u,settings,start=%U,stop=%U,rbw=%u,points=%u\r\n", ts, ev_ms(chVTGetSystemTimeX()),
            s, e, (uint32_t)actual_rbw_x10 * 100, (unsigned)sweep_points);
  }
  REC_OUT("E,%s,%u,%s,%d,%U,%.1f,%u,%u,%u\r\n", ts, ev_ms(when), kind, id, (freq_t)t->f10 * 10,
          t->peak / 10.0f, t->width, ev_ms(t->last - t->t0), t->hits);
}

static void ev_mark(const char *what)
{
  char ts[24];
  rec_utc(ts, sizeof ts);
  REC_OUT("E,%s,%u,log,%s\r\n", ts, ev_ms(chVTGetSystemTimeX()), what);
}

static void ev_fail(void)              // card gone or failing: stop tracking, retry later
{
  sigint_ev_on = false;
  ev_incomplete=true;
  ev_retry = chVTGetSystemTimeX();
  memset(ev_t, 0, sizeof ev_t);
}

static void ev_resume(void)            // log switched on, or the card is back
{
  memset(ev_t, 0, sizeof ev_t);
  ev_prev = 0;
  if (ev_card() && ev_open(true)) {
    ev_gen=sigint_layout_gen;
    ev_mark(ev_incomplete?"resume,gap":"on");
    if (rec_close() == FR_OK) {
      sigint_ev_on = true;
      return;
    }
  }
  ev_fail();
}

static void set_log(bool enabled)
{
  if (enabled==sigint_ev_enabled) return;
  if (sigint_ev_enabled) {             // off: close the signals still on, then log,off
    bool closed=false;
    if (sigint_ev_on && ev_card() && ev_open(false)) {
      for (int j = 0; j < EV_MAX; j++)
        if (ev_t[j].f10) ev_line("end", j + 1, &ev_t[j], ev_t[j].last);
      ev_mark(ev_incomplete?"off,incomplete":"off");
      closed=rec_close()==FR_OK;
    }
    if (!closed || ev_incomplete) {
      if (sigint_watch_scanning) watch_gap=true;
      drawMessageBox("Log incomplete","Some entries may be missing",1700);
    }
    sigint_ev_enabled = sigint_ev_on = false;
    memset(ev_t, 0, sizeof ev_t);
  } else {
    sigint_ev_enabled = true;
    ev_incomplete=false;
    if (setting.trigger_level <= MIN_RSSI_VALUE) // the stock trigger default would log the noise
      set_trigger_level(WATCH_DEFAULT_DBM);
    ev_resume();
    if (!sigint_ev_on) drawMessageBox("Activity log","SD error: not logging",1400);
  }
  redraw_request |= REDRAW_CAL_STATUS;
}

void sigint_events_update(void)
{
  if (!sigint_ev_enabled) return;
  systime_t now = chVTGetSystemTimeX();
  if (!sigint_ev_on) {                 // NO CARD / SD ERROR: nothing else happens
    if (ev_card() && now - ev_retry >= S2ST(EV_RETRY_S))
      ev_resume();
    return;
  }
  if (!ev_card()) { ev_fail(); return; }
  ev_run_end();                        // a run that reached the last point
  bool open = false;
  if (ev_gen!=sigint_layout_gen || (ev_set_rbw && (ev_set_start!=get_sweep_frequency(ST_START) ||
      ev_set_stop!=get_sweep_frequency(ST_STOP) || ev_set_pts!=sweep_points || ev_set_rbw!=actual_rbw_x10))) {
    if (!(open=ev_open(false))) { ev_fail(); return; }
    for (int i=0;i<EV_MAX;i++)
      if (ev_t[i].f10) ev_line("end",i+1,&ev_t[i],ev_t[i].last);
    memset(ev_t,0,sizeof ev_t);
    ev_gen=sigint_layout_gen;
    ev_set_rbw=0;
    ev_mark("range change");
  }
  for (int k = 0; k < ev_cn; k++) {
    uint32_t step, w = ev_width6(ev_ci[k], &step);
    uint32_t f10 = getFrequency(ev_ci[k]) / 10;
    int best = -1;
    uint32_t bd = 0;
    for (int j = 0; j < EV_MAX; j++) {
      if (!ev_t[j].f10 || ev_t[j].band!=getBand(ev_ci[k]) || ev_t[j].last==now) continue;
      // Compare in 10 Hz units. Distances above 4.29 GHz overflow uint32_t in Hz.
      uint32_t d = f10 > ev_t[j].f10 ? f10 - ev_t[j].f10 : ev_t[j].f10 - f10;
      uint64_t tol = (w > ev_t[j].width ? w : ev_t[j].width) + 2ULL * step;
      if (d * 10ULL <= tol && (best < 0 || d < bd)) { best = j; bd = d; }
    }
    ev_track_t *t;
    if (best >= 0) {                   // a signal already on
      t = &ev_t[best];
      if (t->last != now) { t->hits++; t->last = now; }
      if (ev_cl[k] > t->peak) { t->peak = ev_cl[k]; t->f10 = f10; t->width = w; }
      continue;
    }
    if (!(ev_cstrong & (1u << k)))     // below the start level: only keeps a signal going
      continue;
    for (best = 0; best < EV_MAX && ev_t[best].f10; best++) ;
    if (best == EV_MAX) { ev_incomplete=true; continue; }
    t = &ev_t[best];
    t->band=getBand(ev_ci[k]);
    t->f10 = f10; t->width = w; t->t0 = t->last = now; t->peak = ev_cl[k]; t->hits = 1;
    if (!open && !(open = ev_open(false))) { ev_fail(); return; }
    ev_line("start", best + 1, t, now);
  }
  for (int j = 0; j < EV_MAX; j++) {   // gone for two sweeps and EV_HOLD_S: ended
    ev_track_t *t = &ev_t[j];
    if (!t->f10 || t->last == now || t->last == ev_prev || now - t->last < S2ST(EV_HOLD_S))
      continue;
    if (!open && !(open = ev_open(false))) { ev_fail(); return; }
    ev_line("end", j + 1, t, t->last);
    t->f10 = 0;
  }
  ev_prev = now;
  if (open && rec_close() != FR_OK)
    ev_fail();
}

// SEND TO RX: "H,<utc>,<Hz>,<-6 dB width Hz>" for the active marker, on the USB console (with
// a timeout, so a PC that does not read cannot stall the sweep) and into the event log, or
// the recording when the log is off.
void sigint_handoff(void)
{
  int m = active_marker;
  if (m == MARKER_INVALID || !markers[m].enabled) {
    drawMessageBox("SEND TO RX", "No marker", 1000);
    return;
  }
  freq_t f = markers[m].frequency + (setting.frequency_offset - FREQUENCY_SHIFT);
  uint32_t step, w = ev_width6(markers[m].index, &step);
  char ts[24], line[56];
  rec_utc(ts, sizeof ts);
  int n = plot_printf(line, sizeof line, "H,%s,%U,%u\r\n", ts, f, w);
  bool link=false,sent=false,saved=false;
  // Not chnWriteTimeout(): this build compiles the timed channel methods out of the USB and
  // UART drivers (DISABLE_TIME_FUNCTIONS: their vmt entries are NULL). The queue call is there.
#ifdef __USE_SERIAL_CONSOLE__
  if (config._mode & _MODE_SERIAL)
    { link=true; sent=streamWrite((BaseSequentialStream *)&SD1, (const uint8_t *)line,n)==(size_t)n; }
  else
#endif
  if (usbGetDriverStateI(SDU1.config->usbp)==USB_ACTIVE) {
    link=true;
    sent=obqWriteTimeout(&SDU1.obqueue,(const uint8_t *)line,n,MS2ST(100))==(size_t)n;
  }
  if (sigint_ev_on) {
    if (!ev_open(false)) ev_fail();
    else {
      REC_OUT("%s", line);
      if (!(saved=rec_close()==FR_OK)) ev_fail();
    }
  } else if (sigint_rec) {
    if (rec_open(rec_name,REC_CONTINUE) != FR_OK) rec_fail();
    else {
      REC_OUT("%s", line);
      if (!(saved=rec_close()==FR_OK)) rec_fail();
    }
  }
  if (w) plot_printf(line, sizeof line, "%.6QHz  width %.3QHz", f, (freq_t)w);
  else   plot_printf(line, sizeof line, "%.6QHz  width unknown", f);
  const char *state=sent?"Queued":link?"Send failed":"No link";
  char status[48];
  plot_printf(status,sizeof status,"%s / %s",state,saved?"Saved locally":"Not saved");
  drawMessageBox(status,line,1800);
}

static bool watch_export(void)
{
  char stamp[24];
  rec_utc(stamp,sizeof stamp);
  if (!sigint_watch_n || watch_end==watch_since) {
    drawMessageBox("Watch","No data",1100);
    return false;
  }
  if (rec_open("SUMMARY.CSV",FA_OPEN_APPEND|FA_WRITE)==FR_OK) {
    if (!f_size(fs_file)) REC_OUT("UTC,Hz,level_dBm,hits,checks,peak_dBm,last_seen_s,elapsed_s,coarse\r\n");
    for (unsigned i=0;i<sigint_watch_n;i++) {
      watch_total *t=&watched[i];
      REC_OUT("%s,%U,%.0f,%u,%u,",stamp,sigint_watch_f[i],watch_level,t->hits,t->checks);
      if (t->checks) REC_OUT("%d",t->peak);
      REC_OUT(",");
      if (t->hits) REC_OUT("%u",(unsigned)((t->last-watch_since)/CH_CFG_ST_FREQUENCY));
      REC_OUT(",%u,%u\r\n",(unsigned)((watch_end-watch_since)/CH_CFG_ST_FREQUENCY),watch_coarse);
    }
    rec_close();
  }
  drawMessageBox("Watch",rec_res==FR_OK?"Saved to SUMMARY.CSV":"Save failed",1300);
  return rec_res==FR_OK;
}

// ---- Watch list file WATCH.CSV: one "<Hz>,<name>" line per frequency --------------
extern freq_t sigint_watch_f[];
extern uint8_t sigint_watch_n;

// Written to WATCH.TMP first, then swapped in, so a failed write never leaves a
// truncated list behind.
int sigint_watch_save(void)
{
  if (rec_open("WATCH.TMP", FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    return -1;
  for (int i = 0; i < sigint_watch_n; i++)
    REC_OUT("%U,W%d\r\n", sigint_watch_f[i], i + 1);
  if (rec_close() != FR_OK)
    return -1;
  // Keep the previous file recoverable across an interrupted replacement.
  FRESULT r=f_stat("WATCH.CSV",NULL);
  if (r==FR_OK) {
    FRESULT old=f_unlink("WATCH.BAK");
    if (old!=FR_OK && old!=FR_NO_FILE) return -1;
    if (f_rename("WATCH.CSV","WATCH.BAK")!=FR_OK) return -1;
  } else if (r!=FR_NO_FILE) return -1;
  if (f_rename("WATCH.TMP","WATCH.CSV")==FR_OK) return 0;
  if (r==FR_OK) f_rename("WATCH.BAK","WATCH.CSV");
  return -1;
}

// 0 = loaded (or no file yet: an empty list), -1 = card not readable (list unchanged)
int sigint_watch_load(void)
{
  FRESULT res = f_mount(fs_volume, "", 1);
  if (res == FR_OK)
    res = f_open(fs_file, "WATCH.CSV", FA_OPEN_EXISTING | FA_READ);
  if (res==FR_NO_FILE) res=f_open(fs_file,"WATCH.BAK",FA_READ);
  if (res == FR_NO_FILE || res == FR_NO_PATH) {
    sigint_watch_n = 0;
    return 0;
  }
  if (res != FR_OK)
    return -1;
  static char line[40];
  freq_t list[BANDS_MAX];
  uint8_t cnt = 0;
  int n = 0;
  char c;
  UINT got;
  for (;;) {
    res = f_read(fs_file, &c, 1, &got);
    bool end = (res != FR_OK || got != 1);
    if (end || c == '\n' || n == (int)sizeof line - 1) {
      line[n] = 0;
      if (n==(int)sizeof line-1 || (n && (cnt>=BANDS_MAX || line[0]<'0' || line[0]>'9'))) {
        res=FR_INVALID_PARAMETER; break;
      }
      if (n) {
        freq_t f = my_atoui(line);         // stops at the comma
        if (f<minFreq || f>maxFreq || !watch_distinct(list,cnt,f)) { res=FR_INVALID_PARAMETER; break; }
        list[cnt++]=f;
      }
      n = 0;
      if (end) break;
    } else if (c != '\r')
      line[n++] = c;
  }
  if (f_close(fs_file)!=FR_OK || res != FR_OK)
    return -1;                             // read error: keep what is in memory
  memcpy(sigint_watch_f, list, sizeof list[0] * cnt);
  sigint_watch_n = cnt;
  return 0;
}

// Called by the sweep thread after every completed sweep
void sigint_rec_update(void)
{
  if (!sigint_rec) return;
  systime_t now = chVTGetSystemTimeX();
  unsigned interval=rec_rates[rec_index()];
  if (rec_has_sweep && interval && now - rec_last < S2ST(interval))
    return;
  char evt[28];
  // A gap: paused, LISTEN, an open keypad or menu, a long message box...
  systime_t expect = S2ST(interval + 3);
  if (now - rec_last > expect || rec_host_gap) {
    plot_printf(evt, sizeof evt, "gap,%us%s", (unsigned)((now - rec_last) / CH_CFG_ST_FREQUENCY),rec_host_gap?",USB":"");
    rec_host_gap=false;
    if (rec_append(0, evt) != FR_OK) { rec_fail(); sigint_rec_redraw(); return; }
  }
  bool freqs = rec_f0 != get_sweep_frequency(ST_START) || rec_f1 != get_sweep_frequency(ST_STOP) ||
               rec_pts != sweep_points || rec_mb != setting.multi_band || rec_gen != sigint_layout_gen;
  bool modes = rec_rbw!=actual_rbw_x10 || rec_hold != (setting.average[0] != AV_OFF) || rec_base != (setting.normalized[0] || setting.subtract[0]);
  if (freqs || modes) rec_snapshot_settings();
  FRESULT res = rec_append(REC_SWEEP | (freqs ? REC_FREQS : 0) | ((freqs || modes) ? REC_SETTINGS : 0), NULL);
  rec_last = now;
  if (res != FR_OK) rec_fail();
  else rec_has_sweep=true;
  sigint_rec_redraw();
}
#endif // __SIGINT__

#ifndef __SIGINT__
static void sd_icon_save(void) {
  sd_repeat_start = chVTGetSystemTimeX();
  if (config.sd_icon_save & SDIS_CAPTURE)
    menu_sdcard_cb(0, FMT_BMP_FILE);
  if (config.sd_icon_save & SDIS_TRACES)
    menu_save_traces_cb(0, 0);
}

static bool
made_screenshot(int touch_x, int touch_y) {
  if (touch_y < SD_CARD_START || touch_y > SD_CARD_START + 20 || touch_x > OFFSETX)
    return FALSE;
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_fill(4, SD_CARD_START, 16, 16);
  touch_wait_release();
  if (setting.interval) {               // Repeat set: the icon starts and stops saving every interval
    sd_repeat = !sd_repeat;
    redraw_request |= REDRAW_BATTERY;   // icon color
    if (!sd_repeat) return TRUE;
  }
  sd_icon_save();
  return TRUE;
}
#endif
#endif

static int
touch_lever_mode_select(int touch_x, int touch_y)
{
#ifdef TINYSA4
#define BOTTOM_EXTRA_MARGIN 10
#else
#define BOTTOM_EXTRA_MARGIN 0
#endif
#ifdef __SIGINT__
  // Only the frequency label line itself (CHART_BOTTOM..SCREEN_BOTTOM, just above the bar,
  // or the bottom edge with the bar hidden). The stock test against HEIGHT ignored the
  // readout strip at the top, so taps on the lower spectrum toggled the label.
  if (touch_y >= SIGINT_LABEL_TOP && touch_y < SCREEN_BOTTOM) {
#else
  if (touch_y > HEIGHT-BOTTOM_EXTRA_MARGIN) {
#endif
    touch_wait_release();
    // Touch on left frequency field side
    if (touch_x < FREQUENCIES_XPOS2 - 50) {
      if (uistat.lever_mode == LM_CENTER){
        ui_mode_keypad(FREQ_IS_CENTERSPAN() ? KM_CENTER : KM_START);
        return TRUE;
      }
    }
    else if (touch_x <  FREQUENCIES_XPOS2 + 50) {
      // toggle frequency mode start/stop <=> center/span
      setting.freq_mode^= FREQ_MODE_CENTER_SPAN;
      redraw_request |= REDRAW_FREQUENCY;
      return true;
    }
    else if (uistat.lever_mode == LM_SPAN) {
      ui_mode_keypad(FREQ_IS_CW() ? KM_SWEEP_TIME : (FREQ_IS_CENTERSPAN() ? KM_SPAN : KM_STOP));
      return TRUE;
    }
    select_lever_mode(touch_x < FREQUENCIES_XPOS2 ? LM_CENTER : LM_SPAN);
    return TRUE;
  }
  if (touch_x < OFFSETX)
  {
    return invoke_quick_menu(touch_y);
  }
  else if (touch_y < 25) {
#ifdef __VNA__
    if (touch_x < FREQUENCIES_XPOS2 && get_electrical_delay() != 0.0) {
      select_lever_mode(LM_EDELAY);
    } else {
#endif
      select_lever_mode(LM_MARKER);
#ifdef __VNA__
      }
#endif
    return TRUE;
  }
  return FALSE;
}

static int
touch_marker_select(int touch_x, int touch_y)
{
#ifdef TINYSA4
  int active_markers = 0;
  for (int i = 0; i<MARKER_COUNT; i++ ) {
       if (markers[i].enabled)
         active_markers++;
  }
  int max_y = (active_markers>>1) * 15 + 15;
#endif
  int selected_marker = 0;
#ifdef TINYSA4
  if (current_menu_is_form() || touch_x > LCD_WIDTH-MENU_BUTTON_WIDTH || touch_x < 25 || touch_y > max_y)
    return FALSE;
  selected_marker = (touch_y/15)<<1;
#else
  if (current_menu_is_form() || touch_x > LCD_WIDTH-MENU_BUTTON_WIDTH || touch_x < 25 || touch_y > 30)
    return FALSE;
  if (touch_y > 15)
    selected_marker = 2;
#endif
  selected_marker += (touch_x >(LCD_WIDTH/2)-10 ? 1 : 0);
  for (int i = 0; i < MARKERS_MAX; i++) {
    if (markers[i].enabled) {
      if (selected_marker == 0) {
        if (active_marker == i) {
          extern const menuitem_t menu_marker_modify[];
          touch_wait_release();
          selection = -1;
          menu_current_level = 0;
          menu_push_submenu(menu_marker_modify);
          break;
        }
        active_marker = i;
        redraw_marker(active_marker);
        break;
      }
      selected_marker --;
    }
  }
  if (touch_y < 25) {
#ifdef __VNA__
    if (touch_x < FREQUENCIES_XPOS2 && get_electrical_delay() != 0.0) {
      select_lever_mode(LM_EDELAY);
    } else {
#endif
      select_lever_mode(LM_MARKER);
#ifdef __VNA__
      }
#endif
    return TRUE;
  }
  return FALSE;
}

static
void ui_process_touch(void)
{
  int touch_x, touch_y;
  int status = touch_check();
  if (status == EVT_TOUCH_PRESSED || status == EVT_TOUCH_DOWN) {
    touch_position(&touch_x, &touch_y);
    switch (ui_mode) {
#ifdef __SIGINT__
    case UI_SURVEY:
      if (!touch_confirmed()) break;
      survey_press(touch_x, touch_y, 0);
      break;
#endif
    case UI_NORMAL:
#ifdef __SIGINT__
      if (sigint_bar_touch(touch_x, touch_y))
        break;
      // The level meter and a waterfall without history still open Tools.
      if (touch_y >= OFFSETY + graph_bottom && touch_y < SIGINT_LABEL_TOP &&
          (setting.waterfall || setting.level_meter)) {
        if (touch_confirmed()) sigint_bar_activate(BAR_TOOLS);
        break;
      }
#endif
#if defined(__USE_SD_CARD__) && !defined(__SIGINT__)
      if (SDIS_IS_ENABLED && made_screenshot(touch_x, touch_y))
        break;
#endif
      if (touch_quick_menu(touch_x, touch_y))
        break;
#ifdef __SIGINT__
      // Lock the strongest bin near the graph tap. Zoom is a separate action.
      if (touch_y >= OFFSETY && touch_y < OFFSETY + graph_bottom &&
          touch_x >= OFFSETX && touch_x < OFFSETX + WIDTH) {
        touch_wait_release();
        int idx = (touch_x - OFFSETX) * (sweep_points - 1) / (WIDTH - 1), best = idx;
        for (int i = idx - 8; i <= idx + 8; i++)
          if (i >= 0 && i < sweep_points && actual_t[i] > actual_t[best]) best = i;
        select_bin(best);
        draw_sigint_bar();
        break;
      }
#endif
      // Try drag marker
      if (touch_pickup_marker(touch_x, touch_y))
        break;
      // The field level line is read-only. Edit the cutoff in Watch & alerts.
#ifndef __SIGINT_NO_LAB__
      if (touch_pickup_trigger(touch_x, touch_y))
        break;
      // The field header owns these taps. Do not expose the stock marker menus.
      if (touch_marker_select(touch_x, touch_y))
        break;
#endif
      // Try select lever mode (top and bottom screen)
      if (touch_lever_mode_select(touch_x, touch_y)) {
//        touch_wait_release();
        break;
      }

      touch_wait_release();
#ifdef __SIGINT__
      sigint_bar_activate(BAR_TOOLS);
#else
      selection = -1;
      ui_mode_menu();
#endif
      break;
    case UI_MENU:
      menu_apply_touch(touch_x, touch_y);
      break;
#ifdef __SD_FILE_BROWSER__
    case UI_BROWSER:
      browser_apply_touch(touch_x, touch_y);
      break;
#endif
    }
#ifdef __SIGINT__
    sigint_bar_seen = chVTGetSystemTimeX();   // count from the end of a drag
#endif
  }
}



static uint16_t previous_button_state = 0;

void
ui_process(void)
{
#if defined(__USE_SD_CARD__) && !defined(__SIGINT__)
  // SD icon repeat, only from the normal screen: a capture would close an open menu
  if (sd_repeat && setting.interval && ui_mode == UI_NORMAL && !UI_OFF &&
      chVTGetSystemTimeX() - sd_repeat_start >= (systime_t)setting.interval * CH_CFG_ST_FREQUENCY)
    sd_icon_save();
#endif

  int button_state = READ_PORT() & BUTTON_MASK;
  if (ui_mode == UI_NORMAL && current_menu_is_form()) {     //   Force into menu mode
    selection = -1; // hide keyboard mode selection
    ui_mode_menu();
  }
#ifdef __UI_OFF__
  bool wake = false;                    // ui off: a jog press or a touch only gives the UI back
#endif
  // Clear only the handled request: the shell may have set OP_CONSOLE meanwhile for a
  // waiting command, without it an output mode sweep never stops to run that command
  if ((operation_requested&OP_LEVER) || previous_button_state != button_state) {
#ifdef __UI_OFF__
    if (ui_off)
      wake = btn_check() != 0;          // a press, also left or right, the release is no event
    else
#endif
    ui_process_lever();
    previous_button_state = button_state;
    chSysLock();
    operation_requested &= ~OP_LEVER;
    chSysUnlock();
  }
  if (operation_requested&OP_TOUCH) {
#ifdef __UI_OFF__
    if (ui_off) {
      if (touch_check() != EVT_TOUCH_NONE) {
        touch_wait_release();
        wake = true;
      }
    } else
#endif
    ui_process_touch();
    chSysLock();
    operation_requested &= ~OP_TOUCH;
    chSysUnlock();
  }
#ifdef __UI_OFF__
  if (wake)
    set_ui(true);
#endif
#ifdef __SIGINT__
  sigint_bar_tick();
#endif
  touch_start_watchdog();
}

/* Triggered when the button is pressed or released. The LED4 is set to ON.*/
static void extcb1(EXTDriver *extp, expchannel_t channel)
{
  (void)extp;
  (void)channel;
#ifdef  __USE_SD_CARD__
  if (channel == 12)
    SD_PowerOff();
#endif
  if (channel < 9) {
    operation_requested|=OP_LEVER;
    break_execute = true;
  }
  // cur_button = READ_PORT() & BUTTON_MASK;
}

static const EXTConfig extcfg = {
  {
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_RISING_EDGE | EXT_CH_MODE_AUTOSTART | EXT_MODE_GPIOA, extcb1},
    {EXT_CH_MODE_RISING_EDGE | EXT_CH_MODE_AUTOSTART | EXT_MODE_GPIOA, extcb1},
    {EXT_CH_MODE_RISING_EDGE | EXT_CH_MODE_AUTOSTART | EXT_MODE_GPIOA, extcb1},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
#ifdef __WAIT_CTS_WHILE_SLEEPING__
    {EXT_CH_MODE_RISING_EDGE | EXT_CH_MODE_AUTOSTART | EXT_MODE_GPIOB, extcb1},
#else
    {EXT_CH_MODE_DISABLED, NULL},
#endif
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
#ifdef  __USE_SD_CARD__
    {EXT_CH_MODE_RISING_EDGE | EXT_CH_MODE_AUTOSTART | EXT_MODE_GPIOB, extcb1},
#else
    {EXT_CH_MODE_DISABLED, NULL},
#endif
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL},
    {EXT_CH_MODE_DISABLED, NULL}
  }
};

void
handle_touch_interrupt(void)
{
  operation_requested|= OP_TOUCH;
}

void
ui_init()
{
  // Activates the EXT driver 1.
  extStart(&EXTD1, &extcfg);
  // Init touch subsystem
  touch_init();
}

void wait_user(void)
{
  touch_wait_released();
#if 0
  operation_requested = OP_NONE;
  while (true) {
    if (operation_requested & OP_TOUCH)
      break;
    if (operation_requested & OP_LEVER)
      break;
  }
#endif
}

int check_touched(void)
{
  int touched = false;
  if (touch_check() == EVT_TOUCH_RELEASED)
    touched = true;
  return touched;
}

#pragma GCC pop_options

#ifdef __SIGINT__
static uint8_t pending_task;
static UI_FUNCTION_CALLBACK(end_and_switch)
{
  (void)item; (void)data;
  if (sigint_rec) sigint_rec_stop();
  manual_log=false;
  if (sigint_watch_scanning) watch_scan_stop();
  else sync_log();
  if (sigint_walk_active()) walk_stop();
  sigint_alarm_active=sigint_alarm_enabled=setting.listen=sigint_hunt_tone=false;
  sigint_hunt_tone_update();
  if (sigint_rec_error) drawMessageBox("Check SD card","Recording may be incomplete",1800);
  survey_home();
  field_open(0,pending_task);
}

static const menuitem_t task_conflict[] = {
  { MT_TITLE,0,"Receiver busy",NULL },
  { MT_CALLBACK,1,"Resume",menu_sigint_close_cb },
  { MT_CALLBACK,0,"Stop all\nand switch",end_and_switch },
  { MT_CANCEL,0,"Cancel",NULL },
  { MT_NONE,0,NULL,NULL }
};
static void field_custom(void)
{
  menu_push_submenu(menu_custom);
}

static void field_inspect(freq_t f,int action)
{
  field_return=true;
  if (action==1) {
    menu_sigint_watchlist_open_cb(0,0);
    watch_add(f);
    draw_menu();
    return;
  }
#ifdef __SIGINT_NO_LAB__
  measure_end();
#endif
  if (action==2) {
    sweep_mode |= SWEEP_ENABLE;
    walk_start(true,f);
    draw_sigint_bar();
    return;
  }
  zoom_n=0;
  setting.multi_band=false;
  setting.multi_trace=false;
  set_sweep_frequency(ST_SPAN,1000000);
  set_sweep_frequency(ST_CENTER,f);
  active_marker=0;
  markers[0].enabled=true;
  markers[0].mtype &= ~M_TRACKING;
  set_marker_frequency(0,f);
  sweep_mode |= SWEEP_ENABLE;  // Live spectrum must also resume a paused analyzer.
  draw_sigint_bar();
}
#include "survey.inc"

static bool from_data_files(void)
{
  return menu_stack[menu_current_level]==data_files;
}

// Direct entries from the survey UI have no tile parent. Do not steal Back
// from nested menus or return to a survey while the receiver is in use.
static bool field_menu_back(void)
{
  const menuitem_t *m=menu_stack[1];
  if (field_return && m==menu_sigint_watchlist) {
    if (!field_running()) menu_current_level=0;
    field_reading_back();
    return true;
  }
  return false;
}
#endif
