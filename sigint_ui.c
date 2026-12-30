/*
 * Radio Recce SA: drawing kit for the 2026-12 UI redesign.
 *
 * Colour tokens (Normal, Night and Sunlight), the two new faces (Barlow Semi Condensed for labels,
 * B612 Mono for readouts) as 1-bit bitmaps, the one-colour icons, and the few shapes the
 * design is built from: rounded boxes with an outline, the jog-highlight ring, toggles,
 * radio dots and status chips. Everything is drawn opaque, once, straight to the LCD;
 * no screen-sized buffers (spi_buffer holds at most a few rows).
 */
#include "ch.h"
#include "hal.h"
#include "nanovna.h"
#include <string.h>

#ifdef __SIGINT__
#include "field_pixels.h"

// ---- colour tokens ------------------------------------------------------------------
// Expand six colour stops to the same 32 RGB565 samples at compile time.
// Paused history reads the indices back from the display.
#define CHANNEL(a,b,shift,f) ((((a>>shift)&255)*(256-(f))+((b>>shift)&255)*(f))>>8)
#define MIX(a,b,q) RGB565(CHANNEL(a,b,16,(q)*1280/31%256), \
                          CHANNEL(a,b,8,(q)*1280/31%256), CHANNEL(a,b,0,(q)*1280/31%256))
#define SIX(a,b,q) MIX(a,b,q),MIX(a,b,q+1),MIX(a,b,q+2),MIX(a,b,q+3),MIX(a,b,q+4),MIX(a,b,q+5)
#define THEME(a,b,c,d,e,f,...) { {__VA_ARGS__, \
  RGBHEX(a),RGBHEX(b),RGBHEX(c),RGBHEX(d),RGBHEX(e),RGBHEX(f)}, \
  {RGBHEX(a),SIX(a,b,1),SIX(b,c,7),SIX(c,d,13),SIX(d,e,19),SIX(e,f,25),RGBHEX(f)} }

static const struct {
  uint16_t colors[T_COUNT], waterfall[32];
} themes[] = {
  // Normal
  THEME(0x000A40,0x0050C8,0x00B4B4,0xE6E600,0xFF8200,0xFF2000,
    RGBHEX(0x0B1219), RGBHEX(0x14202B), RGBHEX(0x24323F), RGBHEX(0x526778),
    RGBHEX(0xE8EEF2), RGBHEX(0xA9B8C6), RGBHEX(0xFFD230), RGBHEX(0x0B1219),
    RGBHEX(0xFF6B4A), RGBHEX(0xFF6B4A), RGBHEX(0xFFD230), RGBHEX(0xFFD230),
    RGBHEX(0x1E2A36), RGBHEX(0xE8EEF2), RGBHEX(0xFFD230), RGBHEX(0x30D158)),
  // Night
  THEME(0x000000,0x300000,0x760000,0x980000,0xD00000,0xFF0000,
    RGBHEX(0x000000), RGBHEX(0x080000), RGBHEX(0x380000), RGBHEX(0x760000),
    RGBHEX(0xFF0000), RGBHEX(0xDF0000), RGBHEX(0xFF0000), RGBHEX(0x000000),
    RGBHEX(0xD80000), RGBHEX(0xFF0000), RGBHEX(0xFF0000), RGBHEX(0xFF0000),
    RGBHEX(0x300000), RGBHEX(0xFF0000), RGBHEX(0xFF0000), RGBHEX(0xDF0000)),
  // Sunlight
  THEME(0xEEF6FF,0xC4DCF0,0x0085BB,0x00AC76,0xFFAC00,0xCB0015,
    RGBHEX(0xFFFFFF), RGBHEX(0xFFFFFF), RGBHEX(0xC9DCEC), RGBHEX(0x122231),
    RGBHEX(0x000000), RGBHEX(0x12202A), RGBHEX(0x003994), RGBHEX(0xFFFFFF),
    RGBHEX(0xA51000), RGBHEX(0xA51000), RGBHEX(0x9C0800), RGBHEX(0x002480),
    RGBHEX(0xB1C1CC), RGBHEX(0x820000), RGBHEX(0x00226C), RGBHEX(0x005B27)),
};
#undef THEME
#undef SIX
#undef MIX
#undef CHANNEL

