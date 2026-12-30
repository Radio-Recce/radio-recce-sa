#ifndef FT
#define FT(key,literal) literal  // Native state machine tests
#endif
// Included by ui.c. Only the sweep thread draws, samples or changes survey state.
#include "survey_core.h"

enum sv_page { HOME, HOME_SURVEY, PICK, PLAN, RUN, RANGES, PEAKS, DETAIL, WHY, STORE, NOTICE, RECENT, MATCH, ACTIONS, CONFIRM, REPORT, ENVIRONMENT, CHECK_READING, SHELVED, SWITCH_TASK, DROP, FILES, KEEP, DURATION,
#ifdef ID_LAB
               ID_PICK, ID_HELP,
#endif
               ID_RUN, ID_RESULT, ID_NOTE, ID_STATS };
enum sv_action { RECALL, OPEN, CHOOSE, START, MORE, PAUSE, PEEK, END,
                 READ, MODE, SAVE, REFERENCE, COMPARE, CLEAR_REF, INSPECT, CUSTOM, TOOLS, MARK_EXPECTED, SHELVE, TASK, SWITCH, DISCARD, LOAD, ADJUST, ID_OPEN, ID_BACK, ID_START, ID_STOP, ID_TOGGLE, ID_INFO };
typedef struct {
  uint16_t x,y,w,h;
  uint16_t action,arg; // Survey times are in seconds, zero means until stopped.
} sv_target;

typedef struct {
  uint32_t hits, checks;
  int id;
} sv_leader;

// CPU-only data. Neither display nor SD DMA may point into CCM.
static struct {
  sv_total all[SIGINT_BAND_COUNT], single;
  sv_bins bins;
  uint8_t history[SV_POINTS]; // only the latched repetition flags survive a save
  unsigned shown;
  uint16_t groups[4];
  sv_leader top[3];
  // The picker and sweep are closed before drawing a comparison. Both
  // rebuild their scratch data on entry, as does the comparison list.
  union {
    struct {
      int8_t frame[SV_POINTS];
#ifdef __SIGINT__
      char files[3][FF_LFN_BUF+1], labels[3][64];
      uint32_t checksums[3];
      int listed;
#endif
    };
    uint16_t changes[SV_POINTS];
    // Signal tests own this CPU-only scratch space until Back or Stop.
    // Completed bins, references and the restore state remain independent.
    union {
      int8_t diff[179];
      struct { int16_t bins[20][2]; uint32_t envelope[20]; };
      uint16_t hist[60];
      struct {
        unsigned stage, radius, active, offset, width;
        int period, matches;
        int floor, peak;
        uint8_t digital,dm1,dm2,p1,p2,agree,dm_windows[3];
        int8_t header[33];
        union {
          struct { int8_t dm[144],p25[360]; };
          struct { int16_t trace[81], smooth[81]; };
          int8_t fold[384];
          struct { int8_t ring[128]; uint16_t cost[112]; };
        };
      } profile;
    } id;
  };
  int8_t ref_peak[SV_POINTS], ref_cutoff, all_cutoff[SIGINT_BAND_COUNT];
  uint8_t reference[SV_POINTS], prior[SIGINT_BAND_COUNT];
} sv __attribute__((section(".ram4.survey")));
_Static_assert(sizeof sv.id <= sizeof sv.changes, "Signal scratch outgrew the survey buffer");

static struct {
  enum sv_page page, origin, review, parent[2], env_back;
  sv_target keys[14]; // Page controls, three pairs of reading and Identify, footer and Home
  int nkeys, focus, next_task, offset;
  enum sv_page library_back, store_back;
  uint8_t pending_file;
  bool auto_id;
  uint8_t labels[SV_MAX_PEAKS]; // Live checks in ranked order, never part of a saved sweep.
  uint8_t id_planned, id_done;
  uint8_t profile_row; // 1-based, valid while the last manual profile owns sv.id
  bool id_requested;
  uint8_t guide; // Home tile 1 = Watch, 2 = Hunt, otherwise a normal survey
  uint8_t bands[SIGINT_BAND_COUNT], order[SIGINT_BAND_COUNT];
  int count, ranked, pick, row, peak, selected, band, last, ref;
  int visit, visits, point, seconds, duration;
  int16_t attenuation;
  bool ref_partial, ref_spectrum, current_ref, opened;
  enum sv_page compare_back; // HOME reuses Previous. Other callers propose a new one.
  // Selecting a range must not rename the prior result until Start.
  bool spectrum_next, spectrum_result;
  uint16_t expected;
  uint16_t prior_rbw, prior_all_rbw[SIGINT_BAND_COUNT];
  bool settling, broad, paused, expert, partial[2], saved[2], has_ref[2], comparing;
  systime_t since, paused_at, painted;
  bool live;
  int last_visit, last_remaining, leaders, peek;
  uint32_t last_checks;
  freq_t step, custom[2], pending[2], reference_span[2];
  uint32_t rbw, time;
  uint16_t repeat;
  char buf[96], name[24], file[2][20], stamp[2][24], ref_time[2][24];
  const char *message;
} p;

#include "field_nav.h"
#define SV_CHECK_LIMIT 10000000u
#define SV_W LCD_WIDTH
#define SV_H LCD_HEIGHT
#define SV_BOTTOM (SV_H-62)
static void sv_format(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  plot_vprintf(p.buf, sizeof p.buf, fmt, ap);
  va_end(ap);
}

static void sv_draw(void);
static void id_restore(void);
static void sv_show(enum sv_page page)
{
  if (page!=PEAKS && page!=DETAIL && page!=ID_NOTE && page!=ID_STATS) p.profile_row=0;
  if (page==HOME) { survey_home(); return; }
  p.page = page;
  p.focus = -1;
  sv_draw();
}

// Only PLAN previews pending limits. CONFIRM names and saves the previous
// survey, including the original limits when both ranges are custom.
static freq_t sv_f(int band, int i)
{
  if (band==SIGINT_BAND_COUNT) {
    const freq_t *v=(p.page==PLAN)?p.pending:p.custom;
    return v[0]+(v[1]-v[0])*i/(SV_POINTS-1);
  }
  freq_t a = (freq_t)sigint_band_khz(band, false) * 1000;
  freq_t span = (freq_t)sigint_band_khz(band, true) * 1000 - a;
  return a + (span * i + (SV_POINTS-1)/2) / (SV_POINTS-1);
}

static const char *sv_name(int band)
{
  if (band==SIGINT_BAND_COUNT)
    return ((p.page==PLAN)?p.spectrum_next:p.spectrum_result)
           ?"Spectrum range":"Custom range";
  const char *s = sigint_band_label(band);
  unsigned i = 0;
  while (s[i] && s[i] != '\n' && i+1 < sizeof p.name) {
    p.name[i] = s[i];
    i++;
  }
  p.name[i] = 0;
  return p.name;
}

// Keep sub-kHz limits distinct. The small portrait tile needs one limit per line.
static void sv_limits(bool tile, freq_t low, freq_t high)
{
  int digits=(high>=1000000000ULL?6:3)+(low%1000 || high%1000 ? 3:0);
  sv_format(tile?"Spectrum range\n%.*QHz\nto %.*QHz":"%.*QHz to %.*QHz",
            digits,low,digits,high);
}

static void sv_span(int band)
{
  if (band==SIGINT_BAND_COUNT) {
    sv_limits(false,sv_f(band,0),sv_f(band,SV_POINTS-1));
    return;
  }
  uint32_t a=sv_f(band,0)/1000, b=sv_f(band,SV_POINTS-1)/1000;
  sv_format("%u.%03u to %u.%03u MHz",a/1000,a%1000,b/1000,b%1000);
}

// Avoid implying that the receiver identified an exact carrier.
static void sv_reading(freq_t f, bool precise)
{
  // Preserve the sampled Hz when a rounded MHz value could hide a difference.
  if (precise && f%1000)
    sv_format("%u.%06u MHz",(unsigned)(f/1000000),(unsigned)(f%1000000));
  else if (precise) format_mhz(p.buf,sizeof p.buf,"%u.%03u MHz",f);
  else format_mhz(p.buf,sizeof p.buf,"~%u.%03u MHz",f);
}

static sv_total *sv_current(void)
{
  return p.broad ? &sv.all[p.band] : &sv.single;
}

// Keep the survey deadline, countdown and paused intervals in one domain.
#ifdef RRSA_RTC_CLOCK
#define sv_now() rrh_tick(false)
#else
#define sv_now() chVTGetSystemTimeX()
#endif

static void sv_tune(void)
{
  if (p.broad) p.band = p.bands[p.visit % p.count];
  setting.frequency_step = sv_f(p.band,1) - sv_f(p.band,0);
  p.settling = setting.auto_attenuation;
  field_input(p.settling);
  p.point = 0;
  memset(sv.frame,SV_EMPTY,sizeof sv.frame);
  p.since = sv_now();
  p.painted = p.since - MS2ST(300);
}

static void sv_set_previous(void);

// Ranges with no complete checks can still be saved, but cannot be Previous.
static bool sv_can_compare(void)
{
  return p.broad ? p.ranked && sv.all[p.order[0]].checks : sv.single.checks!=0;
}

// Selecting Compare previews the range. Only a confirmed start replaces Previous.
static void sv_compare_plan(enum sv_page back)
{
  p.origin=MATCH;
  p.compare_back=back;
  p.band=p.broad?0:p.last;
  memcpy(p.pending,p.custom,sizeof p.pending);
  p.spectrum_next=p.spectrum_result;
  sv_show(PLAN);
}

// A repeat from What changed uses the selected Previous, even after saving Current.
// Choosing one row of an all-ranges comparison is a new, independent survey.
static bool sv_again(void)
{
  return p.comparing && p.origin==(p.broad?RANGES:PEAKS);
}

// Survey and Identify borrow the same receiver, never at the same time.
static void sv_save_input(void)
{
  p.attenuation = setting.extra_lna ? 60 : setting.attenuate_x2;
  p.step = setting.frequency_step;
  p.rbw = setting.rbw_x10;
  p.time = setting.sweep_time_us;
  p.repeat = setting.repeat;
  setting.repeat = 1;
}

static void sv_release_input(void)
{
  setting.attenuate_x2 = p.attenuation;
  setting.frequency_step = p.step;
  setting.rbw_x10 = p.rbw;
  setting.sweep_time_us = p.time;
  setting.repeat = p.repeat;
  field_input(false);
}

static void sv_start(int seconds)
{
  p.live=false;
  p.seconds = seconds;
  p.visit = 0;
  p.visits = p.broad ? seconds * p.count : 1;
  p.leaders=p.peek=0;
  p.paused = p.saved[p.broad] = false;
  if (p.origin==MATCH && p.compare_back!=HOME) sv_set_previous();
  p.comparing = p.origin==MATCH || sv_again();
  p.partial[p.broad] = true;
  if (p.origin!=PEAKS && !(p.broad && p.origin==RANGES))
    p.parent[p.broad]=p.origin;
  if (!p.broad) p.expected=0;
  rec_utc(p.stamp[p.broad], sizeof p.stamp[0]);
  if (p.broad) {
    memset(sv.all,0,sizeof sv.all);
    p.row = p.ranked = 0;
  } else {
    memset(p.labels,0,sizeof p.labels);
    p.id_planned=p.id_done=0;
    p.id_requested=p.auto_id && !p.guide && !p.comparing;
    memset(&sv.single,0,sizeof sv.single);
    memset(&sv.bins,0,sizeof sv.bins);
    memset(sv.history,0,sizeof sv.history);
    sv.shown=0;
    p.current_ref=p.opened=false;
    if (p.band==SIGINT_BAND_COUNT) {
      memcpy(p.custom,p.pending,sizeof p.custom);
      p.spectrum_result=p.spectrum_next;
    }
    p.last = p.band;
    p.peak = 0;
  }
  sv_save_input();
  setting.rbw_x10 = setting.sweep_time_us = 0;
#ifdef __SIGINT__
  rrh_begin(1);
#endif
  sv_tune();
  sv_show(RUN);
}

// Use identical ordering on the live overview, in Recent and in saved reports.
static void sv_sort(int ranges, bool finished)
{
  if (p.broad) {
    for (int i=0; i<ranges; i++) {
      int j=i, b=p.bands[i];
      while (j && sv_before(&sv.all[b], &sv.all[p.order[j-1]])) {
        p.order[j] = p.order[j-1];
        j--;
      }
      p.order[j] = b;
    }
  } else {
    unsigned step = sv_f(p.last,1) - sv_f(p.last,0);
    unsigned separation=(sv.single.rbw*100u + step-1)/step + !sv.single.rbw;
    sv_rank(&sv.bins,separation);
    if (finished) sv.shown=sv.single.checks ? sv_review_rows(&sv.bins,sv.history,separation) : 0;
  }
}

