// Included by survey.inc. All measurement and display work runs on the sweep thread.
#include "ft8_sync.h"
#include "ft8_example.h"

enum { ID_TARGET, ID_TIME, ID_PULSE, ID_REPLAY, ID_AUTO };
enum { ID_LISTEN, ID_FT8, ID_WWV, ID_BEACON, ID_OTHER, ID_TIMING, ID_DEMO, ID_PROFILE, ID_FADED, ID_CROWDED,
       ID_WEAK, ID_LOW_CONTRAST };
static struct {
  freq_t target, center;
  systime_t start, due, anchor;
  uint32_t rate, rtc, edges, dwells;
  enum sv_page back;
  unsigned mode, result, channel, elapsed, duration;
  int count, previous, peak, low, high, phase, missed;
  bool running, in_place;
  uint16_t line;
  uint8_t spur, batch, batch_pos;
  bool weak;
} ident;

static void id_restore(void)
{
  ident.batch=0;
  if (!ident.running) return;
  ident.running=false;
  setting.spur_removal=ident.spur;
  sv_release_input();
}

enum { TAG_NONE, TAG_DMR, TAG_P25, TAG_NXDN, TAG_UNKNOWN, TAG_LOST, TAG_MULTIPLE, TAG_TIMING, TAG_FADED,
       TAG_WEAK, TAG_LOW_CONTRAST };
// Keep the advice independent of the sampler. A later check reuses sv.id.
static const struct { const char *label, *meaning, *advice; } id_notes[]={
  [TAG_NONE]={NULL,NULL,NULL},
  [TAG_DMR]={"DMR Data (Likely)","Timing suggests DMR base station data.","Check again during activity."},
  [TAG_P25]={"P25 Control (Likely)","Pattern suggests a P25 control channel.","Check again for the same pattern."},
  [TAG_NXDN]={"NXDN 4800 (Likely)","Pattern suggests an NXDN 4800 control channel.","Check again for the same pattern."},
  [TAG_UNKNOWN]={"Unrecognized signal","No supported pattern matched.","Try again during steady activity."},
  [TAG_LOST]={"Cannot isolate signal","No single clear signal.","Narrow the range in Spectrum."},
  [TAG_MULTIPLE]={"Nearby signals unclear","Nearby signals overlap.","Narrow the range in Spectrum."},
  [TAG_TIMING]={"ID check failed","Too few readings at the required times.","Retry and let the check finish."},
  [TAG_FADED]={"Signal lost","The signal faded or stopped.","Retry when the signal returns."},
  [TAG_WEAK]={"Peak too weak","Too weak during this check.","Retry when stronger."},
  [TAG_LOW_CONTRAST]={"Peak blends in","Peak near background during ID.","Try a quieter location."}
};

static const char *id_label(unsigned tag) { return id_notes[tag].label; }

static void id_explain(unsigned tag, bool details)
{
  sv_title("Signal ID");
  sv_reading(ident.target,true);
  sv_text(54,p.buf,T_TEXT2);
  sv_text(80,id_label(tag),T_ACCENT);
  int y=field_body(id_notes[tag].meaning,108);
  sv_text(y+2,"What to try",T_ACCENT);
  field_body(id_notes[tag].advice,y+24);
  sv_back(ID_BACK,0);
  int n=details?3:2;
  sv_bottom(0,n,"Spectrum",INSPECT,0);
  if (details) sv_bottom(1,n,"Details",OPEN,ID_STATS);
  sv_bottom(n-1,n,"Try again",ID_START,ID_AUTO);
}

static unsigned id_tag(int result)
{
  if (result==ID_TIMING) return TAG_TIMING;
  if (result==ID_CROWDED) return TAG_MULTIPLE;
  if (result==ID_FADED) return TAG_FADED;
  if (result==ID_WEAK) return TAG_WEAK;
  if (result==ID_LOW_CONTRAST) return TAG_LOW_CONTRAST;
  if (result!=ID_PROFILE) return TAG_LOST;
  if (sv.id.profile.digital==1) return TAG_DMR;
  if (sv.id.profile.digital==2) return TAG_P25;
  return sv.id.profile.matches>=3?TAG_NXDN:TAG_UNKNOWN;
}

static void id_end(int result)
{
  bool batch=ident.batch;
  if (batch) p.id_done++;
  if (ident.mode==ID_AUTO && ident.back!=HOME && (unsigned)p.selected<SV_MAX_PEAKS)
    p.labels[p.selected]=id_tag(result);
  id_restore();
  ident.result=result;
  if (!batch) {
    if (ident.in_place && result==ID_PROFILE) p.profile_row=p.selected+1;
    sv_show(ident.in_place?ident.back:ID_RESULT);
  }
}

static void id_start(unsigned mode);

// Follow active peaks and independently repeated weak peaks on page one.
// Only the strongest-reading fallback can be present without either test.
static bool id_candidate(unsigned row)
{
  return row<sv.bins.count || sv.history[sv.bins.order[row]]==SV_REPEATED;
}

