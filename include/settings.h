// settings.h - user settings, stored as JSON in NVS (Preferences "prospector"/"cfg").
// Defaults come from config.h / secrets.h; the web admin changes them at runtime.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "config.h"
#include "secrets.h"
#include "tapzones.h"

#define NUM_PAGES 5   // clock, info, alerts, weather, outages (order = bit order in "pages")

// What changed in fromJson(), so the caller knows what to re-apply
enum : uint32_t {
    CH_NET = 1,      // Wi-Fi / hostname / IP: needs a reboot
    CH_TIME = 2,     // NTP / timezone
    CH_HOME = 4,     // home hromada
    CH_LIGHT = 8,    // backlight
    CH_ALERTS = 16,  // alerts source / interval
    CH_FLIP = 32,    // screen rotation
    CH_WEATHER = 64, // weather location / interval
    CH_BUZZER = 128, // buzzer pin
    CH_ANY = 256,
    CH_OUTAGES = 512, // outages source / interval
    CH_HW = 1024,     // custom board: display/touch/sensor pins (reboot)
    CH_WEBHOOK = 2048, // airmon webhook subscription settings
    CH_DDNS = 4096,    // No-IP dynamic DNS client settings
};

// The S2 frame buffer is fixed at 280x240, so only half turns keep its layout
inline bool validRotation(int deg) {
#if defined(BOARD_CYD) || defined(BOARD_CUSTOM)
    return deg == 0 || deg == 90 || deg == 180 || deg == 270;
#else
    return deg == 0 || deg == 180;
#endif
}

struct Settings {
    // network
    String wifiSsid = WIFI_SSID, wifiPass = WIFI_PASSWORD, hostname = HOSTNAME;
    bool staticIp = STATIC_IP_DEFAULT;
    String apSsid = AP_SSID, apPass = AP_PASSWORD;   // fallback hotspot
    String ip = "192.168.1.244", gateway = "192.168.1.1", subnet = "255.255.255.0", dns = "192.168.1.1";
    // time
    String ntp = "192.168.1.1", tz = TZ_KYIV;
    // web login
    bool login = false;              // web admin without a password by default
    String user = "admin", pass = OTA_PASSWORD;
    // display
    bool power = true;
    int rotation = 0;                // picture turn, clockwise: 0/90/180/270 (S2: 0/180 only)
    // CYD touch calibration (touchcal.h): raw -> default-orientation pixels, valid only when touchCalValid
    bool touchCalValid = false;
    double touchCal[6] = {0, 0, 0, 0, 0, 0};
    // tap zones (tapzones.h); none: only the built-in screen edges work
    TapZone tapZones[TAP_ZONE_MAX];
    int tapZoneCount = 0;
    int brightness = 200;            // manual level 1..255
    bool autoBright = true;
    int brightMin = 35, brightMax = 95;   // % for auto brightness: dark .. bright room
    int pageTime[NUM_PAGES] = {60, 20, 60, 30, 60};   // seconds on screen, per page
    bool autoRotate = true;          // off: stay on defaultPage (manual flips return to it after its time)
    int defaultPage = 0;
    int pages = 0x1F;                // bit per page: clock, info, alerts, weather, outages
    bool alarmBg = true;             // red/yellow background on home alarm/threat
    bool wave = true;                // hand wave over the proximity sensor -> next page
    int waveLevel = 80;              // proximity reading (0..255) that counts as a hand
    // alerts
    String alertsUrl = ALERTS_API_URL;
    String alertsKey = "";           // map.megainet.art key (free tier: 1000/day); sent as X-API-Key
    int alertsInterval = ALERTS_INTERVAL_MS / 1000;
    String homeOblast = HOME_OBLAST, homeHromada = HOME_HROMADA;
    bool mapZoom = false;            // alerts page opens zoomed to the home area
    bool showHromadas = false;       // false: oblast-level map + home hromada; true: all hromadas
    String homeColor = "#2f8cff";    // home hromada on the map (blinks with the alert colour)
    // airmon outbound webhooks: receive instant alert-change triggers on /api/airmon/webhook
    bool webhookEnabled = true;
    String webhookUrl = "";          // public callback override (No-IP/tunnel); empty = LAN IP
    String webhookSecret = "";       // HMAC-SHA256 key returned by airmon on subscription
    // No-IP dynamic DNS (updates the public hostname for remote webhooks/admin access)
    bool ddnsEnabled = false;
    String ddnsHost = "";            // e.g. myprospector.ddns.net
    String ddnsUser = "";            // No-IP username/e-mail or DDNS key
    String ddnsPass = "";            // No-IP password / DDNS key
    int ddnsInterval = 5;            // minutes (min 5, No-IP friendly)
    // outages (airmon aggregator)
    String outagesUrl = OUTAGES_API_URL;
    String outagesKey = "";
    int outagesInterval = OUTAGES_INTERVAL_MS / 1000;
#ifdef BOARD_CUSTOM
    // hardware configuration (Prospector Custom; changed pins/display need a reboot)
    int displayType = 0;      // 0 = ILI9341 320x240 (CYD), 1 = ILI9488 480x320 (MKS TS35-R), 2 = ST7789 320x240 (CYD clone)
    int tftSck = TFT_SCK, tftMosi = TFT_MOSI, tftMiso = TFT_MISO;
    int tftCs = TFT_CS, tftDc = TFT_DC, tftRst = TFT_RST, tftBl = TFT_BL;
    int touchType = 1;        // 0 = none, 1 = XPT2046
    int touchCs = XPT_CS, touchIrq = XPT_IRQ;
    int sensorType = 0;       // 0 = none, 1 = LDR, 2 = APDS9960 (I2C)
    int ldrPin = LDR_PIN;
    int i2cSda = I2C_SDA, i2cScl = I2C_SCL;
#endif
    // buzzer (passive piezo on a free GPIO; -1 = none)
    int buzzerPin = BUZZER_PIN_DEFAULT;
    int buzzerVolume = 60;           // %
    int alarmTune = 0, clearTune = 0;
    bool buzzYellow = false;         // short signal on "threat" too
    bool quiet = false;              // no sound at night
    int quietFrom = 23, quietTo = 7;
    // weather (airmon cache)
    String weatherUrl = WEATHER_BASE_URL;  // airmon base address, e.g. http://192.168.1.58:8099
    int weatherPoint = 0;            // 0 = home hromada from the alerts tab, otherwise a cached point id
    int weatherInterval = 15;        // minutes