static void sv_rank_result(void)
{
  sv_sort(p.count,true);
  if (p.broad) p.ranked=p.count;
  p.page=p.broad?RANGES:PEAKS;
}

// Freeze the top three at visit boundaries for Survey All. During a revisit,
// partial counts must not silently change the last completed ranking.
static void sv_leaders(void)
{
  int old=p.leaders;
  int n=p.visit<p.count?p.visit:p.count;
  sv_sort(n,false);
  if (!p.broad) n=sv.bins.count;
  p.leaders=0;
  for (int i=0;i<n && i<3;i++) {
    int b=p.broad?p.order[i]:sv.bins.order[i];
    sv_total *t=p.broad?&sv.all[b]:&sv.single;
    if (!t->checks) break;
    sv.top[p.leaders++]=(sv_leader){p.broad?t->hits:sv.bins.hits[b],t->checks,b};
  }
  // Keep the jog on the same footer action when new rows appear.
  if (p.focus>=old) p.focus+=p.leaders-old;
  else if (p.focus>=p.leaders) p.focus=-1;
}

static void sv_finish(bool partial)
{
  sv_release_input();
#ifdef __SIGINT__
  rrh_stop(partial);
#endif
  p.partial[p.broad] = partial;
  sv_rank_result();
}

__attribute__((noinline,used,externally_visible)) bool survey_active(void) { return ui_mode == UI_SURVEY; }

void survey_leave(void)
{
  id_restore();
  if (p.page==RUN || field_shelved) {
    field_shelved=false;
    sv_finish(true);
  }
  selection = -1;
  menu_current_level = 0;
  ui_mode = UI_MENU;
  ui_mode_normal();
}

// Home is a menu so ongoing Watch, Hunt and recording keep receiving sweeps.
void survey_home(void)
{
  if (UI_OFF) return;
  id_restore();
  p.live=false;
  p.page=HOME;
  field_return=false;
  selection=-1;
  menu_current_level=0;
  sigint_bands_from_bar=false;
  ui_mode_menu();
}

static bool sv_id_screen(void)
{
  return p.page==ID_RESULT || p.page==ID_NOTE || p.page==ID_STATS;
}

#ifdef __SIGINT__
void survey_startup(void)
{
  read_card_space();
  if (config.dummy & SIGINT_OPEN_SPECTRUM) {
    redraw_frame();
    plot_init();
  } else {
    survey_home();
  }
}
static void field_reading_back(void)
{
  if (field_running()) {
    drawMessageBox("Receiver busy","End the active task first",1300);
    return;
  }
  field_return=false;
  ui_mode=UI_SURVEY;
  sv_show(sv_id_screen()?p.page:DETAIL);
}
#endif

static void sv_custom(bool spectrum)
{
    if (!setting.multi_band) {
      p.pending[0]=get_sweep_frequency(ST_START);
      p.pending[1]=get_sweep_frequency(ST_STOP);
    }
    if (setting.frequency_offset!=FREQUENCY_SHIFT || setting.multi_band || p.pending[1]<=p.pending[0]+SV_POINTS) {
      drawMessageBox("Survey",setting.frequency_offset!=FREQUENCY_SHIFT?"Turn off frequency offset":
                     setting.multi_band?"Choose one range in Spectrum":"Use a wider frequency range",1500);
      sv_show(HOME_SURVEY);
      return;
    }
    p.spectrum_next=spectrum;
    p.origin=HOME_SURVEY;
    p.band=SIGINT_BAND_COUNT;
    p.broad=false;
    sv_show(PLAN);
    return;
}

static void field_open(int item, uint16_t data)
{
  (void)item;
#ifdef __SIGINT__
  if (field_running()) {
    pending_task=data;
    menu_push_submenu(task_conflict);
    return;
  }
#endif
  if (setting.mode!=M_LOW || field_running() || UI_OFF) {
    drawMessageBox("Receiver busy","End the active task first",1500);
    return;
  }
  p.count = 0;
  // Full spans are analyzer shortcuts. 33 cm duplicates ISM 915 exactly.
  for (int i=2; i<(int)SIGINT_BAND_COUNT; i++) {
    if (i == SIGINT_BAND_WIFI6E && !max2871) continue;
    if (sv_f(i,0) < minFreq || sv_f(i,SV_POINTS-1) > maxFreq) continue;
    int j = 0;
    while (j<p.count && (sv_f(i,0)!=sv_f(p.bands[j],0) ||
          sv_f(i,SV_POINTS-1)!=sv_f(p.bands[j],SV_POINTS-1))) j++;
    if (j==p.count) p.bands[p.count++] = i;
  }
  p.pick = 0;
  p.guide = data==1 || data==2 ? data : 0;
  p.expert = !sigint_simple();
  ui_mode = UI_SURVEY;
  if (p.comparing) p.peak=p.selected=0;
  p.comparing=false;
  p.compare_back=HOME;
  if (data==3) {
    p.broad=false;
    if (!p.has_ref[0] && !p.has_ref[1] && !(p.last && sv.single.checks)) {
      p.offset=0;
      p.library_back=HOME;
      sv_show(FILES);
      return;
    }
  }
  if (p.guide) sv_show(PICK);
  else if (data==9) sv_custom(false);
  else sv_show(data==3?MATCH:HOME_SURVEY);
}

static void sv_text(int y, const char *s, int color)
{
  ui_text_clip(&sfont_s14,s,10,y,tk[color],tk[T_BG],SV_W-8);
}

static void sv_title(const char *s)
{
  task_heading(s,SV_W-76);
}

// Fit complete words to this orientation. A newline starts a new thought.
static int field_body(const char *lines,int y)
{
  for (; *lines && y<SV_BOTTOM-16; y+=SV_W==320?32:26) {
    int width=0, n=0, space=0;
    while (lines[n] && lines[n]!='\n' && n<(int)sizeof p.buf-1) {
      width+=ui_char_w(&sfont_s14,lines[n]);
      if (lines[n]==' ') space=n;
      if (width>SV_W-20) {
        if (space) n=space;
        break;
      }
      n++;
    }
    memcpy(p.buf,lines,n);
    p.buf[n]=0;
    sv_text(y,p.buf,T_TEXT);
    lines+=n;
    if (*lines=='\n') y+=6;
    if (*lines==' ' || *lines=='\n') lines++;
  }
  return y;
}

static void sv_guide(const char *title,const char *lines)
{
  sv_title(title);
  field_body(lines,56);
}

static void sv_key(int x, int y, int w, int h, const char *label, int style,
                   int icon, int action, int arg)
{
  // Keep both paging slots visible. An unavailable direction has no touch
  // target and is skipped by the jog wheel.
  int n = p.nkeys;
  if (action==MORE && arg<0) style=UB_DIM;
  else p.keys[p.nkeys++] = (sv_target){x,y,w,h,action,arg};
  ui_button(x,y,w,h,icon,label,&sfont_s14,style,style!=UB_DIM && n==p.focus);
}

static void sv_tile(int n, const char *s, int icon, int act, int arg)
{
  int rows=p.page==HOME_SURVEY?2:3;
  int w=(SV_W-6)/2, h=(SV_BOTTOM-54)/rows;
  sv_key(6+n%2*w,54+n/2*h,w-6,h-6,s,UB_NORMAL,icon,act,arg);
}

static void sv_help_key(void)
{
  sv_key(SV_W-70,HOME_Y,64,HOME_H,"Help",UB_NORMAL,-1,OPEN,WHY);
}

static void sv_back(int action,int arg)
{
  sv_key(SV_W-72,0,66,52,"Back",UB_BACK,-1,action,arg);
}

static void sv_bottom(int i,int n,const char *s,int act,int arg)
{
  int x=HOME_X+HOME_W+6, w=(SV_W-x)/n;
  if (p.page==HOME_SURVEY || p.page==FILES || p.page==PICK || p.page==DURATION || p.page==MATCH || p.page==PLAN || p.page==ACTIONS)
    w=(SV_W-76-x)/n;
  bool back=(i==0 && ((act==OPEN && arg!=DROP) || act==PEEK || act==TOOLS)) ||
            (act==OPEN && (p.page==CONFIRM || p.page==KEEP || p.page==DROP));
  bool history=act==OPEN && (p.page==HOME_SURVEY || p.page==MATCH) && (arg==RECENT || arg==FILES);
  sv_key(x+i*w,HOME_Y,w-6,HOME_H,s,back && !history?UB_BACK:UB_NORMAL,history?SI_CLOCK:-1,act,arg);
}

// Back always leaves the picker. Prev and Next only change its page.
static void sv_picker(int pos,bool next,int parent)
{
  if (parent==HOME)
    sv_key(SV_W-72,0,66,52,"New\nsurvey",UB_NORMAL,-1,OPEN,HOME_SURVEY);
  else sv_back(OPEN,parent);
  sv_bottom(0,2,"Prev",MORE,pos?1:-1);
  sv_bottom(1,2,"Next",MORE,next?0:-1);
  sv_help_key();
}

static void sv_meter(int y,int percent,int height)
{
  int w=SV_W-20, filled=(w*percent+99)/100;
  if (filled<0) filled=0;
  if (filled) ui_fill(10,y,filled,height,tk[T_ACCENT]);
  ui_fill(10+filled,y,w-filled,height,tk[T_SURFACE_HI]);
}

// Each glyph paints its own background. Only erase the unused end of the line.
static void sv_line(int y,const char *text,int color)
{
  int end=ui_text_clip(&sfont_s14,text,10,y,tk[color],tk[T_BG],SV_W-8);
  ui_fill(end,y,SV_W-8-end,sfont_s14.height,tk[T_BG]);
}

static void sv_leader_name(int b)
{
  if (p.broad) sv_format("%s",sv_name(b));
  else sv_reading(sv_f(p.last,b),p.expert || sv_f(p.last,1)-sv_f(p.last,0)<1000);
}

// Reference shares are RAM only. Reserve 101 for a nonzero count that
// rounds to zero, distinct from both real zero and missing data (255).
static unsigned sv_share(unsigned hits, unsigned checks)
{
  unsigned percent=sv_percent(hits,checks);
  return hits && !percent ? 101 : percent;
}

enum { SV_WEAK_SHARE=102 };

static const char *sv_share_text(char *buf,unsigned share)
{
  if (share==101) return "<1%";
  if (share==SV_WEAK_SHARE) return "Repeated";
  if (share==255) return "--";
  plot_printf(buf,8,"%u%%",share);
  return buf;
}

// A weak repeat is evidence for review, never a hit. Compare the entire
// sampled grid, including points absent from the current ranked peaks.
static unsigned sv_point_share(int b)
{
  return !sv.bins.hits[b] && sv.history[b]==SV_REPEATED ? SV_WEAK_SHARE :
         sv_share(sv.bins.hits[b],sv.single.checks);
}

static void sv_set_previous(void)
{
  if (p.broad) {
    for (int b=0;b<(int)SIGINT_BAND_COUNT;b++) {
      p.prior_all_rbw[b]=sv.all[b].rbw;
      sv.all_cutoff[b]=sv.all[b].cutoff;
      sv.prior[b]=sv.all[b].checks?sv_share(sv.all[b].hits,sv.all[b].checks):255;
    }
  } else {
    p.current_ref=true;
    p.ref_partial=p.partial[0];
    p.ref_spectrum=p.spectrum_result;
    p.ref=p.last;
    p.prior_rbw=sv.single.rbw;
    sv.ref_cutoff=sv.single.cutoff;
    memcpy(sv.ref_peak,sv.bins.peak,sizeof sv.ref_peak);
    memcpy(p.reference_span,p.custom,sizeof p.custom);
    for (int b=0;b<SV_POINTS;b++)
      sv.reference[b]=sv_point_share(b);
  }
  memcpy(p.ref_time[p.broad],p.stamp[p.broad],sizeof p.stamp[0]);
  p.ref_time[p.broad][10]=' ';
  strcpy(p.ref_time[p.broad]+19," UTC");
  p.has_ref[p.broad]=true;
}

static const char *sv_mismatch(void)
{
  if (!sv.single.checks) return "No checks";
  if (p.last!=p.ref || (p.ref==SIGINT_BAND_COUNT &&
      memcmp(p.custom,p.reference_span,sizeof p.custom))) return "Range differs";
  if (sv.single.rbw!=p.prior_rbw) return "Resolution differs";
  return sv.single.cutoff==sv.ref_cutoff ? NULL : "Cutoff differs";
}

static int sv_group(int i)
{
  bool now=sv.bins.hits[i] || sv.history[i]==SV_REPEATED;
  return now + (sv.reference[i]?2:0);
}

// Within each group show the most active first. Previous stores a display
// share, not a hit count. Rank <1% above weak repeats and below 1%.
static unsigned sv_activity(int i, int group)
{
  if (group!=2) return sv.bins.hits[i];
  unsigned share=sv.reference[i];
  return share==SV_WEAK_SHARE?0:share==101?1:share+1;
}

