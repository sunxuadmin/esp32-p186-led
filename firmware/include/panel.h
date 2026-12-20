#pragma once
#include <stdint.h>
#include <stddef.h>
// Double-buffered RGB888 framebuffer (PSRAM) + bit-plane shift engine.
// Shift engine v1: direct GPIO register writes on core 1 (deterministic,
// no LCD_CAM pin-function conflicts with LAT/OE/row signals encoded as
// data bits). DMA word-stream upgrade path documented in README.
namespace panel {
bool begin();                 // pins safe, EN low, buffers alloc, refresh task
void set_pixel(int x, int y, uint8_t r, uint8_t g, uint8_t b);
void fill(uint8_t r, uint8_t g, uint8_t b);
void clear();
void swap();                  // publish back buffer (content hot-update)
uint8_t* back_buffer();       // PANEL_W*PANEL_H*3 RGB888
void set_brightness(uint8_t v);
void set_enabled(bool on);    // EN245 gate; on only after first frame ready
bool enabled();
void run_init_sequence();     // SM16386S config table (placeholder, see header)
uint32_t fps();
enum TestMode { TEST_NONE, TEST_SOLID, TEST_ROW, TEST_PIXEL, TEST_GRAY, TEST_CROSS };
void set_test(TestMode m, uint8_t r=255, uint8_t g=255, uint8_t b=255);
}
