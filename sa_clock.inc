// SAT1 laboratory firmware only. The host owns capability verification,
// serialization and nonce freshness. Never send console text inside a frame.
static bool sa_clock_request(const char *line)
{
  if (strncmp(line,"RRTIME1 ",8)) return false;
  if (shell_stream!=(BaseSequentialStream *)&SDU1 || abort_enabled ||
      msc_disk_mode || fwu_active || survey_active()) return true;
  uint32_t nonce=0;
  for (const char *p=line+8; *p; p++) {
    unsigned digit=(unsigned)(*p-'0');
    if (digit>9 || nonce>429496729u || (nonce==429496729u && digit>5))
      return true;
    nonce=nonce*10+digit;
  }
  if (!nonce || line[8]=='0') return true;

  // First challenge seeds a volatile connection epoch. Reset/suspend
  // invalidates it. Keep intervals below half a native counter cycle.
  static uint32_t origin;
  chSysLock();
  uint32_t now=chVTGetSystemTimeX();
  if (!sa_epoch || now-origin>=0x80000000u) {
    sa_epoch=nonce;
    origin=now;
    rrh_clock_tag=0;
  }
  uint32_t epoch=sa_epoch, tag=rrh_clock_tag;
  rrh_clock_tag=0;
  chSysUnlock();
  shell_printf("RRTIME1 %u %u %u\r\nRRSA1 %u %u\r\nch> ",
               nonce,epoch,(now-origin)/10u,now,tag);
  return true;
}