static void id_batch(unsigned row)
{
  unsigned n=sv.shown<3?sv.shown:3;
  unsigned first=n && !id_candidate(0);
  if (row<first) row=first;
  if (row>=n) { sv_show(PEAKS); return; }
  p.selected=row;
  ident.target=sv_f(p.last,sv_bin(row));
  p.id_planned=ident.batch=n-first;
  ident.batch_pos=row-first+1;
  ident.back=p.page=PEAKS;
  p.focus=-1;
  id_start(ID_AUTO);
  if (!ident.running) ident.batch=0;
}
#ifdef __SIGINT__
static void identify_watch(unsigned channel)
{
  if (channel>=sigint_watch_n || field_running()) return;
  field_help_open=0;
  ident.channel=channel;
  ident.target=sigint_watch_f[channel];
  ident.back=HOME;
  ui_mode=UI_SURVEY;
  id_start(ID_AUTO);
  if (!ident.running) {
    ui_mode=UI_MENU;
    watch_details(channel);
  }
}
#endif

static void id_back(void)
{
  id_restore();
#ifdef __SIGINT__
  if (ident.back==HOME) {
    ui_mode=UI_MENU;
    // Spectrum resets the menu stack. Return to the stopped Watch row,
    // with the summary still one Back away.
    if (menu_stack[menu_current_level]!=menu_summary) {
      menu_stack[1]=menu_sigint_watch;
      menu_stack[2]=menu_summary;
      menu_current_level=2;
      selection=-1;
    }
    watch_details(ident.channel);
    return;
  }
#endif
  sv_show(ident.back);
}

#ifdef ID_LAB
static void id_options(void)
{
  sv_title("Signal tests");
  sv_format("FT8 here\n%.6QHz",ident.target);
  sv_tile(0,p.buf,-1,ID_START,ID_TARGET);
  sv_tile(1,"60 ms bursts\nSelected",SI_CLOCK,ID_START,ID_PULSE);
  sv_tile(2,"Time code\n10 MHz",SI_CLOCK,ID_START,ID_TIME);
  sv_tile(3,"Replay FT8\nRecorded test",SI_LOG,ID_START,ID_REPLAY);
  sv_back(ID_BACK,0);
  sv_bottom(0,1,"Help",OPEN,ID_HELP);
}
#endif

static void id_progress(void)
{
  sv_format("%u / %u seconds",ident.elapsed,ident.duration);
  ui_fill(8,174,SV_W-16,24,tk[T_BG]);
  sv_text(176,p.buf,T_TEXT);
  int w=SV_W-20, done=w*ident.elapsed/ident.duration;
  if (done) ui_fill(10,210,done,7,tk[T_ACCENT]);
  if (done<w) ui_fill(10+done,210,w-done,7,tk[sigint_sunlight ? T_SURFACE_HI : T_OUTLINE]);
}

// The front end trims HSI to avoid spurs. Measure ticks per three RTC
// seconds at the selected frequency, without changing either clock.
static uint32_t id_ticks(unsigned ms)
{
  return (ms*ident.rate+1500u)/3000u;
}

static uint32_t id_rtc(void)
{
  uint32_t tr=rtc_get_tr_bin();
#ifdef __SIGINT__
  (void)rtc_get_dr_bin(); // Release the STM32 calendar shadow lock.
#endif
  return tr;
}

enum { COARSE, FINE, LOWER, UPPER, CENTER, NX_LOW, NX_HIGH, DP_LOW, DP_HIGH };

static const char *id_stage(void)
{
  unsigned stage=sv.id.profile.stage;
  return !ident.rate?"Preparing receiver":stage<LOWER?"Locating signal":
         stage<NX_LOW?"Measuring signal":"Checking patterns";
}

// The final ranking can include weak signals absent from the last live sweep.
static void id_survey(void)
{
  ui_fill(SV_W-93,0,93,30,tk[T_BG]);
  task_heading(sv_name(p.last),SV_W-94);
  sv_format("%u of %u",ident.batch_pos,ident.batch);
  ui_text_clip(&sfont_s14,p.buf,SV_W-85,7,tk[T_ACCENT],tk[T_BG],SV_W-6);
  sv_meter(35,100*p.id_done/ident.batch,7);
  sv_line(48,"Survey complete",T_TEXT2);
  sv_line(68,"Auto ID in progress",T_ACCENT);
  if (p.live && (unsigned)p.leaders>sv.shown) {
    int y=88+sv.shown*((SV_BOTTOM-88)/3);
    ui_fill(0,y,SV_W,SV_BOTTOM-y,tk[T_BG]);
  }
  for (int i=0;i<3 && i<(int)sv.shown;i++) {
    int b=sv_bin(i);
    sv_leader r={sv.bins.hits[b],sv.single.checks,b};
    const char *note=p.labels[i]?id_label(p.labels[i]):!id_candidate(i)?"Skipped":
                     i==p.selected?id_stage():"Waiting to identify";
    int line=sv_live_row(i,&r,false,note);
    if (i==p.selected) ident.line=line;
  }
  p.leaders=sv.shown<3?sv.shown:3;
  p.live=true;
  sv_bottom(0,1,"Stop Auto ID",ID_BACK,0);
}

// Refresh only the active line between timed blocks.
static void id_stage_changed(void)
{
  if (!ident.in_place) { sv_draw(); return; }
  int end=ui_text_clip(&sfont_s14,id_stage(),18,ident.line,tk[T_ACCENT],tk[T_SURFACE],202);
  ui_fill(end,ident.line,202-end,16,tk[T_SURFACE]);
}

