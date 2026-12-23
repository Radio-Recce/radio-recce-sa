static uint16_t file_count;
static uint16_t page_count;
static uint16_t current_page;
static uint16_t sel_mode;
#ifdef __SIGINT__
static bool from_data_files(void);
static bool browse_only;
static int8_t browser_caller;
static void browser_return(void)
{
  selection=browser_caller;
  ui_mode_menu();
}
#else
#define browse_only false
#endif

// Buttons in browser
enum {FILE_BUTTON_LEFT = 0, FILE_BUTTON_RIGHT, FILE_BUTTON_EXIT, FILE_BUTTON_DEL, FILE_BUTTON_REN,
#ifdef __SIGINT__
      FILE_BUTTON_HOME, FILE_BUTTON_HELP,
#endif
      FILE_BUTTON_FILE};
// Button position on screen
typedef struct  {
  uint16_t x;
  uint16_t y;
  uint16_t w;
  uint8_t  h;
  uint8_t  ofs;
} browser_btn_t;
#ifdef __SIGINT__
// The positions follow the screen orientation: filled from the table below on entry.
static browser_btn_t browser_btn[FILE_BUTTON_FILE + 1];
static void browser_btn_update(void) {
  // Keep Home and Help at the edges, with paging separate from Back.
  const int cols=browse_only?4:6;
  const int order[]={1,2,0,3,4,0,cols-1};
  for (int i=0;i<FILE_BUTTON_FILE;i++) {
    int x=order[i]*LCD_WIDTH/cols;
    browser_btn[i]=(browser_btn_t){x,LCD_HEIGHT-FILE_BOTTOM_HEIGHT,(order[i]+1)*LCD_WIDTH/cols-x,FILE_BOTTOM_HEIGHT,0};
  }
  browser_btn[FILE_BUTTON_EXIT]=(browser_btn_t){LCD_WIDTH-74,0,70,56,0};
  browser_btn[FILE_BUTTON_FILE]=(browser_btn_t){0,56,LCD_WIDTH/FILES_COLUMNS,(LCD_HEIGHT-FILE_BOTTOM_HEIGHT-56)/FILES_ROWS,5};
}
#else
static const browser_btn_t browser_btn[] = {
  [FILE_BUTTON_LEFT] = {         0  + 80, LCD_HEIGHT - FILE_BOTTOM_HEIGHT, LCD_WIDTH/2 -120, FILE_BOTTOM_HEIGHT, (LCD_WIDTH/2 -120 - FONT_WIDTH)/2}, // < previous
  [FILE_BUTTON_RIGHT]= {LCD_WIDTH/2 + 40, LCD_HEIGHT - FILE_BOTTOM_HEIGHT, LCD_WIDTH/2 - 80, FILE_BOTTOM_HEIGHT, (LCD_WIDTH/2 - 80 - FONT_WIDTH)/2}, // > next
  [FILE_BUTTON_EXIT] = {LCD_WIDTH   - 40, LCD_HEIGHT - FILE_BOTTOM_HEIGHT,               40, FILE_BOTTOM_HEIGHT, (              40 - FONT_WIDTH)/2}, // X exit
  [FILE_BUTTON_DEL]  = {         0  +  0, LCD_HEIGHT - FILE_BOTTOM_HEIGHT,               40, FILE_BOTTOM_HEIGHT, (            40 - 3*FONT_WIDTH)/2}, // DEL
  [FILE_BUTTON_REN]  = {         0  + 40, LCD_HEIGHT - FILE_BOTTOM_HEIGHT,               40, FILE_BOTTOM_HEIGHT, (            40 - 3*FONT_WIDTH)/2}, // REN
  // File button, only size and start position, must be idx = FILE_BUTTON_FILE
  [FILE_BUTTON_FILE] = {               0,                               0, LCD_WIDTH/FILES_COLUMNS, FILE_BUTTON_HEIGHT,                          5},
};
#endif

static void browser_get_button_pos(int idx, browser_btn_t *b) {
  int n = idx >= FILE_BUTTON_FILE ? FILE_BUTTON_FILE : idx;
#if 0
  memcpy(b, &browser_btn[n], sizeof(browser_btn_t));
#else
  b->x = browser_btn[n].x;
  b->y = browser_btn[n].y;
  b->w = browser_btn[n].w;
  b->h = browser_btn[n].h;
  b->ofs = browser_btn[n].ofs;
#endif
  if (idx > FILE_BUTTON_FILE) { // for file buttons use multiplier from start offset
    idx-= FILE_BUTTON_FILE;
    b->x+= b->w * (idx / FILES_ROWS);
    b->y+= b->h * (idx % FILES_ROWS);
  }
}