    void toJson(JsonObject o, bool secrets) const {
        o["wifi_ssid"] = wifiSsid;
        o["hostname"] = hostname;
        o["ap_ssid"] = apSsid;
        o["static_ip"] = staticIp;
        o["ip"] = ip;
        o["gateway"] = gateway;
        o["subnet"] = subnet;
        o["dns"] = dns;
        o["ntp"] = ntp;
        o["tz"] = tz;
        o["login"] = login;
        o["user"] = user;
        o["power"] = power;
        o["rotation"] = rotation;
        o["brightness"] = brightness;
        o["auto_bright"] = autoBright;
        o["bright_min"] = brightMin;
        o["bright_max"] = brightMax;
        JsonArray pt = o["page_time"].to<JsonArray>();
        for (int i = 0; i < NUM_PAGES; i++) pt.add(pageTime[i]);
        o["auto_rotate"] = autoRotate;
        o["default_page"] = defaultPage;
        o["pages"] = pages;
        o["alarm_bg"] = alarmBg;
        o["wave"] = wave;
        o["wave_level"] = waveLevel;
        o["alerts_url"] = alertsUrl;
        o["alerts_key_set"] = alertsKey.length() > 0;   // never the key itself
        if (secrets) o["alerts_key"] = alertsKey;
        o["alerts_interval"] = alertsInterval;
        o["home_oblast"] = homeOblast;
        o["home_hromada"] = homeHromada;
        o["home_color"] = homeColor;
        o["map_zoom"] = mapZoom;
        o["show_hromadas"] = showHromadas;
        o["webhook_enabled"] = webhookEnabled;
        o["webhook_url"] = webhookUrl;
        o["webhook_secret_set"] = webhookSecret.length() > 0;
        if (secrets) o["webhook_secret"] = webhookSecret;
        o["ddns_enabled"] = ddnsEnabled;
        o["ddns_host"] = ddnsHost;
        o["ddns_user"] = ddnsUser;
        o["ddns_interval"] = ddnsInterval;
        o["ddns_pass_set"] = ddnsPass.length() > 0;
        if (secrets) o["ddns_pass"] = ddnsPass;
        if (touchCalValid) {
            JsonArray tc = o["touch_cal"].to<JsonArray>();
            for (double v : touchCal) tc.add(v);
        } else {
            o["touch_cal"] = nullptr;
        }
        JsonArray zones = o["tap_zones"].to<JsonArray>();
        for (int i = 0; i < tapZoneCount; i++) {
            JsonArray z = zones.add<JsonArray>();
            z.add(tapZones[i].x);
            z.add(tapZones[i].y);
            z.add(tapZones[i].w);
            z.add(tapZones[i].h);
            z.add(tapZones[i].action);
        }
#ifdef BOARD_CUSTOM
        o["display_type"] = displayType;
        o["tft_sck"] = tftSck; o["tft_mosi"] = tftMosi; o["tft_miso"] = tftMiso;
        o["tft_cs"] = tftCs; o["tft_dc"] = tftDc; o["tft_rst"] = tftRst; o["tft_bl"] = tftBl;
        o["touch_type"] = touchType; o["touch_cs"] = touchCs; o["touch_irq"] = touchIrq;
        o["sensor_type"] = sensorType; o["ldr_pin"] = ldrPin;
        o["i2c_sda"] = i2cSda; o["i2c_scl"] = i2cScl;
#endif
        o["outages_url"] = outagesUrl;
        o["outages_key_set"] = outagesKey.length() > 0;
        if (secrets) o["outages_key"] = outagesKey;
        o["outages_interval"] = outagesInterval;
        o["buzzer_pin"] = buzzerPin;
        o["buzzer_volume"] = buzzerVolume;
        o["alarm_tune"] = alarmTune;
        o["clear_tune"] = clearTune;
        o["buzz_yellow"] = buzzYellow;
        o["quiet"] = quiet;
        o["quiet_from"] = quietFrom;
        o["quiet_to"] = quietTo;
        o["weather_url"] = weatherUrl;
        o["weather_point"] = weatherPoint;
        o["weather_interval"] = weatherInterval;
        if (secrets) {
            o["wifi_pass"] = wifiPass;
            o["pass"] = pass;
            o["ap_pass"] = apPass;
        }
    }

