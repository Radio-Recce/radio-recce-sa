// SAT2 laboratory builds. Device-recipient vendor IN only. EP0 serializes
// setup transfers. Keep this reply alive until completion or a new SETUP.
extern volatile uint32_t rrh_saved_seq, rrh_saved_crc;
static uint32_t stream_epoch;

static bool stream_clock_reply(USBDriver *usbp)
{
  static uint32_t reply[6];
  const setup_pack_t *s=&usbp->setup;
  uint32_t nonce=s->wValue | ((uint32_t)s->wIndex << 16);
  if (!nonce || s->wLength!=sizeof reply || usbp->state!=USB_ACTIVE ||
      msc_disk_mode || fwu_active) return false;
#ifdef RRSA_RTC_CLOCK
  extern bool sat_calendar(uint32_t *);
  if (!sat_calendar(&reply[3])) return false;
  reply[0]=0x33544153u; // SAT3
#else
  reply[0]=0x32544153u;  // "SAT2", little endian
  reply[3]=chVTGetSystemTimeX();
#endif
  if (!stream_epoch) stream_epoch=nonce;
  reply[1]=nonce;
  reply[2]=stream_epoch;
  reply[4]=rrh_saved_seq;
  reply[5]=rrh_saved_crc;
  usbSetupTransfer(usbp,(uint8_t *)reply,sizeof reply,NULL);
  return true;
}