static void browser_draw_button(int idx, const char *txt) {
  if (idx < 0) return;
  ui_button_t b;
  browser_btn_t btn;
  browser_get_button_pos(idx, &btn);
#ifdef __SIGINT__
  if (idx==FILE_BUTTON_EXIT) { txt="Back"; }
  // Standard recording names embed the UTC start. Keep the full
  // filename in Details and leave unrecognized names unchanged.
  char when[28];
  if (txt && idx>=FILE_BUTTON_FILE && browse_only &&
      keypad_mode==FMT_RECORDINGS) {
    const char *v=txt+4;
    bool valid=strlen(v)==17 && v[6]=='_' && v[13]=='.';
    for (int i=0;valid && i<13;i++)
      if (i!=6 && (v[i]<'0' || v[i]>'9')) valid=false;
    if (valid) {
      strcpy(when,"2000-00-00\n00:00:00Z");
      for (int i=0;i<6;i++)
        memcpy(when+2+3*i,v+2*i+(i>=3),2);
      txt=when;
    }
  }
  if (txt) {
    int style=idx==FILE_BUTTON_EXIT?UB_BACK:sel_mode && idx==FILE_BUTTON_DEL-1+sel_mode ? UB_WARN:UB_NORMAL;
    ui_button(btn.x+2,btn.y+2,btn.w-4,btn.h-4,-1,txt,&sfont_s14,style,idx==selection);
    return;
  }
#endif
  // Mark DEL button in file delete mode, REN in rename mode
  b.bg = (sel_mode && idx == FILE_BUTTON_DEL - 1 + sel_mode) ? LCD_LOW_BAT_COLOR : LCD_MENU_COLOR;
  b.fg = LCD_MENU_TEXT_COLOR;
  b.border = (idx == selection) ? BROWSER_BUTTON_BORDER|BUTTON_BORDER_FALLING : BROWSER_BUTTON_BORDER|BUTTON_BORDER_RISE;
  if (txt == NULL) b.border|= BUTTON_BORDER_NO_FILL;
  draw_button(btn.x, btn.y, btn.w, btn.h, &b);
  if (txt) ili9341_drawstring_7x13(txt, btn.x + btn.ofs, btn.y + (btn.h - bFONT_STR_HEIGHT) / 2);
}

static char to_lower(char c) {return (c >='A' && c <= 'Z') ? c - 'A' + 'a' : c;}

static bool strcmpi(const char *t1, const char *t2) {
  int i = 0;
  while (1) {
    char ch1 = to_lower(t1[i]), ch2 = to_lower(t2[i]);
    if (ch1 != ch2) return false;
    if (ch1 ==   0) return true;
    i++;
  }
}

static bool compare_ext(const char *name, const char *ext) {
  int i = 0, j = 0;
  while (name[i]) if (name[i++] == '.') j = i;    // Get last '.' position + 1
  return j == 0 ? false : strcmpi(&name[j], ext); // Compare text after '.' and ext
}

static FRESULT sd_findnext(DIR* dp, FILINFO* fno) {
  FRESULT result;
  while ((result=f_readdir(dp, fno)) == FR_OK && fno->fname[0]) {
    if (fno->fattrib & AM_DIR) continue;
    if (compare_ext(fno->fname, dp->pat)) return FR_OK;
//#if FF_USE_LFN && FF_USE_FIND == 2
//    if (compare_ext(fno->altname, dp->pat)) return FR_OK;
//#endif
  }
  return result==FR_OK ? FR_NO_FILE : result;
}

// Keep file display and selection on the same filtered directory order.
// Survey and host commands also use sd_findnext and must see every match.
static FRESULT browser_next(DIR *dir, FILINFO *file, int format) {
  FRESULT res;
  while ((res=sd_findnext(dir,file))==FR_OK) {
    if (format==FMT_RECORDINGS && strncmp(file->fname,"REC_",4)) continue;
    break;
  }
  return res;
}

static FRESULT sd_open_dir(DIR* dp, const TCHAR* path, const TCHAR* pattern) {
  dp->pat = pattern;
  return f_opendir(dp, path);
}

#ifdef __SIGINT__
// Newest FAT modification time first. Equal timestamps keep directory order.
// The bounded scratch window also handles cards with more than 20 matches.
static int file_page(int format,int skip,int limit,bool newest)
{
  if (history_row>=0 || f_mount(fs_volume,"",1)!=FR_OK) return -1;
  file_entry *list=field_scratch.recent;
  const int capacity=sizeof field_scratch.recent/sizeof *list;
  if (limit>capacity) return -1;
  uint32_t before=UINT32_MAX;
  int after=-1;
  for (;;) {
    DIR dir;
    FILINFO file;
    int total=0,n=0;
    FRESULT result=sd_open_dir(&dir,format==FMT_LOG_FILE?"RRSA/LOGS":"",file_ext[format]);
    // A working card has no log directory until its first event.
    if (format==FMT_LOG_FILE && result==FR_NO_PATH) return 0;
    if (result!=FR_OK) return -1;
    while ((result=browser_next(&dir,&file,format))==FR_OK) {
      uint32_t stamp=((uint32_t)file.fdate<<16)|file.ftime;
      int pos=total++;
      if (!newest) {
        // Keep management in directory order, but remember exactly what was drawn.
        if (pos>=skip && pos-skip<limit) strcpy(list[pos-skip].name,file.fname);
        continue;
      }
      if (stamp>before || (stamp==before && pos<=after)) continue;
      int i=n;
      while (i && list[i-1].stamp<stamp) i--;
      if (i==capacity) continue;
      if (n<capacity) n++;
      memmove(&list[i+1],&list[i],(n-1-i)*sizeof *list);
      list[i].stamp=stamp;
      list[i].ordinal=pos;
      strcpy(list[i].name,file.fname);
    }
    if (f_closedir(&dir)!=FR_OK || result!=FR_NO_FILE || total>UINT16_MAX) return -1;
    if (!newest) return total;
    if (skip>=n && n<capacity) return total;
    if (skip+limit<=capacity || n<capacity) {
      memmove(list,list+skip,(n-skip)*sizeof *list);
      return total;
    }
    int advance=skip<capacity?skip:capacity;
    before=list[advance-1].stamp;
    after=list[advance-1].ordinal;
    skip-=advance;
  }
}