uint16_t tk[T_COUNT];
static const uint16_t *waterfall_colors;

__attribute__((noinline,used,externally_visible)) void ui_theme(bool night)
{
  sigint_night=night;
  unsigned mode=night ? 1 : sigint_sunlight ? 2 : 0;
  memcpy(tk,themes[mode].colors,sizeof tk);
  waterfall_colors=themes[mode].waterfall;
}

uint16_t sigint_wf_color(int s)
{
  if (s<0) s=0;
  if (s>255) s=255;
  return waterfall_colors[s>>3];
}

// ---- fills and boxes -------------------------------------------------------------------
void ui_fill(int x, int y, int w, int h, uint16_t c)
{
  if (w <= 0 || h <= 0) return;
  background_color = c;
  ili9341_fill(x, y, w, h);
}

// Is (xx, yy) inside a w x h rectangle with corner radius r? (pixel centres)
static bool in_rrect(int xx, int yy, int w, int h, int r)
{
  if (xx < 0 || yy < 0 || xx >= w || yy >= h) return false;
  if (r <= 0) return true;
  int dx = xx < r ? 2 * (r - xx) - 1 : (xx >= w - r ? 2 * (xx - (w - r)) + 1 : 0);
  int dy = yy < r ? 2 * (r - yy) - 1 : (yy >= h - r ? 2 * (yy - (h - r)) + 1 : 0);
  if (dx == 0 || dy == 0) return true;
  return dx * dx + dy * dy <= 4 * r * r + 2 * r;     // a hair outside the circle: fuller corners
}

// One rounded box: outline bw px in 'border', inside 'fill', corner pixels outside the
// rounding in 'outside'. bw = 0: no outline. Rows with corners go out as pixel rows,
// the straight middle as three or four plain fills.
void ui_box(int x, int y, int w, int h, int r, int bw, uint16_t border, uint16_t fill, uint16_t outside)
{
  if (w <= 0 || h <= 0) return;
  if (sigint_sunlight && bw==1 && w>28 && h>28) bw=2;
  int edge = r > bw ? r : bw;
  if (2 * edge > h) edge = (h + 1) / 2;
  int ir = r - bw; if (ir < 0) ir = 0;
  int rows_per = SPI_BUFFER_SIZE / w;
  if (rows_per < 1) rows_per = 1;
  for (int part = 0; part < 2; part++) {               // top band, bottom band
    int y0 = part ? h - edge : 0, y1 = part ? h : edge;
    if (part && y0 < edge) y0 = edge;
    for (int yy = y0; yy < y1; ) {
      int n = y1 - yy; if (n > rows_per) n = rows_per;
      pixel_t *p = spi_buffer;
      for (int k = 0; k < n; k++)
        for (int xx = 0; xx < w; xx++) {
          uint16_t c = outside;
          if (in_rrect(xx, yy + k, w, h, r))
            c = (bw == 0 || in_rrect(xx - bw, yy + k - bw, w - 2 * bw, h - 2 * bw, ir)) ? fill : border;
          *p++ = c;
        }
      ili9341_bulk(x, y + yy, w, n);
      yy += n;
    }
  }
  int mh = h - 2 * edge;
  if (mh > 0) {
    if (bw) {
      ui_fill(x, y + edge, bw, mh, border);
      ui_fill(x + w - bw, y + edge, bw, mh, border);
    }
    ui_fill(x + bw, y + edge, w - 2 * bw, mh, fill);
  }
}

// Jog highlight: a 2 px ring in the focus colour on the element's outer bounds (radius 8)
// and a 2 px gap; the caller then draws the element 4 px smaller on each side, radius 4,
// with T_BG as its 'outside' colour (that paints its own corners). Only the 4 px frame
// around the element is drawn here.
static void ring_region(int x, int y, int w, int h, int rx, int ry, int rw, int rh, uint16_t outside)
{
  int rows_per = SPI_BUFFER_SIZE / rw;
  for (int yy = ry; yy < ry + rh; ) {
    int n = ry + rh - yy; if (n > rows_per) n = rows_per;
    pixel_t *p = spi_buffer;
    for (int k = 0; k < n; k++)
      for (int xx = rx; xx < rx + rw; xx++) {
        uint16_t c = outside;
        if (in_rrect(xx, yy + k, w, h, 8))
          c = in_rrect(xx - 2, yy + k - 2, w - 4, h - 4, 6) ? tk[T_BG] : tk[T_FOCUS];
        *p++ = c;
      }
    ili9341_bulk(x + rx, y + yy, rw, n);
    yy += n;
  }
}

