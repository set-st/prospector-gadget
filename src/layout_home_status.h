// Status of the home region on the overview map, drawn in the empty area below the western tip.
#pragma once
void drawHomeRegionStatus(int mapX0, int mapY0) {
    if (alerts.home < 0) return;
    static const char* LV[] = {"Спокій", "Загроза", "Тривога"};
    static const uint16_t LC[] = {C_GREEN, C_YELLOW, C_RED};
    uint8_t lv = alerts.homeOblastLevel();
    String name = AlertsData::oblastName(MAP_UA_HROMADA[alerts.home].oblast);
    name.replace(" обл.", "");
    const int x = mapX0 + 2, maxW = 78;
    const int y1 = mapY0 + 118, y2 = mapY0 + 136, y3 = mapY0 + 154;
    canvas->fillRect(x, mapY0 + 103, maxW + 2, 57, C_BLACK);
    while (name.length() > 1 && aaWidth(roboto_14, name.c_str()) > maxW) name.remove(name.length() - 1);
    text("Домашній", x, y1, roboto_14, C_GRAY);
    text(name, x, y2, roboto_14, C_WHITE);
    canvas->fillCircle(x + 4, y3 - 4, 4, LC[lv]);
    text(LV[lv], x + 12, y3, roboto_14, LC[lv]);
}
