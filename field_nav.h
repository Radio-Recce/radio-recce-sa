// Physical Home target shared by Spectrum, menus and Survey in either orientation.
#pragma once
#define HOME_X 6
#define HOME_Y (LCD_HEIGHT - 56)
#define HOME_W (LCD_WIDTH == 320 ? 72 : 64)
#define HOME_H 52

// Use the same rectangles for drawing, direct taps and a paused survey.
enum { HOME_SURVEY_TILE, HOME_WATCH_TILE, HOME_HUNT_TILE, HOME_COMPARE_TILE,
       HOME_SPECTRUM_TILE, HOME_SETTINGS_TILE, HOME_TILES };
typedef struct { int x,y,w,h; } home_rect;
static home_rect home_bounds(int i)
{
  int cols=LCD_WIDTH==320?2:3;
  int col=(LCD_WIDTH-6)/cols, row=(LCD_HEIGHT-56)/(HOME_TILES/cols);
  return (home_rect){6+i%cols*col,56+i/cols*row,col-6,row-6};
}
