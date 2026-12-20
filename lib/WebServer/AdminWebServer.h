// AdminWebServer.h - web admin (web/index.html, gzipped into include/web_index.h) and its JSON API.
#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/md.h>
#include "esp32-hal-tinyusb.h"
#include <Adafruit_GFX.h>

#include "AlertsDisplay.h"
#include "Outages.h"
#include "Weather.h"
#include "Buzzer.h"
#include "settings.h"
#include "log.h"
#include "web_index.h"

// Defined in main.cpp
extern Settings cfg;
extern AlertsData alerts;
extern OutagesData outages;
extern WeatherData weather;
extern Canvas* canvas;
extern float ambientLight, proximity;
extern int ldrRaw;
extern bool apMode, apdsOk;
extern bool forceAlerts;
extern bool timeValid();
extern bool webhookRegistered;
extern unsigned long webhookLastOk, webhookEvents, webhookFlashUntil;
extern int webhookLastHttp;
extern String webhookLastError;
extern bool ddnsOk, ddnsTried;
extern int ddnsLastHttp;
extern unsigned long ddnsLastAttempt, ddnsLastOk, ddnsEvents;
extern String ddnsLastIp, ddnsLastError;
extern uint8_t backlightLevel;
extern bool rebootPending;
extern void showPage(int page);
extern void nextPage(int dir);
extern int getCurrentPage();
extern void applySettings(uint32_t changed);
extern void showTapZones(uint32_t ms);
extern void tapAt(int x, int y);
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
extern bool captureCydPreview(uint16_t**, int*, int*);
#endif
#ifdef BOARD_CUSTOM
extern uint16_t* gCustomBuffer;
extern bool customBuffered;
#endif
#ifdef BOARD_CYD
extern void touchCalStart();
extern void touchCalCancel();
extern bool touchCalApplyPending();
extern void touchCalClear();
extern void touchCalFillStatus(JsonDocument& d);
#endif
extern void playSignal(int what, int tune);
extern Buzzer buzzer;
extern int simLevel;
extern unsigned long simUntil;
extern void simulateAlert(int level);

static WebServer* gWebServer = nullptr;

