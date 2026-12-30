/*
 * Copyright (c) 2014-2015, TAKAHASHI Tomohiro (TTRFTECH) edy555@gmail.com
 * All rights reserved.
 *
 * This is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3, or (at your option)
 * any later version.
 *
 * The software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with GNU Radio; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */
#include "ch.h"
#include "hal.h"
#include "nanovna.h"
#include <string.h>
#include <stddef.h>
#include "usbcfg.h"
static int flash_wait_for_last_operation(void)
{
  while (FLASH->SR == FLASH_SR_BSY) {
    //WWDG->CR = WWDG_CR_T;
  }
  return FLASH->SR;
}

static void flash_erase_page0(uint32_t page_address)
{
  flash_wait_for_last_operation();
  FLASH->CR |= FLASH_CR_PER;
  FLASH->AR = page_address;
  FLASH->CR |= FLASH_CR_STRT;
  flash_wait_for_last_operation();
  FLASH->CR &= ~FLASH_CR_PER;
}

int flash_erase_page(uint32_t page_address)
{
  chSysLock();
  flash_erase_page0(page_address);
  chSysUnlock();
  return 0;
}

void flash_program_half_word(uint32_t address, uint16_t data)
{
  flash_wait_for_last_operation();
  FLASH->CR |= FLASH_CR_PG;
  *(__IO uint16_t*)address = data;
  flash_wait_for_last_operation();
  FLASH->CR &= ~FLASH_CR_PG;
}

void flash_unlock(void)
{
  // unlock sequence
  FLASH->KEYR = 0x45670123;
  FLASH->KEYR = 0xCDEF89AB;
}

uint32_t
checksum(const void *start, size_t len)
{
  uint32_t *p = (uint32_t*)start;
  uint32_t *tail = (uint32_t*)(start + len);
  uint32_t value = 0;
  while (p < tail) {
    value = __ROR(value, 31) + *p;
//    if (SDU1.config->usbp->state == USB_ACTIVE) shell_printf("%x, %x\r\n", *p, value);
    p++;
  }
  return value;
}


int
config_save(void)
{
  uint16_t *src = (uint16_t*)&config;
  uint16_t *dst = (uint16_t*)SAVE_CONFIG_ADDR;
  int count = sizeof(config_t) / sizeof(uint16_t);


  config.magic = CONFIG_MAGIC;
  config.checksum = checksum(&config, sizeof config - sizeof config.checksum);

  flash_unlock();

  /* erase flash pages */
  flash_erase_page((uint32_t)dst);
#if SAVE_CONFIG_SIZE > FLASH_PAGESIZE       // two flash pages
  flash_erase_page(((uint32_t)dst) + FLASH_PAGESIZE);
#endif

  /* write to flash */
  while (count-- > 0) {
    flash_program_half_word((uint32_t)dst, *src++);
    dst++;
  }

  return 0;
}