static int sv_row_count(void)
{
  if (!p.comparing) return sv.shown;
  p.profile_row=0; // Comparison order shares memory with the ID samples.
  int n=0;
  for (int g=1;g<=3;g++) {
    int first=n;
    for (int i=0;i<SV_POINTS;i++) if (sv_group(i)==g) {
      unsigned level=sv_activity(i,g);
      int j=n++;
      while (j>first && sv_activity(sv.changes[j-1],g)<level) {
        sv.changes[j]=sv.changes[j-1];
        j--;
      }
      sv.changes[j]=i;
    }
    sv.groups[g]=n-first;
  }
  return n;
}

static int sv_bin(int row)
{
  return p.comparing?sv.changes[row]:sv.bins.order[row];
}

static int sv_live_row(int i,const sv_leader *r,bool controls,const char *note)
{
  int h=(SV_BOTTOM-88)/3;
  int y=88+i*h, mid=y+(h-4)/2, right=SV_W-110;
  if (controls) sv_key(6,y,SV_W-12,h-4,NULL,UB_NORMAL,-1,PEEK,i+1);
  if (note && (!p.live || i>=p.leaders)) ui_button(6,y,SV_W-12,h-4,-1,NULL,&sfont_s14,UB_NORMAL,false);
  sv_leader_name(r->id);
  int x=ui_text_clip(&sfont_s14,p.buf,18,mid-18,tk[T_TEXT],tk[T_SURFACE],right);
  ui_fill(x,mid-18,right-x,16,tk[T_SURFACE]);
  if (!note) sv_format("%u of %u checks active",r->hits,r->checks);
  x=ui_text_clip(&sfont_s14,note?note:p.buf,18,mid+2,tk[note?T_ACCENT:T_TEXT2],tk[T_SURFACE],right);
  ui_fill(x,mid+2,right-x,16,tk[T_SURFACE]);
  unsigned pct=sv_percent(r->hits,r->checks);
  char share[8];
  sv_format("%s",sv_share_text(share,note?sv_point_share(r->id):sv_share(r->hits,r->checks)));
  x=ui_text_clip(&sfont_s14,p.buf,right,mid-18,tk[T_ACCENT],tk[T_SURFACE],SV_W-16);
  ui_fill(x,mid-18,SV_W-16-x,16,tk[T_SURFACE]);
  int fill=(85*pct+99)/100;
  if (fill) ui_fill(right,mid+6,fill,7,tk[T_ACCENT]);
  if (fill<85) ui_fill(right+fill,mid+6,85-fill,7,tk[sigint_sunlight ? T_SURFACE_HI : T_OUTLINE]);
  return mid+2;
}

// The footer and the ranked rows are separate touch targets. When counts
// change, overwrite only the labels and bars, without blanking the page.
static void sv_live(bool controls)
{
  sv_total *t=sv_current();
  systime_t now=p.paused?p.paused_at:sv_now();
  int elapsed=(now-p.since)/CH_CFG_ST_FREQUENCY;
  int dwell=p.broad?5:p.seconds;
  if (elapsed>dwell) elapsed=dwell;
  int remaining=(p.visits-p.visit)*(p.broad?6:dwell)-elapsed;
  if (p.broad && elapsed==dwell) remaining--;
  bool visit=!p.live || p.last_visit!=p.visit;
  bool changed=visit || p.last_checks!=t->checks;
  if (!p.broad && changed) {
    int old=p.leaders;
    sv_leaders();
    if (old>p.leaders) ui_fill(0,88,SV_W,SV_BOTTOM-88,tk[T_BG]);
    if (!controls && old!=p.leaders) { sv_draw(); return; }
  }
  if (controls || visit) {
    int limit=SV_W-(p.broad?170:94);
    ui_fill(72,2,limit-72,24,tk[T_BG]);
    task_heading(p.paused?"Paused":p.broad?"Overview":sv_name(p.band),limit);
    int x;
    if (p.broad) {
      sv_format("%d/%d",p.visit+1,p.visits);
      x=ui_text_clip(&sfont_s14,p.buf,SV_W-166,10,tk[T_TEXT2],tk[T_BG],SV_W-94);
      ui_fill(x,10,SV_W-94-x,16,tk[T_BG]);
      sv_format("Checking  %s",sv_name(p.band));
    } else sv_span(p.last);
    sv_line(48,p.buf,T_TEXT2);
    if (p.broad && SV_W>320) {
      sv_span(p.band);
      ui_text_clip(&sfont_s14,p.buf,SV_W-228,48,tk[T_TEXT2],tk[T_BG],SV_W-8);
    }
  }
  if (!p.live || remaining!=p.last_remaining) {
    if (dwell) sv_format("%d:%02d",remaining/60,remaining%60);
    else sv_format("Live");
    int end=ui_text_clip(&sfont_m22,p.buf,SV_W-88,6,tk[T_ACCENT],tk[T_BG],SV_W);
    ui_fill(end,6,SV_W-88-end,sfont_m22.height,tk[T_BG]);
    if (dwell) sv_meter(35,100-remaining*100/(p.visits*(p.broad?6:dwell)),7);
    p.last_remaining=remaining;
  }
  if (changed || controls) {
    if (p.broad) sv_format("Most active so far  /  %u checks here",t->checks);
    else sv_format("%s%u of %u checks active",p.guide==1?"Watch   ":p.guide==2?"Hunt   ":"",t->hits,t->checks);
    sv_line(68,p.buf,T_TEXT);
    if (!p.leaders) {
      sv_format("No reading reached %d dBm",t->cutoff);
      sv_line(106,p.broad?"Waiting for a completed visit":t->checks?p.buf:p.paused?"No data":"Checking for activity",T_TEXT2);
    }
    for (int i=0;i<p.leaders;i++) {
      if (controls || !p.broad || visit) sv_live_row(i,&sv.top[i],controls,NULL);
    }
    p.last_checks=t->checks;
  }
  p.live=true;
  p.last_visit=p.visit;
  p.painted=now;
}

#include "identify.inc"

static bool sv_auto_available(void)
{
  return !p.broad && !p.guide && p.origin!=MATCH && !sv_again() &&
         sv_f(p.band,1)-sv_f(p.band,0)<=400000;
}

static void sv_results(void)
{
  if (p.id_requested && !p.comparing && !p.partial[p.broad] && sv_auto_available() && sv.shown)
    id_batch(0);
  else sv_show(p.page);
}

__attribute__((noinline,used,externally_visible)) void survey_tick(void)
{
  if (p.page==ID_RUN && ident.running) {
    id_tick();
    // Start the next measurement only after the timed sampler has returned.
    if (!ident.running && p.page==ID_RUN) id_batch(p.selected+1);
    return;
  }
  if (p.page!=RUN || p.paused || p.peek) {
    if (p.page==SHELVED) home_clock(false);
    chThdSleepMilliseconds(10);
    return;
  }
  for (int n=0;n<16 && !operation_requested;n++) {
    int i=p.point;
#ifdef __SIGINT__
    if (!i && !p.settling && rrh.active)
      rrh_plan(sv_f(p.band,0),sv_f(p.band,SV_POINTS-1),SV_POINTS,
               p.band==SIGINT_BAND_COUNT ? 2 : 1,p.band,p.broad ? 5 : p.seconds);
#endif
    int v=perform(false,i,sv_f(p.band,i),false);
#ifdef __SIGINT__
    rrh_sample(v);
#endif
    sv.frame[i]=v==30000?SV_EMPTY:sv_level(v);
    if (++p.point==SV_POINTS) {
      if (p.settling) {
        int peak=SV_EMPTY;
        for (int j=0;j<SV_POINTS;j++)
          if (sv.frame[j]>peak) peak=sv.frame[j];
        if (peak!=SV_EMPTY) {
          setting.attenuate_x2=sv_attenuation(peak,(int)setting.external_gain);
          dirty=true;
        }
        p.settling=false;
        p.point=0;
        break;
      }
      sv_commit(sv_current(),p.broad?NULL:&sv.bins,sv.frame,actual_rbw_x10,sv.history);
#ifdef __SIGINT__
      rrh_finish(sv_current()->cutoff,0);
#endif
      p.point=0;
      unsigned dwell=p.broad?5:p.seconds;
      // Stop at the snapshot limit before any counter or floor sum can overflow.
      if (!p.broad && sv.single.checks>=SV_CHECK_LIMIT) {
        sv_finish(true);
        drawMessageBox("Survey stopped","Check limit reached",1800);
        sv_show(p.page);
        return;
      }
      if (dwell && sv_now()-p.since >= dwell*CH_CFG_ST_FREQUENCY) {
        if (++p.visit==p.visits) {
          sv_finish(false);
          sv_results();
          return;
        }
        sv_leaders();
        sv_tune();
        sv_draw();
        return;
      }
      break;
    }
  }
  if (sv_now()-p.painted>=MS2ST(600)) sv_live(false);
}

// Prev only reverses a page turn.
// A new selection from Recent starts at the beginning. Inspect preserves position.
static void sv_pages(int pos, bool next, int parent)
{
  // Leave the same exit in reach on every page. Portrait needs the header
  // width for the full frequency, so paging flanks the extra action row.
  bool narrow=SV_W==320;
  int y=narrow?SV_BOTTOM-58:0;
  sv_key(narrow?6:SV_W-216,y,66,52,"Prev",UB_NORMAL,-1,MORE,pos?1:-1);
  sv_key(narrow?SV_W-72:SV_W-144,y,66,52,"Next",UB_NORMAL,-1,MORE,next?0:-1);
  sv_back(OPEN,parent);
}

// Measured ranges sort ahead of missing ones, including on file reopen.
// Count a finished sweep even if End interrupted the first visit.
static int sv_checked(void)
{
  int n=0;
  while (n<p.ranked && sv.all[p.order[n]].checks) n++;
  return n;
}

static void sv_peak_change(int b)
{
  int delta=sv.bins.peak[b]-sv.ref_peak[b];
  if (delta) sv_format("%d dB %s",delta<0?-delta:delta,delta>0?"stronger":"weaker");
  else sv_format("Same peak");
}

// Use a shared day only when both UTC dates match. Keep the full
// timestamps on the reading and on lists that span midnight.
static void sv_time(int y, bool all);
static int sv_dates(bool all, bool reading, bool shared)
{
  bool narrow=SV_W==320;
  int y=narrow?55:reading?33:19;
  if (!p.comparing) {
    if (narrow || reading) sv_time(y,all);
    else {
      memcpy(p.buf,p.stamp[all],10);
      p.buf[10]=0;
      ui_text_clip(&sfont_s14,p.buf,144,2,tk[T_TEXT],tk[T_BG],SV_W-218);
      memcpy(p.buf,p.stamp[all]+11,8);
      strcpy(p.buf+8," UTC");
      ui_text_clip(&sfont_s14,p.buf,144,20,tk[T_TEXT],tk[T_BG],SV_W-218);
    }
    return narrow?18:0;
  }
  if (shared) {
    memcpy(p.buf,p.stamp[0],10);
    strcpy(p.buf+10," UTC");
    ui_text_clip(&sfont_s10,p.buf,137,1,tk[T_TEXT],tk[T_BG],SV_W-218);
  }
  for (int prev=0;prev<2;prev++) {
    const char *stamp=prev?p.ref_time[all]:p.stamp[all];
    sv_format("%s %s",prev?"Previous":"Current ",stamp+(shared?11:0));
    if (shared) p.buf[17]=0;
    else {
      p.buf[19]=' ';
      strcpy(p.buf+28," UTC");
    }
    ui_text_clip(narrow?&sfont_s14:&sfont_s10,p.buf,shared?137:10,y,tk[prev?T_TEXT2:T_ACCENT],tk[T_BG],narrow?SV_W-8:SV_W-218);
    y+=18;
  }
  return narrow?36:reading?8:0;
}

