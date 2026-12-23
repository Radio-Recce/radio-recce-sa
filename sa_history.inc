// RRH1, little endian. Only the sweep thread owns the journal. Each append
// closes the shared FatFs handle. An interrupted file has no valid terminal row.
#ifdef __arm__
// The updater's CRC implementation lives in its own flash region.
__attribute__((long_call)) uint32_t fwu_crc32(uint32_t, const void *, uint32_t);
#endif

typedef struct __attribute__((packed)) {
  char magic[4];
  uint16_t board;
  uint8_t role, clock_set;
  uint32_t hz, origin, image_crc;
  char utc[24], build[64];
} rrh_header;

typedef struct __attribute__((packed)) {
  uint64_t lo, hi;
  int64_t offset;
  uint32_t seq, start, end, points, attempted, valid, peak_index;
  uint32_t requested_rbw, vbw, schedule;
  float external_gain;
  uint16_t rbw, repeat;
  int16_t attenuation, peak, cutoff, zero;
  uint8_t grid, band, mode, agc, lna, extra, automatic, spur, calibrated, status, delivery;
} rrh_visit;

_Static_assert(sizeof(rrh_header)==108 && sizeof(rrh_visit)==91, "RRH1 layout");
_Static_assert(sizeof(VERSION)<=64, "RRH1 version too long");

static struct {
  rrh_visit row;
  char name[20];
  uint32_t crc, length, seq;
  bool active, pending, mixed;
} rrh;

#ifdef RRSA_STREAM_CLOCK
// The USB ISR sees either the previous or the new complete pair. Never
// expose an in-progress card write or hold the lock over filesystem I/O.
volatile uint32_t rrh_saved_seq, rrh_saved_crc;
static void rrh_publish(uint32_t seq, uint32_t crc)
{
  chSysLock();
  rrh_saved_seq=seq;
  rrh_saved_crc=crc;
  chSysUnlock();
}
#endif

static void rrh_write(const void *data, unsigned size)
{
  bool first = !rrh.length;
  if (rec_open(rrh.name,first ? FA_CREATE_NEW | FA_WRITE : REC_CONTINUE)==FR_OK) {
    rrh.crc=fwu_crc32(rrh.crc,data,size);
    bool ok=f_size(fs_file)==rrh.length && write_checked(data,size)==FR_OK &&
            write_checked(&rrh.crc,sizeof rrh.crc)==FR_OK;
    if (rec_close()==FR_OK && ok) {
      rrh.length+=size+sizeof rrh.crc;
#ifdef RRSA_STREAM_CLOCK
      rrh_publish(rrh.seq,rrh.crc);
#endif
      return;
    }
  }
  rrh_error=true;
  rrh.active=rrh.pending=false;
}

#ifdef RRSA_CLOCK_LAB
volatile uint32_t rrh_clock_tag;
#endif

#ifdef RRSA_RTC_CLOCK
extern bool sat_calendar(uint32_t *);
extern volatile uint32_t sat_calendar_edits;
static uint32_t last_raw, last_rtc, edits, last_change;
static bool clock_fault;

static uint32_t rrh_tick(bool first)
{
  uint32_t rtc;
  chSysLock();
  uint32_t raw=chVTGetSystemTimeX();
  bool ok=sat_calendar(&rtc);
  uint32_t generation=sat_calendar_edits;
  chSysUnlock();
  if (first) {
    clock_fault=!ok;
    edits=generation;
    last_change=raw;
    if (!ok) rtc=raw;
  } else {
    // Allow the intentional HSI trim, plus one RTC bucket at each edge.
    uint32_t dt=raw-last_raw, tolerance=dt/20+80;
    if (ok && rtc!=last_rtc) last_change=raw;
    if (!ok || raw-last_change>100 || generation!=edits || rtc-last_rtc>=0x80000000u ||
        rtc-last_rtc-dt+tolerance>2*tolerance)
      clock_fault=true;
    if (clock_fault) rtc=last_rtc+dt;
  }
  last_raw=raw;
  return last_rtc=rtc;
}
#else
#define rrh_tick(first) chVTGetSystemTimeX()
#endif