#ifdef __SIGINT__
// ---------------------------------------------------------------------------
// Migrate the saved config of stock firmware v1.4-151 (magic 0x434f4e67).
// Newer upstream firmware changed the layout (added shift4_level_offset and
// three option bytes) and silently falls back to defaults, which would throw
// away the unit's level calibration and touch calibration on upgrade.
// The struct below is the v1.4-151 config_t for TINYSA4 with the same build
// switches (__NEW_SWITCHES__, __ULTRA__, __NOISE_FIGURE__, __USE_SD_CARD__).
// Fields are copied one by one so differing padding cannot shift anything.
// ---------------------------------------------------------------------------
#define CONFIG_MAGIC_V14_151  0x434f4e67
#pragma pack(push, 4)                             // same packing as config_t in nanovna.h
typedef struct {
  int32_t magic;
  uint32_t deviceid;
  uint16_t lcd_palette[MAX_PALETTE];
  int16_t  touch_cal[4];
  uint32_t _serial_speed;
  uint16_t dac_value;
  uint16_t vbat_offset;
  int16_t  cor_am;
  float low_level_offset;
  float high_level_offset;
  float low_level_output_offset;
  float high_level_output_offset;
  float receive_switch_offset;
  float out_switch_offset;
  float lna_level_offset;
  float harmonic_level_offset;
  float harmonic_lna_level_offset;
  float shift_level_offset;
  float shift1_level_offset;
  float shift2_level_offset;
  float shift3_level_offset;
  float drive1_level_offset;
  float drive2_level_offset;
  float drive3_level_offset;
  float direct_level_offset;
  float ultra_level_offset;
  float direct_lna_level_offset;
  float ultra_lna_level_offset;
  float adf_level_offset;
  float direct_level_output_offset;
  float noise_figure;
  float  correction_value[CORRECTION_SIZE][CORRECTION_POINTS];
  freq_t correction_frequency[CORRECTION_SIZE][CORRECTION_POINTS];
  freq_t setting_frequency_30mhz;
  uint16_t gridlines;
  uint16_t hambands;
  freq_t frequency_IF1;
  freq_t frequency_IF2;
  freq_t ultra_start;
  freq_t harmonic_start;
  freq_t direct_start;
  freq_t direct_stop;
  freq_t overclock;
  int8_t  ultra;
  uint8_t input_is_calibrated;
  uint8_t output_is_calibrated;
  uint8_t _mode;
  int8_t  cor_wfm;
  int8_t  cor_nfm;
  int8_t  cor_nfm2;
  int8_t  cor_nfm3;
  uint8_t _brightness;
  uint8_t flip;
  uint8_t direct;
  uint8_t hide_21MHz;
  float sweep_voltage;
  float switch_offset;
  int16_t ext_zero_level;
  uint32_t dummy;
  freq_t checksum;
} config_v14_151_t;
#pragma pack(pop)
// Verified against a real v1.4-151 config page (3168 bytes, checksum match).
_Static_assert(sizeof(config_v14_151_t) == 3168, "v1.4-151 config layout changed");

// Factory 345 reuses the former three shift offsets in place. A legacy
// record has no curve signature. Keep these bytes intact for rollback.
_Static_assert(sizeof(config_t) == 3176, "Radio Recce settings layout changed");
_Static_assert(offsetof(config_t, correction_frequency) == 1148, "Frequency grid moved");
_Static_assert(sizeof(config.bpf_curve) == offsetof(config_v14_151_t, shift3_level_offset)
                 - offsetof(config_v14_151_t, shift_level_offset), "Legacy shift offsets moved");