void ui_focus_ring(int x, int y, int w, int h, uint16_t outside)
{
  ring_region(x, y, w, h, 0, 0, w, 4, outside);            // top band with the corners
  ring_region(x, y, w, h, 0, h - 4, w, 4, outside);        // bottom band
  ring_region(x, y, w, h, 0, 4, 4, 4, outside);            // corner ends of the sides
  ring_region(x, y, w, h, w - 4, 4, 4, 4, outside);
  ring_region(x, y, w, h, 0, h - 8, 4, 4, outside);
  ring_region(x, y, w, h, w - 4, h - 8, 4, 4, outside);
  ui_fill(x, y + 8, 2, h - 16, tk[T_FOCUS]);
  ui_fill(x + w - 2, y + 8, 2, h - 16, tk[T_FOCUS]);
  ui_fill(x + 2, y + 8, 2, h - 16, tk[T_BG]);
  ui_fill(x + w - 4, y + 8, 2, h - 16, tk[T_BG]);
}

// ---- text ---------------------------------------------------------------------------
// Synchronous LCD source, never used directly for DMA. Each dictionary
// entry uses only earlier codes. The generator checks depth and image size.
static const uint8_t *ui_pixels(const uint8_t *bits, unsigned entry, int height)
{
  static uint8_t glyph[108] __attribute__((section(".ram4.glyph")));
  uint8_t pending[12];
  const uint8_t *src=bits+(entry>>5);
  int n=0, len=height*(((entry&31)+7)/8);
  for (int i=0;i<len;i++) {
    unsigned c=n?pending[--n]:*src++;
    while (c>64) {
      const uint8_t *pair=pixel_pairs+2*(c-65);
      pending[n++]=pair[1];
      c=pair[0];
    }
    glyph[i]=c==64?*src++:pixel_alphabet[c];
  }
  return glyph;
}

static uint16_t ui_entry(const sfont_t *f, uint8_t c)
{
  if (c<f->first || c>f->last) c=f->last>='?'?'?':f->first;
  return f->entries[c-f->first];
}

const uint8_t *ui_glyph(const sfont_t *f, uint8_t c, int *adv)
{
  unsigned entry=ui_entry(f,c);
  *adv=entry&31;
  return ui_pixels(f->bits,entry,f->height);
}

int ui_char_w(const sfont_t *f, uint8_t c)
{
  return ui_entry(f,c)&31;
}

// Width of s up to the end, a '\n' or a '\b'
int ui_text_w(const sfont_t *f, const char *s)
{
  int w = 0;
  for (; *s && *s != '\n' && *s != '\b'; s++)
    w += ui_char_w(f, (uint8_t)*s);
  return w;
}

// Draw s at (x, y) (top of the line cell) up to '\0', '\n' or '\b'; nothing past xmax.
// Returns the x after the last glyph drawn.
int ui_text_clip(const sfont_t *f, const char *s, int x, int y, uint16_t fg, uint16_t bg, int xmax)
{
  foreground_color = fg;
  background_color = bg;
  for (; *s && *s != '\n' && *s != '\b'; s++) {
    int a;
    const uint8_t *g = ui_glyph(f, (uint8_t)*s, &a);
    if (x + a > xmax || x + a > LCD_WIDTH) break;
    ili9341_blitBitmap(x, y, a, f->height, g);
    x += a;
  }
  return x;
}

int ui_text(const sfont_t *f, const char *s, int x, int y, uint16_t fg, uint16_t bg)
{
  return ui_text_clip(f, s, x, y, fg, bg, LCD_WIDTH);
}

