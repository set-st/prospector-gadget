#!/usr/bin/env python3
"""Rasterize Ukraine's hromadas (communities) into a map for the 280x240 display.

Usage:  python3 tools/genmap.py [alerts.json]   -> include/map_ua.h + tools/map_preview.png
        (optional alerts.json = saved API response, coloured into the preview)

Data: OCHA COD-AB Ukraine (HDX "cod-ab-ukr", CC BY-IGO), ukr_admin3.geojson.
      Downloaded automatically into tools/data/cache/ if missing.

Map encoding (RLE, 3 bytes per run: value lo, value hi, run length 1..255):
  value bits 0..11  hromada index + 1 (0 = outside Ukraine)
  bit 14            raion border pixel
  bit 15            oblast border / country outline pixel
"""
import io
import json
import math
import sys
import urllib.request
import zipfile
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / "tools/data/cache"
SRC = CACHE / "ukr_admin3.geojson"
URL = ("https://data.humdata.org/dataset/d23f529f-31e4-4021-a65b-13987e5cfb42/resource/"
       "e65466f4-bdc6-4b11-b62f-23458aacf3c3/download/ukr_admin_boundaries.geojson.zip")
MAP_W, MAP_H = 252, 172
SS = 4
ZOOM = 5                       # detail of the zoomed home view (x the base scale)

OBLAST_ISO = {
    "Вінницька": "UA-05", "Волинська": "UA-07", "Луганська": "UA-09",
    "Дніпропетровська": "UA-12", "Донецька": "UA-14", "Житомирська": "UA-18",
    "Закарпатська": "UA-21", "Запорізька": "UA-23", "Івано-Франківська": "UA-26",
    "Київ": "UA-30", "Київська": "UA-32", "Кіровоградська": "UA-35",
    "Севастополь": "UA-40", "Автономна Республіка Крим": "UA-43", "Львівська": "UA-46",
    "Миколаївська": "UA-48", "Одеська": "UA-51", "Полтавська": "UA-53",
    "Рівненська": "UA-56", "Сумська": "UA-59", "Тернопільська": "UA-61",
    "Харківська": "UA-63", "Херсонська": "UA-65", "Хмельницька": "UA-68",
    "Черкаська": "UA-71", "Чернігівська": "UA-74", "Чернівецька": "UA-77",
}
# Old raion names the alert feed may still use -> current name
RAION_ALIASES = {
    ("UA-63", "Красноградський"): "Берестинський",
    ("UA-12", "Новомосковський"): "Самарівський",
}


def norm(s):
    return s.replace("’", "").replace("'", "").replace("ʼ", "").strip()


def zone_key(rtype, name):
    """API zone -> ('R'|'H', normalized name). Same rules as the firmware."""
    n = norm(name)
    if rtype == "District":
        return "R", n.removesuffix(" район")
    if " та " in n:
        n = n.split(" та ", 1)[1]
    return "H", n.removesuffix(" територіальна громада")


def load():
    if not SRC.exists():
        CACHE.mkdir(parents=True, exist_ok=True)
        print("downloading COD-AB ...")
        data = urllib.request.urlopen(URL, timeout=600).read()
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            SRC.write_bytes(z.read("ukr_admin3.geojson"))
    return json.loads(SRC.read_text())["features"]


def cstr(s):
    out = '"'
    for c in s:
        if ord(c) < 128 and c not in '"\\':
            out += c
        else:
            out += "".join(f"\\x{b:02x}" for b in c.encode()) + '""'
    return out + '"'