static int recent_files(int format,int skip,int limit)
{
  return file_page(format,skip,limit,true);
}

// Filesystem objects occupy the end of spi_buffer until the file closes.
// Stage the tail separately so a short read can never overwrite live calibration.
__attribute__((noinline,noclone)) static bool restore_device(UINT length)
{
  _Static_assert(BACKUP_HEAD+sizeof(FATFS)+sizeof(FIL)<=sizeof spi_buffer,"SD workspace");
  _Static_assert(sizeof config<=sizeof spi_buffer,"Backup workspace");
  uint8_t *tail=field_scratch.restore_tail;
  const UINT rest=sizeof field_scratch.restore_tail;
  UINT n;
  bool ok=history_row<0 && length==sizeof config &&
          f_read(fs_file,spi_buffer,BACKUP_HEAD,&n)==FR_OK && n==BACKUP_HEAD &&
          f_read(fs_file,tail,rest,&n)==FR_OK && n==rest;
  if (f_close(fs_file)!=FR_OK || !ok) return false;
  memcpy((uint8_t *)spi_buffer+BACKUP_HEAD,tail,rest);
  const config_t *copy=(const config_t *)(void *)spi_buffer;
  if (copy->magic!=CONFIG_MAGIC || copy->checksum!=checksum(copy,sizeof config-sizeof copy->checksum) ||
      copy->_brightness>100 || copy->flip>1 ||
      copy->touch_cal[0]==copy->touch_cal[2] || copy->touch_cal[1]==copy->touch_cal[3] ||
      (copy->gridlines && (copy->gridlines<3 || copy->gridlines>20))) return false;
  memcpy(&config,copy,sizeof config);
  config._mode=(config._mode & ~_MODE_CONNECTION_MASK) | _MODE_USB | _MODE_AUTO_FILENAME | _MODE_MHZ_CSV;
  return config_save()==0;
}
#endif
static char delete_name[FF_LFN_BUF+1];
static void browser_open_file(int sel) {
  FILINFO fno;
  FRESULT res;
  DIR dj;
#ifdef __SIGINT__
  // Revalidate the displayed name even for rename, delete and restore.
  const char *name=field_scratch.recent[sel%FILES_PER_PAGE].name;
  if ((uint16_t)sel >= file_count || f_mount(fs_volume,"",1)!=FR_OK ||
      sd_open_dir(&dj,keypad_mode==FMT_LOG_FILE?"RRSA/LOGS":"",file_ext[keypad_mode])!=FR_OK)
    goto unavailable;
  while ((res=browser_next(&dj,&fno,keypad_mode))==FR_OK && strcmp(fno.fname,name)) {}
  if (f_closedir(&dj)!=FR_OK || res!=FR_OK) {
unavailable:
    delete_name[0]=0;
    drawMessageBox("File unavailable","Check SD card",1300);
    return;
  }
#else
  int cnt;
  if ((uint16_t)sel >= file_count || f_mount(fs_volume,"",1)!=FR_OK) return;
repeat:
  cnt=sel;
  if (sd_open_dir(&dj,keypad_mode==FMT_LOG_FILE?"RRSA/LOGS":"",file_ext[keypad_mode])!=FR_OK) return;
  while ((res=sd_findnext(&dj,&fno))==FR_OK && cnt) cnt--;
  f_closedir(&dj);
  if (cnt != 0 || res!=FR_OK) return;
#endif

  // The field browser restores complete backups only.
  if (!sel_mode && (keypad_mode==FMT_CFG_FILE
#ifndef __SIGINT__
                    || keypad_mode==FMT_CMD_FILE || keypad_mode==FMT_PRS_FILE
#endif
                    )) {
    if (strcmp(delete_name,fno.fname)) {
      strcpy(delete_name,fno.fname);
      drawMessageBox(keypad_mode==FMT_CFG_FILE?"Tap again: restore all":keypad_mode==FMT_CMD_FILE?"Tap again to run":"Tap again to load",delete_name,1800);
      return;
    }
    delete_name[0]=0;
  }
  // Delete file if in delete mode
  if (sel_mode == 1) {
    if (strcmp(delete_name,fno.fname)) {
      strcpy(delete_name,fno.fname);
      drawMessageBox("Tap same file again to delete",delete_name,1800);
      return;
    }
    delete_name[0]=0;
    if (f_unlink(fno.fname)!=FR_OK) drawMessageBox("Delete failed",fno.fname,1500);
    return;
  }
#ifdef __SIGINT__
  if (browse_only || (!sel_mode && keypad_mode==FMT_ACTIVITY_FILE)) {
    char info[64];
    plot_printf(info,sizeof info,"%u bytes\n%04u-%02u-%02u  %02u:%02u",
      (unsigned)fno.fsize,1980+(fno.fdate>>9),(fno.fdate>>5)&15,fno.fdate&31,
      fno.ftime>>11,(fno.ftime>>5)&63);
    drawMessageBox(fno.fname,info,2300);
    return;
  }
#endif
  // Rename mode: edit the name without extension in the text keypad
  if (sel_mode == 2) {
    int format = keypad_mode;
    ui_preset_keypad_text(fno.fname, strlen(fno.fname) - strlen(file_ext[format]) - 1);
    ui_mode_keypad(KM_FILENAME);
    if (kp_buf[0]) {
      char new_name[FF_LFN_BUF];
      plot_printf(new_name, FF_LFN_BUF, "%s.%s", kp_buf, file_ext[format]);
      if (f_rename(fno.fname,new_name)!=FR_OK) drawMessageBox("Rename failed",new_name,1500);
    }
    ui_mode = UI_BROWSER;   // the keypad left to the normal screen
    area_width = area_height = 0;
    keypad_mode = format;
    return;
  }
#ifdef __SIGINT__
  if (keypad_mode!=FMT_CFG_FILE
#ifdef __SD_FIRMWARE_UPDATE__
      && keypad_mode!=FMT_BIN_FILE
#endif
      ) return;
#else
run_file:
  {}
  const char *error = NULL;
  bool leave_show = true;
  UINT size;
#endif
  if (f_open(fs_file, fno.fname, FA_READ) != FR_OK) {
#ifdef __SIGINT__
    goto unavailable;
#else
    return;
#endif
  }

  ili9341_set_foreground(LCD_FG_COLOR);
  ili9341_set_background(LCD_BG_COLOR);
  switch (keypad_mode) {
#ifdef __SD_FIRMWARE_UPDATE__
  /*
   * Firmware update, fw_update_ui() returns only on cancel or error
   */
  case FMT_BIN_FILE:
    f_close(fs_file);
    fw_update_ui(fno.fname);
    return;
#endif
#ifndef __SIGINT__
  case FMT_TBL_FILE:
  {
    const int buffer_size = 256;
    const int line_size = 128;
    char *buf_8 = (char *)spi_buffer; // must be greater then buffer_size + line_size
    char *line  = buf_8 + buffer_size;
    uint16_t j = 0, i, count = 0;
    while (f_read(fs_file, buf_8, buffer_size, &size) == FR_OK && size > 0) {
      for (i = 0; i < size; i++) {
        uint8_t c = buf_8[i];
        if (c == '\r') {                                                     // New line (Enter)
          line[j] = 0; j = 0;
          char *args[16];
          int nargs = parse_line(line, args, 16);                            // Parse line to 16 args
          if (nargs < 2 || args[0][0] == '#' || args[0][0] == '!') continue; // No data or comment or settings
          if (count >= LIMITS_MAX) {error = "Format err"; goto finish2;}
          setting.limits[current_trace][count].frequency = my_atoui(args[0]);// Get frequency
          setting.limits[current_trace][count].level = my_atof(args[1]);     // Get frequency
          setting.limits[current_trace][count].enabled = true;               // Get frequency
          count++;
        }
        else if (c < 0x20) continue;                 // Others (skip)
        else if (j < line_size) line[j++] = (char)c; // Store
      }
    }
finish2:
    for (; count < LIMITS_MAX; i++) {
      setting.limits[current_trace][count].frequency = 0;
      setting.limits[current_trace][count].level = 0;
      setting.limits[current_trace][count].enabled = false;
      count++;
    }
    setting.stored[current_trace] = true;
    TRACE_ENABLE(1<<current_trace);
    set_average(current_trace,AV_TABLE);
    dirty = true;
    limits_update();
    break;
  }
#ifdef __BANDS__
  case FMT_BND_FILE:
  {
    const int buffer_size = 256;
    const int line_size = 128;
    char *buf_8 = (char *)spi_buffer; // must be greater then buffer_size + line_size
    char *line  = buf_8 + buffer_size;
    uint16_t j = 0, i, count = 0;
    while (f_read(fs_file, buf_8, buffer_size, &size) == FR_OK && size > 0) {
      for (i = 0; i < size; i++) {
        uint8_t c = buf_8[i];
        if (c == '\r') {                                                     // New line (Enter)
          line[j] = 0; j = 0;
          char *args[16];
          int nargs = parse_line(line, args, 16);                            // Parse line to 16 args
          if (nargs < 3 || args[0][0] == '#' || args[0][0] == '!') continue; // No data or comment or settings
          if (count >= BANDS_MAX) {error = "Format err"; goto finish3;}
          setting.bands[count].start = my_atoui(args[0]);// Get frequency
          setting.bands[count].end = my_atoui(args[1]);// Get frequency
          setting.bands[count].level = my_atof(args[2]);     // Get frequency
          if (nargs > 3)                                     // Name, files of older firmware have none
            plot_printf(setting.bands[count].name, BAND_NAME_SIZE, "%s", args[3]);
          setting.bands[count].enabled = true;               // Get frequency
          count++;
        }
        else if (c < 0x20) continue;                 // Others (skip)
        else if (j < line_size) line[j++] = (char)c; // Store
      }
    }
finish3:
    for (; count < BANDS_MAX; i++) {
      setting.bands[count].start = 0;
      setting.bands[count].end = 0;
      setting.bands[count].level = 0;
      setting.bands[count].enabled = false;
      count++;
    }
    dirty = true;
    update_frequencies();
    break;
  }
#endif
  case FMT_CSV_FILE:
  {
    const int buffer_size = 256;
    const int line_size = 128;
    char *buf_8 = (char *)spi_buffer; // must be greater then buffer_size + line_size
    char *line  = buf_8 + buffer_size;
    uint16_t j = 0, i, count = 0;
    freq_t start = 0, stop = 0, f;
    while (f_read(fs_file, buf_8, buffer_size, &size) == FR_OK && size > 0) {
      for (i = 0; i < size; i++) {
        uint8_t c = buf_8[i];
        if (c == ',') c = ' ';
        if (c == '\r') {                                                     // New line (Enter)
          line[j] = 0; j = 0;
          char *args[16];
          int nargs = parse_line(line, args, 16);                            // Parse line to 16 args
          if (nargs < 2 || args[0][0] == '#' || args[0][0] == '!') continue; // No data or comment or settings
          if (strchr(args[0], '.'))                                          // MHz (CONFIG MHz CSV), Hz has no decimals
            args[0][strlen(args[0])] = 'M';                                  // suffix so my_atoui returns Hz
          f = my_atoui(args[0]);                                             // Get frequency
          if (count >= POINTS_COUNT || f > maxFreq) {error = "Format err"; goto finish;}
          if (count == 0)  {
            start = f;                                                      // For index 0 set as start
            setting.stored[current_trace] = true;
            TRACE_ENABLE(1<<current_trace);
          }
          stop  = f;                                                         // last set as stop
          measured[current_trace][count] = my_atof(args[1]);
         count++;
        }
        else if (c < 0x20) continue;                 // Others (skip)
        else if (j < line_size) line[j++] = (char)c; // Store
      }
    }
finish:
    if (count != 0) { // Points count not zero, so apply data to traces
//      pause_sweep();
      setting._sweep_points = count;
      set_sweep_frequency(ST_START, start);
      set_sweep_frequency(ST_STOP, stop);
//      request_to_redraw(REDRAW_AREA);
    }
    break;
  }

  case FMT_CMD_FILE:
  {
static char cmd_buffer[256+128];
    const int buffer_size = 256;
    const int line_size = 128;
    char *buf_8 = cmd_buffer; // (char *)spi_buffer; // must be greater then buffer_size + line_size
    char *line  = buf_8 + buffer_size;
    uint16_t j = 0, i;
    break_execute = false;
    while (f_read(fs_file, buf_8, buffer_size, &size) == FR_OK && size > 0) {
      for (i = 0; i < size; i++) {
        if (break_execute) goto done;
        uint8_t c = buf_8[i];
        if (c == '\r') {                             // New line (Enter)
          line[j] = 0; j = 0;
          if (line[0] == 'r' && line[1] == 'u' && line[2] == 'n') {
            j = 4;
            while (line[j] == ' ' || line[j] == '"')
              j++;
            i = 0;
            while (line[j] != '"' && line[j] != 0)
              fno.fname[i++] = line[j++];
            fno.fname[i] = 0;
            f_close(fs_file);
            goto run_file;
          }
          shell_executeCMDLine(line);
        }
        else if (c < 0x20) continue;                 // Others (skip)
        else if (j < line_size) line[j++] = (char)c; // Store
      }
    }
    done:
    break;
  }
  /*
   * BMP file load procedure, load only device screenshots
   */
  case FMT_BMP_FILE:
  {
    int y;
    leave_show = false;      // allow step up/down load bitmap
    uint16_t *buf_16 = spi_buffer; // prepare buffer
    res = f_read(fs_file, (void *)buf_16, sizeof(bmp_header_v4), &size); // read heaser
    if (res != FR_OK || buf_16[9] != LCD_WIDTH || buf_16[11] != LCD_HEIGHT || buf_16[14] != 16) {error = "Format err"; break;}
#ifdef __CAPTURE_RLE8__
    capture_verify = true;   // the image can hold any colour
#endif
    for (y = LCD_HEIGHT-1; y >=0 && res == FR_OK; y--) {
      res = f_read(fs_file, (void *)buf_16, LCD_WIDTH * sizeof(uint16_t), &size);
      swap_bytes(buf_16, LCD_WIDTH);
      ili9341_bulk(0, y, LCD_WIDTH, 1);
    }
    ili9341_drawstring_7x13(fno.fname, 0, LCD_HEIGHT - 3*bFONT_STR_HEIGHT);
  }
  break;
#endif
  /*
   *  Load calibration
   */
//  case FMT_CAL_FILE:
//  {
//    uint32_t magic;
//    char *src = (char*)&current_props + sizeof(magic);
//    uint32_t total = sizeof(current_props) - sizeof(magic);
//    // Compare file size and try read magic header, if all OK load it
//    if (fno.fsize == sizeof(current_props) && f_read(fs_file, &magic, sizeof(magic), &size) == FR_OK &&
//        magic == PROPS_MAGIC && f_read(fs_file, src, total, &size) == FR_OK)
//        load_properties(NO_SAVE_SLOT);
//    else error = "Format err";
//  }
//  break;
  /*
   *  Load preset
   */
#ifdef __SIGINT__
  case FMT_CFG_FILE:
    if (restore_device(fno.fsize)) drawMessageBox("Backup restored","Restart the device",2000);
    else drawMessageBox("Restore failed","Check the backup file",2000);
    return;
#else
  case FMT_PRS_FILE:
  {
    uint32_t magic;
    char *src = (char*)&setting + sizeof(magic);
    uint32_t total = sizeof(setting_t) - sizeof(magic);
    // Compare file size and try read magic header, if all OK load it
    if (fno.fsize == sizeof(setting) && f_read(fs_file, &magic, sizeof(magic), &size) == FR_OK &&
        magic == SETTING_MAGIC && f_read(fs_file, src, total, &size) == FR_OK) {

     // TODO remove code duplication with flash.c
      memset(setting.normalized, 0, sizeof setting.normalized);     // the normalize reference trace is not in a preset
      setting.normalized_trace = -1;
      update_min_max_freq();
      update_frequencies();
      set_scale(setting.scale);
      set_reflevel(setting.reflevel);
      set_level_meter_or_waterfall();
      update_rbw();                     // as caldata_recall(), else the RBW of the loaded preset is not used
      // Remember where this preset came from so storing it back can default to it
      plot_printf(sd_preset_path, sizeof(sd_preset_path), "%s", fno.fname);
    }
    else error = "Format err";
  }
  break;
  /*
   *  Load preset
   */
  case FMT_CFG_FILE:
  {
    uint32_t magic;
    char *src = (char*)&config + sizeof(magic);
    uint32_t total = sizeof(config_t) - sizeof(magic);
    // Compare file size and try read magic header, if all OK load it
    if (fno.fsize == sizeof(config) && f_read(fs_file, &magic, sizeof(magic), &size) == FR_OK &&
        magic == CONFIG_MAGIC && f_read(fs_file, src, total, &size) == FR_OK) {
      config_save();
      drawMessageBox("Info", "Restart tinySA to load new config", 2000);
    }
    else error = "Format err";
  }
  break;
#endif
  default: break;
  }
  f_close(fs_file);
#ifndef __SIGINT__
  if (error) {
    ili9341_clear_screen();
    drawMessageBox(error, fno.fname, leave_show ? 2000 : 0);
  } else
    if (leave_show) drawMessageBox("Loaded", fno.fname, leave_show ? 1000 : 0);
  if (leave_show) return;
  // Process input
  while (1) {
    uint16_t status = btn_check();
    int key = -1;
    if (status & EVT_DOWN) key = 0;
    if (status & EVT_UP  ) key = 1;
    if (status & EVT_BUTTON_SINGLE_CLICK) key = 2;

    status = touch_check();
    if (status == EVT_TOUCH_PRESSED || status == EVT_TOUCH_DOWN) {
      int touch_x, touch_y;
      touch_position(&touch_x, &touch_y);
           if (touch_x < LCD_WIDTH *1/3) key = 0;
      else if (touch_x < LCD_WIDTH *2/3) key = 2;
      else                               key = 1;
      touch_wait_release();
    }
    chThdSleepMilliseconds(100);
    int old_sel = sel;
         if (key == 0) {if (--sel < 0) sel = file_count - 1;}
    else if (key == 1) {if (++sel > file_count - 1) sel = 0;}
    else if (key == 2) break;
    if (old_sel != sel) goto repeat;
  }
#endif
}