class AdminWebServer {
public:
    explicit AdminWebServer(int port = 80) {
        gWebServer = new WebServer(port);
        auto& s = *gWebServer;
        s.on("/", HTTP_GET, handleRoot);
        s.on("/api/status", HTTP_GET, handleStatus);
        s.on("/api/settings", HTTP_GET, handleGetSettings);
        s.on("/api/settings", HTTP_POST, handleSetSettings);
        s.on("/api/page", HTTP_POST, handlePage);
        s.on("/api/tapzones/show", HTTP_POST, [] {   // outlines of the saved tap zones on the screen
            if (!guard()) return;
            showTapZones(TAP_ZONES_SHOW_MS);
            sendOk();
        });
        s.on("/api/page/next", HTTP_POST, [] { if (guard()) { nextPage(1); sendPage(); } });
        s.on("/api/page/prev", HTTP_POST, [] { if (guard()) { nextPage(-1); sendPage(); } });
        s.on("/api/screen", HTTP_GET, handleScreen);
        // {"play": "alarm" | "clear" | "threat" | "stop", "tune": n}
        // {"level": "yellow" | "red" | "off"} -> temporary test of the home alert state (60 s)
        s.on("/api/simulate", HTTP_POST, [] {
            if (!guard()) return;
            JsonDocument in;
            if (deserializeJson(in, gWebServer->arg("plain"))) {
                gWebServer->send(400, "application/json", "{\"ok\":false}");
                return;
            }
            String level = in["level"] | "off";
            if (level == "off" || level == "stop") simulateAlert(0);
            else if (level == "yellow" || level == "threat") simulateAlert(1);
            else if (level == "red" || level == "alarm") simulateAlert(2);
            else {
                gWebServer->send(400, "application/json", "{\"ok\":false}");
                return;
            }
            sendOk();
        });
        s.on("/api/buzzer", HTTP_POST, [] {
            if (!guard()) return;
            JsonDocument in;
            deserializeJson(in, gWebServer->arg("plain"));
            String what = in["play"] | "alarm";
            int tune = in["tune"] | -1;
            if (what == "stop") buzzer.stop();
            else playSignal(what == "clear" ? 1 : what == "threat" ? 2 : 0, constrain(tune, -1, 2));
            sendOk();
        });
        s.on("/api/touch", HTTP_POST, [] {
            if (!guard()) return;
            JsonDocument in;
            deserializeJson(in, gWebServer->arg("plain"));
            tapAt(in["x"] | 140, in["y"] | 120);
            sendPage();
        });
#ifdef BOARD_CYD
        // touch calibration: the device shows five targets, the admin page starts and applies it
        s.on("/api/touchcal", HTTP_GET, [] {
            if (!guard()) return;
            JsonDocument d;
            touchCalFillStatus(d);
            sendJson(d);
        });
        s.on("/api/touchcal", HTTP_POST, [] {
            if (!guard()) return;
            JsonDocument in;
            if (deserializeJson(in, gWebServer->arg("plain"))) { gWebServer->send(400, "application/json", "{\"ok\":false}"); return; }
            String action = in["action"] | "";
            bool ok = true;
            if (action == "start") touchCalStart();
            else if (action == "cancel") touchCalCancel();
            else if (action == "apply") ok = touchCalApplyPending();
            else if (action == "clear") touchCalClear();
            else ok = false;
            JsonDocument d;
            touchCalFillStatus(d);
            d["ok"] = ok;
            sendJson(d, ok ? 200 : 400);
        });
#endif
        s.on("/api/alerts", HTTP_GET, handleAlerts);
        s.on("/api/airmon/webhook", HTTP_POST, handleAirmonWebhook);
        s.on("/api/outages", HTTP_GET, handleOutages);
        s.on("/api/outages/regions", HTTP_GET, handleOutageRegions);
        s.on("/api/weather/points", HTTP_GET, handleWeatherPoints);
        s.on("/api/feed", HTTP_GET, handleFeed);
        s.on("/api/hromadas", HTTP_GET, handleHromadas);
        s.on("/api/map", HTTP_GET, handleMap);
        s.on("/api/wifi/scan", HTTP_POST, handleScanStart);
        s.on("/api/wifi/scan", HTTP_GET, handleScanResult);
        s.on("/api/log", HTTP_GET, handleLog);
        s.on("/api/reboot", HTTP_POST, [] { if (guard()) { sendOk(); delay(500); ESP.restart(); } });
        s.on("/api/reset", HTTP_POST, [] {
            if (!guard()) return;
            Settings::erase();
            sendOk();
            delay(500);
            ESP.restart();
        });
        s.on("/api/update", HTTP_POST, handleUpdate, handleUpdateUpload);
        // Restart into the ROM USB download mode (esptool over USB, e.g. to change the partition table)
        s.on("/api/bootloader", HTTP_POST, [] {
            if (!guard()) return;
            sendOk();
            delay(500);
#if CONFIG_IDF_TARGET_ESP32S2
            logf("[Boot] -> USB download mode\n");
            usb_persist_restart(RESTART_BOOTLOADER);
#else
            logf("[Boot] restart requested\n");
            ESP.restart();                       // no USB download mode here: BOOT+RST by hand
#endif
        });
        s.onNotFound([] { gWebServer->send(404, "text/plain", "Not found"); });
        const char* keep[] = {"Authorization", "X-Airmon-Timestamp", "X-Airmon-Signature"};
        s.collectHeaders(keep, 3);
    }

    void begin() {
        gWebServer->begin();
        logf("[Web] admin on port 80\n");
    }
    void handleClient() { gWebServer->handleClient(); }

private:
    // Whole UI and API behind basic auth when "login" is on
    static bool guard() {
        if (!cfg.login || !cfg.pass.length()) return true;
        if (gWebServer->authenticate(cfg.user.c_str(), cfg.pass.c_str())) return true;
        gWebServer->requestAuthentication(BASIC_AUTH, "Prospector");
        return false;
    }

