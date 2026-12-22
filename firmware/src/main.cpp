#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <Update.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <mbedtls/md.h>
#include "config.h"
#include "panel.h"

// Remote management (LAN only; never expose these ports to the internet):
//   GET  /status        version/partition/ip/uptime/fps (JSON, no secrets)
//   POST /restart       auth: header X-Token: <token>
//   POST /check-update  auth; pull-OTA check now (also auto: boot+5min, then 6h)
//   POST /update        auth; curl -H "X-Token: <token>" -F firmware=@firmware.bin
// Content hot-update (no reboot):
//   POST /fill?r=&g=&b=   POST /frame (raw RGB888)   GET /brightness?v=
//   GET  /test?m=none|solid|row|pixel|gray|cross
// Token: generated on first boot, stored in NVS, printed on serial only
// (serial 'token' shows it, 'token <new>' replaces it). Same token is the
// ArduinoOTA password. It is never compiled in or committed to the repo.
// Pull-OTA: manifest.json on the public repo's latest GitHub Release
// (version_code/url/sha256); TLS verified with the built-in CA bundle,
// firmware SHA256 must match the manifest or the update is aborted before
// the boot partition switches. Dual OTA partitions + rollback as before.
static WebServer server(80);
static Preferences prefs;
static String g_token;
static volatile bool g_check_update_now = false;
static bool g_upload_authorized = false;

static void beep(uint16_t freq=2000, uint16_t ms=80){
  ledcWriteTone(PIN_BUZZER, freq); delay(ms); ledcWriteTone(PIN_BUZZER, 0);  // PWM only
}

// ---------- token ----------
static String make_token(){
  char buf[25];
  for(int i=0;i<3;i++) snprintf(buf+i*8, 9, "%08lx", (unsigned long)esp_random());
  return String(buf);  // 24 hex chars
}
static void token_load_or_create(){
  prefs.begin("panel", false);
  g_token = prefs.getString("token", "");
  if(g_token.isEmpty()){
    g_token = make_token();
    prefs.putString("token", g_token);
    Serial.printf("[token] generated (save it): %s\n", g_token.c_str());
  }
  prefs.end();
}
static bool authorized(){
  if(g_token.isEmpty()) return false;
  String given = server.header("X-Token");
  if(given.isEmpty()) given = server.arg("token");
  if(given.length() != g_token.length()) return false;
  uint8_t diff = 0;  // constant-time compare
  for(size_t i=0;i<given.length();i++) diff |= (uint8_t)(given[i] ^ g_token[i]);
  return diff == 0;
}
static bool require_auth(){
  if(authorized()) return true;
  server.send(403, "text/plain", "forbidden: X-Token header required\n");
  return false;
}

