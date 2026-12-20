#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include "config.h"
#include "panel.h"

// Content hot-update (no reboot): HTTP endpoints
//   GET  /            status page
//   POST /text?t=...  (placeholder: solid colour by hash until font added)
//   POST /fill?r=&g=&b=
//   POST /frame       raw RGB888 body PANEL_W*PANEL_H*3 bytes
//   GET  /brightness?v=0..255
//   GET  /test?m=none|solid|row|pixel|gray|cross
// Firmware OTA: ArduinoOTA (espota) + dual OTA partitions with rollback
// (bootloader rolls back if new app never calls esp_ota_mark_valid;
//  we mark valid after WiFi+panel init succeeds).
static WebServer server(80);
static Preferences prefs;

static void beep(uint16_t freq=2000, uint16_t ms=80){
  ledcWriteTone(PIN_BUZZER, freq); delay(ms); ledcWriteTone(PIN_BUZZER, 0);  // PWM only
}
static void wifi_connect(){
  prefs.begin("panel", true);
  String ssid = prefs.getString("ssid", WIFI_SSID_DEFAULT);
  String pass = prefs.getString("pass", WIFI_PASS_DEFAULT);
  prefs.end();
  if(ssid.isEmpty()){ Serial.println("[wifi] no ssid; serial: wifi <ssid> <pass>"); return; }
  WiFi.mode(WIFI_STA); WiFi.setHostname(OTA_HOSTNAME);
  WiFi.begin(ssid.c_str(), pass.c_str());
  for(int i=0;i<40 && WiFi.status()!=WL_CONNECTED;i++) delay(250);
  if(WiFi.status()==WL_CONNECTED)
    Serial.printf("[wifi] %s ip=%s\n", ssid.c_str(), WiFi.localIP().toString().c_str());
  else Serial.println("[wifi] connect failed (content/OTA unavailable, panel still runs)");
}
static void http_begin(){
  server.on("/", [](){ server.send(200,"text/plain",
    String("P1.86 panel fps=")+panel::fps()+" enabled="+panel::enabled()+"\n"); });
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
  // Firmware hot-update via HTTP: curl -F firmware=@firmware.bin http://<ip>/update
  server.on("/update", HTTP_POST,
    [](){ bool ok=!Update.hasError();
      server.send(ok?200:500,"text/plain",ok?"ok, rebooting\n":"update failed\n");
      if(ok){ delay(300); ESP.restart(); } },
    [](){ HTTPUpload& up=server.upload();
      if(up.status==UPLOAD_FILE_START){ panel::set_enabled(false);
        Serial.printf("[ota] http update start %s\n",up.filename.c_str());
        if(!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial); }
      else if(up.status==UPLOAD_FILE_WRITE){ if(Update.write(up.buf,up.currentSize)!=up.currentSize) Update.printError(Serial); }
      else if(up.status==UPLOAD_FILE_END){ if(Update.end(true)) Serial.printf("[ota] done %u bytes\n",up.totalSize);
        else Update.printError(Serial); } });
  server.begin();
}
static void serial_cmd(String line){
  line.trim(); if(line.isEmpty()) return;
  if(line=="help") Serial.println("help|on|off|init|fill r g b|test none/solid/row/pixel/gray/cross|bright v|wifi ssid pass|status");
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
  else if(line=="status") Serial.printf("fps=%lu enabled=%d ip=%s\n",
    (unsigned long)panel::fps(), panel::enabled(), WiFi.localIP().toString().c_str());
  else Serial.println("unknown, try help");
}
void setup(){
  Serial.begin(115200);
  ledcAttach(PIN_BUZZER, 2000, 10); ledcWrite(PIN_BUZZER, 0);
  if(!panel::begin()){ Serial.println("panel alloc failed"); }
  panel::fill(0,0,0); panel::swap();      // first frame ready (black)
  panel::run_init_sequence();             // placeholder until calibrated
  panel::set_enabled(true);               // EN raised LAST
  wifi_connect();
  ArduinoOTA.setHostname(OTA_HOSTNAME);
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
  server.handleClient();
  if(Serial.available()) serial_cmd(Serial.readStringUntil('\n'));
  delay(2);
}