static void id_calibrate(systime_t now)
{
  if (now-ident.start>MS2ST(5500)) { id_end(ID_TIMING); return; }
  uint32_t tr=id_rtc();
  if (tr==ident.rtc) return;
  ident.rtc=tr;
  if (!ident.edges++) { ident.due=now; return; }
  if (ident.edges<4) return;
  ident.rate=now-ident.due;
  if (ident.rate<MS2ST(2700) || ident.rate>MS2ST(3300)) {
    id_end(ID_TIMING);
    return;
  }
  id_stage_changed();
  ident.anchor=ident.start=ident.due=chVTGetSystemTimeX();
}

// Revisit one result. A survey bin is a tuning hint, not a channel ID.
// Find a persistent peak, then sample its two skirts independently.

static void id_tune_profile(unsigned stage)
{
  sv.id.profile.stage=stage;
  ident.count=0;
  ident.elapsed=0;
  ident.start=chVTGetSystemTimeX();
  setting.frequency_step=stage==COARSE?5000:stage==FINE?500:0;
  setting.rbw_x10=stage==COARSE || stage>=DP_LOW?100:30;
  setting.sweep_time_us=257000;
  dirty=true;
  if (stage<LOWER) return;
  if (stage>=NX_LOW) { id_stage_changed(); return; }
  freq_t f=ident.center;
  if (stage==LOWER) f-=sv.id.profile.offset;
  if (stage==UPPER) f+=sv.id.profile.offset;
  (void)perform(false,0,f,false);
  memset(sv.id.profile.cost,0,sizeof sv.id.profile.cost);
  memset(sv.id.profile.ring,SV_EMPTY,sizeof sv.id.profile.ring);
  ident.missed=0;
  ident.duration=stage==CENTER?1:2;
  id_stage_changed();
  ident.start=chVTGetSystemTimeX();
}

// Record gaps on the same time grid. A missing pair costs more than a
// typical mismatch, so a periodic scheduler stall cannot create a match.
static void id_sample(unsigned ms,int v)
{
  unsigned i=ms&127;
  if (sv.id.profile.stage==CENTER) {
    if (v!=SV_EMPTY && v>=sv.id.profile.floor+10) sv.id.profile.active++;
    return;
  }
  if (ms>=128) for (unsigned lag=16;lag<=127;lag++) {
    int prev=sv.id.profile.ring[(ms-lag)&127];
    int d=abs(v-prev);
    sv.id.profile.cost[lag-16]+=v==SV_EMPTY || prev==SV_EMPTY || d>16 ? 16 : d;
  }
  sv.id.profile.ring[i]=v;
}

static int id_period_ms(void)
{
  // Prefer the earliest strong minimum if a harmonic is just as good.
  unsigned sum=0, best=0;
  for (int i=0;i<112;i++) {
    sum+=sv.id.profile.cost[i];
    if (sv.id.profile.cost[i]<sv.id.profile.cost[best]) best=i;
  }
  unsigned mean=sum/112;
  if (mean<2808 || sv.id.profile.cost[best]*100>mean*60) return 0;
  for (unsigned i=1;i<best;i++)
    if (sv.id.profile.cost[i]<sv.id.profile.cost[i-1] &&
        sv.id.profile.cost[i]<=sv.id.profile.cost[i+1] &&
        sv.id.profile.cost[i]<=sv.id.profile.cost[best]+mean/12) return i+16;
  return best+16;
}

// 4800 bit/s NXDN outbound common access channel. The 10 sync symbols
// (CDF59) and eight on-air LICH symbols for 0x02 are fixed. Sample the
// expected filtered shape twice per symbol. No system or frequency hint.
static bool id_nx_corr(const int8_t *x, unsigned pos, int begin, int end,
                       int polarity, int percent)
{
  static const int8_t model[36]={
    -10,-6,-4,-6,-7,-1,5,0,-11,-18,-13,0,13,18,14,6,3,7,14,18,
    19,18,12,1,-5,0,12,19,12,0,-5,1,5,0,-8,-9
  };
  int sx=0,sy=0,xx=0,yy=0,xy=0,n=end-begin;
  for (int j=begin;j<end;j++) {
    int a=x[(pos+j)%384],b=model[j];
    sx+=a; sy+=b; xx+=a*a; yy+=b*b; xy+=a*b;
  }
  int cov=polarity*(n*xy-sx*sy);
  int signal=n*xx-sx*sx;
  return cov>0 && signal>n*n*16 &&
    (int64_t)cov*cov*100 >= (int64_t)percent*signal*(n*yy-sy*sy);
}

static bool id_nx_match(const int8_t *x, int polarity)
{
  for (unsigned i=0;i<384;i++)
    if (id_nx_corr(x,i,0,36,polarity,83) &&
        id_nx_corr(x,i,0,20,polarity,66) &&
        id_nx_corr(x,i,20,36,polarity,66)) return true;
  return false;
}