static bool file_management(void)
{
  return !browse_only && keypad_mode==FMT_ACTIVITY_FILE;
}

static bool browser_hidden(int idx)
{
  return (idx==FILE_BUTTON_LEFT && current_page==1) ||
    (idx==FILE_BUTTON_RIGHT && current_page==page_count) ||
    (!file_management() && (idx==FILE_BUTTON_DEL || idx==FILE_BUTTON_REN));
}

static void browser_draw_buttons(void) {
#ifdef __SIGINT__
  browser_draw_button(FILE_BUTTON_HOME,"Home");
  browser_draw_button(FILE_BUTTON_HELP,"Help");
#endif
  if (file_management()) {
    browser_draw_button(FILE_BUTTON_DEL, sel_mode==1?"Cancel":"Delete");
    browser_draw_button(FILE_BUTTON_REN,sel_mode==2?"Cancel":"Rename");
  }
  if (!browser_hidden(FILE_BUTTON_LEFT)) browser_draw_button(FILE_BUTTON_LEFT,"Prev");
  if (!browser_hidden(FILE_BUTTON_RIGHT)) browser_draw_button(FILE_BUTTON_RIGHT,"Next");
  browser_draw_button(FILE_BUTTON_EXIT,  "Back");
}

static void browser_draw_page(int page) {
#ifdef __SIGINT__
  int start=(page-1)*FILES_PER_PAGE;
  int total=file_page(keypad_mode,start,FILES_PER_PAGE,browse_only);
  if (total>=0 && start && start>=total) {
    current_page=1;
    start=0;
    delete_name[0]=0;
    total=file_page(keypad_mode,0,FILES_PER_PAGE,browse_only);
  }
  if (total<0) {
    drawMessageBox("Cannot open","Check SD card",1800);
    browser_return();
    return;
  }
  file_count=total;
  page_count=total ? (total+FILES_PER_PAGE-1)/FILES_PER_PAGE : 1;
  ui_fill(0,0,LCD_WIDTH,LCD_HEIGHT,tk[T_BG]);
  for (int i=0;i<FILES_PER_PAGE && i+start<total;i++)
    browser_draw_button(i+FILE_BUTTON_FILE,field_scratch.recent[i].name);
#else
  FILINFO fno;
  DIR dj;
  // Mount SD card and open directory
  if (f_mount(fs_volume, "", 1) != FR_OK ||
      sd_open_dir(&dj, keypad_mode==FMT_LOG_FILE?"RRSA/LOGS":"", file_ext[keypad_mode]) != FR_OK) {
    drawMessageBox("Cannot open","Check SD card",1800);
    ui_mode_normal();
    return;
  }
  // Draw Browser UI
  int cnt = 0;
  uint16_t start_file = (page - 1) * FILES_PER_PAGE;
  ili9341_set_background(LCD_MENU_COLOR);
  ili9341_clear_screen();
  lcd_set_font(FONT_NORMAL);
  while (sd_findnext(&dj, &fno) == FR_OK) {
    if (cnt >= start_file && cnt < (start_file + FILES_PER_PAGE)) {
      //uint16_t sec = ((fno.ftime<<1)  & 0x3F);
      //uint16_t min = ((fno.ftime>>5)  & 0x3F);
      //uint16_t h   = ((fno.ftime>>11) & 0x1F);
      //uint16_t d   = ((fno.fdate>>0)  & 0x1F);
      //uint16_t m   = ((fno.fdate>>5)  & 0x0F);
      //uint16_t year= ((fno.fdate>>9)  & 0x3F) + 1980;
      //lcd_printf(x, y, "%2d %s %u - %u/%02u/%02u %02u:%02u:%02u", cnt, fno.fname, fno.fsize, year, m, d, h, min, sec);
      browser_draw_button(cnt - start_file + FILE_BUTTON_FILE, fno.fname);
    }
    cnt++;
    if (file_count && (start_file + FILES_PER_PAGE == cnt)) break;
  }
  f_closedir(&dj);
  // Calculate page and file count on first run
  if (file_count == 0) {
    file_count = cnt;
    page_count = cnt == 0 ? 1 : (file_count + FILES_PER_PAGE - 1) / FILES_PER_PAGE;
  }
#endif
#ifdef __SIGINT__
  task_heading(keypad_mode==FMT_RECORDINGS?"Recordings":
               keypad_mode==FMT_ACTIVITY_FILE?(browse_only?"All CSV files":"Manage CSV files"):
               keypad_mode==FMT_LOG_FILE?"Activity logs":
               keypad_mode==FMT_CFG_FILE?"Restore backup":
#ifdef __SD_FIRMWARE_UPDATE__
               keypad_mode==FMT_BIN_FILE?"Firmware update":
#endif
               "SD files",LCD_WIDTH-76);
#endif
  browser_draw_buttons();
  if (!file_count) {
#ifdef __SIGINT__
    ui_text(&sfont_s14,"No files",12,70,tk[T_TEXT],tk[T_BG]);
#else
    lcd_printf(12,12,"No files");
#endif
  } else if (page_count>1 && !browser_hidden(FILE_BUTTON_RIGHT)) {
    char label[18];
    plot_printf(label,sizeof label,"Next\n%u/%u",current_page,page_count);
    browser_draw_button(FILE_BUTTON_RIGHT,label);
  }
  lcd_set_font(FONT_SMALL);
  return;
}