    // Applies only the keys present; empty passwords mean "keep".
    uint32_t fromJson(JsonObjectConst o) {
        uint32_t ch = 0;
        if (str(o, "wifi_ssid", wifiSsid)) ch |= CH_NET;
        if (secret(o, "wifi_pass", wifiPass)) ch |= CH_NET;
        if (str(o, "hostname", hostname)) ch |= CH_NET;
        if (str(o, "ap_ssid", apSsid)) ch |= CH_NET;
        if (secret(o, "ap_pass", apPass) && apPass.length() >= 8) ch |= CH_NET;
        if (flag(o, "static_ip", staticIp)) ch |= CH_NET;
        if (str(o, "ip", ip)) ch |= CH_NET;
        if (str(o, "gateway", gateway)) ch |= CH_NET;
        if (str(o, "subnet", subnet)) ch |= CH_NET;
        if (str(o, "dns", dns)) ch |= CH_NET;
        if (str(o, "ntp", ntp)) ch |= CH_TIME;
        if (str(o, "tz", tz)) ch |= CH_TIME;
        if (flag(o, "login", login)) ch |= CH_ANY;
        if (str(o, "user", user)) ch |= CH_ANY;
        if (secret(o, "pass", pass)) ch |= CH_NET;     // also the ArduinoOTA password
        if (flag(o, "power", power)) ch |= CH_LIGHT;
        if (o["rotation"].is<int>() && validRotation(o["rotation"].as<int>())) {
            rotation = o["rotation"].as<int>();
            ch |= CH_FLIP;
        } else if (o["flip"].is<bool>()) {                 // old 180-degree flag
            rotation = o["flip"].as<bool>() ? 180 : 0;
            ch |= CH_FLIP;
        }
        if (num(o, "brightness", brightness, 1, 255)) ch |= CH_LIGHT;
        if (flag(o, "auto_bright", autoBright)) ch |= CH_LIGHT;
        if (num(o, "bright_min", brightMin, 1, 100)) ch |= CH_LIGHT;
        if (num(o, "bright_max", brightMax, 1, 100)) ch |= CH_LIGHT;
        if (o["page_seconds"].is<int>())             // old single value: all pages
            for (int i = 0; i < NUM_PAGES; i++) pageTime[i] = constrain(o["page_seconds"].as<int>(), 3, 3600);
        if (o["page_time"].is<JsonArrayConst>()) {
            JsonArrayConst pt = o["page_time"];
            for (int i = 0; i < NUM_PAGES && i < (int)pt.size(); i++)
                if (pt[i].is<int>()) pageTime[i] = constrain(pt[i].as<int>(), 3, 3600);
            ch |= CH_ANY;
        }
        if (flag(o, "auto_rotate", autoRotate)) ch |= CH_ANY;
        if (num(o, "default_page", defaultPage, 0, NUM_PAGES - 1)) ch |= CH_ANY;
        if (num(o, "pages", pages, 1, (1 << NUM_PAGES) - 1)) ch |= CH_ANY;
        if (flag(o, "alarm_bg", alarmBg)) ch |= CH_ANY;
        if (flag(o, "wave", wave)) ch |= CH_ANY;
        if (num(o, "wave_level", waveLevel, 10, 250)) ch |= CH_ANY;
        if (str(o, "alerts_url", alertsUrl)) ch |= CH_ALERTS;
        if (num(o, "alerts_interval", alertsInterval, 60, 3600)) ch |= CH_ALERTS;
        if (secret(o, "alerts_key", alertsKey)) ch |= CH_ALERTS;
        if (str(o, "home_oblast", homeOblast)) ch |= CH_HOME;
        if (str(o, "home_hromada", homeHromada)) ch |= CH_HOME;
        if (flag(o, "map_zoom", mapZoom)) ch |= CH_ANY;
        if (flag(o, "show_hromadas", showHromadas)) ch |= CH_ANY;
        if (flag(o, "webhook_enabled", webhookEnabled)) ch |= CH_WEBHOOK;
        if (o["webhook_url"].is<const char*>()) {
            String u = o["webhook_url"].as<const char*>();
            u.trim();
            bool validUrl = u.length() == 0 ||
                ((u.startsWith("http://") || u.startsWith("https://")) && u.length() <= 200);
            if (validUrl && u != webhookUrl) {
                webhookUrl = u;
                ch |= CH_WEBHOOK;
            }
        }
        if (secret(o, "webhook_secret", webhookSecret)) ch |= CH_WEBHOOK;
        if (flag(o, "ddns_enabled", ddnsEnabled)) ch |= CH_DDNS;
        if (o["ddns_host"].is<const char*>()) {
            String h = o["ddns_host"].as<const char*>();
            h.trim();
            bool ok = h.length() <= 120;
            for (size_t i = 0; ok && i < h.length(); i++) {
                char c = h[i];
                if (!isalnum((unsigned char)c) && c != '.' && c != '-') ok = false;
            }
            if (ok && h != ddnsHost) {
                ddnsHost = h;
                ch |= CH_DDNS;
            }
        }
        if (str(o, "ddns_user", ddnsUser) && ddnsUser.length() <= 120) ch |= CH_DDNS;
        if (num(o, "ddns_interval", ddnsInterval, 5, 1440)) ch |= CH_DDNS;
        if (secret(o, "ddns_pass", ddnsPass)) ch |= CH_DDNS;
        if (o["ddns_pass_clear"].is<bool>() && o["ddns_pass_clear"].as<bool>()) {
            if (ddnsPass.length()) { ddnsPass = ""; ch |= CH_DDNS; }
        }
        if (o["touch_cal"].is<JsonArrayConst>() && o["touch_cal"].as<JsonArrayConst>().size() == 6) {
            JsonArrayConst tc = o["touch_cal"];
            for (int i = 0; i < 6; i++) touchCal[i] = tc[i] | 0.0;
            touchCalValid = true;
            ch |= CH_ANY;
        } else if (o["touch_cal"].isNull()) {
            touchCalValid = false;
            ch |= CH_ANY;
        }
        if (o["tap_zones"].is<JsonArrayConst>()) {
            setTapZones(o["tap_zones"].as<JsonArrayConst>());
            ch |= CH_ANY;
        }
        if (o["home_color"].is<const char*>() && strlen(o["home_color"].as<const char*>()) == 7 &&
            o["home_color"].as<const char*>()[0] == '#' && str(o, "home_color", homeColor)) ch |= CH_ANY;
#ifdef BOARD_CUSTOM
        if (num(o, "display_type", displayType, 0, 2)) ch |= CH_HW;
        if (num(o, "tft_sck", tftSck, 0, 48)) ch |= CH_HW;
        if (num(o, "tft_mosi", tftMosi, 0, 48)) ch |= CH_HW;
        if (num(o, "tft_miso", tftMiso, -1, 48)) ch |= CH_HW;
        if (num(o, "tft_cs", tftCs, 0, 48)) ch |= CH_HW;
        if (num(o, "tft_dc", tftDc, 0, 48)) ch |= CH_HW;
        if (num(o, "tft_rst", tftRst, -1, 48)) ch |= CH_HW;
        if (num(o, "tft_bl", tftBl, -1, 48)) ch |= CH_HW;
        if (num(o, "touch_type", touchType, 0, 1)) ch |= CH_HW;
        if (num(o, "touch_cs", touchCs, 0, 48)) ch |= CH_HW;
        if (num(o, "touch_irq", touchIrq, -1, 48)) ch |= CH_HW;
        if (num(o, "sensor_type", sensorType, 0, 2)) ch |= CH_HW;
        if (num(o, "ldr_pin", ldrPin, -1, 48)) ch |= CH_HW;
        if (num(o, "i2c_sda", i2cSda, 0, 48)) ch |= CH_HW;
        if (num(o, "i2c_scl", i2cScl, 0, 48)) ch |= CH_HW;
#endif
        if (str(o, "outages_url", outagesUrl)) ch |= CH_OUTAGES;
        if (num(o, "outages_interval", outagesInterval, 30, 3600)) ch |= CH_OUTAGES;
        if (secret(o, "outages_key", outagesKey)) ch |= CH_OUTAGES;
        if (o["alerts_key_clear"].is<bool>() && o["alerts_key_clear"].as<bool>()) {
            alertsKey = "";
            ch |= CH_ALERTS;
        }
        if (o["buzzer_pin"].is<int>() && validBuzzerPin(o["buzzer_pin"].as<int>()) &&
            num(o, "buzzer_pin", buzzerPin, -1, 46)) ch |= CH_BUZZER;
        if (num(o, "buzzer_volume", buzzerVolume, 0, 100)) ch |= CH_ANY;
        if (num(o, "alarm_tune", alarmTune, 0, 2)) ch |= CH_ANY;
        if (num(o, "clear_tune", clearTune, 0, 2)) ch |= CH_ANY;
        if (flag(o, "buzz_yellow", buzzYellow)) ch |= CH_ANY;
        if (flag(o, "quiet", quiet)) ch |= CH_ANY;
        if (num(o, "quiet_from", quietFrom, 0, 23)) ch |= CH_ANY;
        if (num(o, "quiet_to", quietTo, 0, 23)) ch |= CH_ANY;
        if (o["weather_url"].is<const char*>()) {
            String url = o["weather_url"].as<const char*>();
            url.trim();
            bool httpUrl = url.startsWith("http://") || url.startsWith("https://");
            if (httpUrl && url.length() <= 120 && url != weatherUrl) {
                weatherUrl = url;
                ch |= CH_WEATHER;
            }
        }
        if (num(o, "weather_point", weatherPoint, 0, 1000000)) ch |= CH_WEATHER;
        if (num(o, "weather_interval", weatherInterval, 5, 180)) ch |= CH_WEATHER;
        if (ch) ch |= CH_ANY;
        return ch;
    }

