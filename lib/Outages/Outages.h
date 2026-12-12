// Outages.h - power outage schedule from the airmon aggregator.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "log.h"

class OutagesData {
public:
    static const int MAX_SLOTS = 48;
    uint8_t status[MAX_SLOTS] = {};   // 0 unknown, 1 power, 2 outage
    String label[MAX_SLOTS];          // "HH:MM" from the API
    int slotCount = 0;
    int slotMinutes = 60;
    float outageHours = 0;
    String region, group, date;
    String nextStart, nextEnd;
    bool nextActive = false;
    bool valid = false;
    unsigned long updatedAt = 0;
    time_t updatedEpoch = 0;
    int lastHttpCode = 0;
    unsigned long retryAfter = 0;
    const char* retryHdr[1] = {"Retry-After"};

    void toJson(JsonObject o) const {
        o["valid"] = valid;
        o["age"] = valid ? (long)((millis() - updatedAt) / 1000) : -1;
        o["http"] = lastHttpCode;
        o["region"] = region;
        o["group"] = group;
        o["date"] = date;
        o["slot_minutes"] = slotMinutes;
        o["outage_hours"] = outageHours;
        o["next_start"] = nextStart;
        o["next_end"] = nextEnd;
        o["next_active"] = nextActive;
        o["updated_epoch"] = (long)updatedEpoch;
        JsonArray slots = o["slots"].to<JsonArray>();
        JsonArray labels = o["labels"].to<JsonArray>();
        for (int i = 0; i < slotCount; i++) {
            slots.add((int)status[i]);
            labels.add(label[i]);
        }
    }

    bool fetch(const char* url, const char* apiKey = "") {
        WiFiClientSecure tls;
        tls.setInsecure();
        tls.setTimeout(15);
        WiFiClient plain;
        bool https = !strncmp(url, "https:", 6);
        HTTPClient http;
        http.useHTTP10(true);
        http.setTimeout(15000);
        if (!(https ? http.begin(tls, url) : http.begin(plain, url))) {
            lastHttpCode = -1;
            return false;
        }
        if (apiKey && *apiKey) http.addHeader("X-Api-Key", apiKey);
        http.collectHeaders(retryHdr, 1);
        lastHttpCode = http.GET();
        retryAfter = lastHttpCode == 429 ? (unsigned long)atol(http.header("Retry-After").c_str()) : 0;
        if (lastHttpCode != HTTP_CODE_OK) {
            http.end();
            return false;
        }

        JsonDocument filter;
        filter["region"] = true;
        filter["group"] = true;
        filter["date"] = true;
        filter["slot_minutes"] = true;
        filter["outage_hours"] = true;
        filter["slots"][0]["status"] = true;
        filter["slots"][0]["from"] = true;
        filter["next"]["start"] = true;
        filter["next"]["end"] = true;
        filter["next"]["active"] = true;

        JsonDocument doc;
        DeserializationError err = deserializeJson(
            doc, http.getStream(), DeserializationOption::Filter(filter));
        http.end();
        if (err) {
            logf("[Outages] JSON error: %s\n", err.c_str());
            return false;
        }

        region = doc["region"] | "";
        group = doc["group"] | "";
        date = doc["date"] | "";
        slotMinutes = doc["slot_minutes"] | 60;
        outageHours = doc["outage_hours"] | 0.0f;
        slotCount = 0;
        JsonArray slots = doc["slots"];
        for (JsonObject slot : slots) {
            if (slotCount >= MAX_SLOTS) break;
            const char* statusText = slot["status"] | "";
            if (!strcmp(statusText, "no") || !strcmp(statusText, "first") ||
                !strcmp(statusText, "second") || !strcmp(statusText, "maybe")) {
                status[slotCount] = 2;
            } else if (!strcmp(statusText, "yes")) {
                status[slotCount] = 1;
            } else {
                status[slotCount] = 0;
            }
            String from = slot["from"] | "";
            label[slotCount] = from.length() >= 16 ? from.substring(11, 16) : from;
            slotCount++;
        }
        if (!slotCount) return false;

        nextStart = doc["next"]["start"] | "";
        nextEnd = doc["next"]["end"] | "";
        if (nextStart.length() >= 16) nextStart = nextStart.substring(11, 16);
        if (nextEnd.length() >= 16) nextEnd = nextEnd.substring(11, 16);
        nextActive = doc["next"]["active"] | false;
        updatedAt = millis();
        time_t now = time(nullptr);
        updatedEpoch = now > 1700000000 ? now : 0;
        valid = true;
        logf("[Outages] %s %s: %d slots, %.1f h, next %s-%s\n", region.c_str(),
             group.c_str(), slotCount, outageHours, nextStart.c_str(), nextEnd.c_str());
        return true;
    }
};