static void sv_rows(bool all)
{
  bool checking=p.page==ID_RUN;
  const char *why=!all && p.has_ref[0]?sv_mismatch():NULL;
  if (why && p.comparing) {
    p.comparing=false;
    drawMessageBox("Cannot compare",why,1800);
    ui_fill(0,0,SV_W,SV_H,tk[T_BG]);
  }
  bool diff=!all && p.comparing;
  bool offer=!all && !p.guide && sv.single.checks;
  bool stacked=SV_W==320;
  int pos=all?p.row:p.peak, count=all?p.ranked:sv_row_count();
  bool quiet=!all && !diff && count && !sv.bins.count;
  int parent=p.parent[all];
  if (!checking) sv_pages(pos,pos+3<count,parent);
  bool shared=diff && SV_W>320 && !memcmp(p.stamp[0],p.ref_time[0],10);
  bool split=p.comparing && SV_W>320 && !shared;
  int extra=sv_dates(all,false,shared);
  if (all) sv_format(p.comparing?"Changes Page %d/%d":"All ranges Page %d/%d",1+pos/3,(count+2)/3);
  ui_text_clip(all && !p.comparing && !stacked?&sfont_s10:&sfont_s14,all?p.buf:diff?"What changed?":"Survey results",8,1,tk[T_TEXT],tk[T_BG],SV_W-149);
  if (!all) ui_text_clip(&sfont_s14,sv_name(p.last),split?137:8,split?1:19,tk[T_TEXT2],tk[T_BG],split?SV_W-218:136);
  const char *status=p.partial[all] || (diff && p.ref_partial)?"Partial  ":"";
  if (all) sv_format("%d of %d checked%s",sv_checked(),count,p.partial[1]?" partial":"");
  else if (diff && count>=100 && SV_W>320)
    sv_format("%s%d-%d/%d",status,pos+1,pos+3<count?pos+3:count,count);
  else if (quiet) sv_format("%s%u checks",status,sv.single.checks);
  else if (diff && !count) sv_format("%sCompare",status);
  else if (count) sv_format("%s%d-%d of %d",status,pos+1,pos+3<count?pos+3:count,count);
  bool right=SV_W>320 && p.comparing;
  ui_text_clip(all && right?&sfont_s10:&sfont_s14,count||diff?p.buf:p.partial[all]?"Ended early":"Complete",
               right?330:8,right?56:37,tk[T_TEXT],tk[T_BG],right?SV_W-4:offer && !diff?134:SV_W-149);
  if (offer && !diff) {
    if (p.id_planned) sv_format(p.id_done==1?"1 ID attempt":"%u ID attempts",p.id_done);
    const char *status=checking?"Checking ID":p.id_planned?p.buf:p.opened?"IDs temporary":p.id_requested?"ID skipped":"Auto ID off";
    ui_text_clip(&sfont_s14,status,137,37,tk[checking || p.id_planned?T_ACCENT:T_TEXT2],tk[T_BG],SV_W==320?SV_W-74:SV_W-218);
  }
  if (all && right) extra=22;
  if (diff) {
    int x=8;
    for (int i=1;i<=3;i++) {
      sv_format("%u %s",sv.groups[i],i==1?"Current only":i==2?"Previous only":"Both");
      x=ui_text_clip(&sfont_s14,p.buf,x,56+extra,tk[i==1?T_ACCENT:i==2?T_TEXT2:T_TEXT],tk[T_BG],SV_W-4)+10;
    }
    if (!count) sv_text(108+extra,FT(no_hits_or_repeats_in, "No hits or repeats in either run."),T_TEXT2);
  } else if (!count) {
    sv_text(92,FT(no_data_no_complete_checks, "No data. No complete checks."),T_TEXT);
    sv_text(120,FT(tap_repeat_to_try_again, "Tap Repeat to try again."),T_TEXT2);
  } else if (quiet) {
    sv_format("No reading reached %d dBm",sv.single.cutoff);
    sv_text(57+extra,p.buf,T_TEXT);
    if (count==1) sv_text(88+extra,FT(brief_signals_can_be_missed, "Brief signals can be missed."),T_TEXT2);
  }
  int top=extra+(diff?78:quiet?(count==1?118:78):56);
  int h=(SV_BOTTOM-top-(stacked?58:0))/(quiet && count<3?count:3);
  for (int i=pos;i<pos+3 && i<count;i++) {
    int b=all?p.order[i]:sv_bin(i);
    sv_total *t=all?&sv.all[b]:&sv.single;
    unsigned hits=all?t->hits:sv.bins.hits[b], pct=sv_percent(hits,t->checks);
    unsigned ref=all?sv.prior[b]:sv.reference[b];
    int y=top+(i-pos)*h, right=SV_W-(p.comparing?160:110);
    int side=!all && !p.comparing && !p.guide && SV_W>320 && h>=58?108:0;
    int edge=SV_W-side;
    right-=side;
    bool below=stacked && offer && !diff && h>=88;
    // In portrait, put the button under the activity bar within the row.
    if (checking) ui_button(6,y,edge-12,h-6,-1,NULL,&sfont_s14,UB_NORMAL,false);
    else sv_key(6,y,edge-12,h-6,NULL,UB_NORMAL,-1,all?CHOOSE:READ,all?b:i);
    const char *label=offer && !diff?id_label(p.labels[i]):NULL;
    bool active=checking && i==p.selected;
    if (side || below) {
      int by=below?y+h-58:y, bh=below?52:h-6;
      const char *action=label?"Recheck":"Identify";
      if (checking && !active)
        ui_button(SV_W-108,by,102,bh,-1,action,&sfont_s14,UB_DIM,false);
      else sv_key(SV_W-108,by,102,bh,active?"Stop":action,active?UB_BACK:UB_NORMAL,-1,
                  active?ID_BACK:ID_OPEN,active?0:i);
    }
    int mid=y+(h-6)/2-(diff && stacked?10:0);
    if (active) {
      ident.line=mid+3;
      label=id_stage();
      id_stage_changed();
    } else if (label) {
      int end=ui_text_clip(&sfont_s14,label,18,mid+3,tk[T_ACCENT],tk[T_SURFACE],right-15);
      if (!checking) ui_text_clip(&sfont_s14,">",end+5,mid+3,tk[T_ACCENT],tk[T_SURFACE],right);
    }
    sv_leader_name(b);
    ui_text_clip(&sfont_s14,p.buf,18,mid-19,tk[T_TEXT],tk[T_SURFACE],right);
    const char *mismatch=NULL;
    if (all && p.comparing && t->checks && ref!=255) {
      if (t->rbw!=p.prior_all_rbw[b]) mismatch="RBW differs";
      else if (t->cutoff!=sv.all_cutoff[b]) mismatch="Cutoff differs";
    }
    if (p.comparing && !mismatch) {
      char buf[8];
      unsigned current=all?sv_share(hits,t->checks):sv_point_share(b);
      if (all) sv_span(b);
      ui_text_clip(all?&sfont_s10:&sfont_s14,all?p.buf:!ref?"Current only":!current?"Previous only":"Both",
                   18,mid+3,tk[T_TEXT2],tk[T_SURFACE],right);
      if (diff) {
        sv_peak_change(b);
        ui_text_clip(&sfont_s14,p.buf,stacked?18:172,mid+(stacked?23:-8),tk[T_TEXT],tk[T_SURFACE],right);
      }
      sv_format("Current %s",t->checks?sv_share_text(buf,current):"unchecked");
      ui_text_clip(&sfont_s14,p.buf,right,mid-19,tk[T_ACCENT],tk[T_SURFACE],SV_W-8);
      sv_format("Previous %s",ref==255?"unchecked":sv_share_text(buf,ref));
      ui_text_clip(&sfont_s14,p.buf,right,mid+3,tk[T_TEXT2],tk[T_SURFACE],SV_W-8);
      continue;
    }
    if (!all && !hits) {
      bool repeated=sv.history[b]==SV_REPEATED;
      if (!label) ui_text_clip(&sfont_s14,repeated?"Worth checking":"Strongest reading",18,mid+3,tk[T_TEXT2],tk[T_SURFACE],right);
      sv_format("%d dBm",sv.bins.peak[b]);
      ui_text_clip(&sfont_s14,p.buf,right,below?y+1:mid-19,tk[T_ACCENT],tk[T_SURFACE],edge-12);
      if (repeated) ui_text_clip(&sfont_s14,"Repeated",right,below?y+15:mid+3,tk[T_TEXT2],tk[T_SURFACE],edge-12);
      continue;
    }
    if (all) sv_span(b);
    else sv_format("%u of %u checks",hits,t->checks);
    if (!label) ui_text_clip(all?&sfont_s10:&sfont_s14,p.buf,18,mid+3,tk[T_TEXT2],tk[T_SURFACE],right);
    if (all && t->checks) {
      sv_format("%u of %u",hits,t->checks);
      ui_text_clip(&sfont_s10,p.buf,right,mid+14,tk[T_TEXT2],tk[T_SURFACE],edge-12);
    }
    if (!t->checks) sv_format("No data");
    else if (mismatch) sv_format("%s",mismatch);
    else {
      char now[8];
      sv_format("%s",sv_share_text(now,sv_share(hits,t->checks)));
    }
    ui_text_clip(&sfont_s14,p.buf,right,below?y+2:mid-18,tk[T_ACCENT],tk[T_SURFACE],edge-12);
    if (below) mid=y+14;
    ui_fill(right,mid+6,85,7,tk[sigint_sunlight ? T_SURFACE_HI : T_OUTLINE]);
    if (pct) ui_fill(right,mid+6,(85*pct+99)/100,7,tk[T_ACCENT]);
  }
  if (checking) {
    ui_text_clip(&sfont_s14,"Allow up to 22 seconds.",HOME_X+HOME_W+14,HOME_Y+17,tk[T_TEXT2],tk[T_BG],SV_W-6);
    return;
  }
  int buttons=offer && !stacked?4:3;
  sv_bottom(0,buttons,p.comparing?"Compare\nagain":"Repeat\nsurvey",CHOOSE,all?0:p.last);
  if (offer) {
    const char *label=diff?"Survey\nresults":"Compare";
    if (stacked) sv_key(78,SV_BOTTOM-58,SV_W-156,52,label,UB_NORMAL,-1,COMPARE,1);
    else sv_bottom(1,buttons,label,COMPARE,1);
  }
  sv_bottom(buttons-2,buttons,p.saved[all]?"Saved":p.comparing?"Save\ncurrent":"Save\nsurvey",OPEN,STORE);
  sv_bottom(buttons-1,buttons,"Help",OPEN,WHY);
}