    static void sendJson(const JsonDocument& d, int code = 200) {
        String out;
        serializeJson(d, out);
        gWebServer->sendHeader("Cache-Control", "no-store");
        gWebServer->send(code, "application/json", out);
    }
    static void sendOk() { gWebServer->send(200, "application/json", "{\"ok\":true}"); }
    static void sendError(int code, const char* msg) {
        JsonDocument d;
        d["error"] = msg;
        sendJson(d, code);
    }
    static void sendPage() {
        JsonDocument d;
        d["page"] = getCurrentPage();
        sendJson(d);
    }

    static void handleRoot() {
        if (!guard()) return;
        gWebServer->sendHeader("Content-Encoding", "gzip");
        gWebServer->sendHeader("Cache-Control", "no-cache");
        gWebServer->send_P(200, "text/html; charset=utf-8", (const char*)WEB_INDEX_GZ, WEB_INDEX_GZ_LEN);
    }

    static void handleStatus() {
        if (!guard()) return;
        JsonDocument d;
        d["version"] = FW_VERSION;
        d["build"] = __DATE__ " " __TIME__;
        d["hostname"] = cfg.hostname;
        d["ip"] = apMode && WiFi.status() != WL_CONNECTED ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
        d["mac"] = WiFi.macAddress();
        d["ssid"] = WiFi.SSID();
        d["wifi"] = WiFi.status() == WL_CONNECTED;
        d["rssi"] = WiFi.RSSI();
        d["ap"] = apMode;
        d["uptime"] = millis() / 1000;
        d["heap"] = ESP.getFreeHeap();
        d["heap_min"] = ESP.getMinFreeHeap();
        d["psram"] = ESP.getFreePsram();
        d["page"] = getCurrentPage();
        d["webhook_enabled"] = cfg.webhookEnabled;
        d["webhook_registered"] = webhookRegistered;
        d["webhook_url"] = cfg.webhookUrl;
        d["webhook_events"] = webhookEvents;
        d["ddns_enabled"] = cfg.ddnsEnabled;
        d["ddns_host"] = cfg.ddnsHost;
        d["ddns_ok"] = ddnsOk;
        d["ddns_http"] = ddnsLastHttp;
        d["ddns_ip"] = ddnsLastIp;
        d["ddns_age"] = ddnsLastOk ? (long)((millis() - ddnsLastOk) / 1000) : -1;
        d["ddns_last_age"] = ddnsLastAttempt ? (long)((millis() - ddnsLastAttempt) / 1000) : -1;
        d["ddns_events"] = ddnsEvents;
        d["ddns_error"] = ddnsLastError;
        d["apds"] = apdsOk;
        d["board"] = BOARD_NAME;
#ifdef BOARD_CUSTOM
        d["has_apds"] = cfg.sensorType == 2;
        d["buffer"] = customBuffered;
        d["display_type"] = cfg.displayType;
        d["sensor_type"] = cfg.sensorType;
#else
        d["has_apds"] = HAS_APDS;                      // board has the APDS9960 (gestures, prox)
#endif
        if (ldrRaw >= 0) d["ldr_raw"] = ldrRaw;        // CYD: raw ADC on GPIO34
        if (!isnan(ambientLight)) d["light"] = (int)ambientLight;
        if (!isnan(proximity)) d["prox"] = (int)proximity;
        d["backlight"] = backlightLevel;
        d["power"] = cfg.power;
        d["auto_bright"] = cfg.autoBright;
        d["brightness"] = cfg.brightness;
        d["auto_rotate"] = cfg.autoRotate;
        d["reboot_pending"] = rebootPending;
        d["time"] = (uint32_t)time(nullptr);
        const esp_partition_t* run = esp_ota_get_running_partition();
        const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
        d["partition"] = run ? run->label : "?";
        d["slot_size"] = next ? next->size : 0;
        d["sketch_size"] = ESP.getSketchSize();
        JsonObject a = d["alerts"].to<JsonObject>();
        fillAlerts(a, false);
        JsonObject o = d["outages"].to<JsonObject>();
        outages.toJson(o);
        JsonObject w = d["weather"].to<JsonObject>();
        w["valid"] = weather.valid;
        w["age"] = weather.valid ? (long)((millis() - weather.updatedAt) / 1000) : -1;
        w["http"] = weather.lastHttpCode;
        w["point"] = cfg.weatherPoint;
        w["name"] = weather.name;
        if (weather.valid) {
            w["temp"] = weather.temp;
            w["feels"] = weather.feels;
            w["humidity"] = weather.humidity;
            w["wind"] = weather.wind;
            w["code"] = weather.code;
            w["text"] = wmoText(weather.code);
        }
        sendJson(d);
    }