// Double size (the walk-down number): each glyph in bands of rows that fit spi_buffer
int ui_text2x(const sfont_t *f, const char *s, int x, int y, uint16_t fg, uint16_t bg, int xmax)
{
  for (; *s && *s != '\n'; s++) {
    int a;
    const uint8_t *g = ui_glyph(f, (uint8_t)*s, &a);
    int W = 2 * a, bpr = (a + 7) / 8;
    if (x + W > xmax || x + W > LCD_WIDTH) break;
    int band = SPI_BUFFER_SIZE / W / 2;             // source rows per band (each drawn twice)
    for (int r0 = 0; r0 < f->height; r0 += band) {
      int n = f->height - r0; if (n > band) n = band;
      ili9341_bulk_finish();
      pixel_t *p = spi_buffer;
      for (int r = r0; r < r0 + n; r++) {
        const uint8_t *row = g + r * bpr;
        pixel_t *line = p;
        for (int c = 0; c < a; c++) {
          uint16_t v = (row[c >> 3] & (0x80 >> (c & 7))) ? fg : bg;
          *p++ = v; *p++ = v;
        }
        memcpy(p, line, W * sizeof(pixel_t));
        p += W;
      }
      ili9341_bulk(x, y + 2 * r0, W, 2 * n);
    }
    x += W;
  }
  return x;
}

// ---- icons, toggles, radio dots, chips -------------------------------------------------
void ui_icon(int id, int x, int y, uint16_t fg, uint16_t bg)
{
  if (id < 0 || id >= SI_COUNT) return;
  foreground_color = fg;
  background_color = bg;
  int w=ui_icon_size(id);
  ili9341_blitBitmap(x,y,w,w,ui_pixels(icons_bits,icons_entries[id],w));
}

int ui_icon_size(int id) { return (id >= 0 && id < SI_COUNT) ? (icons_entries[id]&31) : 0; }

// Toggle: 26 x 14 pill, 1 px outline; knob 8 px, left (off, text2) or right (on, filled accent)
void ui_toggle(int x, int y, bool on, uint16_t tile_bg)
{
  uint16_t edge = on ? tk[T_ACCENT] : tk[T_TEXT2];
  ui_box(x, y, 26, 14, 7, 1, edge, on ? tk[T_ACCENT] : tile_bg, tile_bg);
  ui_box(x + (on ? 15 : 3), y + 3, 8, 8, 4, 0, 0, on ? tk[T_ON_ACCENT] : tk[T_TEXT2], on ? tk[T_ACCENT] : tile_bg);
}

// One-of-many: 14 px ring (2 px), 6 px dot when selected
void ui_radio(int x, int y, bool sel, uint16_t tile_bg)
{
  uint16_t c = sel ? tk[T_ACCENT] : tk[T_TEXT2];
  ui_box(x, y, 14, 14, 7, 2, c, tile_bg, tile_bg);
  if (sel) ui_box(x + 4, y + 4, 6, 6, 3, 0, 0, c, tile_bg);
}

// Status chip: 20 px tall, radius 4, 1 px outline, optional 16 px icon + 10 px text.
// filled: the chip is the colour, icon and text in onAccent. Returns its width.
int ui_chip(int x, int y, int w, int icon, const char *text, uint16_t col, bool filled)
{
  uint16_t bg = tk[T_BG];
  uint16_t fill = filled ? col : bg, fg = filled ? tk[T_ON_ACCENT] : col;
  ui_box(x, y, w, 20, 4, 1, filled ? col : (col == tk[T_TEXT] ? tk[T_OUTLINE] : col), fill, bg);
  int tw = text ? ui_text_w(&sfont_s10, text) : 0;
  int iw = icon >= 0 ? 16 : 0;
  int cw = iw + (iw && tw ? 2 : 0) + tw;
  int cx = x + (w - cw) / 2;
  if (iw) { ui_icon(icon, cx, y + 2, fg, fill); cx += 18; }
  if (tw) ui_text(&sfont_s10, text, cx, y + 4, fg, fill);
  return w;
}
#endif // __SIGINT__