#define CP(f) config.f = o->f
static int
config_recall_v14_151(void)
{
  const config_v14_151_t *o = (const config_v14_151_t*)SAVE_CONFIG_ADDR;
  if (o->magic != CONFIG_MAGIC_V14_151)
    return -1;
  if (checksum(o, sizeof *o - sizeof o->checksum) != o->checksum)
    return -1;
  CP(deviceid);
  memcpy(config.lcd_palette, o->lcd_palette, sizeof config.lcd_palette);
  memcpy(config.touch_cal,   o->touch_cal,   sizeof config.touch_cal);
  CP(_serial_speed); CP(dac_value); CP(vbat_offset); CP(cor_am);
  CP(low_level_offset); CP(high_level_offset);
  CP(low_level_output_offset); CP(high_level_output_offset);
  CP(receive_switch_offset); CP(out_switch_offset); CP(lna_level_offset);
  CP(harmonic_level_offset); CP(harmonic_lna_level_offset);
  memcpy(config.bpf_curve, (const uint8_t *)o + offsetof(config_v14_151_t, shift_level_offset),
         sizeof config.bpf_curve);
  CP(shift3_level_offset);
  config.shift4_level_offset = 0;                 // new in later firmware; factory default
  CP(drive1_level_offset); CP(drive2_level_offset); CP(drive3_level_offset);
  CP(direct_level_offset); CP(ultra_level_offset); CP(direct_lna_level_offset);
  CP(ultra_lna_level_offset); CP(adf_level_offset); CP(direct_level_output_offset);
#if defined(__NOISE_FIGURE__) || defined(__SIGINT__)
  CP(noise_figure);
#endif
  memcpy(config.correction_value,     o->correction_value,     sizeof config.correction_value);
  memcpy(config.correction_frequency, o->correction_frequency, sizeof config.correction_frequency);
  CP(setting_frequency_30mhz);
  CP(gridlines); CP(hambands);
  CP(frequency_IF1); CP(frequency_IF2);
  CP(ultra_start); CP(harmonic_start); CP(direct_start); CP(direct_stop); CP(overclock); CP(ultra);
  CP(input_is_calibrated); CP(output_is_calibrated); CP(_mode);
  CP(cor_wfm); CP(cor_nfm); CP(cor_nfm2); CP(cor_nfm3);
  CP(_brightness); CP(flip); CP(direct); CP(hide_21MHz);
  config.no_audio_agc = 0;
  config.wfm_1khz_harmonic = 0;
#ifdef __USE_SD_CARD__
  config.sd_icon_save = SDIS_DEFAULT;
#endif
  CP(sweep_voltage); CP(switch_offset); CP(ext_zero_level);
  config.dummy = 0;                               // SIGINT flags (night mode) start cleared
  config_save();                                  // store in the current format
  return 0;
}
#undef CP
#endif // __SIGINT__

int
config_recall(void)
{
  const config_t *src = (const config_t*)SAVE_CONFIG_ADDR;
  void *dst = &config;

#ifdef __SIGINT__
  if (src->magic == CONFIG_MAGIC_V14_151)
    return config_recall_v14_151();
#endif
  if (src->magic != CONFIG_MAGIC)
    return -1;
//  if (SDU1.config->usbp->state == USB_ACTIVE) shell_printf("Checksum %x\r\n", src->checksum);
  if (checksum(src, sizeof config - sizeof config.checksum) != src->checksum)
    return -1;

  /* duplicated saved data onto sram to be able to modify marker/trace */
  memcpy(dst, src, sizeof(config_t));

#ifdef __USE_SD_CARD__
  // Migrate from old config without sd_icon_save member
  if (config.sd_icon_save == 0)
    config.sd_icon_save = SDIS_DEFAULT;
#endif // __USE_SD_CARD__
#ifdef TINYSA4
  if (config.wfm_1khz_harmonic > 100)   // v1.4-220 placed it on the old sd_icon_save byte (always >= 0x80)
    config.wfm_1khz_harmonic = 0;
#endif

  return 0;
}


//int16_t lastsaveid = 0;

int
caldata_save(uint16_t id)
{
  if (id >= SAVEAREA_MAX)
    return -1;
  uint16_t *src = (uint16_t*)&setting;
  uint16_t *dst;
  int count = sizeof(setting_t) / sizeof(uint16_t);

  dst = (uint16_t*)(SAVE_PROP_CONFIG_ADDR + id * SAVE_PROP_CONFIG_SIZE);

  setting.magic = SETTING_MAGIC;
  setting.checksum = 0x12345678;
  setting.checksum = checksum(
      &setting,
//      (sizeof (setting)) - sizeof setting.checksum
      (void *)&setting.checksum - (void *) &setting
      );

  flash_unlock();

  /* erase flash pages */
  void *p = dst;
  void *tail = p + sizeof(setting_t);
  while (p < tail) {
    flash_erase_page((uint32_t)p);
    p += FLASH_PAGESIZE;
  }

  /* write settings to flash */
  while (count-- > 0) {
    flash_program_half_word((uint32_t)dst, *src++);
    dst++;
  }
#if 0
  // Flash stored trace to flash
  count = sizeof(stored_t) /  sizeof(uint16_t);
  src = (uint16_t*)&stored_t[0];
  while (count-- > 0) {
    flash_program_half_word((uint32_t)dst, *src++);
    dst++;
  }
#endif
  /* after saving data, make active configuration points to flash */
//  active_props = (setting_t*)saveareas[id];
//  lastsaveid = id;

  return 0;
}

