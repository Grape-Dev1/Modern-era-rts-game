#!/usr/bin/env python3
"""Builds a real-world map's heightmap (.rtsmap) from public elevation data.

    python tools/terrain/import_heightmap.py --lat 50.67 --lon 9.77 --size 2560 --cells 640 \
        --out assets/maps/fulda_gap.rtsmap --preview fulda_gap.png

Elevation comes from the AWS Terrain Tiles open dataset ("terrarium" PNG tiles, mostly SRTM at
about 30 m). Attribution is required; see assets/maps/ATTRIBUTION.md.

The square map is centred on --lat/--lon, --size metres on a side, split into --cells x --cells
cells; heights are sampled at the (cells+1)^2 cell corners with bilinear filtering, then shifted
so the lowest point sits --floor metres above sea level (so valleys are not flooded).

File format (little-endian): "RTSM", u32 version=1, u32 width, u32 height (cells),
i32 cell size in millimetres, then (width+1)*(height+1) i32 heights in millimetres, row by row
(north to south becomes y = 0 upwards: row 0 is the southern edge).
"""
import argparse
import io
import math
import os
import struct
import sys
import urllib.request

from PIL import Image

TILE_URL = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"


def tile_xy(lat, lon, z):
    n = 2 ** z
    x = (lon + 180.0) / 360.0 * n
    lat_r = math.radians(lat)
    y = (1.0 - math.asinh(math.tan(lat_r)) / math.pi) / 2.0 * n
    return x, y  # fractional tile coordinates


class Tiles:
    def __init__(self, z, cache):
        self.z = z
        self.cache = cache
        self.mem = {}

    def tile(self, tx, ty):
        key = (tx, ty)
        if key in self.mem:
            return self.mem[key]
        path = os.path.join(self.cache, f"{self.z}_{tx}_{ty}.png")
        if not os.path.exists(path):
            url = TILE_URL.format(z=self.z, x=tx, y=ty)
            with urllib.request.urlopen(url, timeout=60) as r:
                data = r.read()
            os.makedirs(self.cache, exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
        img = Image.open(path).convert("RGB")
        px = img.load()
        heights = [[0.0] * 256 for _ in range(256)]
        for y in range(256):
            row = heights[y]
            for x in range(256):
                r, g, b = px[x, y]
                row[x] = r * 256.0 + g + b / 256.0 - 32768.0
        self.mem[key] = heights
        return heights

    def height(self, fx, fy):
        """Height at fractional global pixel coordinates (bilinear)."""
        x0, y0 = math.floor(fx), math.floor(fy)
        tx_, ty_ = fx - x0, fy - y0

        def at(px, py):
            t = self.tile(px // 256, py // 256)
            return t[py % 256][px % 256]

        h00, h10 = at(x0, y0), at(x0 + 1, y0)
        h01, h11 = at(x0, y0 + 1), at(x0 + 1, y0 + 1)
        top = h00 + (h10 - h00) * tx_
        bot = h01 + (h11 - h01) * tx_
        return top + (bot - top) * ty_


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lat", type=float, required=True)
    ap.add_argument("--lon", type=float, required=True)
    ap.add_argument("--size", type=float, default=2560.0, help="map side in metres")
    ap.add_argument("--cells", type=int, default=640, help="cells per side")
    ap.add_argument("--zoom", type=int, default=13, help="tile zoom (13 is about 19 m per pixel at 50 N)")
    ap.add_argument("--floor", type=float, default=3.0, help="height of the lowest point, metres")
    ap.add_argument("--vertical", type=float, default=1.0, help="vertical exaggeration")
    ap.add_argument("--smooth", type=int, default=1, help="3x3 box-blur passes against tile noise")
    ap.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "rts-terrain"))
    ap.add_argument("--out", required=True)
    ap.add_argument("--preview", help="also write a shaded PNG preview")
    a = ap.parse_args()

    tiles = Tiles(a.zoom, a.cache)
    n = a.cells
    # Metres per degree around the centre (good enough over a few kilometres).
    m_per_deg_lat = 111_320.0
    m_per_deg_lon = 111_320.0 * math.cos(math.radians(a.lat))
    grid = []
    for vy in range(n + 1):  # vy = 0 is the southern edge
        north = (vy / n - 0.5) * a.size
        lat = a.lat + north / m_per_deg_lat
        row = []
        for vx in range(n + 1):
            east = (vx / n - 0.5) * a.size
            lon = a.lon + east / m_per_deg_lon
            fx, fy = tile_xy(lat, lon, a.zoom)
            row.append(tiles.height(fx * 256.0 - 0.5, fy * 256.0 - 0.5))
        grid.append(row)
        if vy % 64 == 0:
            print(f"  row {vy}/{n}", file=sys.stderr)

    for _ in range(a.smooth):
        new = [r[:] for r in grid]
        for y in range(n + 1):
            for x in range(n + 1):
                s, c = 0.0, 0
                for dy in (-1, 0, 1):
                    for dx in (-1, 0, 1):
                        yy, xx = y + dy, x + dx
                        if 0 <= yy <= n and 0 <= xx <= n:
                            s += grid[yy][xx]
                            c += 1
                new[y][x] = s / c
        grid = new

    lo = min(min(r) for r in grid)
    hi = max(max(r) for r in grid)
    out = [[(h - lo) * a.vertical + a.floor for h in r] for r in grid]
    print(f"elevation {lo:.0f} to {hi:.0f} m, relief {hi - lo:.0f} m", file=sys.stderr)

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "wb") as f:
        f.write(b"RTSM")
        f.write(struct.pack("<IIIi", 1, n, n, int(round(a.size / n * 1000))))
        for r in out:
            f.write(struct.pack(f"<{n + 1}i", *[int(round(h * 1000)) for h in r]))
    print(f"wrote {a.out} ({os.path.getsize(a.out)} bytes)", file=sys.stderr)

    if a.preview:
        img = Image.new("RGB", (n + 1, n + 1))
        px = img.load()
        top = max(max(r) for r in out)
        for y in range(n + 1):
            for x in range(n + 1):
                h = out[y][x]
                dzx = out[y][min(x + 1, n)] - out[y][max(x - 1, 0)]
                dzy = out[min(y + 1, n)][x] - out[max(y - 1, 0)][x]
                shade = max(0.0, min(1.0, 0.6 - (dzx - dzy) * 0.08))
                t = h / top
                base = (int(60 + 120 * t), int(110 + 80 * t), int(50 + 60 * t))
                px[x, n - y] = tuple(int(c * (0.5 + shade)) for c in base)
        img.save(a.preview)


if __name__ == "__main__":
    main()