static void sv_detail(void)
{
  bool checking=p.page==ID_RUN;
  int b=sv_bin(p.selected), v=sv.bins.peak[b];
  sv_total *t=&sv.single;
  freq_t f=sv_f(p.last,b);
  int count=p.comparing?sv.groups[1]+sv.groups[2]+sv.groups[3]:sv.shown;
  if (!checking) sv_pages(p.selected,p.selected+1<count,PEAKS);
  bool stacked=SV_W==320;
  int right=stacked?SV_W-76:SV_W-218;
  sv_reading(f,p.expert);
  int end=ui_text_clip(&sfont_s14,p.buf,10,2,tk[T_TEXT],tk[T_BG],right);
  sv_format("%d of %d",p.selected+1,count);
  ui_text_clip(&sfont_s14,p.buf,end+12,2,tk[T_ACCENT],tk[T_BG],right);
  if (t->rbw<=160) simple_band(f,p.buf,sizeof p.buf);
  else sv_format("%s",sv_name(p.last));
  ui_text_clip(stacked?&sfont_s14:&sfont_s10,p.buf,10,stacked?30:19,tk[T_TEXT2],tk[T_BG],right);
  int base=61+sv_dates(false,true,false);
  const char *label=p.comparing || p.guide?NULL:id_label(p.labels[p.selected]);
  if (checking) {
    ui_button(6,base-5,SV_W-12,52,-1,NULL,&sfont_s14,UB_NORMAL,false);
    ident.line=base+13;
    id_stage_changed();
    base+=52;
  } else if (label) {
    sv_key(6,base-5,SV_W-12,52,label,UB_NORMAL,SI_CHEV,ID_INFO,p.selected);
    base+=52;
  }
  int gap=(SV_BOTTOM-base-1-(stacked?60:0))/(p.expert?7:6);
  char share[8];
  const char *percent=sv_share_text(share,sv_share(sv.bins.hits[b],t->checks));
  bool change=p.comparing && !p.expert;
  if (change) {
    int delta=v-sv.ref_peak[b];
    sv_format("Peak change   %+d dB",delta);
    ui_text_clip(&sfont_m22,p.buf,10,base,tk[T_TEXT],tk[T_BG],SV_W-8);
  } else if (p.comparing) {
    sv_format("Current checks active   %s",percent);
    sv_text(base,p.buf,T_ACCENT);
  } else if (!sv.bins.hits[b]) {
    sv_format("Below %d dBm",t->cutoff);
    ui_text_clip(&sfont_m22,p.buf,10,base,tk[p.comparing?T_TEXT:T_ACCENT],tk[T_BG],SV_W-8);
  } else if (p.expert) {
    sv_format("Active on %s of checks",percent);
    sv_text(base,p.buf,p.comparing?T_TEXT:T_ACCENT);
  } else {
    sv_format("%s of checks active",percent);
    ui_text_clip(&sfont_m22,p.buf,10,base,tk[p.comparing?T_TEXT:T_ACCENT],tk[T_BG],SV_W-8);
  }
  if (!change) {
    if (!sv.bins.hits[b] && sv.history[b]==SV_REPEATED)
      sv_format("Seen on 3+ checks%s",p.partial[0]?"  /  partial":"");
    else sv_format("%u of %u checks%s",sv.bins.hits[b],t->checks,p.partial[0]?"  /  partial":"");
    sv_text(base+gap,p.buf,T_TEXT2);
  }
  int floor=t->floor_sum/(int)t->checks;
  if (p.expert) {
    sv_format(p.comparing?"Current peak   %d dBm":"Strongest reading   %d dBm",v);
    sv_text(base+2*gap,p.buf,p.comparing?T_ACCENT:T_TEXT);
    sv_format("Typical background   %d dBm",floor);
    sv_text(base+3*gap,p.buf,T_TEXT);
    // The whole-band estimate can exceed a quiet bin in Compare.
    if (v==floor) sv_format("Peak at background level");
    else sv_format(v>floor?"Above background   +%d dB":"Below background   %d dB",abs(v-floor));
    sv_text(base+4*gap,p.buf,T_TEXT);
    sv_format("Activity threshold   %d dBm",t->cutoff);
    sv_text(base+5*gap,p.buf,T_TEXT);
    if (!t->rbw) sv_format("Resolution bandwidth   --");
    else if (t->rbw<10) sv_format("Resolution bandwidth   %u Hz",t->rbw*100u);
    else if (t->rbw%10) sv_format("Resolution bandwidth   %u.%u kHz",t->rbw/10,t->rbw%10);
    else sv_format("Resolution bandwidth   %u kHz",t->rbw/10);
    sv_text(base+6*gap,p.buf,T_TEXT);
  } else if (change) {
    // Compare measured peaks on the same scale, even below the activity cutoff.
    int top=v>sv.ref_peak[b]?v:sv.ref_peak[b];
    int span=128+(top>0?top:0);
    for (int i=0;i<2;i++) {
      int peak=i?v:sv.ref_peak[b], y=base+(3-2*i)*gap;
      sv_format("%s peak   %d dBm",i?"Current":"Previous",peak);
      sv_text(y,p.buf,i?T_ACCENT:T_TEXT2);
      int filled=(SV_W-20)*(peak+128)/span;
      ui_fill(10,y+gap,filled,gap-10,tk[i?T_ACCENT:T_TEXT2]);
      ui_fill(10+filled,y+gap,SV_W-20-filled,gap-10,tk[T_SURFACE_HI]);
    }
    sv_text(base+5*gap,p.partial[0] || p.ref_partial?"Partial survey":FT(longer_bar_means_stronger, "Longer bar means stronger"),T_TEXT2);
  } else {
    const char *word;
    simple_strength(v,-140,false,&word);
    int y=base-1+2*gap;
    sv_text(y+5,"Peak strength",T_TEXT);
    ui_text_clip(&sfont_m22,word,148,y,tk[T_TEXT],tk[T_BG],SV_W-6);
    int meter_h=gap-8;
    sv_meter(y+gap,v>=-20?100:v+120,meter_h);
    sv_format("%d dBm   /   strongest reading",v);
    sv_text(y+2*gap,p.buf,T_TEXT2);
    sv_text(y+3*gap,FT(higher_dbm_means_stronger, "Higher dBm means stronger"),T_TEXT2);
  }
  int buttons=p.guide || stacked?3:4;
  if (checking) {
    if (stacked) sv_key(78,SV_BOTTOM-58,SV_W-156,52,"Stop",UB_BACK,-1,ID_BACK,0);
    else sv_bottom(1,buttons,"Stop",ID_BACK,0);
    return;
  }
  if (!p.guide && !p.comparing) sv_bottom(0,buttons,"Spectrum",INSPECT,0);
  if (stacked && !p.comparing && !p.guide) sv_key(78,SV_BOTTOM-58,SV_W-156,52,label?"Recheck":"Identify",UB_NORMAL,-1,ID_OPEN,0);
  else if (stacked && !p.guide) sv_key(78,SV_BOTTOM-58,SV_W-156,52,"Live spectrum",UB_NORMAL,-1,INSPECT,0);
  else if (!p.guide && !p.comparing) sv_bottom(1,buttons,label?"Recheck":"Identify",ID_OPEN,0);
  else if (!p.guide) sv_bottom(1,buttons,"Live\nspectrum",INSPECT,0);
  sv_bottom(buttons-2,buttons,p.expert?"Summary":"Details",MODE,0);
  if (p.guide) sv_bottom(2,3,p.guide==1?"Add to list":"Start hunt",INSPECT,p.guide);
  else if (p.comparing) sv_bottom(buttons-1,buttons,"Add to\nWatch",INSPECT,1);
  else sv_bottom(buttons-1,buttons,"Inspect",OPEN,ACTIONS);
}

// Versioned, same-model survey snapshots. Use the DMA-safe part of the SD
// buffer, never a direct FatFs read into CCM. Validate before replacing RAM.
typedef struct {
  uint32_t magic, model, band, partial;
  char stamp[24];
  uint8_t span[2*sizeof(freq_t)];
  union {
    sv_total all[SIGINT_BAND_COUNT];
    struct { sv_total total; sv_bins bins; } one;
  } result;
  uint32_t check;
} sv_disk;
#define SV_RRS2 0x32535252u
// The reader ranks the samples again. In RRS2 the 24 unused order words
// hold one bit per point, followed by the Spectrum range origin flag.
enum { SV_ORIGIN_WORD=(SV_POINTS+15)/16 };
_Static_assert(SV_ORIGIN_WORD<SV_MAX_PEAKS,"survey flags exceed disk space");
static bool sv_spectrum_file(const sv_disk *d)
{
  return d->result.one.bins.order[SV_ORIGIN_WORD]!=0;
}
static void sv_restore_single(const sv_disk *d)
{
  memset(p.labels,0,sizeof p.labels);
  p.id_planned=p.id_done=0;
  p.id_requested=false;
  p.spectrum_result=sv_spectrum_file(d);
  p.current_ref=false;
  sv.single=d->result.one.total;
  sv.bins=d->result.one.bins;
  for (int i=0;i<SV_POINTS;i++)
    sv.history[i]=(sv.bins.order[i/16] & (1u<<(i%16))) ? SV_REPEATED : 0;
  // sv_rank_result rebuilds the order from the saved measurements.
}
#define SV_MODEL (SIGINT_BAND_COUNT*4u+(hw_if?2u:0u)+(max2871?1u:0u))
#define SV_ALL 255
static bool sv_valid(const sv_disk *d)
{
  if (d->magic!=SV_RRS2 || d->model!=SV_MODEL || (d->partial>>2)>SV_POINTS || (d->band==SV_ALL && (d->partial>>2)) ||
      d->stamp[23] || d->check!=checksum(d,sizeof *d-4)) return false;
  bool all=d->band==SV_ALL;
  if (!all && (d->band<2 || d->band>SIGINT_BAND_COUNT)) return false;
  if (!all && d->band==SIGINT_BAND_COUNT) {
    freq_t ab[2];
    memcpy(ab,d->span,sizeof ab);
    if (ab[0]<minFreq || ab[1]>maxFreq || ab[0]>=ab[1] || ab[1]-ab[0]<SV_POINTS) return false;
  }
  for (unsigned i=0;i<(all?SIGINT_BAND_COUNT:1);i++) {
    const sv_total *t=all?&d->result.all[i]:&d->result.one.total;
    if (t->hits>t->checks || t->checks>SV_CHECK_LIMIT ||
        (t->checks && (t->cutoff<SV_LIMIT || t->floor_sum/(int)t->checks < -128 ||
         t->floor_sum>0))) return false;
  }
  if (!all) {
    const uint16_t *bits=d->result.one.bins.order;
    if (bits[SV_ORIGIN_WORD]>(d->band==SIGINT_BAND_COUNT)) return false;
    if (d->result.one.total.checks<3)
      for (unsigned i=0;i<SV_ORIGIN_WORD;i++) if (bits[i]) return false;
    for (int i=0;i<SV_POINTS;i++)
      if (d->result.one.bins.hits[i]>d->result.one.total.checks) return false;
  }
  return true;
}
static void sv_pack(sv_disk *d, bool all)
{
  memset(d,0,sizeof *d);
  d->magic=SV_RRS2;
  d->model=SV_MODEL;
  d->band=all?SV_ALL:p.last;
  // Bit 1 is reserved. Higher bits preserve the marked point.
  d->partial=p.partial[all] | (all?0:p.expected<<2);
  memcpy(d->stamp,p.stamp[all],sizeof d->stamp);
  if (all) memcpy(d->result.all,sv.all,sizeof sv.all);
  else {
    if (p.last==SIGINT_BAND_COUNT) memcpy(d->span,p.custom,sizeof d->span);
    d->result.one.total=sv.single;
    sv_bins *disk=&d->result.one.bins;
    // Copy the measurements only. The zero-filled tail holds flags on disk.
    memcpy(disk->hits,sv.bins.hits,sizeof disk->hits);
    memcpy(disk->peak,sv.bins.peak,sizeof disk->peak);
    for (int i=0;i<SV_POINTS;i++)
      if (sv.history[i]==SV_REPEATED) disk->order[i/16]|=1u<<(i%16);
    disk->order[SV_ORIGIN_WORD]=p.last==SIGINT_BAND_COUNT && p.spectrum_result;
  }
  d->check=checksum(d,sizeof *d-4);
}
#ifdef __SIGINT__
_Static_assert(sizeof(sv_disk)+sizeof(FATFS)+sizeof(FIL)<=sizeof spi_buffer,"snapshot overlaps FatFs");
static bool sv_snapshot(bool all)
{
  char file[20];
  strcpy(file,p.file[all]);
  strcpy(strchr(file,'.'),".RRS");
  if (rec_open(file,FA_CREATE_NEW|FA_WRITE)!=FR_OK) return false;
  sv_pack((sv_disk *)(void *)spi_buffer,all);
  rec_res=write_checked(spi_buffer,sizeof(sv_disk));
  return rec_close()==FR_OK;
}
static bool sv_read_file(const char *name)
{
  sv_disk *d=(void *)spi_buffer;
  UINT n;
  if (field_running() || f_open(fs_file,name,FA_READ)!=FR_OK) return false;
  bool ok=f_size(fs_file)==sizeof *d && f_read(fs_file,d,sizeof *d,&n)==FR_OK && n==sizeof *d;
  if (f_close(fs_file)!=FR_OK || !ok || !sv_valid(d)) return false;
  return d->band>=SIGINT_BAND_COUNT ||
         (sv_f(d->band,0)>=minFreq && sv_f(d->band,SV_POINTS-1)<=maxFreq);
}

// A separate read-only picker keeps file operations out of the survey path.
// Finish every read before drawing: the LCD and FatFs share scratch space.
static int sv_list_files(void)
{
  int count=recent_files(FMT_RRS_FILE,p.offset,3);
  for (int i=0;i<3 && p.offset+i<count;i++) {
    strcpy(sv.files[i],field_scratch.recent[i].name);
    sv.labels[i][0]=0;
    if (!sv_read_file(sv.files[i])) continue;
    sv_disk *d=(void *)spi_buffer;
    sv.checksums[i]=d->check;
    d->stamp[10]=' ';
    d->stamp[19]=0;
    const char *range=d->band==SV_ALL?"All ranges":d->band==SIGINT_BAND_COUNT?
                      (sv_spectrum_file(d)?"Spectrum range":"Custom range"):sv_name(d->band);
    plot_printf(sv.labels[i],sizeof sv.labels[i],"%s  %s\n%sZ",range,d->partial&1?"Partial":"",d->stamp);
  }
  return count;
}

static void sv_files(void)
{
  // A jog redraw must not reorder entries or re-read the card.
  if (p.focus<0) sv.listed=sv_list_files();
  int count=sv.listed;
  sv_title(p.library_back==HOME?"Compare":"Saved surveys");
  sv_picker(p.offset,count>p.offset+3,p.library_back);
  if (count<=p.offset) sv_text(96,count>=0?FT(no_saved_surveys_here, "No saved surveys here."):FT(check_the_sd_card, "Check the SD card."),T_TEXT);
  int h=(SV_BOTTOM-56)/3;
  for (int i=0;i<3 && p.offset+i<count;i++) {
    if (sv.labels[i][0]) sv_key(6,56+i*h,SV_W-12,h-6,sv.labels[i],UB_NORMAL,-1,LOAD,i);
    else sv_text(68+i*h,FT(cannot_read_this_survey, "Cannot read this survey."),T_WARNING);
  }
}

