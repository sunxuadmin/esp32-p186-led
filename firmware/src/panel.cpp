#include "panel.h"
#include "config.h"
#include "sm16386_init.h"
#include <Arduino.h>
#include "soc/gpio_struct.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Fast GPIO via output register set/clear (pins < 32 only; all panel pins are).
static inline void pin_hi(int p){ GPIO.out_w1ts = (1u<<p); }
static inline void pin_lo(int p){ GPIO.out_w1tc = (1u<<p); }
static inline void pin_set(int p, bool v){ v?pin_hi(p):pin_lo(p); }

static uint8_t* fb[2] = {nullptr,nullptr};
static volatile int front_idx = 0;
static volatile uint8_t brightness = BRIGHTNESS_DEFAULT;
static volatile bool panel_on = false;
static volatile uint32_t frame_count = 0;
static volatile panel::TestMode test_mode = panel::TEST_NONE;
static uint8_t test_rgb[3] = {255,255,255};
static uint32_t last_fps_count = 0, last_fps_ms = 0, fps_val = 0;

static void row_enable(bool on){
  bool lvl = ROW_EN_ACTIVE_LOW ? !on : on;
  pin_set(PIN_ROW_EN, lvl);
}
// Advance serial row selector: C=data, A=clock pulse. One '1' walks 43 rows.
static void row_shift(bool bit){
  pin_set(PIN_ROW_DAT, bit);
  pin_hi(PIN_ROW_CLK); pin_lo(PIN_ROW_CLK);
}
static void latch(){ pin_hi(PIN_LAT); pin_lo(PIN_LAT); }