// Fold six periods at 4800 samples/sec. A timed batch lasts 5 ms.
// Two windows on each side. Require at least three, including both sides.
static void id_nx_tick(void)
{
  int upper=sv.id.profile.stage==NX_HIGH;
  freq_t f=upper?ident.center+2400:ident.center-2400;
  int8_t *x=sv.id.profile.fold;
  if (!ident.count) {
    if (!ident.elapsed) (void)perform(false,0,f,false);
    memset(x,0,384);
    ident.missed=0;
    ident.start=chVTGetSystemTimeX();
  }
  for (int n=0;n<24;n++) {
    int i=ident.count++;
    systime_t due=ident.start+(i*ident.rate+7200)/14400;
    while ((int32_t)(chVTGetSystemTimeX()-due)<0) {}
    if (chVTGetSystemTimeX()-due>1) { ident.missed++; continue; }
    int raw=perform(false,1,f,false);
    if (raw==30000) { ident.missed++; continue; }
    int v=sv_level(raw)-sv.id.profile.peak+8;
    x[i%384]+=v<-20?-20:v>20?20:v;
  }
  if (ident.count<2304) return;
  if (ident.missed<115 && id_nx_match(x,upper?1:-1)) sv.id.profile.matches++;
  ident.count=0;
  if (++ident.elapsed<2) return;
  if (upper) id_end(ID_PROFILE);
  else id_tune_profile(NX_HIGH);
}

// The two data sync words are 24 symbols long. Approximate the measured
// 10 kHz filter response to the outer FSK levels at 4800 symbols per second.
// Neither the carrier frequency nor a network identifier enters this test.
static const int8_t id_dmr_sync[24]={
  -11,8,-15,-23,-22,-15,15,23,15,-15,-16,16,15,-8,16,15,-8,8,-15,-16,16,15,-8,11
};
static const int8_t id_p25_sync[24]={
  16,20,19,20,12,-5,13,13,-13,-13,13,13,-13,-20,-20,-12,5,-5,5,-12,-21,-19,-20,-16
};

static void id_accum(int8_t *p,int d)
{
  int s=*p+d;
  *p=s<-127?-127:s>127?127:s;
}

// Return squared correlation in percent for the strongest positive dot
// product. Center both vectors. Require contrast in the folded level.
static int id_score(const int8_t *x,const int8_t *model,int n)
{
  int a=0,b=0,c=0,u=0,v=0;
  for (int j=0;j<n;j++) {
    a+=x[j]; b+=model[j]; c+=x[j]*model[j];
    u+=x[j]*x[j]; v+=model[j]*model[j];
  }
  c=c*n-a*b;
  u=u*n-a*a;
  v=v*n-b*b;
  if (u<16*n*n || !v || c<=0) return 0;
  return (int64_t)c*c*100/((int64_t)u*v);
}

static int id_correlate(const int8_t *x,int n,const int8_t *model,int *pos)
{
  int8_t window[24];
  int best=0,sum=0;
  for (int j=0;j<24;j++) sum+=model[j];
  *pos=0;
  for (int i=0;i<n;i++) {
    int dot=0;
    for (int j=0;j<24;j++) dot+=x[(i+j)%n]*(24*model[j]-sum);
    if (dot>best) { best=dot; *pos=i; }
  }
  for (int j=0;j<24;j++) window[j]=x[(*pos+j)%n];
  return id_score(window,model,24);
}

static int id_dmr_window(void)
{
  // The sample grid may fall half way between DMR symbol centers.
  static const int8_t half[24]={
    0,0,-24,-22,-24,0,23,22,1,-22,0,23,1,0,24,-1,0,0,-23,0,23,0,0,12
  };
  int pos;
  int d=id_correlate(sv.id.profile.dm,144,id_dmr_sync,&pos);
  int other=id_correlate(sv.id.profile.dm,144,half,&pos);
  return other>d?other:d;
}

static void id_compare_sides(void)
{
  // Median keeps the same threshold and requires two matches on each slope.
  const uint8_t *scores=sv.id.profile.dm_windows;
  int lo=scores[0], hi=scores[1], d=scores[2];
  if (lo>hi) { int tmp=lo; lo=hi; hi=tmp; }
  if (d<lo) d=lo;
  if (d>hi) d=hi;
  int pos;
  int a=id_correlate(sv.id.profile.p25,360,id_p25_sync,&pos);
  int8_t header[33];
  for (int j=0;j<33;j++) header[j]=sv.id.profile.p25[(pos+24+j)%360];
  if (sv.id.profile.stage==DP_LOW) {
    sv.id.profile.dm1=d;
    sv.id.profile.p1=a;
    memcpy(sv.id.profile.header,header,sizeof header);
    return;
  }
  // A P25 trunking header follows the sync through a status symbol.
  // Test whether its shape agrees across both slopes, without assuming a NAC.
  int h=0;
  for (int offset=0;offset<=2;offset++) {
    int score=id_score(header+offset,sv.id.profile.header+1,31);
    if (score>h) h=score;
  }
  bool dm=d>=71 && sv.id.profile.dm1>=71;
  bool p25=a>=53 && sv.id.profile.p1>=53 && a+sv.id.profile.p1>=129 && h>=30;
  sv.id.profile.digital=dm==p25?0:dm?1:2;
  sv.id.profile.dm2=d;
  sv.id.profile.p2=a;
  sv.id.profile.agree=h;
}