static void browser_key_press(int key) {
  int page;
  if (key<FILE_BUTTON_FILE) delete_name[0]=0;
#ifdef __SIGINT__
  if (key==FILE_BUTTON_HOME) {
    field_help_open=0;
    sel_mode=0;
    survey_home();
    return;
  }
  if (field_help_open) {
    field_help_open=0;
    selection=-1;
    browser_draw_page(current_page);
    return;
  }
  if (key==FILE_BUTTON_HELP) {
    sel_mode=0;
    file_help();
    return;
  }
#endif
  switch (key) {
    case FILE_BUTTON_LEFT:
    case FILE_BUTTON_RIGHT: // Switch page on left / right change
      page = current_page;
      if (key==FILE_BUTTON_LEFT && current_page>1) current_page--;
      if (key==FILE_BUTTON_RIGHT && current_page<page_count) current_page++;
      if (page != current_page) {
        if (browser_hidden(selection)) selection=-1;
        browser_draw_page(current_page);
      }
    break;
    case FILE_BUTTON_EXIT:
#ifdef __SIGINT__
      browser_return();
#else
      ui_mode_normal();
#endif
    break;
    case FILE_BUTTON_DEL:   // Toggle delete mode (1) or rename mode (2)
    case FILE_BUTTON_REN:
      if (!file_management()) return;
      key = key - FILE_BUTTON_DEL + 1;
      sel_mode = sel_mode == key ? 0 : key;
      browser_draw_buttons();
    break;
    case FILE_BUTTON_FILE:  // Open or delete file
    default:
    {
#ifndef __SIGINT__
      int old_mode = setting.mode;
#endif
      browser_open_file(key - FILE_BUTTON_FILE + (current_page - 1) * FILES_PER_PAGE);
      if (browse_only || delete_name[0] || (!sel_mode && (keypad_mode==FMT_LOG_FILE || keypad_mode==FMT_ACTIVITY_FILE))) {
        browser_draw_page(current_page);
        return;
      }
#ifdef __SIGINT__
      if (ui_mode==UI_SURVEY) return;
#else
      if (!sel_mode && keypad_mode == FMT_PRS_FILE) {
        menu_preset_loaded(old_mode);
        return;
      }
#endif
    }
      if (sel_mode) {
        current_page = 1;
        file_count = 0;     // Reeset file count (recalculate on draw page)
        selection = -1;     // Reset delection
        sel_mode = 0;       // Exit file delete mode
        browser_draw_page(current_page);
        return;
      }
#ifdef __SIGINT__
      browser_return();
#else
      ui_mode_normal();
#endif
    break;
  }
}