setting_t *
caldata_pointer(uint16_t id)
{
  setting_t *src;

  if (id >= SAVEAREA_MAX)
    return NULL;

  // point to saved area on the flash memory
  src = (setting_t*)(SAVE_PROP_CONFIG_ADDR + id * SAVE_PROP_CONFIG_SIZE);

  if (src->magic != SETTING_MAGIC)
    return NULL;
//  if (SDU1.config->usbp->state == USB_ACTIVE) shell_printf("Checksum %x\r\n", src->checksum);
  if (checksum(src,
//               (sizeof (setting)) - sizeof src->checksum
               (void *)&setting.checksum - (void *) &setting
               ) != src->checksum)
    return NULL;
  return src;
}

int
caldata_recall(uint16_t id)
{
  setting_t *src;
  void *dst = &setting;

  if (id >= SAVEAREA_MAX)
    return -1;

  // point to saved area on the flash memory
  src = (setting_t*)(SAVE_PROP_CONFIG_ADDR + id * SAVE_PROP_CONFIG_SIZE);

  if (src->magic != SETTING_MAGIC)
    return -1;
//  if (SDU1.config->usbp->state == USB_ACTIVE) shell_printf("Checksum %x\r\n", src->checksum);
  if (checksum(src,
//               (sizeof (setting)) - sizeof src->checksum
               (void *)&setting.checksum - (void *) &setting
               ) != src->checksum)
    return -1;

  /* active configuration points to save data on flash memory */
//  active_props = src;
//  lastsaveid = id;

  /* duplicated saved data onto sram to be able to modify marker/trace */
  memcpy(dst, src, sizeof(setting_t));
#ifdef __SIGINT__
  // Recall also runs before driver init. Sanitize the RAM copy only.
  setting.refer = -1;
  setting.tracking_output = false;
  setting.pulse = false;
  if (setting.extra_lna) {
    setting.extra_lna = false;
    setting.attenuate_x2 = 60;
  }
#endif
  memset(setting.normalized, 0, sizeof setting.normalized);     // the normalize reference trace is not in a preset
  setting.normalized_trace = -1;
#ifdef __SD_FILE_BROWSER__
  sd_preset_path[0] = 0;              // this preset came from flash, not from SD
#endif
#if 0
  // Restore stored trace
  src = &(src[1]);
  memcpy(stored_t, src, sizeof(stored_t));
#endif
  update_min_max_freq();
  update_frequencies();
  set_scale(setting.scale);
  set_reflevel(setting.reflevel);
  set_level_meter_or_waterfall();
  update_rbw();
  sweep_mode = SWEEP_ENABLE;
#ifdef __ULTRA__
  ultra_start = (config.ultra_start == ULTRA_AUTO ? ULTRA_THRESHOLD : config.ultra_start);
#endif

//  if (setting.show_stored)
//    enableTracesAtComplete(TRACE_STORED_FLAG);
  return 0;
}
#if 0
const setting_t *
caldata_ref(int id)
{
  const setting_t *src;
  if (id < 0 || id >= SAVEAREA_MAX)
    return NULL;
  src = (const setting_t*)saveareas[id];

  if (src->magic != SETTING_MAGIC)
    return NULL;
  if (checksum(src, sizeof *src - sizeof src->checksum) != src->checksum)
    return NULL;
  return src;
}
#endif

void
clear_all_config_prop_data(void)
{
  flash_unlock();

  /* erase flash pages */
  void *p = (void*)SAVE_CONFIG_ADDR;
  void *tail = p + SAVE_CONFIG_AREA_SIZE;
  while (p < tail) {
    flash_erase_page((uint32_t)p);
    p += FLASH_PAGESIZE;
  }
}