    static void fillAlerts(JsonObject a, bool full) {
        a["valid"] = alerts.valid;
        a["age"] = alerts.valid ? (long)((millis() - alerts.updatedAt) / 1000) : -1;
        a["http"] = alerts.lastHttpCode;
        a["home_alarm"] = alerts.homeAlarm;
        a["sim_level"] = simLevel;
        a["sim_left"] = simLevel ? (long)(simUntil - millis()) / 1000 : 0;
        a["home"] = alerts.home;
        a["home_level"] = alerts.home >= 0 ? alerts.level[alerts.home] : 0;
        int red = 0, yellow = 0;
        for (int i = 0; i < MAP_UA_HROMADAS; i++) {
            if (alerts.level[i] == ALERT_RED) red++;
            else if (alerts.level[i] == ALERT_YELLOW) yellow++;
        }
        a["red"] = red;
        a["yellow"] = yellow;
        a["unmatched"] = alerts.unmatched;
        if (!full) return;
        JsonArray u = a["unmatched_names"].to<JsonArray>();
        for (int i = 0; i < alerts.unmatched && i < AlertsData::MAX_UNMATCHED; i++) u.add(alerts.unmatchedNames[i]);
        char lv[MAP_UA_HROMADAS + 1];
        for (int i = 0; i < MAP_UA_HROMADAS; i++) lv[i] = '0' + alerts.level[i];
        lv[MAP_UA_HROMADAS] = 0;
        a["levels"] = lv;
        a["webhook_enabled"] = cfg.webhookEnabled;
        a["webhook_registered"] = webhookRegistered;
        a["webhook_age"] = webhookLastOk ? (long)((millis() - webhookLastOk) / 1000) : -1;
        a["webhook_http"] = webhookLastHttp;
        a["webhook_events"] = webhookEvents;
        a["webhook_error"] = webhookLastError;
    }

    static bool hmacEquals(const String& hex, const uint8_t* mac) {
        const char* p = hex.startsWith("sha256=") ? hex.c_str() + 7 : hex.c_str();
        if (strlen(p) != 64) return false;
        uint8_t diff = 0;
        for (int i = 0; i < 32; i++) {
            char hi = p[i * 2], lo = p[i * 2 + 1];
            uint8_t h = hi >= 'a' ? hi - 'a' + 10 : (hi >= 'A' ? hi - 'A' + 10 : hi - '0');
            uint8_t l = lo >= 'a' ? lo - 'a' + 10 : (lo >= 'A' ? lo - 'A' + 10 : lo - '0');
            if (hi == 0 || lo == 0 || h > 15 || l > 15) return false;
            diff |= (uint8_t)((h << 4 | l) ^ mac[i]);
        }
        return diff == 0;
    }