#ifdef __SIGINT__
// ---- components -------------------------------------------------------------------------
// Button (bottom bar, keypad keys, pop-up actions): icon over a label, centred.
// Radius 6, 1 px outline; ON = accent fill, REC = recording fill, BACK = bg + 2 px text2
// outline. With the jog highlight the ring takes the outer 4 px and the button is drawn
// inside it with radius 4.
void ui_button(int x, int y, int w, int h, int icon, const char *label, const sfont_t *f,
               int style, bool focus)
{
  uint16_t fill = tk[T_SURFACE], edge = tk[T_OUTLINE], fg = tk[T_TEXT];
  int bw = 1;
  switch (style) {
  case UB_ON:      fill = edge = tk[T_ACCENT]; fg = tk[T_ON_ACCENT]; break;
  case UB_REC:     fill = edge = tk[T_REC];    fg = tk[T_ON_ACCENT]; break;
  case UB_WARN:    fill = edge = tk[T_WARNING]; fg = tk[T_ON_ACCENT]; break;
  case UB_PRESSED: fill = tk[T_SURFACE_HI]; edge = tk[T_TEXT]; break;
  case UB_BACK:    fill = tk[T_BG]; edge = tk[T_TEXT2]; bw = 2; break;
  case UB_DIM:
    if (label) {
      fill = tk[T_BG];
      fg = edge = sigint_sunlight ? RGBHEX(0x717C86) : tk[T_OUTLINE];
    }
    break;
  }
  int r = 6;
  if (focus) {
    ui_focus_ring(x, y, w, h, tk[T_BG]);
    x += 4; y += 4; w -= 8; h -= 8; r = 4;
  }
  ui_box(x, y, w, h, r, bw, edge, fill, tk[T_BG]);
  int ih = icon >= 0 ? ui_icon_size(icon) : 0;
  int lines = 0;
  for (const char *p = label; p && *p; p++) if (*p == '\n') lines++;
  if (label && *label) lines++;
  int th = ih + (ih && lines ? 2 : 0) + lines * f->height;
  int cy = y + (h - th) / 2;
  if (ih) { ui_icon(icon, x + (w - ih) / 2, cy, style==UB_NORMAL?tk[T_ACCENT]:fg, fill); cy += ih + 2; }
  for (const char *p = label; p && *p; ) {
    const sfont_t *lf = f;
    int tw = ui_text_w(lf, p);
    if (tw > w - 4 && f == &sfont_s14) { lf = &sfont_s10; tw = ui_text_w(lf, p); }
    int tx = x + (w - tw) / 2; if (tx < x + 2) tx = x + 2;
    ui_text_clip(lf, p, tx, cy + (f->height - lf->height) / 2, fg, fill, x + w - 2);
    cy += f->height;
    while (*p && *p != '\n') p++;
    if (*p) p++;
  }
}