static void sv_load(int i)
{
  const char *name=sv.files[i];
  sv_disk *d=(void *)spi_buffer;
  if (f_mount(fs_volume,"",1)!=FR_OK || !sv_read_file(name) || d->check!=sv.checksums[i]) {
    drawMessageBox("Cannot open survey","Check the SD card",1500);
    sv_show(FILES);
    return;
  }
  bool all=d->band==SV_ALL;
  if (p.page!=KEEP && !p.saved[all] && (all?p.ranked:p.last)) {
    p.broad=all;
    p.pending_file=i;
    p.message=NULL;
    sv_show(KEEP);
    return;
  }
  p.parent[all]=FILES;
  p.broad=all;
  p.partial[all]=d->partial&1;
  if (!all) p.expected=d->partial>>2;
  p.saved[all]=true;
  p.comparing=false;
  memcpy(p.stamp[all],d->stamp,sizeof d->stamp);
  if (all) {
    memcpy(sv.all,d->result.all,sizeof sv.all);
    p.row=0;
  } else {
    p.opened=true;
    p.band=p.last=d->band;
    memcpy(p.custom,d->span,sizeof p.custom);
    sv_restore_single(d);
    p.peak=0;
  }
  ui_mode=UI_SURVEY;
  sv_rank_result();
  if ((p.library_back==HOME || p.library_back==MATCH) && sv_can_compare()) sv_compare_plan(FILES);
  else sv_show(p.page);
}
#endif

static bool sv_save(bool all)
{
  char *name=p.file[all];
  uint32_t ts=rtc_get_tr_bin();
  for (int i=0;i<100;i++) {
    plot_printf(name,sizeof p.file[0],"%s%02d%02d%02d.CSV",all?"RA":"RS",
                (int)(ts>>16)&255,(int)(ts>>8)&255,i);
    if (rec_open(name,FA_CREATE_NEW|FA_WRITE)==FR_OK) break;
    if (rec_res!=FR_EXIST || i==99) return false;
  }
  REC_OUT("# %s,%s,%s\r\n",VERSION,p.stamp[all],p.partial[all]?"partial":"complete");
  REC_OUT("# type=Unspecified,source=SA,location=unknown\r\n");
  if (!all && p.expected) REC_OUT("# expected_Hz=%U,user marked,identity=unknown\r\n",sv_f(p.last,p.expected-1));
  REC_OUT("# %d points per sweep,threshold from first check\r\n",SV_POINTS);
  REC_OUT("start_Hz,stop_Hz,sample_Hz,hits,checks,peak_dBm,rbw_Hz,cutoff_dBm%s\r\n",all?"":",repeated_below_cutoff");
  for (int i=0;i<(all?p.ranked:SV_POINTS);i++) {
    int b=all?p.order[i]:p.last;
    sv_total *t=all?&sv.all[b]:&sv.single;
    REC_OUT("%U,%U,",sv_f(b,0),sv_f(b,SV_POINTS-1));
    if (!all) REC_OUT("%U",sv_f(b,i));
    if (!t->checks) REC_OUT(",,0,,,%s\r\n",all?"":",");
    else REC_OUT(",%u,%u,%d,%u,%d%s\r\n",all?t->hits:sv.bins.hits[i],t->checks,
                 all?t->peak:sv.bins.peak[i],t->rbw*100u,t->cutoff,
                 all?"":sv.history[i]==SV_REPEATED?",1":",0");
  }
  return rec_close()==FR_OK;
}

static void sv_time(int y, bool all)
{
  sv_format("%s",p.stamp[all]);
  p.buf[10]=' ';
  strcpy(p.buf+19," UTC");
  sv_text(y,p.buf,T_TEXT2);
}