    // Called by airmon server-to-server on the LAN (no Web admin basic auth):
    // HMAC-SHA256(secret, timestamp + "." + body), small JSON trigger only.
    static void handleAirmonWebhook() {
        if (!cfg.webhookEnabled || !cfg.webhookSecret.length()) {
            sendError(403, "webhook disabled");
            return;
        }
        String body = gWebServer->arg("plain");
        if (!body.length() || body.length() > 8192) {
            sendError(413, "payload too large");
            return;
        }
        String ts = gWebServer->header("X-Airmon-Timestamp");
        String sig = gWebServer->header("X-Airmon-Signature");
        if (!ts.length() || !sig.length()) {
            sendError(401, "missing signature");
            return;
        }
        long now = timeValid() ? (long)time(nullptr) : 0;
        long stamp = atol(ts.c_str());
        if (now && (stamp < now - 300 || stamp > now + 300)) {
            sendError(401, "stale timestamp");
            return;
        }
        String signedText = ts + "." + body;
        uint8_t mac[32];
        mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                        (const unsigned char*)cfg.webhookSecret.c_str(), cfg.webhookSecret.length(),
                        (const unsigned char*)signedText.c_str(), signedText.length(), mac);
        if (!hmacEquals(sig, mac)) {
            sendError(401, "invalid signature");
            return;
        }
        JsonDocument doc;
        if (deserializeJson(doc, body)) {
            sendError(400, "bad json");
            return;
        }
        String event = doc["event"] | "";
        if (event != "alerts" && event != "test") {
            sendError(400, "unknown event");
            return;
        }
        webhookLastOk = millis();
        webhookFlashUntil = millis() + 2000UL;
        webhookEvents++;
        forceAlerts = true;                  // loop refreshes /api/alerts immediately
        unsigned regionCount = doc["regions"].is<JsonArray>() ? (unsigned)doc["regions"].as<JsonArray>().size() : 0;
        logf("[Webhook] %s accepted, %u region(s), refreshing alerts\n",
             event.c_str(), regionCount);
        JsonDocument res;
        res["ok"] = true;
        res["event"] = event;
        res["accepted"] = true;
        sendJson(res);
    }

    static void handleAlerts() {
        if (!guard()) return;
        JsonDocument d;
        fillAlerts(d.to<JsonObject>(), true);
        sendJson(d);
    }

    // Compact feed for other devices on the LAN: they poll this instead of map.megainet.art,
    // so the API quota is spent once, here. Cached 30 s on the client side.
    static void handleFeed() {
        if (!guard()) return;
        JsonDocument d;
        d["updated"] = alerts.valid ? (uint32_t)(time(nullptr) - (millis() - alerts.updatedAt) / 1000) : 0;
        d["age"] = alerts.valid ? (long)((millis() - alerts.updatedAt) / 1000) : -1;
        d["valid"] = alerts.valid;
        d["home_oblast"] = cfg.homeOblast;
        d["home_hromada"] = cfg.homeHromada;
        if (alerts.home >= 0) {
            d["home_level"] = alerts.level[alerts.home];
            if (alerts.since[alerts.home]) d["home_since"] = alerts.since[alerts.home];
        }
        d["home_alarm"] = alerts.homeAlarm;
        int red = 0, yellow = 0;
        for (int i = 0; i < MAP_UA_HROMADAS; i++) {
            if (alerts.level[i] == ALERT_RED) red++;
            else if (alerts.level[i] == ALERT_YELLOW) yellow++;
        }
        d["red"] = red;
        d["yellow"] = yellow;
        // one char per hromada in map order ('0' none, '1' threat, '2' alert); index = /api/hromadas list
        char lv[MAP_UA_HROMADAS + 1];
        for (int i = 0; i < MAP_UA_HROMADAS; i++) lv[i] = '0' + alerts.level[i];
        lv[MAP_UA_HROMADAS] = 0;
        d["levels"] = lv;
        String out;
        serializeJson(d, out);
        gWebServer->sendHeader("Cache-Control", "max-age=30");
        gWebServer->send(200, "application/json", out);
    }

    static void handleOutages() {
        if (!guard()) return;
        JsonDocument d;
        outages.toJson(d.to<JsonObject>());
        sendJson(d);
    }

    static String outagesBaseUrl() {
        String u = cfg.outagesUrl;
        int p = u.indexOf("://");
        if (p < 0) return "";
        int slash = u.indexOf('/', p + 3);
        String base = slash < 0 ? u : u.substring(0, slash);
        while (base.endsWith("/")) base.remove(base.length() - 1);
        return base;
    }

    // Proxy for airmon's region/group lists: the browser stays same-origin on the device.
    static void handleOutageRegions() {
        if (!guard()) return;
        String base = outagesBaseUrl();
        if (base.isEmpty()) {
            base = cfg.weatherUrl;
            while (base.endsWith("/")) base.remove(base.length() - 1);
        }
        JsonDocument d;
        if (base.isEmpty()) {
            d["error"] = "не задана адреса airmon";
            sendJson(d, 502);
            return;
        }
        WiFiClient client;
        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(10000);
        if (!http.begin(client, base + "/api/v1/regions")) {
            d["error"] = "airmon недоступний";
            sendJson(d, 502);
            return;
        }
        if (cfg.outagesKey.length()) http.addHeader("X-Api-Key", cfg.outagesKey.c_str());
        int code = http.GET();
        if (code != HTTP_CODE_OK) {
            http.end();
            d.clear();
            d["error"] = "airmon недоступний";
            d["http"] = code;
            sendJson(d, 502);
            return;
        }
        JsonDocument filter;
        filter["regions"][0]["id"] = true;
        filter["regions"][0]["name"] = true;
        filter["regions"][0]["groups"] = true;
        DeserializationError err = deserializeJson(
            d, http.getStream(), DeserializationOption::Filter(filter));
        http.end();
        if (err) {
            d.clear();
            d["error"] = "airmon: некоректна відповідь";
            sendJson(d, 502);
            return;
        }
        sendJson(d);
    }

    // Proxy for airmon's list of cached weather points, so the browser stays on the device.
    static void handleWeatherPoints() {
        if (!guard()) return;
        int code = 0;
        String body = fetchWeatherPoints(cfg.weatherUrl, cfg.outagesKey.c_str(), code);
        JsonDocument d;
        if (body.isEmpty() || deserializeJson(d, body)) {
            d.clear();
            d["error"] = "airmon недоступний";
            d["http"] = code;
            sendJson(d, 502);
            return;
        }
        sendJson(d);
    }

    static void handleGetSettings() {
        if (!guard()) return;
        JsonDocument d;
        cfg.toJson(d.to<JsonObject>(), false);
        sendJson(d);
    }

    static void handleSetSettings() {
        if (!guard()) return;
        JsonDocument in;
        if (deserializeJson(in, gWebServer->arg("plain")) || !in.is<JsonObject>())
            return sendError(400, "bad JSON");
        uint32_t ch = cfg.fromJson(in.as<JsonObjectConst>());
        if (ch) {
            cfg.save();
            applySettings(ch);
        }
        JsonDocument d;
        d["ok"] = true;
        d["reboot"] = rebootPending;
        sendJson(d);
    }

    static void handlePage() {
        if (!guard()) return;
        JsonDocument in;
        deserializeJson(in, gWebServer->arg("plain"));
        if (in["page"].is<int>()) showPage(in["page"].as<int>());
        else nextPage(in["dir"] | 1);
        sendPage();
    }

    // Frame buffer, run-length encoded: (uint16 count, uint16 RGB565) little endian.
    // No frame buffer (CYD / Custom without PSRAM): render a downscaled RGB565 preview instead.
    static void handleScreen() {
        if (!guard()) return;
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
#ifdef BOARD_CUSTOM
        if (customBuffered && gCustomBuffer) {
            if (!canvas) return sendError(503, "no display");
            size_t px = canvas->width() * canvas->height();
            static uint16_t* rle = nullptr;
            if (!rle) rle = (uint16_t*)ps_malloc(px * 4);
            if (!rle) return sendError(503, "no memory");
            const uint16_t* b = gCustomBuffer;
            size_t n = 0;
            for (size_t i = 0; i < px;) {
                uint16_t c = b[i];
                size_t j = i + 1;
                while (j < px && b[j] == c && j - i < 65535) j++;
                rle[n++] = j - i;
                rle[n++] = c;
                i = j;
            }
            gWebServer->sendHeader("X-Width", String(canvas->width()));
            gWebServer->sendHeader("X-Height", String(canvas->height()));
            gWebServer->sendHeader("X-Screen-Width", String(canvas->width()));
            gWebServer->sendHeader("X-Screen-Height", String(canvas->height()));
            gWebServer->sendHeader("Cache-Control", "no-store");
            gWebServer->setContentLength(n * 2);
            gWebServer->send(200, "application/octet-stream", "");
            gWebServer->client().write((const uint8_t*)rle, n * 2);
            return;
        }
#endif
        uint16_t* buf = nullptr;
        int pw = 0, ph = 0;
        if (!captureCydPreview(&buf, &pw, &ph) || !buf)
            return sendError(503, "no memory for preview");
        gWebServer->sendHeader("X-Width", String(pw));
        gWebServer->sendHeader("X-Height", String(ph));
        gWebServer->sendHeader("X-Screen-Width", String(canvas->width()));
        gWebServer->sendHeader("X-Screen-Height", String(canvas->height()));
        gWebServer->sendHeader("X-Format", "rgb565");
        gWebServer->sendHeader("Cache-Control", "no-store");
        size_t len = (size_t)pw * ph * sizeof(uint16_t);
        gWebServer->setContentLength(len);
        gWebServer->send(200, "application/octet-stream", "");
        gWebServer->client().write((const uint8_t*)buf, len);
        free(buf);
        return;
#else
        if (!canvas) return sendError(503, "no display");
        size_t px = canvas->width() * canvas->height();
        static uint16_t* rle = nullptr;
        if (!rle) rle = (uint16_t*)ps_malloc(px * 4);
        if (!rle) return sendError(503, "no memory");
        const uint16_t* b = canvas->getBuffer();
        size_t n = 0;
        for (size_t i = 0; i < px;) {
            uint16_t c = b[i];
            size_t j = i + 1;
            while (j < px && b[j] == c && j - i < 65535) j++;
            rle[n++] = j - i;
            rle[n++] = c;
            i = j;
        }
        gWebServer->sendHeader("X-Width", String(canvas->width()));
        gWebServer->sendHeader("X-Height", String(canvas->height()));
        gWebServer->sendHeader("Cache-Control", "no-store");
        gWebServer->setContentLength(n * 2);
        gWebServer->send(200, "application/octet-stream", "");
        gWebServer->client().write((const uint8_t*)rle, n * 2);
#endif
    }

    // Hromada table for the web map: [[oblast index, "name"], ...]
    static void handleHromadas() {
        if (!guard()) return;
        auto& s = *gWebServer;
        s.sendHeader("Cache-Control", "no-cache");
        s.setContentLength(CONTENT_LENGTH_UNKNOWN);
        s.send(200, "application/json", "");
        String chunk = "{\"w\":" + String(MAP_UA_W) + ",\"h\":" + String(MAP_UA_H) + ",\"oblasts\":[";
        for (int i = 0; i < MAP_UA_OBLASTS; i++) {
            if (i) chunk += ',';
            chunk += '"';
            chunk += MAP_UA_OBLAST_CODES[i];
            chunk += '"';
        }
        chunk += "],\"list\":[";
        for (int i = 0; i < MAP_UA_HROMADAS; i++) {
            if (i) chunk += ',';
            chunk += '[';
            chunk += MAP_UA_HROMADA[i].oblast;
            chunk += ",\"";
            for (const char* p = MAP_UA_HROMADA[i].name; *p; p++) {
                if (*p == '"' || *p == '\\') chunk += '\\';
                chunk += *p;
            }
            chunk += "\"]";
            if (chunk.length() > 1400) {
                s.sendContent(chunk);
                chunk = "";
            }
        }
        chunk += "],\"raion\":[";
        for (int i = 0; i < MAP_UA_HROMADAS; i++) {
            if (i) chunk += ',';
            chunk += MAP_UA_HROMADA[i].raion;
            if (chunk.length() > 1400) {
                s.sendContent(chunk);
                chunk = "";
            }
        }
        chunk += "],\"raions\":[";
        for (int i = 0; i < MAP_UA_RAION_ROWS; i++) {
            if (i) chunk += ',';
            chunk += '"';
            for (const char* p = MAP_UA_RAION[i].name; *p; p++) {
                if (*p == '"' || *p == '\\') chunk += '\\';
                chunk += *p;
            }
            chunk += '"';
            if (chunk.length() > 1400) {
                s.sendContent(chunk);
                chunk = "";
            }
        }
        chunk += "]}";
        s.sendContent(chunk);
        s.sendContent("");
    }

    // RLE map: (lo, hi, count) triples, value = hromada index + 1 | 0x8000 oblast border | 0x4000 raion border
    static void handleMap() {
        if (!guard()) return;
        gWebServer->sendHeader("Cache-Control", "no-cache");
        gWebServer->setContentLength(MAP_UA_RLE_LEN);
        gWebServer->send(200, "application/octet-stream", "");
        gWebServer->client().write(MAP_UA_RLE, MAP_UA_RLE_LEN);
    }

    static void handleScanStart() {
        if (!guard()) return;
        if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
            WiFi.scanDelete();
            WiFi.scanNetworks(true);
        }
        sendOk();
    }

    static void handleScanResult() {
        if (!guard()) return;
        int n = WiFi.scanComplete();
        JsonDocument d;
        d["running"] = n == WIFI_SCAN_RUNNING;
        JsonArray arr = d["networks"].to<JsonArray>();
        for (int i = 0; i < n; i++) {
            if (!WiFi.SSID(i).length()) continue;
            JsonObject o = arr.add<JsonObject>();
            o["ssid"] = WiFi.SSID(i);
            o["rssi"] = WiFi.RSSI(i);
            o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
        }
        sendJson(d);
    }

    // Text after position ?from=N; X-Log-Pos = position to ask for next time
    static void handleLog() {
        if (!guard()) return;
        uint32_t from = gWebServer->arg("from").toInt();
        uint32_t start = logPos > LOG_SIZE ? logPos - LOG_SIZE : 0;
        if (from < start || from > logPos) from = start;
        String out;
        out.reserve(logPos - from);
        for (uint32_t i = from; i < logPos; i++) out += logRing[i % LOG_SIZE];
        gWebServer->sendHeader("X-Log-Pos", String(logPos));
        gWebServer->sendHeader("Cache-Control", "no-store");
        gWebServer->send(200, "text/plain; charset=utf-8", out);
    }

    static bool uploadOk;

    static void handleUpdateUpload() {
        HTTPUpload& up = gWebServer->upload();
        if (up.status == UPLOAD_FILE_START) {
            uploadOk = !cfg.login || !cfg.pass.length() ||
                       gWebServer->authenticate(cfg.user.c_str(), cfg.pass.c_str());
            if (!uploadOk) {
                logf("[Update] rejected: not logged in\n");
                return;
            }
            logf("[Update] start: %s\n", up.filename.c_str());
            uploadOk = Update.begin(UPDATE_SIZE_UNKNOWN);
            if (!uploadOk) Update.printError(Serial);
        } else if (up.status == UPLOAD_FILE_WRITE) {
            if (uploadOk && Update.write(up.buf, up.currentSize) != up.currentSize) {
                Update.printError(Serial);
                uploadOk = false;
            }
        } else if (up.status == UPLOAD_FILE_END) {
            if (uploadOk) {
                uploadOk = Update.end(true);
                if (uploadOk) logf("[Update] done: %u bytes\n", up.totalSize);
                else Update.printError(Serial);
            }
        } else if (up.status == UPLOAD_FILE_ABORTED) {
            Update.abort();
            uploadOk = false;
        }
    }

    static void handleUpdate() {
        if (!guard()) return;
        if (!uploadOk) return sendError(400, "update failed");
        gWebServer->send(200, "application/json", "{\"ok\":true,\"message\":\"Firmware updated. Rebooting...\"}");
        delay(1000);
        ESP.restart();
    }
};

bool AdminWebServer::uploadOk = false;