// A 30 ms DMR slot and a 75 ms P25 three-block control frame both fit
// an integer number of times into 4.5 s. Subtract a slow baseline first.
static void id_dp_tick(void)
{
  bool upper=sv.id.profile.stage==DP_HIGH;
  freq_t f=upper?ident.center+7000:ident.center-7000;
  if (!ident.count) {
    (void)perform(false,0,f,false);
    memset(sv.id.profile.dm,0,sizeof sv.id.profile.dm);
    memset(sv.id.profile.p25,0,sizeof sv.id.profile.p25);
    ident.previous=0;
    ident.missed=0;
    ident.start=chVTGetSystemTimeX();
  }
  for (int n=0;n<24;n++) {
    unsigned i=ident.count++;
    systime_t due=ident.start+(i*ident.rate+7200)/14400;
    while ((int32_t)(chVTGetSystemTimeX()-due)<0) {}
    if (chVTGetSystemTimeX()-due>1) { ident.missed++; continue; }
    int raw=perform(false,1,f,false);
    if (raw==30000) { ident.missed++; continue; }
    if (!ident.previous) ident.previous=raw*128;
    int d=raw-ident.previous/128;
    ident.previous+=d;
    if (!upper) d=-d;
    d=(d+(d<0?-16:16))/32;
    if (d>8) d=8;
    if (d<-8) d=-8;
    id_accum(&sv.id.profile.dm[i%144],d);
    id_accum(&sv.id.profile.p25[i%360],d);
  }
  if (ident.count%2400==0) {
    // Score at a progress boundary and reuse the same 144 bytes. Leave
    // the clock running so the next batch accounts for any missed samples.
    if (ident.count%7200==0) {
      sv.id.profile.dm_windows[ident.count/7200-1]=id_dmr_window();
      memset(sv.id.profile.dm,0,sizeof sv.id.profile.dm);
    }
    // Each filter slope contributes 4.5 seconds at 4800 samples/s.
    ident.elapsed=(ident.count+(upper?21600:0))/4800;
    ident.duration=9;
    if (!ident.in_place) id_progress();
  }
  if (ident.count<21600) return;
  if (ident.missed>1080) { id_end(ID_TIMING); return; }
  id_compare_sides();
  if (upper) id_end(ID_PROFILE);
  else id_tune_profile(DP_HIGH);
}

static void id_profile_tick(systime_t now)
{
  unsigned stage=sv.id.profile.stage;
  if (stage>=DP_LOW) { id_dp_tick(); return; }
  if (stage>=NX_LOW) { id_nx_tick(); return; }
  if (stage<LOWER) {
    int half=stage==COARSE?sv.id.profile.radius:40;
    int n=2*half+1, i=ident.count%n;
    freq_t f=ident.center-half*setting.frequency_step+i*setting.frequency_step;
    int v=perform(false,i,f,false);
    if (v==30000) { id_end(ID_TIMING); return; }
    int db=sv_level(v);
    if (ident.count<n) sv.id.profile.trace[i]=db;
    else if (stage==FINE) sv.id.profile.trace[i]+=db;
    else if (db<sv.id.profile.trace[i]) sv.id.profile.trace[i]=db;
    bool weak=stage==FINE && ident.weak;
    int passes=stage==COARSE?2:weak?7:3;
    if (++ident.count<n*passes) return;
    // A narrow filter can resolve individual excursions of a weak FSK
    // signal as separate peaks. Average within one filter width first.
    if (weak) {
      for (int j=2;j<n-2;j++) {
        int sum=0;
        for (int k=j-2;k<=j+2;k++) sum+=sv.id.profile.trace[k];
        sv.id.profile.smooth[j]=sum/5;
      }
      memcpy(sv.id.profile.trace+2,sv.id.profile.smooth+2,(n-4)*sizeof(int16_t));
    }
    int best=0, floor=127;
    for (int j=0;j<n;j++) {
      if (stage==FINE) sv.id.profile.trace[j]/=passes;
      if (sv.id.profile.trace[j]>sv.id.profile.trace[best]) best=j;
      if (sv.id.profile.trace[j]<floor) floor=sv.id.profile.trace[j];
    }
    int peak=sv.id.profile.trace[best];
    if (peak < -108) { id_end(ID_WEAK); return; }
    if (peak-floor<15) { id_end(ID_LOW_CONTRAST); return; }
    if (stage==COARSE) {
      ident.center=ident.center-half*5000+best*5000;
      id_tune_profile(FINE);
      return;
    }
    int a=best,b=best;
    while (a && sv.id.profile.trace[a-1]>=peak-6) a--;
    while (b<n-1 && sv.id.profile.trace[b+1]>=peak-6) b++;
    if (!a || b==n-1) { id_end(ID_OTHER); return; }
    for (int j=0;j<n;j++)
      if ((j<a-4 || j>b+4) && sv.id.profile.trace[j]>=peak-6) {
        id_end(ID_CROWDED); return;
      }
    freq_t mid=ident.center-20000+(a+b)*250;
    if ((mid>ident.target?mid-ident.target:ident.target-mid)>sv.id.profile.radius*5000u) {
      id_end(ID_OTHER); return;
    }
    // A nearby stronger carrier can win two overlapping searches. Do not
    // credit it to a row when another ranked peak is as close or closer.
    if (ident.back!=HOME) {
      freq_t delta=mid>ident.target?mid-ident.target:ident.target-mid;
      for (unsigned j=0;j<sv.shown;j++) {
        if (!id_candidate(j)) continue;
        freq_t other=sv_f(p.last,sv.bins.order[j]);
        if (j!=(unsigned)p.selected && (other>mid?other-mid:mid-other)<=delta) {
          id_end(ID_CROWDED); return;
        }
      }
    }
    ident.center=mid;
    sv.id.profile.floor=floor;
    sv.id.profile.peak=peak;
    sv.id.profile.width=(b-a+1)*500;
    sv.id.profile.offset=sv.id.profile.width/2+500;
    if (sv.id.profile.offset<2500) sv.id.profile.offset=2500;
    id_tune_profile(LOWER);
    return;
  }

  // Keep re-tunes and LCD transfers outside timed windows.
  if (ident.count>=1000*(int)ident.duration) {
    if (ident.missed>50*(int)ident.duration) { id_end(ID_TIMING); return; }
    if (stage==LOWER) sv.id.profile.period=id_period_ms();
    if (stage==UPPER) {
      ident.phase=id_period_ms();
      if (sv.id.profile.period!=ident.phase) sv.id.profile.period=0;
    }
    if (stage==CENTER) {
      if (sv.id.profile.active<600) id_end(ID_FADED);
      else if (sv.id.profile.period==80 && sv.id.profile.width<=8000) id_tune_profile(NX_LOW);
      else if (sv.id.profile.width<=14000) id_tune_profile(DP_LOW);
      else id_end(ID_PROFILE);
      return;
    }
    id_tune_profile(stage+1);
    return;
  }
  systime_t due=ident.start+id_ticks(ident.count);
  if ((int32_t)(now-due)<0) return;
  int value=SV_EMPTY;
  if (now-due<MS2ST(1)) {
    freq_t f=ident.center;
    if (stage==LOWER) f-=sv.id.profile.offset;
    if (stage==UPPER) f+=sv.id.profile.offset;
    int raw=perform(false,1,f,false);
    if (raw!=30000) value=sv_level(raw);
  }
  if (value==SV_EMPTY) ident.missed++;
  id_sample(ident.count++,value);
}