    // Replaces the zone list from JSON [[x, y, w, h, action], ...]; bad entries are skipped.
    void setTapZones(JsonArrayConst list) {
        tapZoneCount = 0;
        for (JsonArrayConst e : list) {
            if (tapZoneCount >= TAP_ZONE_MAX || e.size() < 5) continue;
            TapZone z = tapZoneClamp({(uint16_t)constrain(e[0] | 0, 0, TAP_PERMILLE),
                                      (uint16_t)constrain(e[1] | 0, 0, TAP_PERMILLE),
                                      (uint16_t)constrain(e[2] | 0, 0, TAP_PERMILLE),
                                      (uint16_t)constrain(e[3] | 0, 0, TAP_PERMILLE),
                                      (uint8_t)constrain(e[4] | 0, 0, TAP_ACTION_COUNT - 1)});
            tapZones[tapZoneCount++] = z;
        }
    }

    void load() {
        Preferences p;
        p.begin("prospector", true);
        String s = p.getString("cfg", "");
        p.end();
        if (!s.length()) return;
        JsonDocument d;
        if (!deserializeJson(d, s)) fromJson(d.as<JsonObjectConst>());
    }

    void save() const {
        JsonDocument d;
        toJson(d.to<JsonObject>(), true);
        String s;
        serializeJson(d, s);
        Preferences p;
        p.begin("prospector", false);
        p.putString("cfg", s);
        p.end();
    }