// ---------- pull OTA ----------
static String json_string(const String& body, const char* key){
  String pat = String("\"") + key + "\"";
  int i = body.indexOf(pat); if(i < 0) return "";
  i = body.indexOf(':', i + pat.length()); if(i < 0) return "";
  int a = body.indexOf('"', i); if(a < 0) return "";
  int b = body.indexOf('"', a + 1); if(b < 0) return "";
  return body.substring(a + 1, b);
}
static long json_long(const String& body, const char* key){
  String pat = String("\"") + key + "\"";
  int i = body.indexOf(pat); if(i < 0) return -1;
  i = body.indexOf(':', i + pat.length()); if(i < 0) return -1;
  return body.substring(i + 1).toInt();
}
static bool https_get(const String& url, String& out_body){
  WiFiClientSecure client; client.useBuiltinCACertBundle();
  HTTPClient http; http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if(!http.begin(client, url)) return false;
  int code = http.GET();
  if(code == 200) out_body = http.getString();
  http.end();
  if(code != 200) Serial.printf("[ota] GET %s -> %d\n", url.c_str(), code);
  return code == 200;
}
// Download firmware, stream into the inactive OTA partition while hashing.
// Boot partition only switches in Update.end(), after SHA256 matches.
static bool https_download_and_flash(const String& url, const String& sha256_hex){
  WiFiClientSecure client; client.useBuiltinCACertBundle();
  HTTPClient http; http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if(!http.begin(client, url)) return false;
  int code = http.GET();
  if(code != 200){ Serial.printf("[ota] firmware GET -> %d\n", code); http.end(); return false; }
  int total = http.getSize();
  panel::set_enabled(false);  // dark during OTA
  if(!Update.begin(total > 0 ? (size_t)total : UPDATE_SIZE_UNKNOWN)){
    Update.printError(Serial); http.end(); panel::set_enabled(true); return false;
  }
  mbedtls_md_context_t ctx; mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
  mbedtls_md_starts(&ctx);
  WiFiClient* stream = http.getStreamPtr();
  uint8_t buf[4096]; size_t done = 0; bool ok = true;
  uint32_t last_data = millis();
  while(http.connected() && (total < 0 || done < (size_t)total)){
    size_t avail = stream->available();
    if(avail == 0){
      if(millis() - last_data > 15000){ ok = false; break; }  // stalled
      delay(10); continue;
    }
    int n = stream->readBytes(buf, min(avail, sizeof(buf)));
    if(n <= 0) continue;
    last_data = millis();
    mbedtls_md_update(&ctx, buf, n);
    if(Update.write(buf, n) != (size_t)n){ ok = false; break; }
    done += n;
  }
  http.end();
  uint8_t digest[32]; mbedtls_md_finish(&ctx, digest); mbedtls_md_free(&ctx);
  char hex[65];
  for(int i=0;i<32;i++) snprintf(hex+i*2, 3, "%02x", digest[i]);
  if(ok && sha256_hex.length() == 64 && !sha256_hex.equalsIgnoreCase(hex)){
    Serial.printf("[ota] sha256 mismatch: got %s want %s\n", hex, sha256_hex.c_str());
    ok = false;
  }
  if(!ok || (total > 0 && done != (size_t)total)){
    Update.abort(); panel::set_enabled(true);
    Serial.printf("[ota] download failed (%u/%d bytes), old firmware kept\n",
                  (unsigned)done, total);
    return false;
  }
  if(!Update.end(true)){ Update.printError(Serial); panel::set_enabled(true); return false; }
  Serial.printf("[ota] flashed %u bytes, rebooting\n", (unsigned)done);
  delay(300); ESP.restart();
  return true;  // not reached
}
static void check_for_update(){
  if(WiFi.status() != WL_CONNECTED){ Serial.println("[ota] check skipped: no WiFi"); return; }
  String body;
  if(!https_get(OTA_MANIFEST_URL, body)){ Serial.println("[ota] manifest fetch failed"); return; }
  long code = json_long(body, "version_code");
  String url = json_string(body, "url");
  String sha = json_string(body, "sha256");
  Serial.printf("[ota] manifest version_code=%ld (running %d)\n", code, FW_VERSION_CODE);
  if(code <= FW_VERSION_CODE){ Serial.println("[ota] up to date"); return; }
  if(url.isEmpty() || sha.length() != 64){ Serial.println("[ota] manifest incomplete, skip"); return; }
  https_download_and_flash(url, sha);
}