// Tile (menu pages): label top-left (up to 3 lines), value bottom-left, state bottom-right.
// The label text is "LINE1\nLINE2\bVALUE": after '\b' comes the value line.
void ui_tile(int x, int y, int w, int h, const char *text, int kind, bool on, bool focus, bool dim)
{
  int pad = 7, bw = 1, r = 6;
  uint16_t fill = tk[T_SURFACE], edge = tk[T_OUTLINE];
  if (kind == UT_BACK)       { fill = tk[T_BG]; edge = tk[T_TEXT2]; bw = 2; pad = 6; }
  else if (on)               { edge = tk[T_ACCENT]; bw = 2; pad = 6; }
  else if (kind == UT_TITLE) { fill = edge = tk[T_BG]; }
  if (kind == UT_PRESSED)    { fill = tk[T_SURFACE_HI]; edge = tk[T_TEXT]; }
  if (focus) {
    ui_focus_ring(x, y, w, h, tk[T_BG]);
    x += 4; y += 4; w -= 8; h -= 8; r = 4;
    if (pad > 5) pad -= 2;
  }
  ui_box(x, y, w, h, r, bw, edge, fill, tk[T_BG]);
  uint16_t fg = dim ? tk[T_TEXT2] : tk[T_TEXT];
  int ty = y + pad, xmax = x + w - pad;
  const char *p = text ? text : "";
  while (*p == ' ') p++;
  int tx = x + pad;
  if (kind == UT_BACK) {                         // back arrow before the label
    ui_icon(SI_BACK, tx, ty - 2, tk[T_TEXT], fill);
    tx += 20 + 6;
  }
  // value line: after the first '\b'
  const char *val = strchr(p, '\b');
  int vh = val ? sfont_s14.height : 0;
  int label_bottom = y + h - pad - vh;
  int lines = 1;
  for (const char *q = p; *q && *q != '\b'; q++) if (*q == '\n') lines++;
  const bool small = lines * 16 > label_bottom - ty && lines * 12 <= label_bottom - ty;   // short tile
  const int pitch = small ? 12 : 16;
  while (*p && *p != '\b') {
    if (ty + pitch > label_bottom && ty != y + pad) break;
    while (*p == ' ') p++;
    const sfont_t *lf = small ? &sfont_s10 : &sfont_s14;
    if (ui_text_w(lf, p) > xmax - tx) lf = &sfont_s10;
    ui_text_clip(lf, p, tx, ty + (pitch - lf->height) / 2, fg, fill, xmax);
    ty += pitch;
    while (*p && *p != '\n' && *p != '\b') p++;
    if (*p == '\n') p++;
    tx = x + pad;
  }
  int ind_w = kind == UT_TOGGLE ? 26 + 4 : (kind == UT_RADIO ? 14 + 4 : (kind == UT_SUB ? 16 + 2 : 0));
  if (val) {
    val++;
    while (*val == ' ') val++;
    uint16_t vc = on && kind == UT_TOGGLE ? tk[T_ACCENT] : tk[T_TEXT2];
    const sfont_t *lf = &sfont_s14;
    if (ui_text_w(lf, val) > xmax - ind_w - (x + pad)) lf = &sfont_s10;
    int vy = y + h - pad - 16;
    if (vy < ty) vy = ty;
    ui_text_clip(lf, val, x + pad, vy + (16 - lf->height) / 2, vc, fill, xmax - ind_w);
  }
  int by = y + h - pad;
  switch (kind) {
  case UT_TOGGLE: ui_toggle(xmax - 26, by - 14, on, fill); break;
  case UT_RADIO:  ui_radio(xmax - 14, by - 14, on, fill); break;
  case UT_SUB:    ui_icon(SI_CHEV, xmax - 16, by - 16, tk[T_TEXT2], fill); break;
  }
}

// Message pop-up: 360 x 88 landscape, 296 x 96 portrait, centred, radius 8, 2 px outline,
// 28 px title strip. warn: amber outline and strip, warning icon and a text line.
// Blank where the pop-up was: the graph redraws itself, but the waterfall rows under
// the box are only scrolled, so its outline would stay there.
void ui_popup_clear(void)
{
  int w = LCD_WIDTH > LCD_HEIGHT ? 360 : 296, h = LCD_WIDTH > LCD_HEIGHT ? 88 : 96;
  ui_fill((LCD_WIDTH - w) / 2, (LCD_HEIGHT - h) / 2, w, h, tk[T_BG]);
}

void ui_popup(const char *title, const char *text, bool warn)
{
  int w = LCD_WIDTH > LCD_HEIGHT ? 360 : 296, h = LCD_WIDTH > LCD_HEIGHT ? 88 : 96;
  int x = (LCD_WIDTH - w) / 2, y = (LCD_HEIGHT - h) / 2;
  uint16_t edge = warn ? tk[T_WARNING] : tk[T_TEXT];
  // the box in three parts so nothing is drawn twice: outline + strip + body
  ui_box(x, y, w, h, 8, 2, edge, tk[T_SURFACE], tk[T_BG]);
  uint16_t sc = warn ? tk[T_WARNING] : tk[T_SURFACE_HI];
  ui_fill(x + 2, y + 2, w - 4, 28 - 2, sc);
  ui_box(x + 2, y + 2, w - 4, 8, 0, 0, 0, sc, sc);
  ui_text_clip(&sfont_s14, title, x + 12, y + 2 + 5, warn ? tk[T_ON_ACCENT] : tk[T_TEXT], sc, x + w - 8);
  int by = y + 30, bh = h - 32;
  const sfont_t *f = warn ? &sfont_s14 : &sfont_m22;
  int tw = ui_text_w(f, text);
  if (tw > w - 16) { f = &sfont_s14; tw = ui_text_w(f, text); }
  if (tw > w - 16) { f = &sfont_s10; tw = ui_text_w(f, text); }
  int iw = warn ? 24 + 10 : 0;
  int tx = x + (w - tw - iw) / 2;
  if (tx < x + 8) tx = x + 8;
  if (warn) { ui_icon(SI_WARN, tx, by + (bh - 24) / 2, tk[T_WARNING], tk[T_SURFACE]); tx += iw; }
  ui_text_clip(f, text, tx, by + (bh - f->height) / 2, tk[T_TEXT], tk[T_SURFACE], x + w - 6);
  // second line (after '\n'), small
  const char *nl = strchr(text, '\n');
  if (nl) {
    nl++;
    int w2 = ui_text_w(&sfont_s10, nl);
    if (w2>w-16) w2=w-16;
    ui_text_clip(&sfont_s10, nl, x + (w - w2) / 2, y + h - 16, tk[T_TEXT2], tk[T_SURFACE], x + w - 6);
  }
}

