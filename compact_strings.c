// Small byte-at-a-time alternatives for the F303 handheld build.
#include <stddef.h>

// Keep the linker entry points under LTO and prevent a loop becoming a
// recursive call to the library routine it replaces.
#define COMPACT __attribute__((used, externally_visible, optimize("no-tree-loop-distribute-patterns")))

COMPACT int __wrap_strcmp(const char *a, const char *b)
{
  while (*a && *a == *b) {
    ++a;
    ++b;
  }
  return (unsigned char)*a - (unsigned char)*b;
}

COMPACT char *__wrap_strchr(const char *s, int c)
{
  while ((unsigned char)*s != (unsigned char)c) {
    if (!*s) return NULL;
    ++s;
  }
  return (char *)s;
}

COMPACT char *__wrap_strcpy(char *dest, const char *src)
{
  char *p = dest;
  while ((*p++ = *src++)) {}
  return dest;
}

COMPACT size_t __wrap_strlen(const char *s)
{
  const char *p = s;
  while (*p) ++p;
  return p - s;
}
