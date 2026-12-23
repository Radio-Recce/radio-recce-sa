// Optional F303 receiver diagnostic. RSSI and cutoff use signed 1/32 dBm.
#ifndef PAIR_AUDIT_H
#define PAIR_AUDIT_H
#include <stdint.h>

#define PAIR_POINTS 301
enum { PAIR_FIRST=1, PAIR_SECOND=2, PAIR_BOTH=4, PAIR_UNPAIRED=8 };
typedef struct {
  uint32_t quiet, first, second, both, single, direct;
  uint64_t peak_hz;
  int16_t cutoff, peak_first, peak_second;
  uint8_t flags[(PAIR_POINTS+1)/2];
} pair_report;

static unsigned pair_flags(const pair_report *r, unsigned i)
{
  return (r->flags[i/2] >> (4*(i&1))) & 15;
}

// A displayed bin may contain several substeps. Keep all outcomes as flags.
// Do not compare a direct-path reading with a retuned pair.
static void pair_note(pair_report *r, unsigned i, uint64_t hz, int direct,
                      int paired, int16_t a, int16_t b)
{
  if (i >= PAIR_POINTS) return;
  unsigned flag;
  if (direct || !paired) {
    if (direct) r->direct++;
    else r->single++;
    flag = PAIR_UNPAIRED;
  } else if (a < r->cutoff && b < r->cutoff) {
    r->quiet++;
    return;
  } else if (a >= r->cutoff && b >= r->cutoff) {
    r->both++;
    flag = PAIR_BOTH;
  } else {
    if (!(r->first || r->second) ||
        (a > b ? a : b) > (r->peak_first > r->peak_second ? r->peak_first : r->peak_second)) {
      r->peak_hz = hz;
      r->peak_first = a;
      r->peak_second = b;
    }
    if (a >= r->cutoff) { r->first++; flag = PAIR_FIRST; }
    else { r->second++; flag = PAIR_SECOND; }
  }
  r->flags[i/2] |= flag << (4*(i&1));
}
#endif
