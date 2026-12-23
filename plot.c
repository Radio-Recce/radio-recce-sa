/* All rights reserved.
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

#include <math.h>
#include <string.h>
#include "ch.h"
#include "hal.h"
#include "chprintf.h"
#include "nanovna.h"

#pragma GCC push_options
#pragma GCC optimize ("Os")      // Makes the code just a bit faster, disable during debugging.

#ifdef __SCROLL__
#ifdef __SIGINT__
uint16_t _grid_y = 24;                  // set by set_level_meter_or_waterfall()
uint16_t graph_bottom = 240;
#else
uint16_t _grid_y = (CHART_BOTTOM / NGRIDY);
uint16_t graph_bottom = NO_WATERFALL;
#endif
#endif
static void cell_draw_marker_info(int x0, int y0);
static void cell_grid_line_info(int x0, int y0);
#ifdef __SIGINT__
static void sigint_cell_marker(int x, int y, int m, bool filled);
#endif
static void cell_blit_bitmap(int x, int y, uint16_t w, uint16_t h, const uint8_t *bitmap);
static void draw_battery_status(void);
static void update_waterfall(void);
#ifdef __LEVEL_METER__
static void update_level_meter(void);
char level_text[20];
char freq_text[20];
#endif
void cell_draw_test_info(int x0, int y0);
int cell_printf(int16_t x, int16_t y, const char *fmt, ...);
#ifndef wFONT_GET_DATA
static void cell_drawstring_size(char *str, int x, int y, int size);
#endif
static int16_t grid_offset;
static int16_t grid_width;
static freq_t grid_span;

#ifdef __SIGINT__
uint16_t area_width  = 480;             // set at start (ui_mode_normal / orientation)
#else
uint16_t area_width  = AREA_WIDTH_NORMAL;
#endif
uint16_t area_height; // initialized in main()  = AREA_HEIGHT_NORMAL;

// Cell render use spi buffer
pixel_t *cell_buffer = (pixel_t *)spi_buffer;

// Check buffer size
#if CELLWIDTH*CELLHEIGHT > SPI_BUFFER_SIZE
#error "Too small spi_buffer size SPI_BUFFER_SIZE < CELLWIDTH*CELLHEIGH"
#endif

// indicate dirty cells (not redraw if cell data not changed)
#define MAX_MARKMAP_X    ((LCD_WIDTH_MAX+CELLWIDTH-1)/CELLWIDTH)
#define MAX_MARKMAP_Y    ((LCD_HEIGHT_MAX+CELLHEIGHT-1)/CELLHEIGHT)
// Define markmap mask size
#if MAX_MARKMAP_X <= 8
typedef uint8_t map_t;
#elif MAX_MARKMAP_X <= 16
typedef uint16_t map_t;
#elif MAX_MARKMAP_X <= 32
typedef uint32_t map_t;
#endif

static map_t   markmap[2][MAX_MARKMAP_Y+1];
static uint8_t current_mappage = 0;

// Trace data cache, for faster redraw cells
// Set data size types depend from screen resolution
// Set type for x resolution
#if LCD_WIDTH_MAX < 256
typedef uint8_t   index_x_t;
#else
typedef uint16_t  index_x_t;
#endif
// Set type for y resolution
#if LCD_HEIGHT_MAX < 256
typedef uint8_t   index_y_t;
#else
typedef uint16_t  index_y_t;
#endif

static index_x_t trace_index_x[POINTS_COUNT];
// A visible line uses the field default even before the first Watch.
static inline float displayed_level(void)
{
#ifdef __SIGINT__
  if (setting.draw_line && setting.trigger_level<=MIN_RSSI_VALUE) return -80;
#endif
  return setting.trigger_level;
}
static index_y_t trace_index_y[TRACES_MAX][POINTS_COUNT];

uint16_t marker_color(int m_i)
{
  return LCD_TRACE_1_COLOR + markers[m_i].trace;
}

#if 1
#define float2int(v) ((int)(v))
#else
static int 
float2int(float v) 
{
  if (v < 0) return v - 0.5;
  if (v > 0) return v + 0.5;
  return 0;
}
#endif

static void calculate_grid(int16_t *offset, int16_t *width, freq_t *span)
{
  freq_t gdigit = 1000000000;
  freq_t fstart = get_sweep_frequency(ST_START) + (setting.frequency_offset - FREQUENCY_SHIFT);
  freq_t fspan  = get_sweep_frequency(ST_SPAN);
  freq_t grid;
  bool time_domain = fspan == 0;

  if (time_domain) {
    fspan = setting.actual_sweep_time_us; // Time in uS
    fstart = 0;
  }
  if (fspan == 0)
    fspan = 1;
  if (config.gridlines == 0) {
    grid = fspan/10;
    if (grid == 0)
      grid = 1;
  } else {
  if (config.gridlines < 3)
    config.gridlines = 6;
  while (gdigit > 1) {
    grid = 5 * gdigit;
    if (fspan / grid >= config.gridlines)
      break;
    grid = 2 * gdigit;
    if (fspan / grid >= config.gridlines)
      break;
    grid = gdigit;
    if (fspan / grid >= config.gridlines)
      break;
    gdigit /= 10;
  }
  }
  *span = grid;
  if (time_domain) {
    // The zero-span x axis is measured in microseconds. Keep the full ratio
    // until the final division so 5-20 ms sweeps do not shift by whole pixels.
    *offset = (int16_t)((uint64_t)WIDTH * (fstart % grid) / fspan);
    *width = (int16_t)((uint64_t)WIDTH * 10U * grid / fspan);
  } else if (grid > 1000) {
    *offset = (WIDTH) * ((fstart % grid) / 100) / (fspan / 100);
    *width = (WIDTH) * (grid / 100) / (fspan / 1000);
  } else {
    *offset = (WIDTH) * ((fstart % grid)) / (fspan);
    *width = (WIDTH) * (grid) / (fspan/10);
  }
  if (*width < 1)
    *width = 1;
  if (config.gridlines == 0)
    *offset = 0;
}

static void apply_grid(int16_t offset, int16_t width, freq_t span)
{
  grid_offset = offset;
  grid_width = width;
  grid_span = span;
//  if (setting.waterfall)
  set_level_meter_or_waterfall();
  redraw_request |= REDRAW_FREQUENCY | REDRAW_AREA;
}

void update_grid(void)
{
  int16_t offset;
  int16_t width;
  freq_t span;
  calculate_grid(&offset, &width, &span);
  apply_grid(offset, width, span);
}

void update_grid_if_changed(void)
{
  int16_t offset;
  int16_t width;
  freq_t span;
  calculate_grid(&offset, &width, &span);
  if (offset != grid_offset || width != grid_width || span != grid_span)
    apply_grid(offset, width, span);
}

#if 0
static int
rectangular_grid(int x, int y)
{
  //#define FREQ(x) (((x) * (fspan / 1000) / (WIDTH-1)) * 1000 + fstart)
  //int32_t n = FREQ(x-1) / fgrid;
  //int32_t m = FREQ(x) / fgrid;
  //if ((m - n) > 0)
  //if (((x * 6) % (WIDTH-1)) < 6)
  //if (((x - grid_offset) % grid_width) == 0)
  if (x == 0 || x == WIDTH-1)
    return 1;
  if ((y % GRIDY) == 0)
    return 1;
  if ((((x + grid_offset) * 10) % grid_width) < 10)
    return 1;
  return 0;
}
#endif

#ifdef __HAM_BAND__
// Fixed display bands have exact 100 Hz edges. Keep comparisons in Hz.
#define HAM_EDGE(hz) ((hz)/100ULL + 0*sizeof(char[(hz)%100==0 && (hz)/100ULL<=UINT32_MAX ? 1 : -1]))
#define HAM_BAND(lo,hi) { HAM_EDGE(lo), HAM_EDGE(hi) }
typedef struct {
  uint32_t start;
  uint32_t stop;
} ham_bands_t;

static const ham_bands_t ham_bands[] =
{
  HAM_BAND(135700, 137800),
  HAM_BAND(472000, 479000),
  HAM_BAND(1800000, 2000000),
  HAM_BAND(3500000, 3800000),
  HAM_BAND(5250000, 5450000),
  HAM_BAND(7000000, 7200000),
  HAM_BAND(10100000, 10150000),
  HAM_BAND(14000000, 14350000),
  HAM_BAND(18068000, 18168000),
  HAM_BAND(21000000, 21450000),
  HAM_BAND(24890000, 24990000),
  HAM_BAND(28000000, 29700000),
  HAM_BAND(50000000, 52000000),
  HAM_BAND(70000000, 70500000),
  HAM_BAND(144000000, 148000000),
  HAM_BAND(222000000, 225000000),
  HAM_BAND(420000000, 450000000),
  HAM_BAND(902000000, 928000000),
#ifdef TINYSA4
  HAM_BAND(1240000000, 1300000000),
  HAM_BAND(2300000000, 2310000000),
  HAM_BAND(2390000000, 2450000000),
  HAM_BAND(3300000000, 3500000000),
  HAM_BAND(5650000000, 5925000000),
  HAM_BAND(10000000000, 10500000000)
#endif
};
#undef HAM_BAND
#undef HAM_EDGE

int ham_band(int x)      // Search which index in the frequency tabled matches with frequency  f using actual_rbw
{
  freq_t f = getFrequency(x);
#ifdef __BANDS__
  if ((config.hambands & 2) && !setting.multi_band)   // band table
    for (int i = 0; i < BANDS_MAX; i++)
      if (setting.bands[i].enabled && setting.bands[i].start <= f && f <= setting.bands[i].end)
        return true;
  if (!(config.hambands & 1))
    return false;
#endif
  f += (setting.frequency_offset - FREQUENCY_SHIFT);
  int L = 0;
  int R = sizeof ham_bands / sizeof ham_bands[0] - 1;
  while (L <= R) {
    int m = (L + R) / 2;
    if (ham_bands[m].stop * 100ULL < f)
      L = m + 1;
    else if (ham_bands[m].start * 100ULL > f)
      R = m - 1;
    else
       return true; // index is m
  }
  return false;
}
#endif

static int
rectangular_grid_x(int x)
{
  x -= CELLOFFSETX;
  if (x < 0) return 0;
  if (x == 0 || x == WIDTH)
    return 1;
  if ((((x + grid_offset) * 10) % grid_width) < 10)
    return 1;
  return 0;
}

static int
rectangular_grid_y(int y)
{
  if (y < 0)
    return 0;
  if ((y % GRIDY) == 0)
    return 1;
  return 0;
}

#if 0
int
set_strut_grid(int x)
{
  uint16_t *buf = spi_buffer;
  int y;

  for (y = 0; y < HEIGHT; y++) {
    int c = rectangular_grid(x, y);
    c |= smith_grid(x, y);
    *buf++ = c;
  }
  return y;
}

void
draw_on_strut(int v0, int d, int color)
{
  int v;
  int v1 = v0 + d;
  if (v0 < 0) v0 = 0;
  if (v1 < 0) v1 = 0;
  if (v0 >= HEIGHT) v0 = HEIGHT-1;
  if (v1 >= HEIGHT) v1 = HEIGHT-1;
  if (v0 == v1) {
    v = v0; d = 2;
  } else if (v0 < v1) {
    v = v0; d = v1 - v0 + 1;
  } else {
    v = v1; d = v0 - v1 + 1;
  }
  while (d-- > 0)
    spi_buffer[v++] |= color;
}
#endif

/*
 * calculate log10f(abs(gamma))
 */ 
#if 0
float
index_to_value(const int i)
{
  return(value(actual_t[i]));
}
#endif

#ifdef __MARKER_CACHE__
float marker_cache[MARKERS_MAX];
bool marker_cache_valid[MARKERS_MAX];
int32_t marker_cache_index[MARKERS_MAX];

void
clear_marker_cache(void)
{
  for (int i = 0; i<MARKERS_MAX; i++) {
    marker_cache_valid[i] = false;
  }
}
#endif

float
marker_to_value(const int i)
{
#ifdef __MARKER_CACHE__
  if (markers[i].mtype & M_AVER && linear_averaging && marker_cache_valid[i] && marker_cache_index[i] == markers[i].index)
    return marker_cache[i];
#endif
  float *ref_marker_levels;
  ref_marker_levels = measured[markers[i].trace];
  float v = value(ref_marker_levels[markers[i].index]);
  if (markers[i].mtype & M_AVER) {
    int old_unit = setting.unit;
    if (markers[i].mtype & M_NOISE
#ifdef TINYSA4
        && linear_averaging
#endif
    )
      setting.unit = U_WATT;            // Noise averaging should always be done in Watts
    v = 0;
    for (int i=0; i<sweep_points; i++)
      v += value(ref_marker_levels[i]); // TODO this should be power averaging for noise markers
    v /= sweep_points;
    v = to_dBm(v);
    setting.unit = old_unit;
    v = value(v);
  }
  if (markers[i].mtype & M_NOISE){
    v = v - logf(actual_rbw_x10*100.0) * (10.0/logf(10.0))
#ifdef TINYSA4
    + ((float)SI4463_noise_correction_x10)/10.0 + (linear_averaging ? 0.0 : log_averaging_correction);
#endif
    ;
  }
#ifdef __MARKER_CACHE__
  marker_cache_valid[i] = true;
  marker_cache_index[i] = markers[i].index;
  marker_cache[i] = v;
#endif
  return(v);
}

#ifdef __NOISE_FIGURE__
// Noise figure of marker 0 in the NF measurements, for the marker info and for nf_store
float noise_figure(void)
{
  float nf = marker_to_value(0) + 173.93f - nf_gain;   // measured noise figure at 20C
  if (setting.measurement != M_NF_TINYSA) {
    float mnf = expf(nf/10.0f * logf(10.0f));                     // measure noise factor
    float tnf = expf(config.noise_figure/10.0f * logf(10.0f));    // tinySA noise factor
    float amp_gain = expf(nf_gain/10.0f * logf(10.0f));
    float anf = mnf - (tnf - 1.0f)/amp_gain;
    nf = 10.0f*logf(anf)/logf(10.0f);
  }
  // powf(10,x) =  expf(x * logf(10))
  // log10f(x)  =  logf(x)/logf(10)
  return nf;
}
#endif