static void sv_draw(void)
{
  p.nkeys=0;
  if (p.page!=RUN && !(p.page==ID_RUN && ident.batch)) p.live=false;
  if (!p.live) ui_fill(0,0,SV_W,SV_H,tk[T_BG]);
  switch (p.page) {
  case HOME: return;
  case ID_RUN:
    if (ident.batch) id_survey();
    else if (!ident.in_place) id_page();
    else if (ident.back==PEAKS) sv_rows(false);
    else sv_detail();
    break;
  case ID_RESULT: case ID_NOTE: case ID_STATS: id_page(); break;
#ifdef ID_LAB
  case ID_PICK: id_options(); break;
  case ID_HELP:
    sv_guide("Identify signal","FT8 checks one strong peak for up to a minute. Time code checks 10 MHz for 20 seconds.\nUnknown means no clear match. Replay uses stored data.");
    sv_back(OPEN,ID_PICK);
    break;
#endif
  case HOME_SURVEY:
    task_heading("Survey",SV_W-76);
    sv_format("All ranges\n%d presets",p.count);
    sv_tile(0,p.buf,SI_BANDS,OPEN,PLAN);
    sv_tile(1,"One range\nPick a preset",SI_CHEV,OPEN,PICK);
    sv_tile(2,"Custom range\nSet frequencies",SI_MENU,TOOLS,0);
    if (setting.multi_band || setting.frequency_offset!=FREQUENCY_SHIFT)
      sv_format("Spectrum range\nCheck settings");
    else sv_limits(true,get_sweep_frequency(ST_START),get_sweep_frequency(ST_STOP));
    sv_tile(3,p.buf,SI_PEAK,CUSTOM,0);
    if (p.last || p.ranked) {
      sv_bottom(0,2,"Recent",OPEN,RECENT);
      sv_bottom(1,2,SV_W==320?"Saved":"Saved surveys",OPEN,FILES);
    } else sv_bottom(0,1,"Saved surveys",OPEN,FILES);
    sv_help_key();
    break;
  case MATCH: {
    bool one=p.has_ref[0], all=p.has_ref[1];
    bool pair=one && p.last && !p.current_ref && !sv_mismatch();
    sv_title("Compare");
    if (one || all) {
      if (pair) {
        sv_text(50,p.ref==SIGINT_BAND_COUNT && p.ref_spectrum?"Spectrum range":sv_name(p.ref),T_TEXT);
        sv_format("Current   %s",p.stamp[0]);
        p.buf[20]=' ';
        strcpy(p.buf+29," UTC");
        sv_text(78,p.buf,T_ACCENT);
        sv_format("Previous  %s",p.ref_time[0]);
        sv_text(104,p.buf,T_TEXT2);
        if (p.partial[0] || p.ref_partial) sv_text(130,p.partial[0] && p.ref_partial?"Both partial":p.partial[0]?"Current partial":"Previous partial",T_TEXT2);
        if (all) {
          sv_format("All ranges  %s",p.ref_time[1]);
          sv_text(158,p.buf,T_TEXT2);
        }
      } else {
        sv_text(43,one && p.ref_partial?FT(previous_partial, "Previous (partial)"):"Previous",T_TEXT2);
        sv_text(72,!one?"All ranges":p.ref==SIGINT_BAND_COUNT?(p.ref_spectrum?"Spectrum range":"Custom range"):sv_name(p.ref),T_TEXT);
        sv_text(100,p.ref_time[!one],T_TEXT2);
        if (one && all) {
          sv_text(145,"All ranges",T_TEXT);
          sv_text(173,p.ref_time[1],T_TEXT2);
        } else {
          if (one && p.ref==SIGINT_BAND_COUNT) {
            sv_limits(false,p.reference_span[0],p.reference_span[1]);
            sv_text(130,p.buf,T_TEXT);
          }
          sv_text(170,FT(repeat_with_the_same_antenna, "Repeat with the same antenna."),T_TEXT2);
        }
      }
      int half=(SV_W-6)/2;
      if (pair) sv_key(6,SV_BOTTOM-56,all?half-6:SV_W-12,52,"View changes",UB_NORMAL,SI_CLOCK,RECALL,0);
      if (one && all) {
        int x=pair?6+half:6;
        sv_key(x,SV_BOTTOM-56,SV_W-x-6,52,"Saved surveys",UB_NORMAL,SI_CLOCK,OPEN,FILES);
        sv_bottom(0,2,"Run all",CHOOSE,0);
      } else sv_bottom(0,2,SV_W==320?"Saved":"Saved surveys",OPEN,FILES);
      sv_bottom(1,2,one && all?"Run range":"Run again",CHOOSE,one?p.ref:0);
    } else if (p.last && sv.single.checks) {
      sv_text(48,sv_name(p.last),T_ACCENT);
      sv_time(78,false);
      sv_text(120,FT(compare_this_survey_or_open, "Compare this survey or open one."),T_TEXT);
      sv_bottom(0,2,SV_W==320?"Saved":"Saved surveys",OPEN,FILES);
      sv_bottom(1,2,"Compare",COMPARE,1);
    } else sv_bottom(0,1,"Saved surveys",OPEN,FILES);
    sv_help_key();
    break;
  }
  case RECENT: {
    sv_title("Recent surveys");
    sv_back(OPEN,HOME_SURVEY);
    int tile=0,h=(SV_BOTTOM-54)/3;
    for (int all=0;all<2;all++) if (all?p.ranked:p.last) {
      const char *name=all?"All ranges":sv_name(p.last);
      int y=54+tile++*h;
      sv_format("%s   %s%s\n%s",name,p.saved[all]?"Saved":"RAM only",p.partial[all]?" / partial":"",p.stamp[all]);
      sv_key(6,y,SV_W-12,h-6,p.buf,UB_NORMAL,SI_CLOCK,OPEN,all?RANGES:PEAKS);
    }
    if (p.expected) sv_key(6,54+tile++*h,SV_W-12,h-6,"My note",UB_NORMAL,SI_LOG,OPEN,ENVIRONMENT);
    if (!tile) sv_text(84,"No recent surveys",T_TEXT2);
    sv_help_key();
    break;
  }
  case ACTIONS:
    sv_title("Inspect");
    sv_text(34,p.expected==sv_bin(p.selected)+1?FT(tagged_familiar_in_this_survey, "Tagged familiar in this survey"):"Use this reading",T_TEXT2);
    sv_tile(0,"Live spectrum",SI_PEAK,INSPECT,0);
    sv_tile(1,"Add to watch list",SI_BELL,INSPECT,1);
    sv_tile(2,"Save / compare",SI_SD,OPEN,STORE);
    sv_help_key();
    sv_tile(4,p.expected==sv_bin(p.selected)+1?"Remove tag":"Tag familiar",SI_LOG,MARK_EXPECTED,0);
    sv_tile(3,"How to verify",SI_BANDS,OPEN,CHECK_READING);
    sv_back(OPEN,DETAIL);
    sv_bottom(0,2,"Identify",ID_OPEN,1);
    sv_bottom(1,2,"Start\nhunt",INSPECT,2);
    break;
  case CHECK_READING:
    sv_guide("How to verify",
      FT(guide_1, "Narrow the range in Spectrum and check again. "
      "Does the reading repeat?\n"
      "A brief peak may be interference. "
      "A band name is only a clue."));
    sv_back(OPEN,ACTIONS);
    sv_bottom(0,1,"Spectrum",INSPECT,0);
    break;
  case ENVIRONMENT:
    if (p.expected) {
      format_mhz(p.buf,sizeof p.buf,"Familiar here   %u.%03u MHz",sv_f(p.last,p.expected-1));
      sv_text(48,p.buf,T_ACCENT);
      sv_guide("Survey note",
        FT(guide_2, "\nSave this survey to keep the tag. A new tag replaces it.\n"
        "It will not hide readings or change Watch or Compare. "
        "Source unknown."));
    } else sv_guide("Survey note",FT(guide_3, "Tag removed. Save to keep changes."));
    sv_back(OPEN,p.env_back);
    break;
  case REPORT: {
    bool all=p.broad;
    int b=all?p.order[0]:p.last;
    sv_total *t=all?&sv.all[b]:&sv.single;
    sv_title("Report");
    sv_text(38,p.partial[all]?"Partial":"Complete",T_ACCENT);
    sv_time(64,all);
    if (all) {
      int n=sv_checked();
      sv_format("Ranges: %d checked, %d unchecked",n,p.ranked-n);
      sv_text(90,p.buf,T_TEXT);
    }
    if (all && !t->hits) {
      sv_text(128,t->checks?FT(no_activity_observed, "No activity observed"):"No data",T_TEXT);
    } else {
      sv_format("%s%s",all?"Most active: ":"",sv_name(b));
      sv_text(116,p.buf,T_TEXT);
      sv_span(b);
      sv_text(142,p.buf,T_TEXT2);
      if (t->checks) sv_format(all?"Range active on %u of %u sweeps":"Any point active on %u of %u sweeps",t->hits,t->checks);
      else sv_format("No data");
      sv_text(168,p.buf,T_TEXT);
    }
    if (t->checks && (!all || t->hits)) {
      sv_format("Peak %d dBm",t->peak);
      sv_text(193,p.buf,T_TEXT);
    }
    sv_text(220,all?"Sweeps do not measure airtime.":"Rows group peaks. Sweeps count once.",T_TEXT2);
    sv_back(OPEN,STORE);
    sv_bottom(0,1,p.saved[all]?"Saved":"Save",SAVE,0);
    break;
  }
  case FILES:
#ifdef __SIGINT__
    sv_files();
#endif
    break;
  case KEEP:
  case DROP:
  case CONFIRM: {
    bool drop=p.page==DROP;
    bool keep=p.origin==MATCH && (p.compare_back || (!p.broad && p.current_ref));
    bool repeat=p.origin==(p.broad?RANGES:PEAKS);
    // Register Cancel first for either initial jog direction and first click.
    // Its touch position is always the rightmost button.
    int n=drop?2:3;
    int cancel=repeat?p.origin:PLAN;
    if (drop) cancel=p.broad?RANGES:PEAKS;
    if (p.page==KEEP) cancel=FILES;
    sv_bottom(n-1,n,"Cancel",OPEN,cancel);
    sv_title(p.page==KEEP?"Open saved survey?":drop?(p.saved[p.broad]?"Close results?":p.comparing?"Discard current?":"Discard survey?"):
             sv_again() || p.origin==MATCH?"Run comparison?":"Start new survey?");
    int gap=SV_W==320?32:20;
    int y=40;
    if (p.page==CONFIRM) {
      const char *range=p.broad?"All ranges":p.band==SIGINT_BAND_COUNT?(p.spectrum_next?"Spectrum range":"Custom range"):sv_name(p.band);
      sv_text(y,"New survey",T_TEXT2);
      // All ranges stores a visit count. Match the plan's estimate.
      int sec=p.broad?p.seconds*p.count*6:p.seconds;
      if (p.broad) sv_format("%s   ~%d:%02d",range,sec/60,sec%60);
      else if (!sec) sv_format("%s   Until stopped",range);
      else if (sec<60) sv_format("%s   %d sec",range,sec);
      else if (sec%60) sv_format("%s   %d min %d sec",range,sec/60,sec%60);
      else sv_format("%s   %d min",range,sec/60);
      sv_text(y+gap,p.buf,T_TEXT);
      y+=2*gap+8;
    }
    if (!drop) {
      sv_text(y,"Unsaved survey",T_TEXT2);
      y+=gap;
    }
    sv_format("%s  %s",p.broad?"All ranges":sv_name(p.last),p.partial[p.broad]?"(partial)":"");
    sv_text(y,p.buf,T_TEXT);
    sv_time(y+gap,p.broad);
    y+=2*gap+10;
    if (p.page==KEEP) {
      sv_text(y,FT(open_replaces,"Open replaces these unsaved results."),T_ACCENT);
      sv_text(y+gap,FT(save_open,"Save & open keeps a copy on SD."),T_TEXT);
      sv_bottom(1,3,"Save &\nopen",SAVE,0);
      sv_bottom(0,3,"Discard &\nopen",LOAD,p.pending_file);
    } else if (drop) {
      sv_text(120,p.saved[p.broad]?FT(the_sd_copy_stays_saved, "The SD copy stays saved."):FT(lose_current_survey_results, "Discard removes these results."),T_ACCENT);
      sv_text(151,p.comparing?FT(previous_stays_in_memory, "Previous stays in memory."):FT(other_surveys_are_unchanged, "Other surveys are unchanged."),T_TEXT2);
      sv_bottom(0,2,p.saved[p.broad]?"Close":"Discard",DISCARD,0);
    } else {
      sv_text(y,keep?FT(keep_reference,"Start keeps a comparison in memory."):FT(start_replaces,"Start replaces these unsaved results."),T_ACCENT);
      sv_text(y+gap,FT(save_start,"Save & start keeps a copy on SD."),T_TEXT);
      if (sv_again()) sv_text(y+2*gap,FT(previous_stays_in_memory,"Previous stays in memory."),T_TEXT2);
      sv_bottom(1,3,"Save &\nstart",SAVE,0);
      sv_bottom(0,3,keep?"Keep &\ncompare":"Discard &\nstart",START,p.seconds);
    }
    if (!drop && p.message) sv_text(SV_BOTTOM-25,p.message,T_WARNING);
    break;
  }
  case PICK:
    sv_picker(p.pick,p.pick+6<p.count,HOME_SURVEY);
    sv_title(p.guide==1?"Watch":p.guide==2?"Hunt":"Choose a range");
    sv_format("Page %d of %d",1+p.pick/6,(p.count+5)/6);
    sv_text(34,p.buf,T_TEXT2);
    for (int i=0;i<6 && i+p.pick<p.count;i++) {
      int b=p.bands[i+p.pick];
      sv_tile(i,sigint_band_label(b),-1,CHOOSE,b);
    }
    break;
  case DURATION: {
    sv_format("Time   %d:%02d",p.duration/60,p.duration%60);
    sv_title(p.buf);
    sv_text(36,FT(minutes_and_seconds, "Minutes and seconds"),T_TEXT2);
    for (int i=0;i<6;i++) {
      int w=(SV_W-6)/3, h=(SV_BOTTOM-56)/2;
      sv_format("%s %s",i<3?"+":"-",i%3==0?"1 min":i%3==1?"10 sec":"1 sec");
      sv_key(6+i%3*w,56+i/3*h,w-6,h-6,p.buf,UB_NORMAL,-1,ADJUST,i);
    }
    sv_back(OPEN,PLAN);
    sv_help_key();
    sv_bottom(0,1,p.origin==MATCH || sv_again()?"Run and compare":"Start survey",START,p.duration);
    break;
  }
  case PLAN: {
    sv_title(p.broad?"All ranges":sv_name(p.band));
    if (p.origin==MATCH && p.compare_back) sv_format(p.partial[p.broad]?"Previous survey (partial)":"Previous survey");
    else if (p.broad) sv_format("%d ranges / 5 sec + finish sweep",p.count);
    else sv_span(p.band);
    sv_text(54,p.buf,T_ACCENT);
    if (sv_again() || (p.origin==MATCH && !p.compare_back)) {
      sv_format("Previous  %s",p.ref_time[p.broad]);
      sv_text(77,p.buf,T_TEXT2);
    } else if (p.origin==MATCH) sv_time(77,p.broad);
    else sv_text(77,p.broad?FT(approximate_times_min_sec, "Approximate times  /  min:sec"):FT(how_long_should_we_check, "How long should we check?"),T_TEXT);
    for (int i=0;i<3;i++) {
      int v=p.broad?(i==0?1:i==1?2:6):(i==0?30:i==1?60:300);
      int sec=p.broad?v*6*p.count:v;
      if (p.broad) sv_format("%s\n%d %s\n~%d:%02d",i==0?"Quick":i==1?"Standard":"Long",v,v==1?"visit":"visits",sec/60,sec%60);
      else sv_format("%d %s",v<60?v:v/60,v<60?"Sec":"Min");
      int w=(SV_W-6)/3;
      sv_key(6+i*w,101,w-6,p.broad?SV_BOTTOM-180:(SV_BOTTOM-135)/2-6,p.buf,UB_NORMAL,-1,START,v);
    }
    if (!p.broad) {
      int w=(SV_W-6)/2, h=(SV_BOTTOM-135)/2;
      sv_key(6,101+h,w-6,h-6,"Custom time",UB_NORMAL,-1,OPEN,DURATION);
      sv_key(6+w,101+h,w-6,h-6,"Until stopped",UB_NORMAL,-1,START,0);
    }
    bool offer_id=sv_auto_available();
    if (offer_id) sv_bottom(0,1,p.auto_id?"Auto ID   On":"Auto ID   Off",ID_TOGGLE,0);
    sv_text(SV_BOTTOM-29,offer_id && p.auto_id?"Top 3 after scan. ~22 sec each.":p.origin==MATCH || sv_again()?FT(tap_a_time_to_run, "Tap a time to run and compare."):
            p.origin==PEAKS?"Repeat survey without comparing.":"Tap a time to begin.",T_TEXT);
    bool editor=p.origin==HOME_SURVEY && !p.broad && p.band==SIGINT_BAND_COUNT && !p.spectrum_next;
    sv_back(editor?TOOLS:OPEN,editor?0:p.origin==MATCH && p.compare_back?p.compare_back:p.origin);
    sv_help_key();
    break;
  }
  case SHELVED: {
    selection=p.focus;
    home_draw(UINT32_MAX);
    for (int i=0;i<HOME_TILES;i++) {
      home_rect box=home_bounds(i);
      p.keys[p.nkeys++]=(sv_target){box.x,box.y,box.w,box.h,TASK,i};
    }
    p.keys[p.nkeys++]=(sv_target){SV_W-70,1,64,52,OPEN,WHY};
    break;
  }
  case SWITCH_TASK:
    sv_guide("End survey?",
      FT(guide_4, "This survey is paused. "
      "Switching keeps completed checks."));
    sv_bottom(0,2,"Resume",TASK,HOME_SURVEY_TILE);
    sv_bottom(1,2,"End / switch",SWITCH,0);
    break;
  case RUN:
    if (p.peek) {
      sv_leader *r=&sv.top[p.peek-1];
      sv_title("Activity / paused");
      sv_leader_name(r->id);
      sv_text(55,p.buf,T_TEXT);
      if (p.broad) { sv_span(r->id); sv_text(80,p.buf,T_TEXT2); }
      sv_format("%u of %u checks active",r->hits,r->checks);
      sv_text(118,p.buf,T_ACCENT);
      sv_meter(150,sv_percent(r->hits,r->checks),12);
      sv_text(188,p.paused?"Back keeps paused":"Back resumes",T_TEXT);
      sv_text(214,p.broad?FT(end_to_survey_a_range, "End to survey a range."):p.seconds?FT(end_to_inspect_a_reading, "End to inspect a reading."):FT(stop_to_inspect_a_reading, "Stop to inspect a reading."),T_TEXT2);
      sv_back(PEEK,0);
    } else {
      sv_live(true);
      sv_bottom(0,2,p.paused?"Resume":"Pause",PAUSE,0);
    }
    sv_bottom(1,2,p.seconds?"End":"Stop",END,0);
    break;
  case RANGES: sv_rows(true); break;
  case PEAKS: sv_rows(false); break;
  case DETAIL: sv_detail(); break;
  case WHY:
    sv_back(OPEN,p.review);
    if (p.review==SHELVED) {
      sv_guide("Survey paused",FT(paused_home,"Back closes Help.\nTap Continue survey to resume.\nEnd the survey before setting UTC."));
      break;
    }
    if (p.review==MATCH) {
      sv_guide("Compare",FT(compare_pick,
        "Choose a survey, then a time to rerun its range.\n"
        "View changes shows a matching single-range pair without scanning. Power off clears the pair."));
      break;
    }
    if (p.review==FILES) {
      sv_guide(p.library_back==HOME?"Compare":"Saved surveys",p.library_back==HOME || p.library_back==MATCH?
        FT(compare_files,"Pick Previous, then duration. Opening a file does not scan.\nZ means UTC. Prev and Next turn pages."):
        FT(saved_pick,"Tap to reopen. Z means UTC. Prev and Next turn pages."));
      break;
    }
    if (p.review==PICK) {
      sv_guide("Choose a range",FT(pick_help,"Choose a preset, then a time. Prev and Next turn pages."));
      break;
    }
    if (p.review==PLAN || p.review==DURATION) {
      bool compare=p.origin==MATCH || sv_again();
      sv_title(compare?"Compare":"Survey");
      int y=field_body(p.review==DURATION?
        FT(custom_help,"Set 0:01 to 99:59. Back keeps the time without starting.\n"):
        p.broad?FT(visits_help,"Set visits per range. Times are estimates.\n"):
        FT(duration_help,"Choose a time or Until stopped.\n"),56);
      field_body(sv_auto_available()?
        FT(auto_help,"Auto ID checks up to 3 peaks after a full survey. Allow about 22 s each. It stays on until switched off or restarted. One check is a full sweep."):
        compare?
        FT(compare_time,"Compare with Previous. One check is a full sweep. Brief signals can be missed."):
        FT(run_time,"One check is a full sweep. Brief signals can be missed."),y);
      break;
    }
    if (p.review==PEAKS || p.review==RANGES) {
      if (p.review==RANGES)
        sv_guide("All ranges",FT(range_results,"Checked means a full sweep. Partial means ended early. No data means no full sweep. % shows active checks."));
      else if (p.comparing)
        sv_guide("What changed?",FT(compare_help,
          "Only means flagged in one survey. A flag needs an active check or a weak repeat. Both can have peaks.\n"
          "Most active first per group. % is active checks. dB compares peaks. Compare again keeps Previous."));
      else sv_guide("Survey results",FT(result_help,
          "Most active first. Repeated = weak peak seen again. "
          "Tap a frequency for readings or an ID for help.\n"
          "IDs are temporary. Attempts include failures. Tap Recheck to retry."));
      break;
    }
    if (p.review==STORE) {
      sv_guide("Save or compare",
        FT(guide_5, "Save to SD keeps Current. Report summarizes it.\n"
        "Compare again runs a new survey against Previous. Power off clears Previous."));
      break;
    }
    if (p.review==HOME_SURVEY) {
      sv_guide("What is a survey?",
        FT(guide_6, "Check activity over time. Busiest results come first. "
        "Tap a row to pause. End to see results.\n"
        "A check is one full sweep. Active means at least -80 dBm and 10 dB above the first background. Brief signals can be missed. "
        "Save keeps a copy on the SD card."));
      break;
    }
    if (p.review==RECENT) {
      sv_guide("Recent surveys",
        FT(guide_7, "The last single range and All ranges stay in memory until replaced, cleared or powered off. My note shows your tag.\n"
        "Save a survey to keep it on the SD card."));
      break;
    }
    if (p.review==ACTIONS) {
      sv_guide("Inspect",
        FT(guide_8, "Watch adds a channel. Hunt follows its level. Identify checks the live signal. Tag familiar adds a note.\n"
        "List bars show activity. The reading bar shows peak strength. A band is only a clue."));
    }
    break;
  case STORE: {
    sv_title(p.comparing?"Save current survey":"Save or compare");
    if (p.has_ref[p.broad]) {
      sv_format("Previous  %s",p.ref_time[p.broad]);
      sv_text(34,p.buf,T_TEXT2);
    } else sv_text(34,FT(choose_previous_to_compare, "Choose Previous to compare."),T_TEXT2);
    sv_tile(2,"Report",SI_LOG,OPEN,REPORT);
    sv_tile(5,p.saved[p.broad]?"Close results":p.comparing?"Discard current":"Discard survey",SI_CLOSE,OPEN,DROP);
    sv_tile(0,p.saved[p.broad]?"Saved on SD":"Save to SD",SI_SD,SAVE,0);
    sv_tile(1,p.has_ref[p.broad]?"Replace Previous":"Set as Previous",SI_LOG,REFERENCE,0);
    if (p.has_ref[p.broad]) {
      sv_tile(3,"Clear Previous",SI_CLOSE,CLEAR_REF,0);
      const char *why=p.broad?NULL:sv_mismatch();
      if (why) sv_text(58+2*(SV_BOTTOM-54)/3,why,T_TEXT2);
      else sv_tile(4,p.comparing?"Survey results":"Compare to Previous",SI_BANDS,COMPARE,0);
    }
    sv_back(OPEN,p.store_back);
    sv_help_key();
    break;
  }
  case NOTICE:
    sv_title(p.message==p.file[p.broad]?"Saved to SD":"Survey");
    sv_text(66,p.broad?"All ranges":sv_name(p.last),T_ACCENT);
    sv_time(104,p.broad);
    sv_text(154,p.message==p.file[p.broad]?FT(survey_saved_files, "Survey > Saved surveys"):p.message,T_TEXT2);
    sv_back(OPEN,STORE);
    if (p.message==p.file[p.broad] && sv_can_compare() && !p.guide)
      sv_bottom(0,1,"Compare this survey",COMPARE,2);
    break;
  }
  if (p.page!=SHELVED)
    sv_key(HOME_X,HOME_Y,HOME_W,HOME_H,"Home",UB_NORMAL,-1,
           p.page==RUN?SHELVE:OPEN,field_shelved?SHELVED:HOME);
}