    // Free GPIOs on the S2 Mini: not the display, I2C, touch, LED, USB (19/20) or strapping 0/45/46
    static bool validBuzzerPin(int p) {
#ifdef BOARD_CYD
        // ESP32: output pins only (34..39 are input-only), not flash/UART/display/touch
        static const int usedCyd[] = {0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 21, 25, 32, 33};
        if (p == -1) return true;
        if (p < 0 || p > 33) return false;
        for (int u : usedCyd) if (p == u) return false;
        return true;
#endif
        static const int used[] = {0, 8, 9, 10, 15, 19, 20, 33, 34, 35, 36, 38, 39, 45, 46};
        if (p == -1) return true;
        if (p < 1 || p > 44 || (p >= 22 && p <= 32)) return false;   // 22..32: not on the module
        for (int u : used) if (p == u) return false;
        return true;
    }

    // "#rrggbb" -> RGB565
    uint16_t homeColor565() const {
        uint32_t v = strtoul(homeColor.c_str() + 1, nullptr, 16);
        return ((v >> 8) & 0xF800) | ((v >> 5) & 0x07E0) | ((v >> 3) & 0x001F);
    }

    static void erase() {
        Preferences p;
        p.begin("prospector", false);
        p.clear();
        p.end();
    }

private:
    static bool str(JsonObjectConst o, const char* k, String& v) {
        if (!o[k].is<const char*>()) return false;
        String n = o[k].as<const char*>();
        n.trim();
        if (n == v) return false;
        v = n;
        return true;
    }
    static bool secret(JsonObjectConst o, const char* k, String& v) {
        if (!o[k].is<const char*>() || !strlen(o[k].as<const char*>())) return false;
        return str(o, k, v);
    }
    static bool flag(JsonObjectConst o, const char* k, bool& v) {
        if (!o[k].is<bool>() || o[k].as<bool>() == v) return false;
        v = o[k].as<bool>();
        return true;
    }
    static bool fnum(JsonObjectConst o, const char* k, float& v, float lo, float hi) {
        if (!o[k].is<float>()) return false;
        float n = constrain(o[k].as<float>(), lo, hi);
        if (n == v) return false;
        v = n;
        return true;
    }
    static bool num(JsonObjectConst o, const char* k, int& v, int lo, int hi) {
        if (!o[k].is<int>()) return false;
        int n = constrain(o[k].as<int>(), lo, hi);
        if (n == v) return false;
        v = n;
        return true;
    }
};