static void id_page(void)
{
  bool run=ident.running;
  if (!run && ident.mode==ID_AUTO && p.page!=ID_STATS) {
    bool saved=p.page==ID_NOTE;
    id_explain(saved?p.labels[p.selected]:id_tag(ident.result),
               saved?p.profile_row==p.selected+1:ident.result==ID_PROFILE);
    return;
  }
  sv_title(run?"Identifying":"Signal check");
  sv_reading(!run && ident.mode==ID_AUTO && ident.result!=ID_PROFILE?ident.target:ident.center,true);
  sv_text(54,p.buf,T_TEXT2);
  if (ident.mode==ID_AUTO) {
    if (run || ident.result==ID_PROFILE) {
      sv_format(ident.back==HOME?"Watch   %.6QHz":"Survey   %.6QHz",ident.target);
      sv_text(34,p.buf,T_TEXT2);
    }
    if (run) {
      sv_text(95,id_stage(),T_ACCENT);
      sv_text(140,"Allow up to 22 seconds.",T_TEXT);
      sv_bottom(0,1,"Stop",ID_BACK,0);
      return;
    }
    if (ident.result==ID_PROFILE) {
      unsigned tag=id_tag(ident.result);
      if (tag==TAG_UNKNOWN && sv.id.profile.period) {
        sv_format("Pattern repeats every ~%u ms",sv.id.profile.period);
        sv_text(96,p.buf,T_ACCENT);
      } else sv_text(96,id_label(tag),T_ACCENT);
      sv_format("Peak %d dBm   /   3 kHz filter",sv.id.profile.peak);
      sv_text(132,p.buf,T_TEXT);
      sv_format("Span at -6 dB   ~%u Hz",sv.id.profile.width);
      sv_text(162,p.buf,T_TEXT);
      if (sv.id.profile.stage>=DP_LOW) {
        sv_text(193,sv.id.profile.digital==1?"30 ms sync on both sides":sv.id.profile.digital==2?"75 ms sync + header match":"Protocol unknown",T_TEXT2);
        sv_format("D %u/%u   P %u/%u   H %u",sv.id.profile.dm1,sv.id.profile.dm2,sv.id.profile.p1,sv.id.profile.p2,sv.id.profile.agree);
        sv_text(222,p.buf,T_TEXT2);
      } else if (sv.id.profile.matches>=3) {
        sv_format("80 ms + sync + header   %d/4",sv.id.profile.matches);
        sv_text(204,p.buf,T_TEXT2);
      } else sv_text(204,"Protocol unknown",T_TEXT2);
    }
    sv_back(OPEN,p.profile_row?ID_NOTE:ID_RESULT);
    sv_bottom(0,2,"Spectrum",INSPECT,0);
    sv_bottom(1,2,"Try again",ID_START,ID_AUTO);
    return;
  }
#ifdef ID_LAB
  if (run) {
    sv_text(92,!ident.rate?"Checking receiver clock":
            ident.mode==ID_TIME?"Checking 100 Hz time pulses":
            ident.mode==ID_PULSE?"Checking for regular bursts":
            "Checking FT8 sync",T_ACCENT);
    sv_text(128,"Stay here or tap Stop.",T_TEXT2);
    id_progress();
    sv_bottom(0,1,"Stop",ID_STOP,0);
    return;
  }
  const char *title="Unknown", *reason="No repeatable match.";
  switch (ident.result) {
  case ID_FT8: title="Likely FT8"; reason="3 of 3 sync blocks matched."; break;
  case ID_DEMO: title="Test passed"; reason="FT8 replay only. No live RF."; break;
  case ID_WWV: title="Likely WWV / WWVH"; reason="100 Hz pulses repeat each second."; break;
  case ID_BEACON: title="Regular bursts"; reason="60 ms spacing. Protocol unknown."; break;
  case ID_TIMING: reason="Timing lost. Try again."; break;
  default:
    if (ident.mode==ID_PULSE) reason="No regular 60 ms pattern.";
    else if (ident.mode!=ID_TIME) reason="No complete FT8 sync.";
    break;
  }
  sv_text(94,title,T_ACCENT);
  field_body(reason,130);
  if (ident.mode!=ID_REPLAY) {
    sv_format("Clock %u / 3s    Gaps %d",ident.rate,ident.missed);
    sv_text(210,p.buf,T_TEXT2);
  }
  sv_back(OPEN,ID_PICK);
  sv_bottom(0,1,"Again",ID_START,ident.mode);
#endif
}