static int browser_get_max(void) {
  // get max buttons depend from page and file count
  int max = current_page == page_count ? (file_count % FILES_PER_PAGE) : FILES_PER_PAGE;
  if (file_count > 0 && max == 0) max = FILES_PER_PAGE;
  return max + FILE_BUTTON_FILE - 1;
}

// Process UI input for browser
static void browser_apply_touch(int touch_x, int touch_y) {
#ifdef __SIGINT__
  if (field_help_open) {
    if (!touch_confirmed()) return;
    if (touch_y<52 && touch_x>=LCD_WIDTH-72) browser_key_press(FILE_BUTTON_EXIT);
    if (touch_y>=LCD_HEIGHT-56 && touch_x<70) browser_key_press(FILE_BUTTON_HOME);
    return;
  }
#endif
  browser_btn_t btn;
  int old = selection;
  int max = browser_get_max();
  for (int idx = 0; idx <= max; idx++) {
    if (browser_hidden(idx)) continue;
    browser_get_button_pos(idx, &btn);
    if (touch_x < btn.x || touch_x >= btn.x + btn.w ||
        touch_y < btn.y || touch_y >= btn.y + btn.h) continue;
    // Found button under touch
    browser_draw_button(selection = idx, NULL);  // draw new selection
    browser_draw_button(old, NULL);              // clear old
    touch_wait_release();
    selection = -1;
    browser_draw_button(idx, NULL);              // clear selection
#ifdef __SIGINT__
    if (remote_mouse_down==REMOTE_CANCEL) {
      delete_name[0]=0;
      return;
    }
#endif
    browser_key_press(idx);
    return;
  }
}