void rrh_begin(unsigned role)
{
#ifdef RRSA_STREAM_CLOCK
  rrh_publish(0,0);
#endif
#ifdef RRSA_CLOCK_LAB
  rrh_clock_tag=0;
#endif
#ifdef RRSA_RTC_CLOCK
  // The survey timer must also work without a card or history opt-in.
  rrh_tick(true);
#endif
  if (!rrh_enabled || !SD_Inserted()) return;
  // Recheck permission on the actual card, including after USB disk mode.
  if (f_mount(fs_volume,"",1)!=FR_OK || f_stat("RRH.ON",NULL)!=FR_OK) return;
  memset(&rrh,0,sizeof rrh);
  static uint32_t image_crc;
  if (!image_crc) image_crc=fwu_running_crc();
  rrh_header h={"RRH1",hwid,role,!sigint_clock_unset(),CH_CFG_ST_FREQUENCY,
                rrh_tick(true),image_crc,{0},VERSION};
  rec_utc(h.utc,sizeof h.utc);
  plot_printf(rrh.name,sizeof rrh.name,"H%08x.RRH",h.origin ^ rtc_get_tr_bcd() ^ (rtc_get_dr_bcd()<<8));
  rrh.active=true;
  rrh_error=false;
  rrh_write(&h,sizeof h);
}

// grid: 0 scanraw, 1 rounded preset, 2 custom. Schedule is seconds per
// standalone range, zero for indefinite, or the scanraw option bits. No preflight settling passed here.
void rrh_plan(freq_t lo, freq_t hi, uint32_t points, unsigned grid, unsigned band, unsigned schedule)
{
  if (!rrh.active) return;
  rrh_visit *r=&rrh.row;
  memset(r,0,sizeof *r);
  r->lo=lo;
  r->hi=hi;
  r->grid=grid;
  r->band=band;
  r->points=points;
  r->schedule=schedule;
  r->requested_rbw=setting.rbw_x10;
  r->vbw=setting.vbw_x100;
  r->repeat=setting.repeat;
  r->offset=(int64_t)setting.frequency_offset-FREQUENCY_SHIFT;
  r->external_gain=setting.external_gain;
  r->zero=config.ext_zero_level;
  r->mode=setting.mode;
  r->automatic=setting.auto_attenuation;
  r->peak=INT16_MIN;
  rrh.pending=true;
  rrh.mixed=false;
  r->start=rrh_tick(false);
}

void rrh_sample(int value)
{
  if (!rrh.pending) return;
  rrh_visit *r=&rrh.row;
  if (!r->attempted) {
    // perform() has now applied the receiver filter.
    r->rbw=actual_rbw_x10;
    r->attenuation=(int16_t)(2*get_attenuation());
    r->agc=setting.agc;
    r->lna=setting.lna;
    r->extra=setting.extra_lna;
    r->spur=setting.spur_removal;
    r->calibrated=level_is_calibrated();
  }
  if (value!=30000) {
    if (!r->valid || value>r->peak) {
      r->peak=value;
      r->peak_index=r->attempted;
    }
    r->valid++;
  }
  if (++r->attempted==r->points) r->end=rrh_tick(false);
}

// A complete RF check and successful delivery to the host are independent.
void rrh_finish(int cutoff, unsigned delivery)
{
  if (!rrh.pending) return;
  rrh_visit *r=&rrh.row;
  if (r->attempted!=r->points) r->end=rrh_tick(false);
  r->cutoff=cutoff;
  r->delivery=delivery;
  r->status=rrh.mixed ? 3 : r->attempted<r->points ? 2 : r->valid<r->points ? 1 : 0;
  r->seq=++rrh.seq;
  rrh.pending=false;
  rrh_write(r,sizeof *r);
}

void rrh_stop(bool partial)
{
  if (rrh.pending) rrh_finish(0,0);
  if (!rrh.active) return;
  rrh_visit *r=&rrh.row;
  memset(r,0,sizeof *r);
  r->status=partial ? 129 : 128;
  r->seq=++rrh.seq;
  r->start=r->end=rrh_tick(false);
#ifdef RRSA_RTC_CLOCK
  if (clock_fault) r->status+=2;  // Retain counts, invalidate timing.
#endif
  rrh_write(r,sizeof *r);
#ifdef RRSA_CLOCK_LAB
  // Only a closed single-check journal can supply a post-scan tag.
  if (rrh.active && !partial && r->seq==2) rrh_clock_tag=rrh.crc;
#endif
  rrh.active=false;
}