static void survey_press(int x,int y,int key)
{
  if (key & (EVT_UP|EVT_DOWN)) {
    p.focus=p.focus<0?0:(p.focus+p.nkeys+(key&EVT_UP?1:-1))%p.nkeys;
    sv_draw();
    return;
  }
  int i;
  if (key & EVT_BUTTON_SINGLE_CLICK) {
    if (p.focus<0) {
      p.focus=0;
      sv_draw();
      return;
    }
    i=p.focus;
  } else {
    // Hit the topmost visible control first (portrait ID inside a row).
    for (i=p.nkeys-1;i>=0;i--) {
      sv_target *k=&p.keys[i];
      if (x>=k->x && x<k->x+k->w && y>=k->y && y<k->y+k->h) break;
    }
  }
  if (i<0 || i>=p.nkeys) return;
  int arg=p.keys[i].arg;
  int action=p.keys[i].action;
  // The upper half and the jog wheel still open the reading. Its ID
  // button also opens the explanation without requiring a precise tap.
  if (!key && action==READ && !p.comparing && !p.guide && p.labels[arg] &&
      y>p.keys[i].y+p.keys[i].h/2 && x<p.keys[i].x+p.keys[i].w-104)
    action=ID_INFO;
  switch (action) {
  case ID_TOGGLE: p.auto_id=!p.auto_id; break;
  case ID_INFO: case ID_OPEN:
    ident.back=p.page;
    if (p.page==PEAKS) p.selected=arg;
    ident.target=sv_f(p.last,sv_bin(p.selected));
    if (action==ID_INFO) {
      ident.mode=ID_AUTO;
      sv_show(ID_NOTE);
    } else id_start(ID_AUTO);
    return;
  case ID_BACK: id_back(); return;
#ifdef ID_LAB
  case ID_START: id_start(arg); return;
  case ID_STOP: id_restore(); sv_show(ID_PICK); return;
#else
  case ID_START: id_start(ID_AUTO); return;
#endif
  case RECALL:
    p.parent[0]=MATCH;
    p.broad=p.opened=false;
    p.comparing=true;
    p.selected=p.peak=0;
    sv_show(PEAKS);
    return;
  case TOOLS:
    survey_leave();
    field_custom();
    return;
  case INSPECT:
    if (arg==1) {
      // Watch opens another full screen. Do not paint Spectrum in between.
      selection=-1;
      menu_current_level=0;
      ui_mode=UI_MENU;
    } else survey_leave();
    field_inspect(sv_id_screen()?ident.target:sv_f(p.last,sv_bin(p.selected)),arg);
    return;
  case CLEAR_REF:
    if (!p.broad) p.current_ref=false;
    if (p.comparing && !p.broad) { p.peak=p.selected=0; p.store_back=PEAKS; }
    p.has_ref[p.broad]=p.comparing=false;
    break;
  case SHELVE:
#ifdef __SIGINT__
    if (rrh.pending) rrh.mixed=true;
#endif
    if (!p.paused && !p.peek) p.paused_at=sv_now();
    p.peek=0;
    p.paused=field_shelved=true;
    sv_show(SHELVED);
    return;
  case TASK:
    if (arg==HOME_SURVEY_TILE) {
      p.since+=sv_now()-p.paused_at;
      field_shelved=p.paused=false;
      p.painted=sv_now();
      sv_show(RUN);
    } else {
      p.next_task=arg;
      sv_show(SWITCH_TASK);
    }
    return;
  case SWITCH:
    field_shelved=false;
    sv_finish(true);
    survey_home();
    menu_invoke(p.next_task);
    return;
  case CUSTOM: sv_custom(true); return;
  case DISCARD:
    if (p.broad) p.ranked=p.row=0;
    else p.last=p.peak=p.expected=0;
    p.comparing=false;
    arg=p.parent[p.broad];
    if (arg==RANGES) p.broad=true;
    sv_show(arg);
    return;
  case MARK_EXPECTED:
    p.env_back=ACTIONS;
    p.expected=p.expected==sv_bin(p.selected)+1?0:sv_bin(p.selected)+1;
    p.saved[0]=false;
    sv_show(ENVIRONMENT);
    return;
  case LOAD:
#ifdef __SIGINT__
    sv_load(arg);
#endif
    return;
  case ADJUST: {
    int step=arg%3==0?60:arg%3==1?10:1;
    p.duration+=arg<3?step:-step;
    if (p.duration<1) p.duration=1;
    if (p.duration>5999) p.duration=5999;
    break;
  }
  case OPEN:
    if (arg==DURATION && !p.duration) p.duration=60;
    if (arg==FILES && (p.page==HOME_SURVEY || p.page==MATCH)) {
      p.offset=0;
      p.library_back=p.page;
    }
    if (arg==MATCH || arg==RECENT || arg==FILES) {
      if (p.comparing) p.peak=p.selected=0;
      p.comparing=false;
      if (arg==MATCH) p.broad=false;
    }
    if (arg==ENVIRONMENT) p.env_back=p.page;
    if (p.page==RECENT && (arg==RANGES || arg==PEAKS)) {
      p.parent[arg==RANGES]=RECENT;
      if (arg==RANGES) p.row=0;
      else p.peak=0;
    }
    if (arg==HOME_SURVEY && p.guide && p.page==PICK) {
      survey_home();
      menu_invoke(p.guide);
      return;
    }
    if (arg==RECENT || arg==RANGES || arg==HOME_SURVEY) p.guide=0;
    if (arg==PLAN && p.page==HOME_SURVEY) {
      p.broad=true;
      p.origin=HOME_SURVEY;
    }
    if (arg==WHY) p.review=p.page;
    if (arg==STORE && (p.page==RANGES || p.page==PEAKS || p.page==ACTIONS))
      p.store_back=p.page;
    if (arg==RANGES || arg==PEAKS) {
      if (p.broad!=(arg==RANGES)) p.comparing=false;
      p.broad=arg==RANGES;
    }
    sv_show(arg);
    return;
  case CHOOSE:
    if (arg==SIGINT_BAND_COUNT) {
      memcpy(p.pending,p.page==MATCH?p.reference_span:p.custom,sizeof p.custom);
      p.spectrum_next=p.page==MATCH?p.ref_spectrum:p.spectrum_result;
    }
    p.band=arg;
    p.broad=arg==0;
    p.origin=p.page;
    p.compare_back=HOME;
    sv_show(PLAN);
    return;
  case START:
    // PLAN validates the pending range before offering a replacement.
    if (p.page==CONFIRM) { sv_start(arg); return; }
    if ((p.broad && !p.count) || (!p.broad && sv_f(p.band,0)<minFreq) ||
        (!p.broad && sv_f(p.band,SV_POINTS-1)>maxFreq) ||
        setting.frequency_offset!=FREQUENCY_SHIFT) {
      drawMessageBox("Survey","Check range and offset",1500);
      break;
    }
    if (!p.saved[p.broad] && (p.broad?p.ranked:p.last)) {
      p.seconds=arg;
      p.message=NULL;
      sv_show(CONFIRM);
      return;
    }
    sv_start(arg);
    return;
  case MORE: {
    int delta=arg?-3:3;
    if (p.page==DETAIL) {
      p.selected+=arg?-1:1;
      p.peak=p.selected/3*3;
    }
    if (p.page==FILES) p.offset+=delta;
    if (p.page==PICK) p.pick+=2*delta;
    if (p.page==RANGES) p.row+=delta;
    if (p.page==PEAKS) p.peak+=delta;
    break;
  }
  case PAUSE:
#ifdef __SIGINT__
    if (rrh.pending) rrh.mixed=true;
#endif
    if (p.paused) p.since+=sv_now()-p.paused_at;
    else p.paused_at=sv_now();
    p.paused=!p.paused;
    break;
  case PEEK:
#ifdef __SIGINT__
    if (rrh.pending) rrh.mixed=true;
#endif
    if (!p.paused) {
      if (arg) p.paused_at=sv_now();
      else p.since+=sv_now()-p.paused_at;
    }
    p.peek=arg;
    p.live=false;
    break;
  case END:
    sv_finish(p.seconds || !sv.single.checks);
    sv_results();
    return;
  case READ: p.selected=arg; sv_show(DETAIL); return;
  case MODE: p.expert=!p.expert; break;
  case SAVE:
    p.message=p.file[p.broad];
    if (!p.saved[p.broad]) {
      if (!sv_save(p.broad)) p.message="Save failed. Check the SD card.";
      else if (!sv_snapshot(p.broad)) p.message="CSV saved. Cannot reopen survey.";
      else p.saved[p.broad]=true;
    }
    if (p.page==KEEP) {
#ifdef __SIGINT__
      if (p.saved[p.broad]) sv_load(p.pending_file);
      else sv_show(KEEP);
#endif
    } else if (p.page==CONFIRM) {
      if (p.saved[p.broad]) sv_start(p.seconds);
      else sv_show(CONFIRM);
    } else sv_show(NOTICE);
    return;
  case REFERENCE:
    if (!sv_can_compare()) {
      p.message="No checks to compare";
    } else {
      sv_set_previous();
      if (p.comparing && !p.broad) { p.peak=p.selected=0; p.store_back=PEAKS; }
      p.comparing=false;
      p.message="Previous set until power off";
    }
    sv_show(NOTICE);
    return;
  case COMPARE:
    // Save confirmation and a freshly opened file name the survey to repeat.
    // Store also offers an explicit comparison of two existing surveys.
    if (arg==2 || (!p.broad && !p.comparing && (!p.has_ref[0] || p.current_ref || (arg && p.opened)))) {
      sv_compare_plan(p.page);
      return;
    }
    if (!p.broad && sv_mismatch()) {
      drawMessageBox("Cannot compare",sv_mismatch(),1800);
      break;
    }
    if (!p.broad) p.opened=false;
    p.comparing=!p.comparing;
    p.peak=p.selected=0;
    sv_show(p.broad?RANGES:PEAKS);
    return;
  }
  sv_show(p.page);
}