static void ui_process_browser_lever(void) {
  uint16_t status = btn_check();
  if (status == 0) return;
#ifdef __SIGINT__
  if (field_help_open) {
    btn_wait_release();
    browser_key_press(FILE_BUTTON_EXIT);
    return;
  }
#endif
  if (status == EVT_BUTTON_SINGLE_CLICK) {
#ifdef __SIGINT__
    if (btn_wait_release()==EVT_BUTTON_DOWN_LONG) {
      browser_key_press(FILE_BUTTON_EXIT);
      return;
    }
#endif
    if (selection >= 0) browser_key_press(selection); // Process click
    return;
  }
  int max = browser_get_max();
  do {
    int old = selection;
    if (status & (EVT_DOWN | EVT_UP)) {
      do {
        selection+=(status & EVT_DOWN)?-1:1;
        if (selection<0) selection=max;
        if (selection>max) selection=0;
      } while (browser_hidden(selection));
    }
    if (old != selection) {
      browser_draw_button(old, NULL);       // clear old selection
      browser_draw_button(selection, NULL); // draw new selection
    }
    chThdSleepMilliseconds(100);
  } while ((status = btn_wait_release()) != 0);
}

static UI_FUNCTION_CALLBACK(menu_sdcard_browse_cb) {
  (void)item;
  if (ui_mode == UI_BROWSER)
    return;
  area_width = 0;
  area_height = 0;
  ui_mode = UI_BROWSER;
#ifdef __SIGINT__
  // Touch returns to a clean page. Jog resumes on the invoking tile.
  browser_caller=(operation_requested&OP_LEVER)?item:-1;
  browse_only=from_data_files() || data==FMT_LOG_FILE || data==FMT_RECORDINGS;
  browser_btn_update();
#endif
  delete_name[0]=0;
  keypad_mode = data;
  current_page = 1;

  file_count = 0;
  selection = -1;
  sel_mode = 0;
  browser_draw_page(current_page);
}