static void id_start(unsigned mode)
{
  freq_t f=mode==ID_TIME?10000000:mode==ID_REPLAY?7075574:ident.target;
  unsigned radius=3;
  if (mode==ID_AUTO && ident.back!=HOME) {
    freq_t step=sv_f(p.last,1)-sv_f(p.last,0);
    radius=(step+9999)/10000;
    if (radius<3) radius=3;
    if (radius>40) {
      drawMessageBox("Identify","Narrow the survey range",1500);
      sv_draw();
      return;
    }
  }
  unsigned margin=mode==ID_AUTO?radius*5000+20000:mode==ID_TARGET?114:0;
  if (mode==ID_REPLAY) {
    ident.mode=mode;
    ident.center=f;
    id_end(zs405_ft8_sync(ft8_example)==10?ID_DEMO:ID_OTHER);
    return;
  }
  if (setting.mode!=M_LOW || field_running() || setting.multi_band ||
      setting.frequency_offset!=FREQUENCY_SHIFT || f<minFreq || f>maxFreq ||
      f<minFreq+margin || f+margin+(mode==ID_TARGET?2:0)>maxFreq
#ifdef __SIGINT__
      || setting.trigger!=T_AUTO || setting.pulse
#endif
     ) {
    drawMessageBox("Identify","Check range, mode and trigger",1500);
    sv_draw();
    return;
  }
  sv_save_input();
  field_input(false);
  ident.spur=setting.spur_removal;
  ident.mode=mode;
  ident.in_place=mode==ID_AUTO && ident.back!=HOME && (p.page==PEAKS || p.page==DETAIL);
  p.profile_row=0;
  ident.center=f;
  ident.running=true;
  ident.rate=ident.edges=ident.dwells=0;
  ident.result=ID_LISTEN;

  ident.elapsed=ident.missed=ident.count=0;
  ident.peak=-32768;
  ident.low=32767;
  ident.high=-32768;
  ident.phase=-1;
  ident.duration=mode==ID_TIME?20:mode==ID_PULSE?6:60;
  // Always bypass the <100 ms zero-span prefill. Never use triggered capture.
  setting.sweep_time_us=mode>=ID_TIME?257000:0;
  setting.frequency_step=mode==ID_TARGET?1:0;
  setting.rbw_x10=mode==ID_TIME?10:mode==ID_PULSE?100:2;
  memset(&sv.id,0,sizeof sv.id);
  if (mode==ID_AUTO) {
    // Paired spur readings alternate local oscillators and destroy timing.
    setting.spur_removal=0;
    // Older levels can guide averaging, never the gain of a new measurement.
    ident.weak=ident.back!=HOME && sv.bins.peak[sv_bin(p.selected)]<=-80 && setting.auto_attenuation;
    sv.id.profile.radius=radius;
    // A 10 kHz filter can still be on the carrier's skirt 15 kHz out.
    // Use the fine sweep directly when it covers the full search interval.
    id_tune_profile(radius<=3?FINE:COARSE);
  }
  sv_show(ID_RUN);
  (void)perform(false,0,f,false);
  ident.rtc=id_rtc();
  ident.start=ident.due=chVTGetSystemTimeX();
}

