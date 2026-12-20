// Host PC test for sm16386_encoder_v2.h. Build & run:
//   g++ -std=c++17 -O2 -I../include encoder_v2_test.cpp -o /tmp/enc_test && /tmp/enc_test
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "sm16386_encoder_v2.h"
using namespace sm16386v2;
static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

// Count rising edges of a bus bit over clock-low words (even indices).
static long edges(const std::vector<uint16_t> &s, uint16_t bit) {
  long n = 0; bool prev = s.size() > 1 && (s[0] & bit);
  for (size_t i = 0; i + 1 < s.size(); i += 2) { bool cur = s[i] & bit; if (cur && !prev) n++; prev = cur; }
  return n;
}
static long highClocks(const std::vector<uint16_t> &s, uint16_t bit) {
  long n = 0; for (size_t i = 0; i + 1 < s.size(); i += 2) if (s[i] & bit) n++; return n;
}

int main() {
  std::vector<uint16_t> fb(PANEL_W * PANEL_H, 0), buf(4'000'000);
  Encoder enc; Stream st{buf.data(), buf.size(), 0};
  enc.fb = fb.data(); enc.out = &st;

  // 1. Config stream size: per reg 1+3+8+14+8 + 6*(176+8) = 1138 clocks
  enc.reset(); st.n = 0; enc.configAll();
  long cfgClocks = (long)st.n / 2;
  printf("config clocks=%ld (expect %d)\n", cfgClocks, 32 * 1138);
  CHECK(cfgClocks == 32 * 1138, "config clocks %ld", cfgClocks);
  CHECK(!enc.overflow, "config overflow");

  // 2. Held-OE upload: clocks = 43*16*11*16 + 1 + 3
  enc.reset(); st.n = 0; enc.upload(false);
  long upClocks = (long)st.n / 2;
  long expectUp = (long)ROWS * 16 * CHIPS * 16 + 4;
  printf("upload(held) clocks=%ld expect=%ld words=%zu\n", upClocks, expectUp, st.n);
  CHECK(upClocks == expectUp, "upload clocks");
  // LAT pulses: 43*16 group latches + 1 VSYNC
  long lat = edges(std::vector<uint16_t>(buf.begin(), buf.begin() + st.n), BUS_LAT);
  printf("upload LAT pulses=%ld expect=%d\n", lat, ROWS * 16 + 1);
  CHECK(lat == ROWS * 16 + 1, "LAT pulses %ld", lat);

  // 3. Continuous upload padded to whole scan passes
  enc.reset(); st.n = 0; enc.upload(true);
  long contClocks = (long)st.n / 2;
  printf("upload(cont) clocks=%ld scanPass=%d ratio=%.3f\n", contClocks, SCAN_CLKS, (double)contClocks / SCAN_CLKS);
  CHECK(contClocks % SCAN_CLKS == 0, "continuous padding");

  // 4. Scan pass: 43 OE pulses, 43 A pulses, C high only around row0 shift
  enc.reset(); st.n = 0; enc.upload(false); enc.scanPass(); st.n = 0; enc.scanPass();  // measure steady-state pass
  std::vector<uint16_t> scan(buf.begin(), buf.begin() + st.n);
  printf("scan clocks=%zu OE pulses=%ld A pulses=%ld C-high clocks=%ld\n",
         st.n / 2, edges(scan, BUS_OE), edges(scan, BUS_A), highClocks(scan, BUS_C));
  CHECK((long)st.n / 2 == SCAN_CLKS, "scan clocks");
  CHECK(edges(scan, BUS_OE) == ROWS, "OE pulses");
  CHECK(edges(scan, BUS_A) == ROWS, "A pulses");
  CHECK(highClocks(scan, BUS_C) > 0 && highClocks(scan, BUS_C) == ROW_CLKS, "C single-1 window");

  // 5. Pixel placement + dummy: light x=0,y=0 red level15; x=171,y=42 blue 15 (bottom half y=85)
  std::fill(fb.begin(), fb.end(), 0);
  fb[0] = 0xF00; fb[85 * PANEL_W + 171] = 0x00F;
  enc.reset(); st.n = 0; enc.upload(false);
  // Decode: group (y,slot,c) starts at clock ((y*16+slot)*CHIPS+c)*16; level bits at clocks +3..+6
  auto laneBit = [&](int y, int slot, int c, int lb, int lane) {
    size_t clk = ((size_t)(y * 16 + slot) * CHIPS + c) * 16 + (6 - lb);
    return (buf[clk * 2] >> lane) & 1;
  };
  CHECK(laneBit(0, 0, 0, 3, 0) == 1 && laneBit(0, 0, 0, 0, 0) == 1, "x0 red level bits");
  // x=171 -> lx=171 -> c=10, slot=11; bottom half blue lane=5, y=42
  CHECK(laneBit(42, 11, 10, 3, 5) == 1, "x171 bottom blue");
  // dummy positions lx=172..175 (c=10,slot12..15) all zero all lanes
  long dummyOnes = 0;
  for (int slot = 12; slot < 16; slot++) for (int lb = 0; lb < 4; lb++) for (int lane = 0; lane < 6; lane++)
    dummyOnes += laneBit(0, slot, 10, lb, lane);
  printf("dummy tail ones=%ld (expect 0)\n", dummyOnes);
  CHECK(dummyOnes == 0, "dummy not zero");

  // 6. Frame size / fps estimate at 5MHz panel clock
  double upMs = contClocks / 5000.0, scanMs = SCAN_CLKS / 5000.0;
  printf("est @5MHz: upload %.1fms + scan %.2fms -> %.0f fps max\n", upMs, scanMs, 1000.0 / (upMs + scanMs));

  printf(fails ? "RESULT: %d FAILURES\n" : "RESULT: ALL PASS\n", fails);
  return fails ? 1 : 0;
}
