// SPDX-License-Identifier: GPL-3.0-or-later
// v2 encoder for Skyworth P1.86 172x86, 1/43 scan, SM16386S column drivers,
// serial shift-register row drivers. Adapted from the protocol documented by
// StubbyDevs/SM16380_DMA (GPL-3.0-or-later, extras/PROTOCOL.md) and kingdo9's
// SM16380SH regtype2 profile. This firmware is therefore GPL-3.0-or-later.
//
// Model (S-PWM): chips hold frame SRAM and make PWM themselves.
//   1. write 32 config registers (grammar below), rewrite after 5V blips;
//   2. upload frame: rows x slots x chips, 16-bit word/pixel, level<<9;
//   3. scan forever: CLK never stops, one OE pulse per row; the chip counts
//      OE pulses to track its row, so uploads either hold OE (blank+reset)
//      or keep scanning and pad to whole scan passes.
//
// Differences vs SM16380_DMA's tested panel (all TODO-calibrate on hardware):
//   - 172x86 / 1/43 (theirs 128x64 / 1/32); chain 11 chips = 176 outputs,
//     172 used, 4 dummy (head/tail split configurable, default tail).
//   - Row select is serial shift, not A-E binary: A=row shift clock,
//     B=row enable (polarity configurable), C=row serial data (one '1'
//     shifted in at frame start, then 43 A pulses walk it down).
//   - SM16386S vs SM16380 register compatibility UNPROVEN. Config table is
//     SM16380 regtype2 with reg0 = 0x0200|(43-1); treat as first guess only.
//   - ROW_CLKS=232 is their 1/32 value; 1/43 value unknown, calibrate.
//
// Output: uint16 bus words, 2 words per panel clock (CLK low, CLK high),
// ready to stream via LCD_CAM i80 + GDMA (driver glue TODO, see README).
// Bus bits: 0..5 R1 G1 B1 R2 G2 B2, 6 A, 7 B, 8 C, 9 LAT, 10 OE, 11 CLK.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace sm16386v2 {

constexpr int PANEL_W = 172, PANEL_H = 86, ROWS = 43, CHIPS = 11;
constexpr int CHAIN_LEN = CHIPS * 16;              // 176
constexpr int DUMMY_TOTAL = CHAIN_LEN - PANEL_W;   // 4
constexpr int ROW_CLKS = 232;    // TODO calibrate for 1/43
constexpr int LOOK_BEHIND = 28;  // row shift this many clocks before OE pulse
constexpr int OE_CLKS = 4;
constexpr int A_PULSE_CLKS = 4;  // row-clock pulse width (clocks)
constexpr int SCAN_CLKS = ROW_CLKS * ROWS;         // 9976

constexpr uint16_t BUS_RGB = 0x3f;
constexpr uint16_t BUS_A = 1 << 6, BUS_B = 1 << 7, BUS_C = 1 << 8;
constexpr uint16_t BUS_LAT = 1 << 9, BUS_OE = 1 << 10, BUS_CLK = 1 << 11;

// Config registers: kingdo9 SM16380SH regtype2 via SM16380_DMA, reg0 scan
// count patched to 43. UNCALIBRATED for SM16386S.
static const uint16_t CFG_R[32] = {0x022a,0x0300,0x0400,0x0500,0x0600,0x072c,0x0800,0x0900,
                                   0x0a02,0x0b0c,0x0c08,0x0d00,0x0e05,0x0f00,0x1000,0x1100,
                                   0x1200,0x1308,0x1414,0x1500,0x1630,0x1700,0x1801,0x1904,
                                   0x1a03,0x1b14,0x1c12,0x1d00,0x1e00,0x1f0c,0x2000,0x2200};
static const uint16_t CFG_G[32] = {0x022a,0x0300,0x0400,0x0500,0x0600,0x072c,0x0800,0x0900,
                                   0x0a02,0x0b0c,0x0c18,0x0d00,0x0e05,0x0f00,0x1000,0x1100,
                                   0x1200,0x1308,0x1422,0x1500,0x1630,0x1700,0x1801,0x1903,
                                   0x1a01,0x1b14,0x1c8f,0x1d00,0x1e00,0x1f0c,0x2000,0x2200};
static const uint16_t CFG_B[32] = {0x022a,0x0300,0x0400,0x0500,0x0600,0x072c,0x0800,0x0900,
                                   0x0a02,0x0b0c,0x0c30,0x0d00,0x0e05,0x0f00,0x1000,0x1100,
                                   0x1200,0x1308,0x1432,0x1500,0x1630,0x1700,0x1801,0x1903,
                                   0x1a01,0x1b14,0x1c8f,0x1d00,0x1e00,0x1f0c,0x2000,0x2200};

struct Stream { uint16_t *buf; size_t cap, n; };

class Encoder {
 public:
  // Calibration knobs (set from bring-up tests)
  int dummyHead = 0;          // dummy outputs before x=0 (rest at tail)
  bool reverseX = false;      // chain direction vs picture x
  bool rowEnActiveLow = true; // B polarity TODO
  const uint16_t *fb = nullptr;  // RGB444 0x0RGB, PANEL_W x PANEL_H
  Stream *out = nullptr;
  bool overflow = false;
  uint32_t clocks = 0;

  void reset() { row_ = 0; phase_ = 0; oeLeft_ = 0; aLeft_ = 0; opener_ = false; lines_ = 0; clocks = 0; overflow = false; }