#ifdef TINYSA3
float sa_sqrtf(const float x)
{
  union
  {
    int i;
    float x;
  } u;
  u.x = x;
  u.i = (1<<29) + (u.i >> 1) - (1<<22);

  // Two Babylonian Steps (simplified from:)
  // u.x = 0.5f * (u.x + x/u.x);
  // u.x = 0.5f * (u.x + x/u.x);
  u.x =       u.x + x/u.x;
  u.x = 0.25f*u.x + x/u.x;

  return u.x;
}
#else
//#define sa_sqrtf(x) sqrtf(x)
__attribute__((always_inline)) __STATIC_INLINE float sa_sqrtf(float x){__asm__ ("vsqrt.f32 %0, %1" : "=t"(x) : "t"(x)); return x;}
#endif

// Function for convert to different type of values from dBm
// Replaced some equal functions and use recalculated constants:
// powf(10,x) =  expf(x * logf(10))
// log10f(x)  =  logf(x)/logf(10)
float
value(const float v)
{
  switch(setting.unit)
  {
  case U_DBMV:
    return v + (30.0 + 20.0*log10f(sqrtf(50.0)));
  case U_DBUV:
    return v + (90.0 + 20.0*log10f(sqrtf(50.0)));
  case U_DBV:
    return v + (-30.0 + 20.0*log10f(sqrtf(50.0)));
  case U_VOLT:
//  return powf(10.0, (v-30.0)/20.0) * sqrtf(50.0);                     // powf(10.0, v           /20.0) * powf(10, -30.0/20.0) * sqrtf(50)
    return expf(v*(logf(10.0)/20.0)) * (powf(10, -30.0/20.0)*sqrtf(50));//       expf(v*logf(10.0)/20.0) * powf(10, -30.0/20.0) * sqrtf(50)
  case U_VPP:
//  return powf(10.0, (v-30.0)/20.0) * sqrtf(50.0);                     // powf(10.0, v           /20.0) * powf(10, -30.0/20.0) * sqrtf(50)
    return 2.828 * expf(v*(logf(10.0)/20.0)) * (powf(10, -30.0/20.0)*sqrtf(50));//       expf(v*logf(10.0)/20.0) * powf(10, -30.0/20.0) * sqrtf(50)
  case U_WATT:
//    return powf(10.0, v/10.0)/1000.0;               // powf(10.0, v           /10.0) / 1000.0
    return expf(v*(logf(10.0)/10.0)) / 1000.0;        //       expf(v*logf(10.0)/10.0) / 1000.0
  }
  //  case U_DBM:
  //  case U_RAW:
    return v;  // raw data is in logmag*10 format
}

float
to_dBm(const float v)
{
  switch(setting.unit)
  {
  case U_DBMV:
    return v - (30.0 + 20.0*log10f(sqrtf(50.0)));
  case U_DBUV:
    return v - (90.0 + 20.0*log10f(sqrtf(50.0)));
  case U_DBV:
    return v - (-30.0 + 20.0*log10f(sqrtf(50.0)));
  case U_VOLT:
//  return log10f(v/(sqrtf(50.0)))* 20.0             + 30.0;
    return   logf(v/(sqrtf(50.0)))*(20.0/logf(10.0)) + 30.0;
  case U_VPP:
//  return log10f(v/(sqrtf(50.0)))* 20.0             + 30.0;
    return   logf(v/(2.828*sqrtf(50.0)))*(20.0/logf(10.0)) + 30.0;
  case U_WATT:
//  return log10f(v*1000.0)* 10.0;
    return   logf(v*1000.0)*(10.0/logf(10.0));
  }
//  case U_DBM:
    return v;  // raw data is in logmag*10 format
}

float
dBm_to_Watt(const float v)
{
  return   logf(v*1000.0)*(10.0/logf(10.0));
}

static float fast_expf(float x)
{
  union { float f; int32_t i; } v;
  v.i = (int32_t)(12102203.0f*x) + 0x3F800000;
  int32_t m = (v.i >> 7) & 0xFFFF;  // copy mantissa
#if 1
  // cubic spline approximation
  // empirical values for small maximum relative error (8.34e-5):
  v.i += ((((((((1277*m) >> 14) + 14825)*m) >> 14) - 79749)*m) >> 11) - 626;
#else
  // quartic spline approximation
  // empirical values for small maximum relative error (1.21e-5):
  v.i += (((((((((((3537*m) >> 16) + 13668)*m) >> 18) + 15817)*m) >> 14) - 80470)*m) >> 11);
#endif
  return v.f;
}

static void
trace_into_index_x_array(index_x_t *x, uint16_t points){
  // Not need update if index calculated for this points count
  static uint16_t old_points = 0, old_width = 0;
  if (old_points == points && old_width == WIDTH) return;   // WIDTH changes with the orientation
  old_points = points;
  old_width = WIDTH;
  points-=1;
  for (int i=0; i<= points;i++)
    x[i] = (i * WIDTH + (points>>1)) / points + CELLOFFSETX;
}

//
// Optimized by speed/size array processing of value(const float v) function
// on screen need calculate as:
// y = (ref-v)/scale
// and align by top/bottom
static void
trace_into_index_y_array(index_y_t *y, float *array, int points)
{
  float scale = GRIDY / get_trace_scale();
  float ref   = get_trace_refpos();
  float mult = 0, vmult = 1.0;
  float ref_shift = 0;
  switch (setting.unit){
  case U_DBM: break;
#ifdef TINYSA4
  case U_RAW: break;
#endif
    case U_DBMV: ref_shift = 30.0 + 20.0*log10f(sqrtf(50.0));break;
    case U_DBUV: ref_shift = 90.0 + 20.0*log10f(sqrtf(50.0));break;
    case U_DBV:  ref_shift = -30.0 + 20.0*log10f(sqrtf(50.0));break;
    case U_VOLT: vmult = powf(10, -30.0/20.0) * sqrtf(50.0); mult = logf(10.0)/20.0;break;
    case U_VPP:  vmult = 2.828* powf(10, -30.0/20.0) * sqrtf(50.0); mult = logf(10.0)/20.0;break;
    case U_WATT: vmult = 1.0/1000.0;                         mult = logf(10.0)/10.0;break;
    default:
    return;
  }
  // Universal formula look like this:
  // v = (refpos - (mult ? expf(value*mult) : value) - ref_shift) * vmult) * scale;
  // v = ((refpos - ref_shift) * scale) - (mult ? expf(value*mult) : value) * (vmult * scale)
  // Made precalculated constants:
  ref = (ref - ref_shift) * scale + 0.5; // add 0.5 for floor on int convert
  scale  = scale * vmult;
  int max = NGRIDY * GRIDY, i;
  for (i=0;i<points;i++){
    float value = array[i];
    if (mult) value = fast_expf(value*mult);
    value = ref - value * scale;
    int v = value;
         if (v <    0) v = 0;
    else if (v >= max) v = max-1;
    y[i] = v;
  }
  return;
}

static index_y_t trace_into_index_y(float level) {
  index_y_t tp;
  trace_into_index_y_array(&tp, &level, 1);
  return tp;
}

static inline void
swap_markmap(void)
{
  current_mappage^= 1;
}

static void
clear_markmap(void)
{
  memset(markmap[current_mappage], 0, sizeof markmap[current_mappage]);
}

static void
force_set_markmap(void)
{
  memset(markmap[current_mappage], 0xff, sizeof markmap[current_mappage]);
}

/*
 * Force region of screen update
 */
static void
invalidate_rect_func(int x0, int y0, int x1, int y1)
{
  int x, y;
  map_t *map = &markmap[current_mappage][0];
  for (y = y0; y <= y1; y++)
    if ((uint32_t)y < MAX_MARKMAP_Y)
      for (x = x0; x <= x1; x++)
        map[y]|= 1 << x;
}
#define invalidate_rect(x0, y0, x1, y1) invalidate_rect_func((x0)/CELLWIDTH, (y0)/CELLHEIGHT, (x1)/CELLWIDTH, (y1)/CELLHEIGHT)

#define SWAP(x,y) {int t=x;x=y;y=t;}
static void
mark_cells_from_index(void)
{
  int t, i, j;
  /* mark cells between each neighber points */
  map_t *map = &markmap[current_mappage][0];
  index_x_t *index_x = trace_index_x;
  for (t = 0; t < TRACES_MAX; t++) {
    if (IS_TRACE_DISABLE(t))
      continue;
    index_y_t *index_y = trace_index_y[t];
    int m0 = index_x[0] / CELLWIDTH;
    int n0 = index_y[0] / CELLHEIGHT;
    map[n0] |= 1 << m0;
    for (i = 1; i < sweep_points; i++) {
      int m1 = index_x[i] / CELLWIDTH;
      int n1 = index_y[i] / CELLHEIGHT;
      if (m0 == m1 && n0 == n1)
        continue;
      int x0 = m0; int x1 = m1; if (x0>x1) SWAP(x0, x1); m0 = m1;
      int y0 = n0; int y1 = n1; if (y0>y1) SWAP(y0, y1); n0 = n1;
      for (; y0 <= y1; y0++)
        for (j = x0; j <= x1; j++)
          map[y0] |= 1 << j;
    }
  }
}

static inline void
markmap_upperarea(void)
{
  // Hardcoded, Text info from upper area
#if MARKER_COUNT == 4
  invalidate_rect(0, 0, AREA_WIDTH_NORMAL, 31);
#else
  invalidate_rect(0, 0, AREA_WIDTH_NORMAL, 63);
#endif
}

#ifdef __BANDS__
// Triggers draw in multiband mode
bool is_multiband_trigger(void) {
  if (setting.multi_band && !setting.multi_trace
        #ifdef __DRAW_LINE__
          && !setting.draw_line
        #endif
     ) return true;
  return false;
}

// Mark band trigger area for redraw
static void markmap_band_trigger(int band) {
  band_t *b = &setting.bands[band];
  if (!b->enabled) return;
  int tp = trace_into_index_y(b->level);
  int x1 = trace_index_x[b->start_index == 0 ? b->start_index : b->start_index - 1];
  int x2 = trace_index_x[b->stop_index];
  invalidate_rect(x1, tp, x2, tp);
}
#endif

// Mark trigger area or line for redraw
static void markmap_trigger(void) {
  int tp = trace_into_index_y(displayed_level());
  markmap[current_mappage][tp/CELLWIDTH] = (map_t)0xFFFFFFFF;
}

// Mark all trigger lines area for redraw
static void markmap_trigger_area(void) {
#ifdef __BANDS__
  if (is_multiband_trigger()) {
    for (int band = 0; band < BANDS_MAX; band++)
      markmap_band_trigger(band);
  } else
#endif
    markmap_trigger();
}

//
// in most cases _compute_outcode clip calculation not give render line speedup
//
static inline void
cell_drawline(int x0, int y0, int x1, int y1, pixel_t c)
{
  if (x0 < 0 && x1 < 0) return;
  if (y0 < 0 && y1 < 0) return;
  if (x0 >= CELLWIDTH && x1 >= CELLWIDTH) return;
  if (y0 >= CELLHEIGHT && y1 >= CELLHEIGHT) return;

  // modifed Bresenham's line algorithm, see https://en.wikipedia.org/wiki/Bresenham%27s_line_algorithm
  // Draw from top to bottom (most graph contain vertical lines)
  if (y1 < y0) { SWAP(x0, x1); SWAP(y0, y1); }
  int dx =-(x1 - x0), sx = 1; if (dx > 0) { dx = -dx; sx = -sx; }
  int dy = (y1 - y0);
  int err = ((dy + dx) < 0 ? -dx : -dy) / 2;
  // Fast skip points while y0 < 0
  if (y0 < 0){
    while(1){
      int e2 = err;
      if (e2 > dx) { err-= dy; x0+=sx;}
      if (e2 < dy) { err-= dx; y0++; if (y0 == 0) break;}
    }
  }
  // align y by CELLWIDTH for faster calculations
  y0*=CELLWIDTH;
  y1*=CELLWIDTH;
  while (1) {
    if ((uint32_t)x0 < CELLWIDTH)
      cell_buffer[y0 + x0]|= c;
    if (x0 == x1 && y0 == y1)
      return;
    int e2 = err;
    if (e2 > dx) { err-= dy; x0+=sx;}
    if (e2 < dy) { err-= dx; y0+=CELLWIDTH; if (y0>=CELLHEIGHT*CELLWIDTH) return;} // stop after cell bottom
  }
}

static void
cell_draw_hline(int x0, int x1, int y, pixel_t c) {
  if ((uint32_t)y >= CELLHEIGHT) return;
//  if (x1 < x0) SWAP(x0, x1);
  if (x0 <         0) x0 = 0;
  if (x1 > CELLWIDTH) x1 = CELLWIDTH;
  for (;x0 < x1; x0++) cell_buffer[y * CELLWIDTH + x0] = c;
}

static void
cell_draw_vline(int y0, int y1, int x, pixel_t c) {
  if ((uint32_t)x >= CELLWIDTH) return;
//  if (y1 < y0) SWAP(y0, y1);
  if (y0 <          0) y0 = 0;
  if (y1 > CELLHEIGHT) y1 = CELLHEIGHT;
  for (;y0 < y1; y0++) cell_buffer[y0 * CELLWIDTH + x] = c;
}

// Give a little speedup then draw rectangular plot (50 systick on all calls, all render req 700 systick)
// Write more difficult algoritm for seach indexes not give speedup
static int
search_index_range_x(int x1, int x2, int *i0, int *i1)
{
  int i, j;
  int head = 0;
  int tail = sweep_points;
  int idx_x;
  index_x_t *index_x = trace_index_x;
  // Search index point in cell
  while (1) {
    i = (head + tail) / 2;
    idx_x = index_x[i];
    if (idx_x >= x2) { // index after cell
      if (tail == i)
        return false;
      tail = i;
    }
    else if (idx_x < x1) {    // index before cell
      if (head == i)
        return false;
      head = i;
    }
    else  // index in cell (x =< idx_x < cell_end)
      break;
  }
  j = i;
  // Search index left from point
  do {
    j--;
  } while (j > 0 && x1 <= index_x[j]);
  *i0 = j;
  // Search index right from point
  do {
    i++;
  } while (i < sweep_points-1 && index_x[i] < x2);
  *i1 = i;

  return TRUE;
}
#if 0       // Not used as refpos is always at top of screen
#define REFERENCE_WIDTH    6
#define REFERENCE_HEIGHT   5
#define REFERENCE_X_OFFSET 5
#define REFERENCE_Y_OFFSET 2