#ifdef __SIGINT_UIDEMO__
// Stage-1 check: the component sheet, drawn from the console ("uidemo")
void sigint_ui_demo(void)
{
  ui_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, tk[T_BG]);
  ui_text(&sfont_s14, "COMPONENTS", 6, 4, tk[T_TEXT], tk[T_BG]);
  ui_button(6, 24, 62, 52, SI_MENU, "MENU", &sfont_s14, UB_NORMAL, false);
  ui_button(74, 24, 62, 52, SI_PEAK, "PEAK", &sfont_s14, UB_NORMAL, true);
  ui_button(142, 24, 62, 52, SI_HOLD, "HOLD", &sfont_s14, UB_ON, false);
  ui_button(210, 24, 62, 52, SI_REC, "REC", &sfont_s14, UB_REC, false);
  ui_button(278, 24, 72, 52, SI_NIGHT, "NIGHT", &sfont_s14, UB_NORMAL, false);
  ui_button(356, 24, 112, 52, SI_BACK, "BACK", &sfont_s14, UB_BACK, false);
  ui_tile(6, 82, 112, 90, "PAUSE", UT_PLAIN, false, false, false);
  ui_tile(124, 82, 112, 90, "LISTEN\bOFF", UT_TOGGLE, false, false, false);
  ui_tile(242, 82, 112, 90, "WATERFALL\bON", UT_TOGGLE, true, false, false);
  ui_tile(360, 82, 112, 90, "4 MARKERS", UT_RADIO, true, false, false);
  ui_tile(6, 178, 112, 90, "WATCH\bEVERY 1s", UT_SUB, false, false, false);
  ui_tile(124, 178, 112, 90, "ALARM\nLEVEL\b-60.0 dBm", UT_SUB, false, true, false);
  ui_tile(242, 178, 112, 90, "BACK", UT_BACK, false, false, false);
  int x = 360;
  ui_chip(x, 178, 40, SI_SD, "OK", tk[T_TEXT], false);
  ui_chip(x + 44, 178, 46, SI_BATT, "82", tk[T_TEXT], false);
  ui_chip(x, 202, 32, -1, "CLK?", tk[T_WARNING], false);
  ui_chip(x + 36, 202, 62, SI_REC16, "12:34", tk[T_REC], true);
  ui_chip(x, 226, 28, SI_BELL, NULL, tk[T_ACCENT], false);
  ui_chip(x + 32, 226, 28, SI_LOG, NULL, tk[T_ACCENT], false);
  ui_chip(x + 64, 226, 46, SI_SD, "ERR", tk[T_ALARM], true);
  ui_text(&sfont_m32, "146.520", 6, 274, tk[T_TEXT], tk[T_BG]);
  ui_text(&sfont_m22, "-72.4", 170, 280, tk[T_TEXT], tk[T_BG]);
  ui_text2x(&sfont_m32, "-9.5", 250, 250, tk[T_TEXT], tk[T_BG], LCD_WIDTH);
}
void sigint_ui_demo_popup(bool warn)
{
  if (warn) ui_popup("NO CARD", "NOTHING IS LOGGED", true);
  else      ui_popup("SENT TO RX", "146.520000 MHz", false);
}
#endif
#endif // __SIGINT__
