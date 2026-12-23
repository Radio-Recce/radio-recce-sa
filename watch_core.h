#ifndef WATCH_CORE_H
#define WATCH_CORE_H
#include <stdbool.h>
#include <stdint.h>
static inline freq_t watch_distance(freq_t a, freq_t b)
{
  return a>b?a-b:b-a;
}
// A sample belongs to its own window only if that channel is strictly nearest.
static bool watch_owns(const freq_t *list,unsigned n,unsigned slot,freq_t f)
{
  if (slot>=n) return false;
  freq_t d=watch_distance(list[slot],f);
  if (d>8000) return false;
  for (unsigned i=0;i<n;i++)
    if (i!=slot && watch_distance(list[i],f)<=d) return false;
  return true;
}
static bool watch_distinct(const freq_t *list,unsigned n,freq_t f)
{
  for (unsigned i=0;i<n;i++)
    if (watch_distance(list[i],f)<8000) return false;
  return true;
}
#endif