// Reference bitmap
static const uint8_t reference_bitmap[]={
  _BMP8(0b11000000),
  _BMP8(0b11110000),
  _BMP8(0b11111100),
  _BMP8(0b11110000),
  _BMP8(0b11000000),
#endif

#if _MARKER_SIZE_ == 0
#define MARKER_WIDTH       7
#define MARKER_HEIGHT     10
#define X_MARKER_OFFSET    3
#define Y_MARKER_OFFSET   10
#define MARKER_BITMAP(i)  (&marker_bitmap[(i)*MARKER_HEIGHT])
static const uint8_t marker_bitmap[]={
// Marker Back plate
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b11111110),
  _BMP8(0b01111100),
  _BMP8(0b00111000),
  _BMP8(0b00010000),
  // Marker 1
  _BMP8(0b00000000),
  _BMP8(0b00010000),
  _BMP8(0b00110000),
  _BMP8(0b00010000),
  _BMP8(0b00010000),
  _BMP8(0b00010000),
  _BMP8(0b00111000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#if MARKERS_MAX >=2
  // Marker 2
  _BMP8(0b00000000),
  _BMP8(0b00111000),
  _BMP8(0b01000100),
  _BMP8(0b00000100),
  _BMP8(0b00111000),
  _BMP8(0b01000000),
  _BMP8(0b01111100),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=3
  // Marker 3
  _BMP8(0b00000000),
  _BMP8(0b00111000),
  _BMP8(0b01000100),
  _BMP8(0b00011000),
  _BMP8(0b00000100),
  _BMP8(0b01000100),
  _BMP8(0b00111000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=4
  // Marker 4
  _BMP8(0b00000000),
  _BMP8(0b00001000),
  _BMP8(0b00011000),
  _BMP8(0b00101000),
  _BMP8(0b01001000),
  _BMP8(0b01001000),
  _BMP8(0b01111100),
  _BMP8(0b00001000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=5
  // Marker 5
  _BMP8(0b00000000),
  _BMP8(0b01111100),
  _BMP8(0b01000000),
  _BMP8(0b01111000),
  _BMP8(0b00000100),
  _BMP8(0b01000100),
  _BMP8(0b00111000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=6
  // Marker 6
  _BMP8(0b00000000),
  _BMP8(0b00111100),
  _BMP8(0b01000000),
  _BMP8(0b01111000),
  _BMP8(0b01000100),
  _BMP8(0b01000100),
  _BMP8(0b00111000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=7
  // Marker 7
  _BMP8(0b00000000),
  _BMP8(0b01111100),
  _BMP8(0b01000100),
  _BMP8(0b00000100),
  _BMP8(0b00001000),
  _BMP8(0b00010000),
  _BMP8(0b00010000),
  _BMP8(0b00010000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
#if MARKERS_MAX >=8
  // Marker 8
  _BMP8(0b00000000),
  _BMP8(0b00111000),
  _BMP8(0b01000100),
  _BMP8(0b00111000),
  _BMP8(0b01000100),
  _BMP8(0b01000100),
  _BMP8(0b00111000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
  _BMP8(0b00000000),
#endif
};

#elif _MARKER_SIZE_ == 1
#define MARKER_WIDTH       11
#define MARKER_HEIGHT      14
#define X_MARKER_OFFSET     5
#define Y_MARKER_OFFSET    14
#define MARKER_BITMAP(i)   (&marker_bitmap[(i)*2*MARKER_HEIGHT])
static const uint8_t marker_bitmap[]={
  // Marker Back plate
  _BMP16(0b0000000000000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0111111111000000),
  _BMP16(0b0011111110000000),
  _BMP16(0b0001111100000000),
  _BMP16(0b0000111000000000),
  _BMP16(0b0000010000000000),
  // Marker 1
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000111000100000),
  _BMP16(0b1001011000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b0100111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#if MARKERS_MAX >=2
  // Marker 2
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1000111100100000),
  _BMP16(0b1001100110100000),
  _BMP16(0b1001100110100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1000001100100000),
  _BMP16(0b1000111000100000),
  _BMP16(0b1001100000100000),
  _BMP16(0b1001100000100000),
  _BMP16(0b0101111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=3
  // Marker 3
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1001111100100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1000011100100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b0101111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=4
  // Marker 4
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1000001100100000),
  _BMP16(0b1000011100100000),
  _BMP16(0b1000111100100000),
  _BMP16(0b1001101100100000),
  _BMP16(0b1011001100100000),
  _BMP16(0b1011001100100000),
  _BMP16(0b1011111110100000),
  _BMP16(0b1000001100100000),
  _BMP16(0b0100001101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=5
  // Marker 5
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1011111110100000),
  _BMP16(0b1011000000100000),
  _BMP16(0b1011000000100000),
  _BMP16(0b1011111100100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b0101111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=6
  // Marker 6
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1001111100100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000000100000),
  _BMP16(0b1011011100100000),
  _BMP16(0b1011100110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b0101111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=7
  // Marker 7
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1011111110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1000000110100000),
  _BMP16(0b1000001100100000),
  _BMP16(0b1000011000100000),
  _BMP16(0b1000110000100000),
  _BMP16(0b1000110000100000),
  _BMP16(0b1000110000100000),
  _BMP16(0b0100110001000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
#if MARKERS_MAX >=8
  // Marker 8
  _BMP16(0b1111111111100000),
  _BMP16(0b1000000000100000),
  _BMP16(0b1001111100100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1001111100100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b1011000110100000),
  _BMP16(0b0101111101000000),
  _BMP16(0b0010000010000000),
  _BMP16(0b0001000100000000),
  _BMP16(0b0000101000000000),
#endif
};
#endif
#ifdef __SIGINT__
// UI redesign: markers are a 14 x 12 numbered box on a 5 px stem (box filled for the
// active marker), drawn by sigint_cell_marker(); these sizes cover it for redraws.
#undef MARKER_WIDTH
#undef MARKER_HEIGHT
#undef X_MARKER_OFFSET
#undef Y_MARKER_OFFSET
#define MARKER_WIDTH       15
#define MARKER_HEIGHT      18
#define X_MARKER_OFFSET     7
#define Y_MARKER_OFFSET    17
#endif

static void
markmap_marker(int marker)
{
  static index_x_t prev_index_x[MARKERS_MAX];
  static index_y_t prev_index_y[MARKERS_MAX];

  if (!markers[marker].enabled)
    return;
  if (IS_TRACE_DISABLE(markers[marker].trace))
    return;
#ifdef __MARKER_CACHE__
  marker_cache_valid[marker] = false;  // force recalculation
#endif
  int idx = markers[marker].index;
  int x = trace_index_x[idx] - X_MARKER_OFFSET;
  int y = trace_index_y[markers[marker].trace][idx] - Y_MARKER_OFFSET;
  invalidate_rect(x, y, x+MARKER_WIDTH-1, y+MARKER_HEIGHT-1);
  invalidate_rect(prev_index_x[marker],
                  prev_index_y[marker],
                  prev_index_x[marker]+MARKER_WIDTH-1,
                  prev_index_y[marker]+MARKER_HEIGHT-1);
  prev_index_x[marker] = x;
  prev_index_y[marker] = y;
}

void
markmap_all_markers(void)
{
  int i;
  for (i = 0; i < MARKERS_MAX; i++) {
    if (!markers[i].enabled)
      continue;
    markmap_marker(i);
  }
  markmap_upperarea();
}

int
distance_to_index(int8_t t, uint16_t idx, int16_t x, int16_t y)
{
  x-= trace_index_x[idx];
  y-= trace_index_y[t][idx];
  return x*x + y*y;
}

int
search_nearest_index(int x, int y, int t)
{
  int min_i = -1;
  int min_d = MARKER_PICKUP_DISTANCE * MARKER_PICKUP_DISTANCE;
  int i;
  for (i = 0; i < sweep_points; i++) {
    int d = distance_to_index(t, i, x , y);
    if (d < min_d) {
      min_d = d;
      min_i = i;
    }
  }
  return min_i;
}

void
plot_into_index(measurement_t measured)
{
  int t;
//  START_PROFILE
  trace_into_index_x_array(trace_index_x, sweep_points);
  for (t = 0; t < TRACES_MAX; t++) {
    if (IS_TRACE_DISABLE(t))
      continue;
    trace_into_index_y_array(trace_index_y[t], measured[t], sweep_points);
  }
//  STOP_PROFILE
//  START_PROFILE
  mark_cells_from_index();
  markmap_all_markers();
//  STOP_PROFILE
}

static void
draw_cell(int m, int n)
{
  int x0 = m * CELLWIDTH;
  int y0 = n * CELLHEIGHT;
  int w = CELLWIDTH;
  int h = CELLHEIGHT;
  int x, y;
  int i;
  int t;
  uint16_t c;
  // Clip cell by area
  if (w > area_width - x0)
    w = area_width - x0;
  if (h > area_height - y0)
    h = area_height - y0;
  if (w <= 0 || h <= 0)
    return;
//  PULSE;
  cell_buffer = ili9341_get_cell_buffer();
  // Clear buffer ("0 : height" lines)
#if 0
  // use memset 350 system ticks for all screen calls
  // as understand it use 8 bit set, slow down on 32 bit systems
  memset(spi_buffer, LCD_BG_COLOR, (h*CELLWIDTH)*sizeof(uint16_t));
#else
  // use direct set  35 system ticks for all screen calls
#if CELLWIDTH%8 != 0
#error "CELLWIDTH % 8 should be == 0 for speed, or need rewrite cell cleanup"
#endif
  // Set LCD_BG_COLOR for 8 pixels in one cycle
  int count = h*CELLWIDTH / 8;
  uint32_t *p = (uint32_t *)cell_buffer;
  uint32_t clr = GET_PALTETTE_COLOR(LCD_BG_COLOR) | (GET_PALTETTE_COLOR(LCD_BG_COLOR) << 16);
  while (count--) {
    p[0] = clr;
    p[1] = clr;
    p[2] = clr;
    p[3] = clr;
    p += 4;
  }
#endif

// Draw grid
#if 1
  // Generate grid type list
  uint32_t trace_type = 0;

  if (IS_TRACES_ENABLED(TRACE_ACTUAL_FLAG|TRACE_STORED_FLAG|TRACE_TEMP_FLAG
#ifdef TINYSA4
                        |TRACE_STORED2_FLAG
#endif
                        ))
    trace_type |= RECTANGULAR_GRID_MASK;

#ifdef __HAM_BAND__
  if (config.hambands){
    c = GET_PALTETTE_COLOR(LCD_HAM_COLOR);
    for (x = 0; x < w; x++)
      if (ham_band(x+x0))
        for (y = 0; y < h; y++) cell_buffer[y * CELLWIDTH + x] = c;
  }
#endif

  c = GET_PALTETTE_COLOR(LCD_GRID_COLOR);
#ifdef __SIGINT__
  // UI redesign: solid grid lines, the frame in the outline colour, nothing in the gutter
  if (trace_type & RECTANGULAR_GRID_MASK) {
    const uint16_t co = tk[T_OUTLINE];
    for (x = 0; x < w; x++) {
      int gx = x + x0;
      if (gx > WIDTH) break;
      uint16_t cc = (gx == 0 || gx == WIDTH) ? co : (rectangular_grid_x(gx) ? c : 0);
      if (cc == 0 && c != 0) continue;
      for (y = 0; y < h; y++) cell_buffer[y * CELLWIDTH + x] = cc;
    }
    for (y = 0; y < h; y++) {
      int gy = y + y0;
      bool edge = gy == 0 || gy == HEIGHT - 1;
      if (!edge && !rectangular_grid_y(gy)) continue;
      uint16_t cc = edge ? co : c;
      for (x = 0; x < w && x + x0 <= WIDTH; x++)
        if (!edge && cell_buffer[y * CELLWIDTH + x] == co) continue;   // keep the frame
        else cell_buffer[y * CELLWIDTH + x] = cc;
    }
  }
  if (0) {
    const int step = 2;
#else
  // Draw rectangular plot (40 system ticks for all screen calls)
  const int step = 2;
  if (trace_type & RECTANGULAR_GRID_MASK) {
#endif
    for (x = 0; x < w; x++) {
      if (rectangular_grid_x(x + x0)) {
        for (y = 0; y < h; y+=step) cell_buffer[y * CELLWIDTH + x] = c;
      }
    }
    for (y = 0; y < h; y++) {
      if (rectangular_grid_y(y + y0)) {
        for (x = 0; x < w; x+=step)
          if ((uint32_t)(x + x0 - CELLOFFSETX) <= WIDTH)
            cell_buffer[y * CELLWIDTH + x] = c;
      }
    }
  }
#ifdef __CHANNEL_POWER__
  if (setting.measurement == M_CP||setting.measurement == M_SNR) {
    c = GET_PALTETTE_COLOR(LCD_TRIGGER_COLOR);
    cell_draw_vline(0, h, 1*WIDTH/3 - x0, c);
    cell_draw_vline(0, h, 2*WIDTH/3 - x0, c);
  }
#endif
//  PULSE;
#endif

#ifdef __BANDS__
  // Band table highlights (ham_band): name at the bottom left of each band
  if ((config.hambands & 2) && !setting.multi_band && y0 + h >= HEIGHT - 12) {
    ili9341_set_foreground(LCD_FG_COLOR);
    for (int band = 0; band < BANDS_MAX; band++) {
      band_t *b = &setting.bands[band];
      if (!b->enabled || b->start > getFrequency(sweep_points - 1) || b->end < getFrequency(0)) continue;
      i = 0;
      while (getFrequency(i) < b->start) i++;
      cell_printf(trace_index_x[i] + 2 - x0, HEIGHT - 12 - y0, "%s", b->name);
    }
  }
#endif

  // Draw trigger and band splitter lines
  bool draw_trigger = (setting.trigger != T_AUTO
#ifdef __TRIGGER_TRACE__
       && setting.trigger_trace == 255
#endif
      );
  c = GET_PALTETTE_COLOR(LCD_TRIGGER_COLOR);
#ifdef __BANDS__
  if (setting.multi_band && !setting.multi_trace) {
    for (int band = 0; band < BANDS_MAX; band++) {
      band_t *b = &setting.bands[band];
      if (!b->enabled) continue;
      // Get start and stop band display position
      int x1 = trace_index_x[b->start_index == 0 ? 0 : b->start_index - 1] - x0;
      int x2 = trace_index_x[b->stop_index ] - x0;
      cell_draw_vline(0, h, x2, c); // Draw vertical band splitter
      if (draw_trigger)             // Draw trigger line
        cell_draw_hline(x1, x2, trace_into_index_y(b->level) - y0, c);
    }
    draw_trigger = false; // triggers draw in multi-band mode
  }
#endif
  // Draw line or single trigger line
#ifdef __SIGINT__
  // the alarm level: a dashed line (6 on, 4 off) in the alarm colour, also when only armed
  if (draw_trigger || sigint_alarm_enabled
#ifdef __DRAW_LINE__
      || setting.draw_line
#endif
     ) {
    int ty = trace_into_index_y(displayed_level()) - y0;
    if ((uint32_t)ty < (uint32_t)h)
      for (x = 0; x < w && x + x0 <= WIDTH; x++)
        if ((x + x0) % 10 < 6) cell_buffer[ty * CELLWIDTH + x] = tk[T_ALARM];
  }
#else
  if (draw_trigger
#ifdef __DRAW_LINE__
      || setting.draw_line
#endif
     ) cell_draw_hline(0, w, trace_into_index_y(displayed_level()) - y0, c);
#endif

#if 1
  // Only right cells
  if (m >= (GRID_X_TEXT)/CELLWIDTH)
    cell_grid_line_info(x0, y0);
#endif

// Draw traces (50-600 system ticks for all screen calls, depend from lines
// count and size)
#if 1
  int i0 = 0;
  int i1 = 0;
  index_x_t *index_x = trace_index_x;
  search_index_range_x(x0, x0 + w, &i0, &i1);
  for (t = 0; t < TRACES_MAX; t++) {
    if (IS_TRACE_DISABLE(t))
      continue;

    c = GET_PALTETTE_COLOR(LCD_TRACE_1_COLOR + t);
    index_y_t *index_y = trace_index_y[t];
    for (i = i0; i < i1; i++) {
      int x1 = index_x[i  ] - x0;
      int x2 = index_x[i+1] - x0;
      int y1 = index_y[i  ] - y0;
      int y2 = index_y[i+1] - y0;
      cell_drawline(x1, y1, x2, y2, c);
    }
  }
#else
  for (x = 0; x < area_width; x += 6)
    cell_drawline(x - x0, 0 - y0, area_width - x - x0, area_height - y0,
                  config.trace_color[0]);
#endif
//  PULSE;
// draw marker symbols on each trace (<10 system ticks for all screen calls)
#if 1
  for (int t = TRACE_ACTUAL; t < TRACES_MAX; t++ ) {
  if (IS_TRACE_ENABLE(t)) {
    for (i = 0; i < MARKERS_MAX; i++) {
      if (!markers[i].enabled)
        continue;
      if (markers[i].trace != t) {
        continue;
      }
      int idx = markers[i].index;
      int x = trace_index_x[idx] - x0 - X_MARKER_OFFSET;
      int y = trace_index_y[t][idx] - y0 - Y_MARKER_OFFSET;
#ifdef __SIGINT__
      sigint_cell_marker(x + X_MARKER_OFFSET, y + Y_MARKER_OFFSET, i,
                         i == (active_marker == MARKER_INVALID ? 0 : active_marker));
      continue;
#endif
      // Check marker icon on cell
      if ((uint32_t)(x+MARKER_WIDTH ) < (CELLWIDTH  + MARKER_WIDTH ) &&
          (uint32_t)(y+MARKER_HEIGHT) < (CELLHEIGHT + MARKER_HEIGHT)){
          // Draw marker plate
          ili9341_set_foreground(LCD_TRACE_1_COLOR + t);
          cell_blit_bitmap(x, y, MARKER_WIDTH, MARKER_HEIGHT, MARKER_BITMAP(0));
          // Draw marker number
          ili9341_set_foreground(LCD_BG_COLOR);
          cell_blit_bitmap(x, y, MARKER_WIDTH, MARKER_HEIGHT, MARKER_BITMAP(i+1));
      }
    }
  }
  }
#endif
// Draw trace and marker info on the top (50 system ticks for all screen calls)
#if 1
  if (n <= (MARKERS_MAX > 4 ? 1 : 0))
    cell_draw_marker_info(x0, y0);
#endif
#if defined(__SELFTEST__) && !defined(__SIGINT__)
  cell_draw_test_info(x0, y0);
#endif
  //  PULSE;
#if 0
// Draw reference position (<10 system ticks for all screen calls)
  for (t = 0; t < TRACES_MAX; t++) {
    if (!trace[t].enabled)
      continue;
    uint32_t trace_type = (1 << trace[t].type);
    if (trace_type & ((1 << TRC_SMITH) | (1 << TRC_POLAR)))
      continue;
    int x = 0 - x0 + CELLOFFSETX - REFERENCE_X_OFFSET;
    if (x + REFERENCE_WIDTH >= 0 && x - REFERENCE_WIDTH < CELLWIDTH) {
      int y = HEIGHT - float2int((get_trace_refpos(t) * GRIDY)) - y0 - REFERENCE_Y_OFFSET;
      if (y + REFERENCE_HEIGHT >= 0 && y - REFERENCE_HEIGHT < CELLHEIGHT){
        ili9341_set_foreground(GET_PALTETTE_COLOR(LCD_TRACE_1_COLOR + t));
        cell_blit_bitmap(x , y, REFERENCE_WIDTH, REFERENCE_HEIGHT, reference_bitmap);
      }
    }
  }
#endif
// Need right clip cell render (25 system ticks for all screen calls)
#if 1
  if (w < CELLWIDTH) {
    pixel_t *src = cell_buffer + CELLWIDTH;
    pixel_t *dst = cell_buffer + w;
    for (y = h; --y; src += CELLWIDTH - w)
      for (x = w; x--;)
        *dst++ = *src++;
  }
#endif
  // Draw cell (500 system ticks for all screen calls)
  ili9341_bulk_continue(OFFSETX + x0, OFFSETY + y0, w, h);
}

static void
draw_all_cells(bool flush_markmap)
{
  if (UI_OFF) return;                   // redraw_marker(), redraw_trigger(): draw_all() is gated already
  int m, n;
//  START_PROFILE
  for (n = 0; n < (area_height+CELLHEIGHT-1) / CELLHEIGHT; n++){
    map_t update_map = markmap[0][n] | markmap[1][n];
    if (update_map == 0) continue;
    for (m = 0; update_map; update_map>>=1, m++)
      if (update_map & 1)
        draw_cell(m, n);
  }
#if 0
  // Used for debug control cell update
  ili9341_bulk_finish();
  for (m = 0; m < (area_width+CELLWIDTH-1) / CELLWIDTH; m++)
    for (n = 0; n < (area_height+CELLHEIGHT-1) / CELLHEIGHT; n++) {
      ili9341_set_background(((markmap[0][n] | markmap[1][n]) & (1 << m)) ? LCD_LOW_BAT_COLOR : LCD_NORMAL_BAT_COLOR);
      ili9341_fill(m*CELLWIDTH+OFFSETX, n*CELLHEIGHT, 2, 2);
    }
#endif
  if (flush_markmap) {
    // keep current map for update
    swap_markmap();
    // clear map for next plotting
    clear_markmap();
  }
  // Flush LCD buffer, wait completion (need call after end use ili9341_bulk_continue mode)
  ili9341_bulk_finish();
//  STOP_PROFILE
}

void
draw_all(bool flush)
{
  if (isFullScreenMode()) return;
#ifdef __LEVEL_METER__
  level_text[0] = 0;    // Clear level text
#ifdef TINYSA4
  freq_text[0] = 0;    // Clear level text
#endif
#endif
  if (redraw_request & REDRAW_AREA)       // this set all area for update
    force_set_markmap();
  else {
    if (redraw_request & REDRAW_MARKER)   // update marker area
      markmap_upperarea();
    if (redraw_request & REDRAW_TRIGGER)  // update trigger area
      markmap_trigger_area();
  }
  if (redraw_request & (REDRAW_CELLS | REDRAW_MARKER | REDRAW_AREA | REDRAW_TRIGGER)){
    draw_all_cells(flush);
#ifdef __SIGINT__
    // Nothing owns the few rows between the last grid line and the info line when the
    // waterfall, BIG NUMBER and walk-down are off: keep them blank (old pixels stayed there).
    if (setting.waterfall == W_OFF && !setting.level_meter && !sigint_walk_active() &&
        !(redraw_request & REDRAW_INBETWEEN) && sigint_main_screen() && !isFullScreenMode()) {
      const int y = OFFSETY + area_height;
      if (y < CHART_BOTTOM) {
        ili9341_set_background(LCD_BG_COLOR);
        ili9341_fill(OFFSETX, y, LCD_WIDTH - OFFSETX, CHART_BOTTOM - y);
      }
    }
#endif
#ifdef __SCROLL__
  //  START_PROFILE
  if (setting.waterfall && !(redraw_request & REDRAW_INBETWEEN))
    update_waterfall();
  //  STOP_PROFILE
#endif
#ifdef __SIGINT__
  if (!(redraw_request & REDRAW_INBETWEEN))
    sigint_draw_readout();
#endif

#ifdef __SIGINT__
  if (sigint_walk_active()) {
    if (!(redraw_request & REDRAW_INBETWEEN))
      sigint_walk_panel();
  } else
#endif
#ifdef __LEVEL_METER__
  if (setting.level_meter) {
    update_level_meter();
  }
#endif
  }
  if (redraw_request & REDRAW_CAL_STATUS)
    draw_cal_status();                      // calculates the actual sweep time, must be before draw_frequencies
  if (redraw_request & REDRAW_FREQUENCY)
    draw_frequencies();
  if (redraw_request & REDRAW_BATTERY)
    draw_battery_status();
#ifdef __SIGINT__
  if (redraw_request & REDRAW_FREQUENCY)
    draw_sigint_bar();                      // band name follows the frequency range
#endif
  redraw_request = 0;
}

//
// Call this function then need fast draw trigger line
// Used in ui.c for leveler move trigger (not added yet), drag trigger and etc.
void redraw_trigger(int band) {
  (void)band;
#ifdef __BANDS__
  if (is_multiband_trigger())
    markmap_band_trigger(band);
  else
#endif
    markmap_trigger();
  draw_all_cells(TRUE);
  redraw_request|= REDRAW_CAL_STATUS | REDRAW_AREA;  // Force redraw cal after
}

// Convert y display position to value in dBm
float pos_to_trigger_value(int y) {
  if (y <           0) y = 0;
  if (y > area_height) y = area_height;
  return to_dBm(get_trace_refpos() - get_trace_scale() * (float)(y * NGRIDY) / area_height);
}

// Search nearest trigger line on screen
int search_nearest_trigger(int x, int y) {
  if ((setting.trigger == T_AUTO       // Not in auto mode
      #ifdef __TRIGGER_TRACE__
       || setting.trigger_trace != 255 // Not in Trigger trace mode
      #endif
      )
      #ifdef __DRAW_LINE__
       && !setting.draw_line           // Allow in draw line mode
      #endif
  ) return -1;
#ifdef __BANDS__
  if (is_multiband_trigger()) {
    for (int band = 0; band < BANDS_MAX; band++) {
      band_t *b = &setting.bands[band];
      if (!b->enabled) continue;
      int x1 = trace_index_x[b->start_index];
      int x2 = trace_index_x[b->stop_index ];
      if (x < x1 || x > x2) continue;
      int tl = trace_into_index_y(b->level) + DRAG_TRIGGER_DISTANCE - y;
      if ((uint32_t)tl < 2 * DRAG_TRIGGER_DISTANCE) return band;
    }
    return -1;
  }
#endif
  int tl = trace_into_index_y(displayed_level()) + DRAG_TRIGGER_DISTANCE - y;
  if ((uint32_t)tl < 2 * DRAG_TRIGGER_DISTANCE) return 0;
  return -1;
}

//
// Call this function then need fast draw marker and marker info
// Used in ui.c for leveler move marker, drag marker and etc.
void
redraw_marker(int marker)
{
  if (marker < 0)
    return;
  // mark map on new position of marker
  markmap_marker(marker);

  // mark cells on marker info
  markmap_upperarea();

  draw_all_cells(TRUE);
  // Force redraw all area after (disable artifacts after fast marker update area)
  redraw_request|=REDRAW_AREA;
}

#if 0  // Not used
void
request_to_draw_cells_behind_menu(void)
{
  // Values Hardcoded from ui.c
  if (current_menu_is_form())
    invalidate_rect(0, 0, LCD_WIDTH-1, LCD_HEIGHT-1);
  else
    invalidate_rect(LCD_WIDTH-MENU_BUTTON_WIDTH-OFFSETX, 0, LCD_WIDTH-OFFSETX, LCD_HEIGHT-1);
  redraw_request |= REDRAW_CELLS;
}

void
request_to_draw_cells_behind_numeric_input(void)
{
  // Values Hardcoded from ui.c
  invalidate_rect(0, LCD_HEIGHT-NUM_INPUT_HEIGHT, LCD_WIDTH-1, LCD_HEIGHT-1);
  redraw_request |= REDRAW_CELLS;
}
#endif

static void
cell_blit_bitmap(int x, int y, uint16_t w, uint16_t h, const uint8_t *bmp)
{
  if (x <= -w)
    return;
  uint8_t bits = 0;
  int c = h+y, r;
  for (; y < c; y++) {
    for (r = 0; r < w; r++, bits<<=1) {
      if ((r&7)==0) bits = *bmp++;
      if ((0x80 & bits) == 0) continue;    // no pixel
      if ((uint32_t)(y+0) >= CELLHEIGHT) continue; // y   < 0 || y   >= CELLHEIGHT
      if ((uint32_t)(x+r) >= CELLWIDTH ) continue; // x+r < 0 || x+r >= CELLWIDTH
      cell_buffer[y*CELLWIDTH + x + r] = foreground_color;
    }
  }
}

#ifndef wFONT_GET_DATA
static int
cell_drawchar_size(uint8_t ch, int x, int y, int size)
{
  uint8_t bits;
  int c, r, ch_size;
  const uint8_t *char_buf = FONT_GET_DATA(ch);
  ch_size = FONT_GET_WIDTH(ch);
  //  if (y <= -FONT_GET_HEIGHT || y >= CELLHEIGHT || x <= -ch_size || x >= CELLWIDTH)
  //    return ch_size;
  if (x <= -ch_size*size)
    return ch_size*size;
  for (c = 0; c < FONT_GET_HEIGHT; c++) {
    for (int i=0; i < size; i++) {
      bits = *char_buf;
      if ((y + c*size+i) < 0 || (y + c*size+i) >= CELLHEIGHT)
        continue;
      for (r = 0; r < ch_size; r++) {
        for (int j = 0; j < size; j++) {
          if ((x+r*size + j) >= 0 && (x+r*size+j) < CELLWIDTH && (0x80 & bits))
            cell_buffer[(y+c*size+i)*CELLWIDTH + (x+r*size+j)] = foreground_color;
        }
        bits <<= 1;
      }
    }
    char_buf++;
  }
  return ch_size*size;
}
#endif

typedef struct {
  const void *vmt;
  int16_t x;
  int16_t y;
} screenPrintStream;

static msg_t cellPut(void *ip, uint8_t ch) {
  screenPrintStream *ps = ip;
  if (ps->x < CELLWIDTH){
    uint16_t w = FONT_GET_WIDTH(ch);
    cell_blit_bitmap(ps->x, ps->y, w, FONT_GET_HEIGHT, FONT_GET_DATA(ch));
    ps->x+= w;
  }
  return MSG_OK;
}

static msg_t cellPut7x13(void *ip, uint8_t ch) {
  screenPrintStream *ps = ip;
  if (ps->x < CELLWIDTH){
    uint16_t w = bFONT_GET_WIDTH(ch);
    cell_blit_bitmap(ps->x, ps->y, w, bFONT_GET_HEIGHT, bFONT_GET_DATA(ch));
    ps->x+= w;
  }
  return MSG_OK;
}

//#define ENABLE_WIDE_FONT_ON_CELL
#ifdef ENABLE_WIDE_FONT_ON_CELL
static msg_t cellPut10x14(void *ip, uint8_t ch) {
  screenPrintStream *ps = ip;
  if (ps->x < CELLWIDTH){
#ifdef wFONT_GET_DATA
    uint16_t w = wFONT_GET_WIDTH(ch);
    cell_blit_bitmap(ps->x, ps->y, w <=8 ? 9 : w, wFONT_GET_HEIGHT, wFONT_GET_DATA(ch));
#else
    w = cell_drawchar_size( ch, ps->x, ps->y, 2);
#endif
    ps->x+= w;
  }
  return MSG_OK;
}
#endif

// Simple print in buffer function
int cell_printf(int16_t x, int16_t y, const char *fmt, ...) {
  // skip always if right
  if (x>=CELLWIDTH) return 0;
  // Init small cell print stream
  struct cellprintStreamVMT {
    _base_sequential_stream_methods
  } cell_vmt = {NULL, NULL, NULL, NULL};
  screenPrintStream ps = {&cell_vmt, x, y};
  // Select font and skip print if not on cell (at top/bottom)
  switch (*fmt++){
    case _FONT_s:
      if ((uint32_t)(y+FONT_GET_HEIGHT) >= CELLHEIGHT + FONT_GET_HEIGHT) return 0;
      cell_vmt.put = cellPut;
      break;
#ifdef ENABLE_WIDE_FONT_ON_CELL
    case _FONT_w:
      if ((uint32_t)(y+FONT_GET_HEIGHT) >= CELLHEIGHT + FONT_GET_HEIGHT) return 0;
      cell_vmt.put = cellPut10x14;
      break;
#endif
    default:
      fmt--;
      __attribute__ ((fallthrough)); // prevent warning
    case _FONT_b:
      if ((uint32_t)(y+bFONT_GET_HEIGHT) >= CELLHEIGHT + bFONT_GET_HEIGHT) return 0;
      cell_vmt.put = cellPut7x13;
      break;
  }
  // Performing the print operation using the common code.
  va_list ap;
  va_start(ap, fmt);
  int retval = chvprintf((BaseSequentialStream *)(void *)&ps, fmt, ap);
  va_end(ap);
  // Return number of bytes that would have been written.
  return retval;
}

extern float temppeakLevel;

#ifdef __SIGINT__
// A string in one of the new faces into the cell buffer (transparent background)
static int cell_stext(const sfont_t *f, int x, int y, const char *s, uint16_t c)
{
  foreground_color = c;
  for (; *s; s++) {
    int a;
    const uint8_t *g = ui_glyph(f, (uint8_t)*s, &a);
    if (x >= CELLWIDTH) break;
    if (x + a > 0) cell_blit_bitmap(x, y, a, f->height, g);
    x += a;
  }
  return x;
}

// Marker: 14 x 12 box with the number, on a 5 px stem whose foot is at (x, y)
static void sigint_cell_marker(int x, int y, int m, bool filled)
{
  const uint16_t mc = tk[T_MARKER], bg = tk[T_BG];
  int bx = x - 7, by = y - 17;
  for (int yy = 0; yy < 12; yy++)
    for (int xx = 0; xx < 14; xx++) {
      int px = bx + xx, py = by + yy;
      if ((uint32_t)px >= CELLWIDTH || (uint32_t)py >= CELLHEIGHT) continue;
      bool edge = yy == 0 || yy == 11 || xx == 0 || xx == 13;
      cell_buffer[py * CELLWIDTH + px] = (filled || edge) ? mc : bg;
    }
  for (int yy = y - 5; yy < y; yy++)
    if ((uint32_t)x < CELLWIDTH && (uint32_t)yy < CELLHEIGHT) cell_buffer[yy * CELLWIDTH + x] = mc;
  char t[2] = { (char)('1' + m), 0 };
  int a;
  ui_glyph(&sfont_s10, t[0], &a);
  cell_stext(&sfont_s10, bx + (14 - a) / 2 + 1, by + 1, t, filled ? bg : mc);
}

// Level scale in the gutter: a value at every second grid line, the alarm level in red
static void cell_grid_line_info(int x0, int y0)
{
  int xpos = GRID_X_TEXT - x0;
  float ref = get_trace_refpos();
  float scale = get_trace_scale();
  bool whole = scale == (float)(int)scale && ref == (float)(int)ref;
  char buf[12];
  // every second line; on a short graph (walk-down strip) every fifth, so labels never touch
  const int step = 2 * GRIDY >= 14 ? 2 : (5 * GRIDY >= 14 ? 5 : 10);
  for (int i = 0; i <= NGRIDY; i += step) {
    int ly = i * GRIDY - 5;
    if (ly < 1) ly = 1;
    if (ly > HEIGHT - 13) ly = HEIGHT - 13;
    ly -= y0;
    if (ly <= -12 || ly >= CELLHEIGHT) continue;
    float v = ref - i * scale;
    if (whole || (int)v == v) plot_printf(buf, sizeof buf, "%d", (int)v);
    else                      plot_printf(buf, sizeof buf, "%.1f", v);
    cell_stext(&sfont_s10, xpos, ly, buf, tk[T_TEXT2]);
  }
  if (sigint_alarm_enabled || setting.trigger != T_AUTO) {
    int ty = trace_into_index_y(displayed_level());
    if (ty >= 0 && ty < HEIGHT) {
      int ly = ty - 5;
      if (ly < 1) ly = 1;
      if (ly > HEIGHT - 13) ly = HEIGHT - 13;
      ly -= y0;
      if (ly > -12 && ly < CELLHEIGHT) {
        // clear behind the label so it reads over a scale value
        for (int yy = ly < 0 ? 0 : ly; yy < ly + 12 && yy < CELLHEIGHT; yy++)
          for (int xx = xpos < 0 ? 0 : xpos; xx < xpos + 30 && xx < CELLWIDTH; xx++)
            cell_buffer[yy * CELLWIDTH + xx] = tk[T_BG];
        plot_printf(buf, sizeof buf, "%d", (int)(displayed_level() + (displayed_level() < 0 ? -0.5f : 0.5f)));
        cell_stext(&sfont_s10, xpos, ly, buf, tk[T_ALARM]);
      }
    }
  }
}
#else
static void cell_grid_line_info(int x0, int y0)
{
  int xpos = GRID_X_TEXT - x0;
  int ypos = 0 - y0 + 2;
  ili9341_set_foreground(LCD_GRID_VALUE_COLOR);
  float   ref = get_trace_refpos();
  float scale = get_trace_scale();
  for (int i = 0; i < NGRIDY; i++){
    if (ypos >= CELLHEIGHT) break;
    cell_printf(xpos, ypos, FONT_s"% 7.3F", ref);
    ypos+=GRIDY;
    ref-=scale;
  }
}
#endif

static void trace_print_value_string(     // Only used at one place
    int xpos, int ypos,
    bool bold,
    int mi  // Marker number
    )
{
  (void) bold;
  int ref_marker=-1;
  int mtype = markers[mi].mtype;
  int   idx = markers[mi].index;
  float v   = marker_to_value(mi);
  char buf2[24];
  char *ptr2 = buf2;
  // Prepare marker type string
  *ptr2++ = mi == active_marker ? S_SARROW[0] : ' ';
  *ptr2++ = mi+'1';
//  if (mtype & M_REFERENCE)
//    *ptr2++  = 'R';
  if (mtype & M_TRACKING)
    *ptr2++  = 'T';
  if (mtype & M_DELTA) {
    *ptr2++ = S_DELTA[0];
    *ptr2++  = markers[mi].ref+'1';
  }
//  if (mtype & M_NOISE)
//    *ptr2++  = 'N';
  *ptr2++ =  ' ';
  // Not possible ???
  if (v == -INFINITY){
    cell_printf(xpos, ypos, FONT_b"%s-INF", buf2);
    return;
  }
  // Prepare output frequency and value
  freq_t freq = markers[mi].frequency;
  int unit_index = setting.unit;
  // Setup delta values
  if (mtype & M_DELTA) {
    ref_marker = markers[mi].ref;
//    *ptr2++ = S_DELTA[0];
    unit_index+= MAX_UNIT_TYPE;
    freq_t  ref_freq = markers[ref_marker].frequency;
    int ridx = markers[ref_marker].index;
    if (ridx > idx) {idx = ridx - idx; *ptr2++ = '-';}
    else            {idx = idx - ridx; *ptr2++ = '+';}
    if (ref_freq > freq) {freq = ref_freq - freq;}
    else                 {freq = freq - ref_freq;}
    v-= marker_to_value(ref_marker);
  } else
    freq += (setting.frequency_offset - FREQUENCY_SHIFT);

  int negative = (freq > HALF_FREQ);
  if (negative) {
    freq = - freq;
    *ptr2++ = '-';
  }

  // For CW mode output time
  if (FREQ_IS_CW()) {
    plot_printf(ptr2, sizeof(buf2) - 9, "%.3Fs", idx*setting.actual_sweep_time_us/(float)((sweep_points - 1)*ONE_SECOND_TIME));
  } else {
    freq_t step = getFrequency(1)-getFrequency(0);
    int digits = 1;
    if (freq>1000000 && step != 0) {
      while (step < 1000000 && digits<5) {
        digits++;
        step = step*10;
      }
    }
#ifdef TINYSA4
    if (freq >= 1000000000)
      digits += 3;
#endif
    plot_printf(ptr2, sizeof(buf2) - 9, "%9.*QHz", digits, freq);
  }
#ifdef __LEVEL_METER__
#ifdef TINYSA4
  if (freq_text[0] == 0) strcpy(freq_text, &ptr2[0]);
#endif
#endif
  const char *format;
  if (UNIT_IS_LINEAR(setting.unit))
    format = FONT_s"%s %.3F%s%s%s%s"; // 5 characters incl u, m, etc...
  else
    format = FONT_s"%s %.1f%s%s%s%s";
#ifdef TINYSA4
  format++; // Skip small prefix for bold output
#else
  if (bold) format++; // Skip small prefix for bold output
#endif
  cell_printf(xpos, ypos, format, buf2, v, unit_string[unit_index], (mtype & M_DELTA?"c":"") , (mtype & M_NOISE?"/Hz":""), (mtype & M_AVER?"/T":""));
#ifdef __LEVEL_METER__
  if (level_text[0] == 0){
    plot_printf(level_text, sizeof(level_text), &format[3], v, unit_string[unit_index], (mtype & M_DELTA?"c":"") , (mtype & M_NOISE?"/Hz":"") ,(mtype & M_AVER?"/T":""));
  }
#endif
}

static void cell_draw_marker_info(int x0, int y0)
{
  int t;
//  int ref_marker = 0;
  int j = 0;
//  int count = 0;
  int active=0;
  for (int i = 0; i < MARKER_COUNT; i++) {
    if (markers[i].enabled) {
//      if (markers[i].mtype & M_REFERENCE) {
//        ref_marker = i;
//      }
      active++;
    }
  }
#ifdef __CHANNEL_POWER__
  if (setting.measurement==M_CP || setting.measurement==M_SNR) {
    ili9341_set_foreground(LCD_FG_COLOR);
    freq_t bw = get_sweep_frequency(ST_SPAN)/3;
    for (int c=0; c<3;c++) {
      int xpos = 10 + (c)*(WIDTH/3) + CELLOFFSETX - x0;
      int ypos = 1 - y0;
      cell_printf(xpos, ypos, FONT_b"%4.1fdBm/%3QHz", channel_power[c], bw);
      ypos = 14 - y0;
      if (setting.measurement==M_CP ) {
        float v = 100.0 * channel_power_watt[c] /(channel_power_watt[0] + channel_power_watt[1] + channel_power_watt[2]);
        if (c == 1)
          cell_printf(xpos, ypos, FONT_b"%4.1f%%", v );
        else
          cell_printf(xpos, ypos, FONT_b"%4.1f%% %4.1fdBc", v, channel_power[c] - channel_power[1] );

#ifdef __LEVEL_METER__
        if (c == 1)
           plot_printf(level_text, sizeof(level_text), "%4.1f%%", v);
#endif
      }
      else if (c == 1) {
        float v = channel_power[1] - (channel_power[0] + channel_power[2])/2;
        cell_printf(xpos, ypos, FONT_b"SNR: %4.1fdB", v);
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%4.1f", v);
#endif
      }
    }
    return;
  }
#endif
#ifdef __SIGINT__
  if (setting.measurement == M_OFF && active <= 2) {
#ifdef __LEVEL_METER__
    // BIG NUMBER still needs its text (it was left empty here, so the view stayed blank)
    int m = active_marker == MARKER_INVALID ? 0 : active_marker;
    if (setting.level_meter && level_text[0] == 0 && markers[m].enabled) {
      plot_printf(level_text, sizeof level_text, UNIT_IS_LINEAR(setting.unit) ? "%.3F %s" : "%.1f %s",
                  marker_to_value(m), unit_string[setting.unit]);
      sigint_hz(freq_text, sizeof freq_text, markers[m].frequency + (setting.frequency_offset - FREQUENCY_SHIFT), 3);
    }
#endif
    return;                             // one or two plain markers: the readout strip shows them
  }
#endif
#ifndef __SIGINT_NO_LAB__
  if (setting.measurement == M_THD && active >= 1)
    active = 2;
#endif
  for (int i = 0; i < MARKER_COUNT; i++) {
    if (i == 3) {
      if (setting.measurement == M_PASS_BAND||setting.measurement == M_WIDTH) {
        freq_t f;
        if (markers[2].frequency>markers[1].frequency)
          f = markers[2].frequency-markers[1].frequency;
        else
          f = markers[1].frequency-markers[2].frequency;

        j = 3;
        int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
        int ypos = 1 + (j/2)*(16) - y0;
#ifdef __SIGINT__
        if (setting.measurement == M_WIDTH && sigint_width_bad)
          cell_printf(xpos, ypos, FONT_b"WIDTH: NO EDGE");
        else
#endif
        cell_printf(xpos, ypos, FONT_b"WIDTH: %8.3QHz", f);
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%8.3Q", f);
#endif
        //        cell_drawstring(buf, xpos, ypos);
#ifndef __SIGINT_NO_LAB__
      } else if (setting.measurement == M_AM){
#ifdef AM_IN_VOLT
        int old_unit = setting.unit;
        setting.unit = U_VOLT;
        float level = (marker_to_value(1) + marker_to_value(2))/2 / marker_to_value(0);
        setting.unit = old_unit;
        int depth = (int)( level * 2.0 * 80.0) + 20;
#else
        float delta = actual_t[markers[1].index] - actual_t[markers[2].index];
        if (delta < -5 || delta > 5)
          break;
        float level = (actual_t[markers[1].index] + actual_t[markers[2].index])/2.0 -  actual_t[markers[0].index];
        if (level < -70 || level > 0)
          break;
//      int depth = powf(10.0, 2.0 + (level + 6.02)/20.0 ); //
//                  powf(10.0, level/20.0 + 6.02/20.0 + 2.0)
//                  powf(10.0, level            /20.0 ) *  powf(10.0, 6.02/20.0 + 2.0);
        int depth =       expf(level*(logf(10.0)/20.0)) * (powf(10.0, 6.02/20.0 + 2.0));
#endif
        j = 3;
        int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
        int ypos = 1 + (j/2)*(16) - y0;
        cell_printf(xpos, ypos, FONT_b"DEPTH: %3d%%", depth);
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%3d%%", depth);
#endif
      } else if (setting.measurement == M_FM){
        freq_t dev = markers[1].frequency + actual_rbw_x10*100.0;      // Temp value to prevent calculation of negative deviation
        if ( markers[2].frequency < dev)
          break;
        dev = ( markers[2].frequency - dev ) >> 1;
        j = 3;
        int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
        int ypos = 1 + (j/2)*(16) - y0;
        cell_printf(xpos, ypos, FONT_b"DEVIATION:%6.1QHz", dev);
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%6.1Q", dev);
#endif
#ifdef TINYSA4
#define THD_SHIFT   7
#else
#define THD_SHIFT   6
#endif
      } else if (setting.measurement == M_THD && markers[0].enabled && (markers[0].index << THD_SHIFT) > sweep_points ) {
        int old_unit = setting.unit;
        setting.unit = U_WATT;
        float p = marker_to_value(0);
        int h_i = 2;
        freq_t f = markers[0].frequency;
        float h = 0.0;
        int h_count = 0;
        int search_gate = 10;
        if (markers[0].index < search_gate)
          search_gate = markers[0].index * 2 / 3;
        freq_t stop = getFrequency(sweep_points-1);
        while (f * h_i < stop) {
          if (search_maximum(1, f*h_i, search_gate) ) {            // use marker 1 for searching harmonics
            h_count++;
            f = (f * 3 + markers[1].frequency / h_i) >> 2;
            h += marker_to_value(1);
          }
          h_i++;
        }
        float thd = 100.0 * sa_sqrtf(h/p);
        setting.unit = old_unit;
        ili9341_set_foreground(marker_color(0));
//        j = 1;
        int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
        int ypos = 1 + (j/2)*(16) - y0;
        cell_printf(xpos, ypos, FONT_b"#%d THD: %4.1f%%", h_count, thd);
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%4.1f%%", thd);
#endif
        break;
#endif
      }
#ifdef __NOISE_FIGURE__
    } else if (i>=2 && (setting.measurement == M_NF_TINYSA || setting.measurement == M_NF_VALIDATE || setting.measurement == M_NF_AMPLIFIER) && markers[0].enabled) {
      float nf = noise_figure();
      ili9341_set_foreground(marker_color(0));
//        j = 1;
      int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
      int ypos = 1 + (j/2)*(16) - y0;
      if (setting.measurement == M_NF_TINYSA) {
        cell_printf(xpos, ypos, FONT_b"TINYSA NF: %4.1f", nf);
      } else {
        if (setting.measurement == M_NF_VALIDATE)
          cell_printf(xpos, ypos, FONT_b"TINYSA NF ERROR: %4.1f", nf);
        else
          cell_printf(xpos, ypos, FONT_b"GAIN: %4.1fdB   NF: %4.1f", nf_gain, nf);
      }
#ifdef __LEVEL_METER__
        plot_printf(level_text, sizeof(level_text), "%4.1f", nf);
#endif

      break;
#endif
    }
#ifndef __SIGINT_NO_LAB__
    else
    if (i >= 2 && setting.measurement == M_OIP3 && markers[2].enabled && markers[3].enabled) {
      float il = marker_to_value(2);
      float ir = marker_to_value(3);
      float sl = marker_to_value(0);
      float sr = marker_to_value(1);

      float ip = sl+ (sr - il)/2;
      j = 2;
      int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
      int ypos = 1 + (j/2)*(16) - y0;
      cell_printf(xpos, ypos, FONT_s"OIP3: %4.1fdBm", ip);
#ifdef __LEVEL_METER__
      plot_printf(level_text, sizeof(level_text), "%4.1f", ip);
#endif


      ip = sr+ (sl - ir)/2;
      j = 3;
      xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
      ypos = 1 + (j/2)*(16) - y0;
      cell_printf(xpos, ypos, FONT_s"OIP3: %4.1fdBm", ip);
      break;
    }
#endif
#if 0
    if (i >= 2 && in_selftest) {
      j = 2;
      int xpos = 1 + CELLOFFSETX +25 - x0;
      int ypos = 1 + 16 - y0;

      cell_printf(xpos, ypos, FONT_b"DO NOT SWITCH OFF!!");
      break;
    }
#endif
    if (!markers[i].enabled)
      continue;
    for (t = TRACE_ACTUAL; t < TRACES_MAX; t++) { // Only show info on actual trace
      if (IS_TRACE_DISABLE(t))
        continue;
      if (markers[i].trace != t) {
        continue;
      }
      uint16_t color;
      int level = temppeakLevel - get_attenuation() + setting.external_gain;
      if ((!setting.normalized[t] && !setting.subtract[t]) &&     // Disabled when normalized or subtract
          ((setting.mode == M_LOW  &&
              (
#ifdef TINYSA4
                  setting.extra_lna ? level > -33 :
#endif
                      level > -10)
                  )
           || (setting.mode == M_HIGH && level > -29)
           || (setting.mode == M_LOW && (markers[i].mtype & M_NOISE) && vbwSteps > 1))   //MAXPEAK increases noise marker, should reduce span.
           )
        color = LCD_BRIGHT_COLOR_RED;
      else
        color = marker_color(i);
      ili9341_set_foreground(color);
      ili9341_set_background(LCD_BG_COLOR);
#if 1
      int xpos = 1 + (j%2)*(WIDTH/2) + CELLOFFSETX - x0;
      int ypos = 1 + (j/2)*(16) - y0;
#else
      int xpos = 1 + CELLOFFSETX - x0;
      int ypos = 1 + j*(FONT_GET_HEIGHT*2+1) - y0;
#endif
      trace_print_value_string(xpos, ypos, active == 1, i);
      j++;
   }
  }
}

void
draw_frequencies(void)
{
  char buf1[40];
  char buf2[32];
  if (MODE_OUTPUT(setting.mode) || UI_OFF)     // No frequencies during output or ui off
    return;
  if (current_menu_is_form() && !in_selftest)
    return;
#ifdef __SIGINT__
  if (isFullScreenMode())               // tile menu on screen
    return;
#endif
#ifdef __BANDS__
  if (setting.multi_band && !setting.multi_trace) {
    ili9341_set_foreground(LCD_FG_COLOR);
    ili9341_set_background(LCD_BG_COLOR);
    ili9341_fill(FREQUENCIES_XPOS1, CHART_BOTTOM + 1, LCD_WIDTH - FREQUENCIES_XPOS1, SCREEN_BOTTOM - CHART_BOTTOM - 1);
    int idx=0;
    do {
      int next_idx = idx;
      int b = getBand(idx);
      while (b == getBand(++next_idx));
//      plot_printf(buf1, sizeof(buf1), "%.3QHz-%.3QHz %5.1QHz/", setting.bands[b].start + (setting.frequency_offset - FREQUENCY_SHIFT),  setting.bands[b].end + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span);
      if (setting.bands[b].name[0])
        plot_printf(buf1, sizeof(buf1), "%s", setting.bands[b].name);
      else {
        if (next_idx - idx < sweep_points/4-20)
          plot_printf(buf1, sizeof(buf1), "%.3QHz", (setting.bands[b].start+setting.bands[b].end)/2 + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span);
        else
          plot_printf(buf1, sizeof(buf1), "%.3QHz %5.1QHz/", setting.bands[b].start + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span);
      }
      ili9341_drawstring(buf1, FREQUENCIES_XPOS1+idx, FREQUENCIES_YPOS);
      idx = next_idx;
    } while (idx < sweep_points - 10);
    return;
  }
#endif
#ifdef __SIGINT__
  sigint_draw_info_line();
  return;
#endif
  char *shift = (setting.frequency_offset == FREQUENCY_SHIFT ? "" : "shifted");
  if (FREQ_IS_CW()) {
    plot_printf(buf1, sizeof(buf1), " CW %QHz", get_sweep_frequency(ST_CW) + (setting.frequency_offset - FREQUENCY_SHIFT));
    // Show user actual select sweep time?
    uint32_t t = setting.actual_sweep_time_us;
    plot_printf(buf2, sizeof(buf2), " TIME %.3Fs", (float)t/ONE_SECOND_TIME);

  } else if (FREQ_IS_STARTSTOP()) {
#ifdef TINYSA4
    plot_printf(buf1, sizeof(buf1), " START %.6QHz    %5.1QHz/ %s", get_sweep_frequency(ST_START) + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span, shift);
    plot_printf(buf2, sizeof(buf2), " STOP %.6QHz", get_sweep_frequency(ST_STOP) + (setting.frequency_offset - FREQUENCY_SHIFT));
#else
    plot_printf(buf1, sizeof(buf1), " START %.3QHz    %5.1QHz/ %s", get_sweep_frequency(ST_START) + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span, shift);
    plot_printf(buf2, sizeof(buf2), " STOP %.3QHz", get_sweep_frequency(ST_STOP) + (setting.frequency_offset - FREQUENCY_SHIFT));
#endif
  } else if (FREQ_IS_CENTERSPAN()) {
#ifdef TINYSA4
    plot_printf(buf1, sizeof(buf1), " CENTER %.6QHz    %5.1QHz/ %s", get_sweep_frequency(ST_CENTER) + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span, shift);
    plot_printf(buf2, sizeof(buf2), " SPAN %.6QHz", get_sweep_frequency(ST_SPAN));
#else
    plot_printf(buf1, sizeof(buf1), " CENTER %.3QHz    %5.1QHz/ %s", get_sweep_frequency(ST_CENTER) + (setting.frequency_offset - FREQUENCY_SHIFT), grid_span, shift);
    plot_printf(buf2, sizeof(buf2), " SPAN %.3QHz", get_sweep_frequency(ST_SPAN));
#endif
  }
  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_fill(FREQUENCIES_XPOS1, CHART_BOTTOM + 1, LCD_WIDTH - FREQUENCIES_XPOS1, SCREEN_BOTTOM - CHART_BOTTOM - 1);
  if (uistat.lever_mode == LM_CENTER)
    buf1[0] = S_SARROW[0];
  if (uistat.lever_mode == LM_SPAN)
    buf2[0] = S_SARROW[0];
//  int p2 = FREQUENCIES_XPOS2;
//  if (FREQ_IS_CW()) {
    int p2 = LCD_WIDTH - FONT_WIDTH*strlen(buf2);
//  }
  ili9341_drawstring(buf2, p2, FREQUENCIES_YPOS);
  ili9341_drawstring(buf1, FREQUENCIES_XPOS1, FREQUENCIES_YPOS);
  ili9341_set_foreground(LCD_BRIGHT_COLOR_RED);
#ifdef TINYSA4
  if (get_sweep_frequency(ST_STOP) > 2000000000ULL && setting.attenuate_x2 >= 16 ) {
    ili9341_drawstring("REDUCED LINEARITY", p2 - 18*7, FREQUENCIES_YPOS);
  }// else
   // ili9341_drawstring("                 ", p2 - 18*7, FREQUENCIES_YPOS);
#endif
}

#ifdef __SIGINT__
// "146.000 MHz": value, a space, the unit (Hz, kHz, MHz or GHz); dec = decimals shown
void sigint_hz(char *b, int n, freq_t f, int dec)
{
  static const char *const unit[] = { "Hz", "kHz", "MHz", "GHz" };
  int u = 0;
  freq_t div = 1;
  while (u < 3 && f >= div * 1000) { div *= 1000; u++; }
  // Round once at the displayed precision, including carries into the
  // whole part. A 471306667 Hz center must agree with the marker and Survey.
  if (!u) dec=0;
  bool compact=dec<0;
  if (compact || dec>3) dec=3;
  unsigned scale=dec==3?1000:dec==2?100:dec==1?10:1;
  unsigned value=(unsigned)((f*scale+div/2)/div);
  unsigned whole=value/scale, fr=value%scale;
  if (compact) {
    while (dec && fr%10==0) {
      fr/=10;
      dec--;
    }
  }
  switch (dec) {
  case 0:  plot_printf(b, n, "%u %s", whole, unit[u]); break;
  case 1:  plot_printf(b, n, "%u.%01u %s", whole, fr, unit[u]); break;
  case 2:  plot_printf(b, n, "%u.%02u %s", whole, fr, unit[u]); break;
  default: plot_printf(b, n, "%u.%03u %s", whole, fr, unit[u]); break;
  }
}

// Use the same endpoints for live and frozen sweeps. The middle slot is
// reserved for the current reading or the stored maximum of the selected row.
void spectrum_caption(const char *s,int color)
{
  if (get_sweep_frequency(ST_STOP)>2000000000ULL && setting.attenuate_x2>=16) {
    s="REDUCED LINEARITY";
    color=T_WARNING;
  }
  int mid=LCD_WIDTH/2,y=SCREEN_BOTTOM-20;
  ui_fill(mid-72,y,144,18,tk[T_BG]);
  ui_text(&sfont_s14,s,mid-ui_text_w(&sfont_s14,s)/2,y+2,tk[color],tk[T_BG]);
}

void sigint_draw_info_line(void)
{
  char a[24],b[24];
  freq_t ofs=setting.frequency_offset-FREQUENCY_SHIFT;
  int y=CHART_BOTTOM+3;
  int color=tk[ofs?T_WARNING:T_TEXT2];
  ui_fill(0,CHART_BOTTOM+1,LCD_WIDTH,SCREEN_BOTTOM-CHART_BOTTOM-1,tk[T_BG]);
  if (FREQ_IS_CW()) {
    sigint_hz(a,sizeof a,get_sweep_frequency(ST_CW)+ofs,3);
    plot_printf(b,sizeof b,"%.3Fs",(float)setting.actual_sweep_time_us/ONE_SECOND_TIME);
  } else if(FREQ_IS_CENTERSPAN()) {
    plot_printf(a,sizeof a,"CF %.3QHz",get_sweep_frequency(ST_CENTER)+ofs);
    plot_printf(b,sizeof b,"SPAN %.3QHz",get_sweep_frequency(ST_SPAN));
  } else {
    sigint_hz(a,sizeof a,get_sweep_frequency(ST_START)+ofs,-1);
    sigint_hz(b,sizeof b,get_sweep_frequency(ST_STOP)+ofs,-1);
  }
  ui_text(&sfont_s14,a,6,y,color,tk[T_BG]);
  ui_text(&sfont_s14,b,LCD_WIDTH-6-ui_text_w(&sfont_s14,b),y,color,tk[T_BG]);
  plot_printf(a,sizeof a,"RBW %.3QHz",(freq_t)actual_rbw_x10*100);
  spectrum_caption(a,T_TEXT);
}

#endif

// Draw battery level
#define BATTERY_TOP_LEVEL       4200
#define BATTERY_BOTTOM_LEVEL    3300
#define BATTERY_WARNING_LEVEL   3300
#define BATTERY_MID_LEVEL       3900

#ifdef __SIGINT__
#define SD_ICON_X (LCD_WIDTH - SIGINT_STATUS_W + 3)
#define SD_ICON_Y 1
#else
#define SD_ICON_X 4
#define SD_ICON_Y SD_CARD_START
#endif
static void draw_battery_status(void)
{
#ifdef __SIGINT__
  if (!(SD_Inserted() && SDIS_IS_ENABLED)) {
    SD_PowerOff();
#ifdef __DISABLE_HOT_INSERT__
    sd_card_inserted_at_boot = false;
#endif
  }
  extern int16_t sigint_vbat;
  sigint_vbat = adc_vbat_read();
  sigint_draw_status();                 // SD, battery and the other chips in the readout strip
  return;
#endif
#ifdef  __USE_SD_CARD__
static const uint8_t sd_icon [] = {
  _BMP16(0b1111111111111000),  //
  _BMP16(0b1000000000001000),  // 1
  _BMP16(0b1000000000001000),  // 2
  _BMP16(0b1000000000001000),  // 3
  _BMP16(0b1001100111001000),  // 4
  _BMP16(0b1010010100101000),  // 5
  _BMP16(0b1001000100101000),  // 6
  _BMP16(0b1000100100101000),  // 7
  _BMP16(0b1010010100101000),  // 8
  _BMP16(0b1001100111001000),  // 9
  _BMP16(0b0100000000001000),  //10
  _BMP16(0b0100000000001000),  //11
  _BMP16(0b1100000000001000),  //12
  _BMP16(0b1000000000001000),  //13
  _BMP16(0b0101010101011000),  //14
  _BMP16(0b0111111111111000)   //
  };
  if (SD_Inserted() && SDIS_IS_ENABLED) {
    ili9341_set_foreground(sd_repeat ? LCD_BRIGHT_COLOR_RED : LCD_BRIGHT_COLOR_GREEN);
    ili9341_blitBitmap(SD_ICON_X, SD_ICON_Y, 16, 16, sd_icon);
//  ili9341_drawstring("-SD-", x, SD_CARD_START);
  }
  else{
    ili9341_set_background(LCD_BG_COLOR);
    ili9341_fill(SD_ICON_X, SD_ICON_Y, 16, 16);
    SD_PowerOff();
#ifdef __DISABLE_HOT_INSERT__
    sd_card_inserted_at_boot = false;
#endif
  }
#endif
  int16_t vbat = adc_vbat_read();
  if (vbat <= 0)
    return;
  uint8_t string_buf[24];
  // Set battery color
  ili9341_set_foreground(vbat < BATTERY_WARNING_LEVEL ? LCD_LOW_BAT_COLOR : (vbat < BATTERY_MID_LEVEL ? LCD_TRACE_1_COLOR : LCD_NORMAL_BAT_COLOR));
  ili9341_set_background(LCD_BG_COLOR);

  // Prepare battery bitmap image
  // Battery top
  int x = 0;
  string_buf[x++] = 0b00000000;
  string_buf[x++] = 0b00111100;
  string_buf[x++] = 0b00111100;
  string_buf[x++] = 0b11111111;
  // Fill battery status
  for (int power=BATTERY_TOP_LEVEL; power > BATTERY_BOTTOM_LEVEL; ){
    if ((x&3) == 0) {string_buf[x++] = 0b10000001; continue;}
    string_buf[x++] = (power > vbat) ? 0b10000001 : // Empty line
                                       0b10111101;  // Full line
    power-=100;
  }
  // Battery bottom
  string_buf[x++] = 0b10000001;
  string_buf[x++] = 0b11111111;
  // Draw battery
#ifdef __SIGINT__
  ili9341_blitBitmap(LCD_WIDTH - 11, 1, 8, x, string_buf);   // voltage is on the INFO page
  sigint_draw_status();
#else
  ili9341_blitBitmap(7, BATTERY_START, 8, x, string_buf);
  plot_printf((char*)string_buf, sizeof string_buf, "%.2fv", vbat/1000.0);
  ili9341_drawstring((char*)string_buf, 1, BATTERY_START+x+3);
#endif
}

void
request_to_redraw_grid(void)
{
  redraw_request |= REDRAW_AREA;
}

void
redraw_frame(void)
{
  if (UI_OFF) return;
  ili9341_set_background(LCD_BG_COLOR);
  ili9341_clear_screen();
  draw_frequencies();
  draw_cal_status();
#ifdef __SIGINT__
  sigint_readout_force = true;
  sigint_draw_wf_scale();
  draw_sigint_bar();
  request_to_redraw_grid();             // the screen was cleared: every cell, gutter included
#endif
}

int display_test_pattern(pixel_t p)
{
  // write and read display, return false on fail.
  for (int h = 0; h < LCD_HEIGHT; h++) {
    // write test pattern to LCD
    for (int w = 0; w < LCD_WIDTH; w++)
      spi_buffer[w] = p;
    ili9341_bulk(0, h, LCD_WIDTH, 1);
    // Cleanup buffer
    memset(spi_buffer, 0, LCD_WIDTH * sizeof(pixel_t));
    // try read data
    ili9341_read_memory(0, h, LCD_WIDTH, 1, spi_buffer);
    // Check pattern from data    for (volatile int w = 0; w < LCD_WIDTH; w++)
    for (int w = 0; w < LCD_WIDTH; w++)
      if (spi_buffer[w] != p)
        return false;
  }
  return true;
}

int display_test(void)
{
#if 0
  if (!display_test_pattern(RGB565(0,0,0)))
      return false;
  if (!display_test_pattern(RGB565(255,255,255)))
      return false;
  if (!display_test_pattern(RGB565(255,0,0)))
      return false;
  if (!display_test_pattern(RGB565(0,255,0)))
      return false;
  if (!display_test_pattern(RGB565(0,0,255)))
      return false;
  if (!display_test_pattern(0xd200))
      return false;
#endif
#ifdef __CAPTURE_RLE8__
  capture_verify = true;    // the test pattern is not in the capture palette
#endif
  for (int h = 0; h < LCD_HEIGHT; h++) {
    // write test pattern to LCD
    for (int w = 0; w < LCD_WIDTH; w++)
      spi_buffer[w] = h*w; //(h<<8)+w;
    ili9341_bulk(0, h, LCD_WIDTH, 1);
    // Cleanup buffer
    memset(spi_buffer, 0, LCD_WIDTH * sizeof(pixel_t));
    // try read data
    ili9341_read_memory(0, h, LCD_WIDTH, 1, spi_buffer);
    // Check pattern from data
    for (volatile int w = 0; w < LCD_WIDTH; w++)
      if (spi_buffer[w] != (pixel_t) (h*w) )// ((h<<8)+w)) // WARNING: Comparison fails without typecast of (w*h) to pixel_t
        return false;
  }
  return true;
}

#define _USE_WATERFALL_PALETTE
#ifdef  _USE_WATERFALL_PALETTE
#include "waterfall.c"
#endif

#ifdef __CAPTURE_RLE8__
#ifndef _USE_WATERFALL_PALETTE
#error "__CAPTURE_RLE8__ needs _USE_WATERFALL_PALETTE"
#endif
// Add the colours drawn outside the LCD palette to the capture palette: the waterfall, and the
// traces, which draw_cell() ORs over each other and over the colours drawn before them
void plot_capture_colors(void)
{
  static const uint8_t below_traces[] = {LCD_BG_COLOR, LCD_HAM_COLOR, LCD_GRID_COLOR, LCD_TRIGGER_COLOR, LCD_GRID_VALUE_COLOR};
#ifdef __SIGINT__
  for (int i = 0; i < T_COUNT; i++)
    capture_palette_add(tk[i]);
  for (int i = 0; i < 32; i++)
    capture_palette_add(sigint_wf_color(i << 3));
#else
  for (uint32_t i = 0; i < ARRAY_COUNT(waterfall_palette); i++)
    capture_palette_add(waterfall_palette[i]);
#endif
  for (int traces = 1; traces < (1 << TRACES_MAX); traces++) {
    uint16_t c = 0;
    for (int t = 0; t < TRACES_MAX; t++)
      if (traces & (1 << t))
        c |= GET_PALTETTE_COLOR(LCD_TRACE_1_COLOR + t);
    for (uint32_t i = 0; i < ARRAY_COUNT(below_traces); i++)
      capture_palette_add(c | GET_PALTETTE_COLOR(below_traces[i]));
  }
}
#endif

#ifdef __SIGINT__
static int16_t sigint_wf_floor_x4 = -1;   // smoothed waterfall noise floor (row x4), -1 = unknown

// Waterfall colour for strength s (0 .. 255): 32 steps through the wf0 .. wf5 tokens
// (day: deep blue, blue, cyan, yellow, orange, red; night: black to red)
uint16_t sigint_wf_color(int s)
{
  static uint16_t lut[32];
  static int8_t lut_night = -1;
  if (lut_night != (int8_t)sigint_night) {
    lut_night = sigint_night;
    for (int q = 0; q < 32; q++) {
      int pos = q * 5 * 256 / 31, seg = pos >> 8, fr = pos & 255;
      if (seg >= 5) { seg = 4; fr = 256; }
      uint32_t a = ui_token_hex(T_WF0 + seg, sigint_night), b = ui_token_hex(T_WF0 + seg + 1, sigint_night);
      int r = (((a >> 16) & 255) * (256 - fr) + ((b >> 16) & 255) * fr) >> 8;
      int g = (((a >> 8) & 255) * (256 - fr) + ((b >> 8) & 255) * fr) >> 8;
      int bl = ((a & 255) * (256 - fr) + (b & 255) * fr) >> 8;
      lut[q] = RGB565(r, g, bl);
    }
  }
  if (s < 0) s = 0;
  if (s > 255) s = 255;
  return lut[s >> 3];
}

// The waterfall's colour scale in the gutter: six steps, HI at the top, LO at the bottom
void sigint_draw_wf_scale(void)
{
  if (!sigint_main_screen() || isFullScreenMode() || setting.waterfall == W_OFF || setting.level_meter ||
      sigint_walk_active())
    return;
  const int top = OFFSETY + graph_bottom, h = CHART_BOTTOM - top, x = OFFSETX + WIDTH + 5;
  if (h < 24) return;
  ui_fill(OFFSETX + WIDTH + 1, top, LCD_WIDTH - (OFFSETX + WIDTH + 1), h, tk[T_BG]);
  for (int i = 0; i < 6; i++) {
    int y0 = top + h * i / 6, y1 = top + h * (i + 1) / 6;
    ui_fill(x, y0, 10, y1 - y0, tk[T_WF5 - i]);
  }
  ui_text(&sfont_s10, "HI", x + 15, top, tk[T_TEXT2], tk[T_BG]);
  ui_text(&sfont_s10, "LO", x + 15, CHART_BOTTOM - 12, tk[T_TEXT2], tk[T_BG]);
}
#endif
static void update_waterfall(void){
#ifdef __SIGINT__
  if (sigint_walk_active() || !(sweep_mode&SWEEP_ENABLE)) return;
#endif
  int i = CHART_BOTTOM-1;
  int w_width = area_width < WIDTH ? area_width : WIDTH;
#ifdef __SIGINT__
  const int wf_top = OFFSETY + graph_bottom;
  // Never scroll samples from the old tuning under a new frequency axis.
  if (spectrum_clear_pending() && CHART_BOTTOM> wf_top)
    ui_fill(OFFSETX,wf_top,WIDTH,CHART_BOTTOM-wf_top,tk[T_BG]);
#else
  const int wf_top = graph_bottom;
#endif
//  START_PROFILE;
#ifdef TINYSA4
#define WATERFALL_MULTI (SPI_BUFFER_SIZE / WIDTH)
#ifdef __REFRESH_RLE__
  remote_hold = (auto_capture == 2);     // refresh rle: scroll as without remote, then push one "scrl"
  if (!auto_capture || remote_hold) {
#else
  if (!auto_capture) {
#endif
    for (i = CHART_BOTTOM-WATERFALL_MULTI; i>=wf_top; i-=WATERFALL_MULTI) {		// Scroll down WATERFALL_MULTI lines at once
      ili9341_read_memory(OFFSETX, i, w_width, WATERFALL_MULTI, spi_buffer);
      ili9341_bulk(OFFSETX, i+1, w_width, WATERFALL_MULTI);
    }
    i = CHART_BOTTOM-((CHART_BOTTOM-wf_top)/WATERFALL_MULTI)*WATERFALL_MULTI-1;
  }
#endif
  for (; i >=wf_top; i--) {        // Scroll down
    ili9341_read_memory(OFFSETX, i, w_width, 1, spi_buffer);
    ili9341_bulk(OFFSETX, i+1, w_width, 1);
  }
#ifdef __REFRESH_RLE__
  if (remote_hold) {                     // rows wf_top .. CHART_BOTTOM-1 moved down by dy
    remote_region_t rd = {"scrl\r\n", OFFSETX, wf_top, w_width, CHART_BOTTOM - wf_top};
    int16_t dy = 1;
    remote_hold = false;
    send_region(&rd, (uint8_t *)&dy, sizeof(dy));
  }
#endif
  index_y_t *index = NULL;
  for (int t=0;t<TRACES_MAX;t++) {                      // Find trace with active measurement
    if (IS_TRACE_ENABLE(t) && setting.average[t] == AV_OFF) {
      index = trace_index_y[t];
      break;
    }
  }
#ifdef __SIGINT__
  // All non-stored traces are sampled even when hidden. Reuse a live one
  // for the waterfall when the visible trace is holding historical peaks.
  if (!index && setting.average[0]==AV_MAX_HOLD) {
    for (int t=1;t<TRACES_MAX;t++) {
      if (!setting.stored[t] && setting.average[t]==AV_OFF &&
          !setting.normalized[t] && !setting.subtract[t]) {
        index=trace_index_y[t];
        trace_into_index_y_array(index,measured[t],sweep_points);
        break;
      }
    }
  }
#endif
  if (index == NULL) {
    for (int t=0;t<TRACES_MAX;t++) {                      // Find trace with measurement
      if (IS_TRACE_ENABLE(t)) {
        index = trace_index_y[t];
        break;
      }
    }
  }
  if (index == NULL)
    return;
  int j = 0;
#ifdef __SIGINT__
  for(int t=0;t<TRACES_MAX;t++) if(index==trace_index_y[t]) spectrum_row(t);
  // High-contrast waterfall: find this sweep's noise floor (the mean of the weaker half
  // of the points), smooth it over a few sweeps, and spread "floor .. floor + span" over
  // the whole colour range. The background goes dark and active signals stand out,
  // whatever the reference level is. Rows are in pixels: a bigger index is weaker.
  {
    int32_t sum = 0, n = 0;
    for (i = 0; i < sweep_points; i++) sum += index[i];
    const int mean = sum / (sweep_points ? sweep_points : 1);
    sum = 0;
    for (i = 0; i < sweep_points; i++)
      if (index[i] >= mean) { sum += index[i]; n++; }
    const int floor_now = n ? sum / n : mean;
    if (sigint_wf_floor_x4 < 0) sigint_wf_floor_x4 = floor_now * 4;
    else sigint_wf_floor_x4 += floor_now - sigint_wf_floor_x4 / 4;   // ~4-sweep average
  }
  const int wf_floor = sigint_wf_floor_x4 / 4;
  const int wf_span = graph_bottom / 3 > 12 ? graph_bottom / 3 : 12;   // about 30 dB on a 10 dB/div grid
#endif
  for (i=0; i< sweep_points; i++) {			// Add new topline
    uint16_t color;
#ifdef _USE_WATERFALL_PALETTE
    uint16_t y = _PALETTE_ALIGN(255 - graph_bottom + index[i]); // should be always in range 0 - graph_bottom
//    y = (uint8_t)i;  // for test
    if (y > 255)            // at start the index_y_t table could be empty leading to negative y
      break;
#ifdef __SIGINT__
    {
      int s = (wf_floor - (int)index[i]) * 255 / wf_span;   // 0 at the floor, 255 at floor + span
      if (s < 0) s = 0;
      if (s > 255) s = 255;
      s = 255 - ((255 - s) * (255 - s)) / 255;              // lift weak signals off the floor
      color = sigint_wf_color(s);
    }
#else
    color = waterfall_palette[y];
#endif
#elif 1
    uint16_t y = index[i]; // should be always in range 0 - graph_bottom
    uint16_t ratio = (graph_bottom - y)*4;
//    ratio = (i*2);    // Uncomment for testing the waterfall colors
    int16_t b = 255 - ratio;
    if (b > 255) b = 255;
    if (b < 0) b = 0;
    int16_t r = ratio - 255;
    if (r > 255) r = 255;
    if (r < 0) r = 0;
    int16_t g = 255 - b - r;
#define gamma_correct(X) X = (X < 64 ? X * 2 : X < 128 ? 128 + (X-64) : X < 192 ? 192 + (X - 128)/2 : 225 + (X - 192) / 4)
    gamma_correct(r);
    gamma_correct(g);
    gamma_correct(b);
    color = RGB565(r, g, b);
#else
    uint16_t y = SMALL_WATERFALL - index[i]* (graph_bottom == BIG_WATERFALL ? 2 : 1); // should be always in range 0 - graph_bottom *2 depends on height of scroll
    // Calculate gradient palette for range 0 .. 192
    // idx     r   g   b
    //   0 - 127   0   0
    //  32 - 255 127   0
    //  64 - 255 255 127
    //  96 - 255 255 255
    // 128 - 127 255 255
    // 160 -   0 127 255
    // 192 -   0   0 127
    // 224 -   0   0   0
//    y = (uint8_t)i;  // for test
         if (y <  32) color = RGB565( 127+((y-  0)*4),   0+((y-  0)*4),               0);
    else if (y <  64) color = RGB565(             255, 127+((y- 32)*4),   0+((y- 32)*4));
    else if (y <  96) color = RGB565(             255,             255, 127+((y- 64)*4));
    else if (y < 128) color = RGB565( 252-((y- 96)*4),             255,             255);
    else if (y < 160) color = RGB565( 124-((y-128)*4), 252-((y-128)*4),             255);
    else              color = RGB565(               0, 124-((y-160)*4), 252-((y-160)*4));

#endif
    while (j * sweep_points  < (i+1) * WIDTH) {   // Scale waterfall to WIDTH points
      spi_buffer[j++] = color;
    }
  }
  ili9341_bulk(OFFSETX, wf_top, w_width, 1);
//  STOP_PROFILE;
}
#if 0
//extern float peakLevel;
//extern float min_level;
//int w_max = -130;
//int w_min = 0;
uint8_t old_waterfall = 100;
void
set_waterfall(void)
{
  if (old_waterfall == setting.waterfall)
    return;
  old_waterfall = setting.waterfall;
  if (setting.waterfall == W_SMALL)       graph_bottom = SMALL_WATERFALL;
  else if (setting.waterfall == W_BIG)    graph_bottom = BIG_WATERFALL;
  else /*if (setting.waterfall == W_OFF)*/graph_bottom = NO_WATERFALL;
  _grid_y = graph_bottom / NGRIDY;
  area_height = AREA_HEIGHT_NORMAL;
  if (setting.waterfall != W_OFF){
    ili9341_set_background(LCD_BG_COLOR);
    ili9341_fill(OFFSETX, OFFSETY + graph_bottom, LCD_WIDTH - OFFSETX, CHART_BOTTOM - OFFSETY - graph_bottom);
  }
  request_to_redraw_grid();
}
#endif
void
disable_waterfall(void)
{
  setting.waterfall = W_OFF;
  set_level_meter_or_waterfall();
}

#ifdef __LEVEL_METER__
static void update_level_meter(void){
  if (level_text[0] == 0)
    return;
#ifdef __SIGINT__
  {
    const int x = OFFSETX + 4, xmax = OFFSETX + WIDTH, y = OFFSETY + graph_bottom + 4;
    const uint16_t bg = tk[T_BG];
    int e = ui_text2x(&sfont_m22, level_text, x, y, tk[T_TEXT], bg, xmax);
    if (e < xmax) ui_fill(e, y, xmax - e, 2 * sfont_m22.height, bg);
    const int y2 = y + 2 * sfont_m22.height + 4, h2 = CHART_BOTTOM - y2;
    if (freq_text[0] && h2 >= sfont_m22.height) {
      if (h2 >= 2 * sfont_m22.height && 2 * ui_text_w(&sfont_m22, freq_text) <= xmax - x) {
        e = ui_text2x(&sfont_m22, freq_text, x, y2, tk[T_TEXT2], bg, xmax);
        if (e < xmax) ui_fill(e, y2, xmax - e, 2 * sfont_m22.height, bg);
      } else {
        e = ui_text_clip(&sfont_m22, freq_text, x, y2, tk[T_TEXT2], bg, xmax);
        if (e < xmax) ui_fill(e, y2, xmax - e, sfont_m22.height, bg);
      }
    }
    return;
  }
#endif
  ili9341_set_background(LCD_BG_COLOR);
//  const int minimum_text_width = 6*5*7;
//  level_text[6] = 0;
//  if (area_width-minimum_text_width > 0)
//    ili9341_fill(OFFSETX+minimum_text_width, graph_bottom+1, area_width-minimum_text_width, CHART_BOTTOM - graph_bottom);
  ili9341_set_foreground(LCD_FG_COLOR);
  int x_max = area_width+OFFSETX-1;
#ifdef TINYSA4
  int  BIG_SIZE = (auto_capture?2:3);
#else
#define BIG_SIZE 2
#endif
  int w = ili9341_drawstring_size(level_text, OFFSETX + 3, OFFSETY + graph_bottom + 3,BIG_SIZE, x_max);         // TODO Size 4 does not transfer to remote desktop??????
  if (w < x_max)
    ili9341_fill(w, OFFSETY + graph_bottom+3, x_max - w, BIG_SIZE * wFONT_GET_HEIGHT);
#ifdef TINYSA4
  w = ili9341_drawstring_size(freq_text, OFFSETX + 3, OFFSETY + graph_bottom + 3 + BIG_SIZE * wFONT_STR_HEIGHT ,BIG_SIZE, x_max);         // TODO Size 4 does not transfer to remote desktop??????
  if (w < x_max)
    ili9341_fill(w, OFFSETY + graph_bottom+3+ BIG_SIZE * wFONT_STR_HEIGHT, x_max - w, BIG_SIZE * wFONT_GET_HEIGHT);
#endif
}

void
set_level_meter_or_waterfall(void)
{
#ifdef __SIGINT__
  if (sigint_walk_active())                             graph_bottom = WALK_GRAPH;
  else if (setting.level_meter)                         graph_bottom = SUPER_WATERFALL;
  else
#endif
  if (setting.waterfall == W_BIG
#ifdef TINYSA4
      || setting.level_meter
#endif
      )                                                 graph_bottom = BIG_WATERFALL;
  else if (setting.waterfall == W_SMALL
#ifndef TINYSA4
      || setting.level_meter
#endif
    )                                                    graph_bottom = SMALL_WATERFALL;
#ifdef TINYSA4
  else if (setting.waterfall == W_SUPER)                 graph_bottom = SUPER_WATERFALL;
#endif
  else                                                   graph_bottom = NO_WATERFALL;
  _grid_y = graph_bottom / NGRIDY;
  area_height = AREA_HEIGHT_NORMAL;
  if ((setting.waterfall != W_OFF || setting.level_meter
#ifdef __SIGINT__
       || sigint_walk_active()
#endif
      ) && !UI_OFF
#ifdef __SIGINT__
      && !isFullScreenMode()            // never paint over an open tile menu
#endif
      ){
    ili9341_set_background(LCD_BG_COLOR);
    ili9341_fill(OFFSETX, OFFSETY + graph_bottom, LCD_WIDTH - OFFSETX, CHART_BOTTOM - OFFSETY - graph_bottom);
  }
#ifdef __SIGINT__
  sigint_readout_force = true;          // readout strip cleared or moved
  spectrum_reset();
  sigint_wf_floor_x4 = -1;              // new graph height: learn the floor again
  sigint_draw_wf_scale();
#endif
  request_to_redraw_grid();
}

void
disable_level_meter(void)
{
  setting.level_meter = false;
  set_level_meter_or_waterfall();
}
#endif

void
plot_init(void)
{
  redraw_request|= REDRAW_AREA | REDRAW_BATTERY | REDRAW_CAL_STATUS | REDRAW_FREQUENCY;
  draw_all(true);
}

#pragma GCC pop_options
