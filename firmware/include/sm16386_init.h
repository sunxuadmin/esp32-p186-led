#pragma once
#include <stdint.h>
// SM16386S (SiLan S-PWM) initialisation.
//
// FACTS from public sources (2026-12-19 search):
//  - SM16386S is an S-PWM/self-refresh constant-current driver; NovaStar
//    receiving-card firmware treats it under the SM16380SH family.
//  - No public datasheet/register map was found; exact config-register
//    values and LAT-pulse command encoding are NOT public.
//  - Similar S-PWM parts (SM16380/FM6126A class) accept commands encoded
//    as LAT-high clock counts while shifting a config word, typically:
//    unlock -> write config regs (scan rows, current, PWM depth) -> lock.
// THEREFORE: the table below is a CONFIGURABLE PLACEHOLDER, not verified
// register values. Calibrate by (a) logic-analyser capture from a NovaStar
// receiving card driving this module, or (b) .rcfgx + trial on hardware.
// Do not trust defaults to light the panel; test patterns + serial 'init'
// command exist so sequences can be tried without reflashing logic.
struct InitStep {
  uint16_t lat_clocks;   // CLK pulses while LAT high at end of word (command id)
  uint16_t data_bits;    // bits shifted before LAT command
  uint32_t data;         // right-aligned, MSB first
  const char* note;
};
// Placeholder sequence shape only. lat_clocks/data MUST be replaced.
static const InitStep SM16386_INIT_TABLE[] = {
  { 0, 0, 0, "TODO unlock (unknown encoding)" },
  { 0, 0, 0, "TODO set scan rows = 43" },
  { 0, 0, 0, "TODO set current / PWM depth / refresh" },
  { 0, 0, 0, "TODO lock" },
};
static const int SM16386_INIT_COUNT =
    sizeof(SM16386_INIT_TABLE) / sizeof(SM16386_INIT_TABLE[0]);