// ---------- WiFi / HTTP ----------
static void wifi_connect(){
  prefs.begin("panel", true);
  String ssid = prefs.getString("ssid", WIFI_SSID_DEFAULT);
  String pass = prefs.getString("pass", WIFI_PASS_DEFAULT);
  prefs.end();
  if(ssid.isEmpty()){ Serial.println("[wifi] no ssid; serial: wifi <ssid> <pass>"); return; }
  WiFi.mode(WIFI_STA); WiFi.setHostname(OTA_HOSTNAME);
  WiFi.begin(ssid.c_str(), pass.c_str());
  for(int i=0;i<40 && WiFi.status()!=WL_CONNECTED;i++) delay(250);
  if(WiFi.status()==WL_CONNECTED){
    Serial.printf("[wifi] %s ip=%s\n", ssid.c_str(), WiFi.localIP().toString().c_str());
    if(MDNS.begin(OTA_HOSTNAME)) MDNS.addService("http", "tcp", 80);
  } else Serial.println("[wifi] connect failed (content/OTA unavailable, panel still runs)");
}
static void http_begin(){
  static const char* header_keys[] = {"X-Token"};
  server.collectHeaders(header_keys, 1);
  server.on("/", [](){ server.send(200,"text/plain",
    String("P1.86 panel fw=")+FW_VERSION+" fps="+panel::fps()+
    " enabled="+panel::enabled()+"\n"); });
  server.on("/status", HTTP_GET, [](){
    const esp_partition_t* run = esp_ota_get_running_partition();
    char out[320];
    snprintf(out, sizeof(out),
      "{\"fw\":\"%s\",\"version_code\":%d,\"partition\":\"%s\",\"ip\":\"%s\","
      "\"uptime_s\":%lu,\"fps\":%lu,\"enabled\":%d,\"heap\":%u}\n",
      FW_VERSION, FW_VERSION_CODE, run ? run->label : "?",
      WiFi.localIP().toString().c_str(), (unsigned long)(millis()/1000),
      (unsigned long)panel::fps(), panel::enabled() ? 1 : 0,
      (unsigned)ESP.getFreeHeap());
    server.send(200, "application/json", out);
  });
  server.on("/restart", HTTP_POST, [](){
    if(!require_auth()) return;
    server.send(200, "text/plain", "restarting\n");
    panel::set_enabled(false); delay(300); ESP.restart();
  });
  server.on("/check-update", HTTP_POST, [](){
    if(!require_auth()) return;
    g_check_update_now = true;  // handled in loop(), keeps handler short
    server.send(202, "text/plain", "checking\n");
  });
  server.on("/fill", HTTP_POST, [](){
    panel::set_test(panel::TEST_NONE);
    panel::fill(server.arg("r").toInt(),server.arg("g").toInt(),server.arg("b").toInt());
    panel::swap(); server.send(200,"text/plain","ok\n"); });
  server.on("/frame", HTTP_POST, [](){
    const String& body = server.arg("plain");
    size_t need=(size_t)PANEL_W*PANEL_H*3;
    if(body.length()!=need){ server.send(400,"text/plain","bad size\n"); return; }
    panel::set_test(panel::TEST_NONE);
    memcpy(panel::back_buffer(), body.c_str(), need); panel::swap();
    server.send(200,"text/plain","ok\n"); });
  server.on("/brightness", [](){ panel::set_brightness(server.arg("v").toInt());
    server.send(200,"text/plain","ok\n"); });
  server.on("/test", [](){
    String m=server.arg("m");
    panel::set_test(m=="solid"?panel::TEST_SOLID:m=="row"?panel::TEST_ROW:
      m=="pixel"?panel::TEST_PIXEL:m=="gray"?panel::TEST_GRAY:
      m=="cross"?panel::TEST_CROSS:panel::TEST_NONE);
    server.send(200,"text/plain","ok\n"); });
  // Firmware push-OTA (auth checked before any bytes are written)
  server.on("/update", HTTP_POST,
    [](){ if(!g_upload_authorized){
            server.send(403,"text/plain","forbidden: X-Token header required\n"); return; }
      bool ok=!Update.hasError();
      server.send(ok?200:500,"text/plain",ok?"ok, rebooting\n":"update failed\n");
      if(ok){ delay(300); ESP.restart(); } },
    [](){ HTTPUpload& up=server.upload();
      if(up.status==UPLOAD_FILE_START){
        g_upload_authorized = authorized();
        if(!g_upload_authorized){ Serial.println("[ota] push rejected: bad token"); return; }
        panel::set_enabled(false);
        Serial.printf("[ota] http update start %s\n",up.filename.c_str());
        if(!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial); }
      else if(!g_upload_authorized){ return; }
      else if(up.status==UPLOAD_FILE_WRITE){ if(Update.write(up.buf,up.currentSize)!=up.currentSize) Update.printError(Serial); }
      else if(up.status==UPLOAD_FILE_END){ if(Update.end(true)) Serial.printf("[ota] done %u bytes\n",up.totalSize);
        else Update.printError(Serial); } });
  server.begin();
}
static void serial_cmd(String line){
  line.trim(); if(line.isEmpty()) return;
  if(line=="help") Serial.println("help|on|off|init|fill r g b|test none/solid/row/pixel/gray/cross|bright v|wifi ssid pass|token [new]|status|restart|update");
  else if(line=="on"){ panel::set_enabled(true); Serial.println("EN high"); }
  else if(line=="off"){ panel::set_enabled(false); Serial.println("EN low"); }
  else if(line=="init"){ panel::run_init_sequence(); Serial.println("init table sent (placeholder!)"); }
  else if(line.startsWith("fill ")){ int r,g,b; sscanf(line.c_str()+5,"%d %d %d",&r,&g,&b);
    panel::set_test(panel::TEST_NONE); panel::fill(r,g,b); panel::swap(); }
  else if(line.startsWith("test ")){ String m=line.substring(5);
    panel::set_test(m=="solid"?panel::TEST_SOLID:m=="row"?panel::TEST_ROW:
      m=="pixel"?panel::TEST_PIXEL:m=="gray"?panel::TEST_GRAY:
      m=="cross"?panel::TEST_CROSS:panel::TEST_NONE); }
  else if(line.startsWith("bright ")) panel::set_brightness(line.substring(7).toInt());
  else if(line.startsWith("wifi ")){ int sp=line.indexOf(' ',5);
    prefs.begin("panel",false);
    prefs.putString("ssid",line.substring(5,sp));
    prefs.putString("pass",line.substring(sp+1)); prefs.end();
    Serial.println("saved, rebooting"); delay(200); ESP.restart(); }
  else if(line=="token") Serial.printf("token: %s\n", g_token.c_str());
  else if(line.startsWith("token ")){
    g_token = line.substring(6); g_token.trim();
    prefs.begin("panel",false); prefs.putString("token", g_token); prefs.end();
    Serial.println("token saved (ArduinoOTA password updates after reboot)"); }
  else if(line=="restart"){ panel::set_enabled(false); delay(200); ESP.restart(); }
  else if(line=="update") g_check_update_now = true;
  else if(line=="status") Serial.printf("fw=%s fps=%lu enabled=%d ip=%s\n",
    FW_VERSION, (unsigned long)panel::fps(), panel::enabled(),
    WiFi.localIP().toString().c_str());
  else Serial.println("unknown, try help");
}
void setup(){
  Serial.begin(115200);
  ledcAttach(PIN_BUZZER, 2000, 10); ledcWrite(PIN_BUZZER, 0);
  token_load_or_create();
  if(!panel::begin()){ Serial.println("panel alloc failed"); }
  panel::fill(0,0,0); panel::swap();      // first frame ready (black)
  panel::run_init_sequence();             // placeholder until calibrated
  panel::set_enabled(true);               // EN raised LAST
  wifi_connect();
  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.setPassword(g_token.c_str());
  ArduinoOTA.onStart([](){ panel::set_enabled(false); });  // dark during OTA
  ArduinoOTA.begin();
  http_begin();
  // Rollback guard: only confirm this image after panel+WiFi init ran.
  // If a new OTA image crashes before here, bootloader rolls back.
  esp_ota_mark_app_valid_cancel_rollback();
  const esp_partition_t* run=esp_ota_get_running_partition();
  Serial.printf("[boot] partition=%s version=%s ip=%s\n",
    run?run->label:"?", FW_VERSION, WiFi.localIP().toString().c_str());
  beep();
  Serial.println("ready. serial 'help'. FIRST LIGHT: limit supply ~1A, 4.95-5.00V");
}
void loop(){
  ArduinoOTA.handle();
  static uint32_t last_wifi_check=0;
  if(millis()-last_wifi_check>10000){ last_wifi_check=millis();
    if(WiFi.status()!=WL_CONNECTED) WiFi.reconnect(); }
  static uint32_t next_ota_check = OTA_CHECK_FIRST_MS;
  if(g_check_update_now || millis() >= next_ota_check){
    g_check_update_now = false;
    next_ota_check = millis() + OTA_CHECK_PERIOD_MS;
    check_for_update();
  }
  server.handleClient();
  if(Serial.available()) serial_cmd(Serial.readStringUntil('\n'));
  delay(2);
}