  // Config: VSYNC, LAT14, then words 00AA 01AA <reg> F003 0055 0155,
  // each word to every chip (16*CHIPS clocks MSB first), LAT over last 5.
  // Slow clock: caller streams config at ~1.2us/clock, 2ms pause per reg
  // (pause words not emitted here; DMA glue inserts them).
  void configReg(int i) {
    lines_ &= ~(BUS_OE | BUS_LAT | BUS_RGB);
    tickRaw(0, false);                       // VSYNC 1 clock
    for (int k = 0; k < 3; k++) tickRaw(0, true);
    for (int k = 0; k < 8; k++) tickRaw(0, false);
    for (int k = 0; k < 14; k++) tickRaw(0, true);
    for (int k = 0; k < 8; k++) tickRaw(0, false);
    const uint16_t w[6][3] = {{0x00AA,0x00AA,0x00AA},{0x01AA,0x01AA,0x01AA},
                              {CFG_R[i],CFG_G[i],CFG_B[i]},{0xF003,0xF003,0xF003},
                              {0x0055,0x0055,0x0055},{0x0155,0x0155,0x0155}};
    for (auto &word : w) { wordRGB(word[0], word[1], word[2], 5);
                           for (int k = 0; k < 8; k++) tickRaw(0, false); }
  }
  void configAll() { for (int i = 0; i < 32; i++) configReg(i); }

  // Frame upload. continuous=false: hold OE (blank, resets chip row count).
  // continuous=true: keep scanning, pad to whole scan passes.
  void upload(bool continuous) {
    uint32_t clocks0 = clocks;
    if (!continuous) { opener_ = true; oeLeft_ = 1 << 30; row_ = 0; phase_ = 0; }
    for (int y = 0; y < ROWS; y++)
      for (int slot = 0; slot < 16; slot++)
        for (int c = 0; c < CHIPS; c++) {
          int lx = c * 16 + slot;                 // chain position 0..175
          int x = lx - dummyHead;
          if (reverseX) x = PANEL_W - 1 - x;
          uint16_t pt = 0, pb = 0;
          if (x >= 0 && x < PANEL_W) { pt = fb[y * PANEL_W + x]; pb = fb[(y + ROWS) * PANEL_W + x]; }
          bool last = (c == CHIPS - 1);
          for (int bit = 15; bit >= 0; bit--) {
            uint16_t d = (bit >= 9 && bit <= 12) ? lanes(pt, pb, bit - 9) : 0;
            tick(d, last && bit == 0);
          }
        }
    if (opener_) oeLeft_ = 1;                     // drop held OE next clock
    tick(0, false);
    for (int i = 0; i < 3; i++) tick(0, true);    // VSYNC LAT x3
    if (continuous) while ((clocks - clocks0) % SCAN_CLKS) tick(0, false);
  }

  void scanPass() { for (int i = 0; i < SCAN_CLKS; i++) tick(0, false); }

  static uint16_t lanes(uint16_t top, uint16_t bot, int lb) {
    return ((top >> (8 + lb)) & 1) | (((top >> (4 + lb)) & 1) << 1) | (((top >> lb) & 1) << 2) |
           (((bot >> (8 + lb)) & 1) << 3) | (((bot >> (4 + lb)) & 1) << 4) | (((bot >> lb) & 1) << 5);
  }

 private:
  int row_ = 0, phase_ = 0, oeLeft_ = 0, aLeft_ = 0;
  bool opener_ = false;
  uint16_t lines_ = 0;

  void put(uint16_t w) {
    if (out->n + 2 > out->cap) { overflow = true; return; }
    out->buf[out->n++] = w;              // CLK low
    out->buf[out->n++] = w | BUS_CLK;    // CLK high
    clocks++;
  }
  void tickRaw(uint16_t data, bool latch) {  // config path: no scan overlay
    uint16_t w = (lines_ & ~BUS_RGB & ~BUS_LAT) | data | (latch ? BUS_LAT : 0);
    put(w);
  }
  void wordRGB(uint16_t r, uint16_t g, uint16_t b, int latches) {
    const int n = CHIPS * 16;
    for (int i = 0; i < n; i++) {
      uint16_t mask = (uint16_t)(0x8000 >> (i & 15)), on = 0;
      if (r & mask) on |= (1 << 0) | (1 << 3);
      if (g & mask) on |= (1 << 1) | (1 << 4);
      if (b & mask) on |= (1 << 2) | (1 << 5);
      tickRaw(on, i >= n - latches);
    }
  }
  // One clock with scan overlay: serial row shift + OE pulse per row.
  void tick(uint16_t data, bool latch) {
    if (!opener_) {
      if (phase_ == ROW_CLKS - LOOK_BEHIND) {
        row_ = (row_ + 1) % ROWS;
        aLeft_ = A_PULSE_CLKS;                       // pulse A (row clock)
        if (row_ == 0) lines_ |= BUS_C; else lines_ &= ~BUS_C;  // single '1'
      }
      if (phase_ == 0 && oeLeft_ == 0) oeLeft_ = OE_CLKS;
    }
    uint16_t w = (lines_ & ~BUS_RGB & ~BUS_LAT & ~BUS_OE & ~BUS_A & ~BUS_B) | data;
    if (latch) w |= BUS_LAT;
    if (oeLeft_ > 0) w |= BUS_OE;
    if (aLeft_ > 0) w |= BUS_A;
    bool rowEn = (aLeft_ == 0);                      // blank while shifting
    if (rowEn != rowEnActiveLow) w |= BUS_B;
    put(w);
    if (aLeft_ > 0) aLeft_--;
    if (oeLeft_ > 0) oeLeft_--;
    if (opener_) {
      if (oeLeft_ == 0) { opener_ = false; phase_ = ROW_CLKS - LOOK_BEHIND; row_ = ROWS - 1; }
    } else if (++phase_ >= ROW_CLKS) phase_ = 0;
  }
};

}  // namespace sm16386v2