// Shift one row-pair (upper row y, lower row y+43) for one bit-plane.
static void shift_row_plane(int y, int plane){
  const uint8_t* f = fb[front_idx];
  const uint8_t* up = f + (size_t)y * PANEL_W * 3;
  const uint8_t* lo = f + (size_t)(y + SCAN_ROWS) * PANEL_W * 3;
  for(int i = CHAIN_LEN - 1; i >= 0; --i){          // far end first
    int x = i - DUMMY_HEAD;
    uint8_t r1=0,g1=0,b1=0,r2=0,g2=0,b2=0;
    if(x >= 0 && x < PANEL_W){
      const uint8_t* pu = up + x*3; const uint8_t* pl = lo + x*3;
      r1=(pu[0]>>plane)&1; g1=(pu[1]>>plane)&1; b1=(pu[2]>>plane)&1;
      r2=(pl[0]>>plane)&1; g2=(pl[1]>>plane)&1; b2=(pl[2]>>plane)&1;
    }
    pin_set(PIN_R1,r1); pin_set(PIN_G1,g1); pin_set(PIN_B1,b1);
    pin_set(PIN_R2,r2); pin_set(PIN_G2,g2); pin_set(PIN_B2,b2);
    pin_hi(PIN_CLK); pin_lo(PIN_CLK);
  }
  latch();
}
// OE/GCLK burst: S-PWM grayscale clocking + brightness gate.
// NOTE: exact GCLK count per plane for SM16386S is part of calibration.
static void oe_burst(int plane){
  uint32_t n = (uint32_t)brightness << plane;   // BCM weighting
  if(n==0) return;
  for(uint32_t i=0;i<n;i++){ pin_hi(PIN_OE); pin_lo(PIN_OE); }
}
static void render_test_frame(){
  panel::clear();
  switch(test_mode){
    case panel::TEST_SOLID: panel::fill(test_rgb[0],test_rgb[1],test_rgb[2]); break;
    case panel::TEST_ROW: { static int r=0; r=(r+1)%PANEL_H;
      for(int x=0;x<PANEL_W;x++) panel::set_pixel(x,r,255,255,255); break; }
    case panel::TEST_PIXEL: { static int p=0; p=(p+1)%(PANEL_W*PANEL_H);
      panel::set_pixel(p%PANEL_W,p/PANEL_W,255,255,255); break; }
    case panel::TEST_CROSS:
      for(int x=0;x<PANEL_W;x++) panel::set_pixel(x,PANEL_H/2,255,0,0);
      for(int y=0;y<PANEL_H;y++) panel::set_pixel(PANEL_W/2,y,0,255,0); break;
    case panel::TEST_GRAY:
      for(int y=0;y<PANEL_H;y++) for(int x=0;x<PANEL_W;x++){
        uint8_t v=(uint8_t)(x*255/(PANEL_W-1)); panel::set_pixel(x,y,v,v,v);} break;
    default: break;
  }
  panel::swap();
}
static void refresh_task(void*){
  uint32_t frame_us = 1000000UL / TARGET_FPS;
  for(;;){
    uint32_t t0 = micros();
    if(test_mode != panel::TEST_NONE) render_test_frame();
    row_enable(false);
    for(int y=0;y<SCAN_ROWS;y++){
      row_shift(y==0);                    // inject single '1' at frame start
      for(int plane=0;plane<GRAY_BITS;plane++){
        shift_row_plane(y, plane);
        row_enable(true);
        oe_burst(plane);
        row_enable(false);
      }
    }
    frame_count++;
    uint32_t now = millis();
    if(now - last_fps_ms >= 1000){ fps_val = frame_count - last_fps_count;
      last_fps_count = frame_count; last_fps_ms = now; }
    uint32_t used = micros() - t0;
    if(used < frame_us) delayMicroseconds(frame_us - used);
    else taskYIELD();
  }
}
namespace panel {
bool begin(){
  const int pins[]={PIN_R1,PIN_G1,PIN_B1,PIN_R2,PIN_G2,PIN_B2,PIN_ROW_CLK,
    PIN_ROW_EN,PIN_ROW_DAT,PIN_CLK,PIN_LAT,PIN_OE,PIN_EN245};
  for(int p: pins){ pinMode(p, OUTPUT); digitalWrite(p, LOW); }
  digitalWrite(PIN_EN245, LOW);           // 245 disabled: panel dark/safe
  row_enable(false);
  size_t sz = (size_t)PANEL_W*PANEL_H*3;
  for(int i=0;i<2;i++){
    fb[i]=(uint8_t*)heap_caps_calloc(1,sz,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!fb[i]) fb[i]=(uint8_t*)calloc(1,sz);   // SRAM fallback
    if(!fb[i]) return false;
  }
  xTaskCreatePinnedToCore(refresh_task,"refresh",8192,nullptr,5,nullptr,1);
  return true;
}
uint8_t* back_buffer(){ return fb[front_idx^1]; }
void swap(){ front_idx ^= 1; }
void set_pixel(int x,int y,uint8_t r,uint8_t g,uint8_t b){
  if(x<0||y<0||x>=PANEL_W||y>=PANEL_H) return;
  uint8_t* p=back_buffer()+((size_t)y*PANEL_W+x)*3; p[0]=r;p[1]=g;p[2]=b;
}
void fill(uint8_t r,uint8_t g,uint8_t b){
  uint8_t* p=back_buffer();
  for(int i=0;i<PANEL_W*PANEL_H;i++){ p[i*3]=r;p[i*3+1]=g;p[i*3+2]=b; }
}
void clear(){ memset(back_buffer(),0,(size_t)PANEL_W*PANEL_H*3); }
void set_brightness(uint8_t v){ brightness=v; }
void set_enabled(bool on){
  panel_on=on;
  digitalWrite(PIN_EN245, on?HIGH:LOW);   // raise LAST / drop FIRST
}
bool enabled(){ return panel_on; }
uint32_t fps(){ return fps_val; }
void set_test(TestMode m,uint8_t r,uint8_t g,uint8_t b){
  test_mode=m; test_rgb[0]=r;test_rgb[1]=g;test_rgb[2]=b;
}
void run_init_sequence(){
  // Placeholder executor: shifts table words with LAT command clocks.
  // With zeroed table this is a no-op until calibrated values are filled.
  bool was = panel_on; set_enabled(true);
  for(int s=0;s<SM16386_INIT_COUNT;s++){
    const InitStep& st = SM16386_INIT_TABLE[s];
    if(st.data_bits==0 && st.lat_clocks==0) continue;
    for(int i=st.data_bits-1;i>=0;--i){
      bool bit=(st.data>>i)&1;
      pin_set(PIN_R1,bit);pin_set(PIN_G1,bit);pin_set(PIN_B1,bit);
      pin_set(PIN_R2,bit);pin_set(PIN_G2,bit);pin_set(PIN_B2,bit);
      if(i==(int)st.lat_clocks-1) pin_hi(PIN_LAT);
      pin_hi(PIN_CLK); pin_lo(PIN_CLK);
    }
    pin_lo(PIN_LAT);
  }
  if(!was) set_enabled(false);
}
} // namespace panel