#ifdef ID_LAB
static void id_ft8(systime_t now)
{
  int32_t late=(int32_t)(now-ident.due);
  if (late<0) { chThdSleepMilliseconds(1); return; }
  if (late>(int32_t)MS2ST(10)) {
    ident.count=0;
    ident.missed++;
    ident.anchor=now;
    ident.dwells=0;
    ident.due=now;
  }
  ident.due=ident.anchor+id_ticks(80*++ident.dwells);
  int n=ident.count;
  freq_t f=n%2?ident.center-114:ident.center+114;
  int sum=0;
  for (int i=0;i<3;i++) {
    int v=perform(false,i,f+i,false);
    if (v==30000) { ident.count=0; ident.missed++; return; }
    if (i) sum+=v;
  }
  if (n) {
    // Two summed readings in 1/32 dB. Round the delta to quarter dB.
    int d=(sum-ident.previous)*(n%2?1:-1);
    d=(d+(d<0?-8:8))/16;
    sv.id.diff[n-1]=d<-127?-127:d>127?127:d;
  }
  ident.previous=sum;
  if (++ident.count==180) {
    if (zs405_ft8_sync(sv.id.diff)) { id_end(ID_FT8); return; }
    memmove(sv.id.diff,sv.id.diff+16,163);
    ident.count-=16;
  }
}

// Keep phase only inside 150 ms windows. Summing signed samples across
// seconds cancels a genuine 100 Hz tone when either oscillator drifts.
static void id_time_second(void)
{
  for (int i=0;i<20;i++) {
    int a=0,b=0;
    for (int j=0;j<3;j++) {
      a+=sv.id.bins[(i+j)%20][0];
      b+=sv.id.bins[(i+j)%20][1];
    }
    sv.id.envelope[i]+=abs(a)+abs(b);
  }
  memset(sv.id.bins,0,sizeof sv.id.bins);
}

static int id_time_phase(void)
{
  int best=0,pos=-1;
  for (int i=0;i<20;i++) {
    int on=sv.id.envelope[i],off=sv.id.envelope[(i+17)%20];
    if (on-off>best && on>2*off && on-off>1500) {
      best=on-off;
      pos=i;
    }
  }
  memset(sv.id.envelope,0,sizeof sv.id.envelope);
  return pos;
}

// Sample a fixed channel for one 10 ms interval at a time. A late
// interval is dropped instead of moving the phase of later windows.
static void id_fixed(systime_t now)
{
  if ((unsigned)ident.count>=ident.duration*100) return;
  systime_t t=ident.start+id_ticks(10*ident.count);
  if ((int32_t)(now-t)<0) return;
  int slot=ident.count++;
  if (now-t>=MS2ST(1)) { ident.missed++; return; }
  int a=0,b=0;
  static const int8_t cs[10]={10,8,3,-3,-8,-10,-8,-3,3,8};
  static const int8_t sn[10]={0,6,10,10,6,0,-6,-10,-10,-6};
  for (int j=0;j<10;j++) {
    while ((int32_t)(chVTGetSystemTimeX()-t)<0) {}
    if (chVTGetSystemTimeX()-t>=MS2ST(1)) { ident.missed++; return; }
    int v=perform(false,1,ident.center,false);
    if (v==30000) { ident.missed++; return; }
    t=ident.start+id_ticks(10*slot+j+1);
    if (ident.mode==ID_TIME) {
      a+=cs[j]*v;
      b+=sn[j]*v;
    } else {
      int bin=(slot*10+j)%60;
      if (v>ident.high) ident.high=v;
      if (v<ident.low) ident.low=v;
      // Start the phase histogram after a one-second level estimate.
      if (slot>=100 && v>(ident.previous+ident.peak)/2) sv.id.hist[bin]++;
    }
  }
  if (ident.mode==ID_TIME) {
    int16_t *v=sv.id.bins[(slot/5)%20];
    a/=128;
    b/=128;
    v[0]+=a<-200?-200:a>200?200:a;
    v[1]+=b<-200?-200:b>200?200:b;
  } else if (slot<100) {
    ident.previous=ident.low;
    ident.peak=ident.high;
  }
}

#endif
static void id_tick(void)
{
  systime_t now=chVTGetSystemTimeX();
  if (!ident.rate) { id_calibrate(now); return; }
  if (ident.mode==ID_AUTO) { id_profile_tick(now); return; }
#ifdef ID_LAB
  unsigned sec=((now-ident.start)*3)/ident.rate;
  if (sec!=ident.elapsed && ident.mode==ID_TIME) id_time_second();
  if (sec>=ident.duration) {
    int result=ID_OTHER;
    if (ident.missed>(ident.mode>=ID_TIME?100:8)) result=ID_TIMING;
    else if (ident.mode==ID_TIME) {
      int pos=id_time_phase();
      int gap=abs(pos-ident.phase);
      if (pos>=0 && ident.phase>=0 && (gap<=1 || gap==19)) result=ID_WWV;
    } else if (ident.mode==ID_PULSE && ident.peak-ident.previous>=12*32) {
      for (int i=0;i<60;i++) {
        int on=0,off=0;
        for (int j=0;j<24;j++) {
          if (sv.id.hist[(i+j)%60]>=60) on++;
          if (sv.id.hist[(i+j+30)%60]<=20) off++;
        }
        if (on>=20 && off>=20) { result=ID_BEACON; break; }
      }
    }
    id_end(result);
    return;
  }
  if (sec!=ident.elapsed) {
    if (ident.mode==ID_TIME && ident.elapsed<10 && sec>=10)
      ident.phase=id_time_phase();
    ident.elapsed=sec;
    id_progress();
  }
  if (ident.mode==ID_TARGET) id_ft8(chVTGetSystemTimeX());
  else id_fixed(chVTGetSystemTimeX());
#endif
}
