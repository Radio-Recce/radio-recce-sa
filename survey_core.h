/* Survey accounting is independent of the radio, clock and display. */
#ifndef SURVEY_CORE_H
#define SURVEY_CORE_H
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define SV_POINTS 301
#define SV_LIMIT (-80)
#define SV_MAX_PEAKS 24
#define SV_EMPTY (-128)

typedef struct {
  uint32_t checks, hits;
  int32_t floor_sum;
  uint16_t rbw;
  int8_t peak, cutoff;
} sv_total;

typedef struct {
  uint32_t hits[SV_POINTS];
  int8_t peak[SV_POINTS];
  uint16_t order[SV_MAX_PEAKS];
  unsigned count;
} sv_bins;

static unsigned sv_percent(uint32_t hit, uint32_t n)
{
  return n ? (hit * 100 + n / 2) / n : 0;
}

// Use the full ratio, stable on ties. Missing data ranks below measured silence.
static bool sv_before(const sv_total *a, const sv_total *b)
{
  if (!a->checks || !b->checks) return a->checks > b->checks;
  return (uint64_t)a->hits * b->checks > (uint64_t)b->hits * a->checks;
}

// The receiver reports 1/32 dBm. Floor so that -80.03 never counts as -80.
static int8_t sv_level(int v)
{
  int db = v < 0 ? (v - 31) / 32 : v / 32;
  return db < -127 ? -127 : db > 127 ? 127 : db;
}

// Match the receiver's automatic headroom target after an uncounted settling
// sweep. Manual attenuation and the extra LNA are left alone by the caller.
static int sv_attenuation(int peak, int gain)
{
  int db = peak + gain + 35;
  return db <= 0 ? 0 : db >= 30 ? 60 : db * 2;
}

// Two 4-bit ages per point. Zero means absent, 1 means the previous check.
// Latch once three qualifying observations fit within ten complete checks.
#define SV_REPEATED 255
static uint8_t sv_age(uint8_t history, bool seen)
{
  if (history==SV_REPEATED) return history;
  unsigned recent=history&15, older=history>>4;
  if (seen && older) return SV_REPEATED;
  older=seen?recent:older;
  if (seen) recent=1;
  else recent=recent && recent<9 ? recent+1 : 0;
  return (uint8_t)(recent | (older && older<9 ? (older+1)<<4 : 0));
}

// Compare with the median of up to ten neighbors on either side, including
// the point itself. At an even-sized edge window use the two middle values.
static bool sv_local_peak(const int8_t *frame, int i)
{
  int lo=i<10?0:i-10, hi=i+11>SV_POINTS?SV_POINTS:i+11;
  int threshold=frame[i]-10, lower=-128, upper=128, below=0;
  for (int j=lo;j<hi;j++) {
    int v=frame[j];
    if (v<=threshold) {
      below++;
      if (v>lower) lower=v;
    } else if (v<upper) upper=v;
  }
  return 2*below==hi-lo ? lower+upper<=2*threshold : 2*below>hi-lo;
}

// Commit only complete sweeps. One busy range gets one hit even with many peaks.
static bool sv_commit(sv_total *t, sv_bins *bins, const int8_t *frame, uint16_t rbw,
                      uint8_t *history)
{
  static uint16_t hist[64];
  memset(hist, 0, sizeof hist);
  int peak = SV_EMPTY;
  for (int i = 0; i < SV_POINTS; i++) {
    int v = frame[i];
    if (v == SV_EMPTY) return false;
    if (v > peak) peak = v;
    hist[v >= 0 ? 63 : (v + 128) / 2]++;
  }
  unsigned sum = 0;
  int floor = -128;
  for (int i = 0; i < 64; i++) {
    sum += hist[i];
    if (sum > SV_POINTS / 2) {
      floor = i * 2 - 128;
      t->floor_sum += floor;
      // A fixed per-run cutoff keeps every counted sweep on the same scale.
      if (!t->checks) t->cutoff = floor + 10 > SV_LIMIT ? floor + 10 : SV_LIMIT;
      break;
    }
  }
  if (!t->checks || peak > t->peak) t->peak = peak;
  if (bins) {
    for (int i = 0; i < SV_POINTS; i++) {
      if (frame[i] >= t->cutoff) bins->hits[i]++;
      if (!t->checks || frame[i] > bins->peak[i]) bins->peak[i] = frame[i];
      if (history && history[i]!=SV_REPEATED)
        history[i]=sv_age(history[i],frame[i]<t->cutoff && frame[i]>=floor+16 &&
                         sv_local_peak(frame,i));
    }
  }
  t->hits += peak >= t->cutoff;
  t->checks++;
  t->rbw = rbw;
  return true;
}

// Append review-only rows after active peaks. Keep count, hit data and the
// reference untouched. Group adjacent qualifying points into one observation.
static unsigned sv_review_rows(sv_bins *b, const uint8_t *history, unsigned separation)
{
  unsigned n=b->count;
  if (!n) {
    int best=0;
    for (int i=1;i<SV_POINTS;i++) if (b->peak[i]>b->peak[best]) best=i;
    b->order[n++]=best;
  }
  for (int i=0;i<SV_POINTS;) {
    if (history[i]!=SV_REPEATED) { i++; continue; }
    int best=i;
    while (++i<SV_POINTS && history[i]==SV_REPEATED)
      if (b->peak[i]>b->peak[best]) best=i;
    if (b->hits[best]) continue;
    unsigned j=0;
    for (;j<n;j++) {
      int d=best-b->order[j];
      if ((unsigned)(d<0?-d:d)<separation) break;
    }
    if (j<n) continue;
    while (j>b->count && b->peak[best]>b->peak[b->order[j-1]]) {
      if (j<SV_MAX_PEAKS) b->order[j]=b->order[j-1];
      j--;
    }
    if (j<SV_MAX_PEAKS) b->order[j]=best;
    if (n<SV_MAX_PEAKS) n++;
  }
  return n;
}

// Show local maxima at least one resolution bandwidth apart. Keep all bins for CSV.
static bool sv_better(const sv_bins *b, int i, int j)
{
  return b->hits[i] == b->hits[j] ? b->peak[i] > b->peak[j] : b->hits[i] > b->hits[j];
}

static void sv_rank(sv_bins *b, unsigned separation)
{
  b->count = 0;
  while (b->count < SV_MAX_PEAKS) {
    int best = -1;
    for (int i = 0; i < SV_POINTS; i++) {
      if (!b->hits[i] || (best >= 0 && !sv_better(b, i, best))) continue;
      if (i && !sv_better(b, i, i-1)) continue;
      if (i+1 < SV_POINTS && sv_better(b, i+1, i)) continue;
      unsigned k;
      for (k = 0; k < b->count; k++) {
        int d = i - b->order[k];
        if ((unsigned)(d < 0 ? -d : d) < separation) break;
      }
      if (k == b->count) best = i;
    }
    if (best < 0) break;
    b->order[b->count++] = best;
  }
}
#endif