def main():
    feats = load()
    oblasts = sorted(set(OBLAST_ISO.values()))
    raions = []                    # (oblast_idx, name)
    rindex = {}
    hrom = []                      # (oblast_idx, raion_idx, name)
    for f in feats:
        p = f["properties"]
        o = oblasts.index(OBLAST_ISO[p["adm1_name1"]])
        rk = (o, norm(p["adm2_name1"]))
        if rk not in rindex:
            rindex[rk] = len(raions)
            raions.append(rk)
        hrom.append((o, rindex[rk], norm(p["adm3_name1"])))
    # lookup rows: (oblast, name, raion index); aliases point at the renamed raion
    raion_rows = [(o, n, rindex[(o, n)]) for o, n in raions]
    for (iso, old), new in RAION_ALIASES.items():
        o = oblasts.index(iso)
        if (o, new) in rindex:
            raion_rows.append((o, old, rindex[(o, new)]))

    def polys(f):
        g = f["geometry"]
        return g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]

    lon0 = lat0 = 1e9
    lon1 = lat1 = -1e9
    for f in feats:
        for poly in polys(f):
            for x, y in poly[0]:
                lon0, lon1 = min(lon0, x), max(lon1, x)
                lat0, lat1 = min(lat0, y), max(lat1, y)
    k = math.cos(math.radians((lat0 + lat1) / 2))
    scale = min((MAP_W - 1) / ((lon1 - lon0) * k), (MAP_H - 1) / (lat1 - lat0))

    def ob(v): return hrom[v - 1][0] if v else -1
    def rn(v): return hrom[v - 1][1] if v else -1

    def raster(z, ss, hromada_borders):
        """Whole country at z x the base scale -> (w, h, values with border flags)."""
        sc = scale * z
        w = round((lon1 - lon0) * k * sc) + 1
        h = round((lat1 - lat0) * sc) + 1

        def xy(p, s):
            return ((p[0] - lon0) * k * sc * s, (lat1 - p[1]) * sc * s)

        img = Image.new("I", (w * ss, h * ss), 0)
        d = ImageDraw.Draw(img)
        for i, f in enumerate(feats):
            for poly in polys(f):
                d.polygon([xy(p, ss) for p in poly[0]], fill=i + 1)
        if ss > 1:
            img = img.resize((w, h), Image.NEAREST)
        px = img.load()
        grid = [[px[x, y] for x in range(w)] for y in range(h)]

        # hromadas smaller than a pixel: give them their centroid pixel
        present = {v for row in grid for v in row}
        for i, f in enumerate(feats):
            if i + 1 in present:
                continue
            ring = max((poly[0] for poly in polys(f)), key=len)
            cx = sum(p[0] for p in ring) / len(ring)
            cy = sum(p[1] for p in ring) / len(ring)
            x, y = (int(v) for v in xy((cx, cy), 1))
            if 0 <= x < w and 0 <= y < h and grid[y][x]:
                grid[y][x] = i + 1

        vals = []
        for y in range(h):
            row = grid[y]
            below = grid[y + 1] if y + 1 < h else None
            above = grid[y - 1] if y else None
            for x in range(w):
                v = row[x]
                if not v:
                    vals.append(0)
                    continue
                flags = 0
                for n, fwd in ((row[x + 1] if x + 1 < w else 0, True), (row[x - 1] if x else 0, False),
                               (below[x] if below else 0, True), (above[x] if above else 0, False)):
                    if n == 0 or (fwd and ob(n) != ob(v)):
                        flags |= 0x8000
                    elif fwd and rn(n) != rn(v):
                        flags |= 0x4000
                    elif fwd and hromada_borders and n != v:
                        flags |= 0x2000
                vals.append(v | flags)
        return w, h, vals

    def encode(vals, w, h, split_rows):
        """RLE triples (lo, hi, count<=255); split_rows -> runs never cross a row, plus row offsets."""
        rle, rows = bytearray(), []
        for y in range(h) if split_rows else [None]:
            seg = vals[y * w:(y + 1) * w] if split_rows else vals
            rows.append(len(rle) // 3)
            i = 0
            while i < len(seg):
                j = i
                while j < len(seg) and seg[j] == seg[i] and j - i < 255:
                    j += 1
                rle += bytes((seg[i] & 0xFF, seg[i] >> 8, j - i))
                i = j
        return rle, rows

    w, h, vals = raster(1, SS, False)
    rle, _ = encode(vals, w, h, False)

    # detailed map for the zoomed home view: ZOOM x the scale, hromada borders, row index
    zw, zh, zvals = raster(ZOOM, 1, True)
    zrle, zrows = encode(zvals, zw, zh, True)
    Z = ["// Generated by tools/genmap.py - do not edit. Detailed map for the zoomed view.",
         "#pragma once", "#include <Arduino.h>", "",
         f"#define MAP_Z_SCALE {ZOOM}      // pixels per pixel of map_ua.h",
         f"#define MAP_Z_W {zw}", f"#define MAP_Z_H {zh}", f"#define MAP_Z_RLE_LEN {len(zrle)}",
         "// value = hromada index + 1 | 0x8000 oblast border | 0x4000 raion border | 0x2000 hromada border",
         "// MAP_Z_ROW[y] = index of the first (lo, hi, count) triple of row y; runs never cross rows",
         "static const uint32_t MAP_Z_ROW[MAP_Z_H] PROGMEM = {"]
    for i in range(0, len(zrows), 16):
        Z.append("  " + ",".join(str(r) for r in zrows[i:i + 16]) + ",")
    Z.append("};")
    Z.append("static const uint8_t MAP_Z_RLE[MAP_Z_RLE_LEN] PROGMEM = {")
    for i in range(0, len(zrle), 36):
        Z.append("  " + ",".join(str(b) for b in zrle[i:i + 36]) + ",")
    Z.append("};")
    (ROOT / "include/map_zoom.h").write_text("\n".join(Z) + "\n")
    print(f"include/map_zoom.h: {zw}x{zh}, RLE {len(zrle)} bytes + rows {4 * len(zrows)} bytes")

    L = ["// Generated by tools/genmap.py - do not edit.",
         "// Boundaries: OCHA COD-AB Ukraine (data.humdata.org/dataset/cod-ab-ukr), CC BY-IGO",
         "#pragma once", "#include <Arduino.h>", "",
         f"#define MAP_UA_W {w}", f"#define MAP_UA_H {h}",
         f"#define MAP_UA_OBLASTS {len(oblasts)}", f"#define MAP_UA_RAION_ROWS {len(raion_rows)}",
         f"#define MAP_UA_HROMADAS {len(hrom)}", f"#define MAP_UA_RLE_LEN {len(rle)}",
         "// pixel (x, y) centre -> lon = LON0 + (x + 0.5) / PX_LON, lat = LAT1 - (y + 0.5) / PX_LAT",
         f"#define MAP_UA_LON0 {lon0:.6f}f", f"#define MAP_UA_LAT1 {lat1:.6f}f",
         f"#define MAP_UA_PX_LON {k * scale:.6f}f", f"#define MAP_UA_PX_LAT {scale:.6f}f",
         "struct MapRaion { uint8_t oblast; uint8_t raion; const char* name; };",
         "struct MapHromada { uint8_t oblast; uint8_t raion; const char* name; };",
         "static const char* const MAP_UA_OBLAST_CODES[MAP_UA_OBLASTS] = {"
         + ", ".join(f'"{c}"' for c in oblasts) + "};",
         "static const MapRaion MAP_UA_RAION[MAP_UA_RAION_ROWS] = {"]
    L += [f"  {{{o},{r},{cstr(n)}}}," for o, n, r in raion_rows]
    L.append("};")
    L.append("static const MapHromada MAP_UA_HROMADA[MAP_UA_HROMADAS] = {")
    L += [f"  {{{o},{r},{cstr(n)}}}," for o, r, n in hrom]
    L.append("};")
    L.append("static const uint8_t MAP_UA_RLE[MAP_UA_RLE_LEN] PROGMEM = {")
    for i in range(0, len(rle), 36):
        L.append("  " + ",".join(str(b) for b in rle[i:i + 36]) + ",")
    L.append("};")
    (ROOT / "include/map_ua.h").write_text("\n".join(L) + "\n")

    # ---- preview, optionally coloured with a saved API response ----
    level = [0] * len(hrom)
    missing = []
    if len(sys.argv) > 1:
        api = json.loads(Path(sys.argv[1]).read_text())
        for iso, reg in api["regions"].items():
            if iso not in oblasts:
                continue
            o = oblasts.index(iso)
            lv = {"red": 2, "yellow": 1}.get(reg.get("alert_level"), 0)
            parts = reg.get("partial") or []
            if reg.get("alert") or (lv and not parts):
                for hi, hh in enumerate(hrom):
                    if hh[0] == o:
                        level[hi] = max(level[hi], lv or 2)
            for p in parts:
                plv = {"red": 2, "yellow": 1}.get(p.get("alert_level"), 0)
                t, n = zone_key(p["region_type"], p["name"])
                hit = False
                if t == "R":
                    rids = {r for ro, rname, r in raion_rows if ro == o and rname == n}
                    for hi, hh in enumerate(hrom):
                        if hh[1] in rids:
                            level[hi] = max(level[hi], plv)
                            hit = True
                else:
                    for hi, hh in enumerate(hrom):
                        if hh[0] == o and hh[2] == n:
                            level[hi] = max(level[hi], plv)
                            hit = True
                if not hit:
                    missing.append(f"{iso} {p['region_type']} {p['name']}")
    col = {0: (0, 150, 0), 1: (255, 200, 0), 2: (230, 0, 0)}
    nodata = {oblasts.index("UA-40"), oblasts.index("UA-43")}
    prev = Image.new("RGB", (w, h), (0, 0, 0))
    pp = prev.load()
    for y in range(h):
        for x in range(w):
            v = vals[y * w + x]
            if not v:
                continue
            hi = (v & 0xFFF) - 1
            c = (75, 75, 75) if hrom[hi][0] in nodata else col[level[hi]]
            if v & 0x8000:
                c = (25, 25, 25)
            elif v & 0x4000:
                c = tuple(int(a * 0.7) for a in c)
            pp[x, y] = c
    prev.resize((w * 3, h * 3), Image.NEAREST).save(ROOT / "tools/map_preview.png")
    print(f"include/map_ua.h: {w}x{h}, {len(hrom)} hromadas, {len(raions)} raions, "
          f"RLE {len(rle)} bytes; preview tools/map_preview.png")
    for m in missing:
        print("  not matched:", m)


if __name__ == "__main__":
    main()
