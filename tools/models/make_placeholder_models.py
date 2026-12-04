#!/usr/bin/env python3
"""Builds simple placeholder unit models as .glb files.

These are stand-ins so the game shows proper tank / IFV / soldier silhouettes with real PBR
materials while the final models are made in Blender. They follow the art style guide:
real size in metres, +Y up, facing +Z, origin on the ground at the centre, moving parts as
named nodes (hull, turret, barrel), a `muzzle` empty, and a `team_paint` material that the
engine tints with the player's colour.

Usage:  python3 tools/models/make_placeholder_models.py [output_dir]
Default output_dir is assets/models/varkov next to this repository's root.
Only the Python standard library is needed.
"""

import json
import math
import os
import struct
import sys
import zlib

UV_METRES = 2.5  # one texture repeat every 2.5 m


# ----------------------------------------------------------------------------- textures

def png_bytes(width, height, rgb_rows):
    raw = b"".join(b"\x00" + bytes(row) for row in rgb_rows)

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def tileable_noise(x, y, size, seed):
    # Sum of sine waves with whole-number periods, so the pattern tiles seamlessly.
    v = 0.0
    waves = [(1, 2, 0.9), (2, 1, 0.7), (3, 2, 0.45), (2, 5, 0.3), (5, 3, 0.25), (7, 6, 0.12)]
    for i, (fx, fy, amp) in enumerate(waves):
        ph = seed * 1.7 + i * 2.3
        v += amp * math.sin(2 * math.pi * (fx * x + fy * y) / size + ph)
        v += amp * 0.6 * math.sin(2 * math.pi * (fy * x - fx * y) / size + ph * 1.3)
    return v


def camo_texture(size=256):
    olive, brown, dark = (88, 94, 58), (84, 66, 44), (34, 34, 28)
    rows = []
    for y in range(size):
        row = []
        for x in range(size):
            a = tileable_noise(x, y, size, 1)
            b = tileable_noise(x, y, size, 7)
            c = olive
            if a > 0.9:
                c = brown
            if b > 1.2:
                c = dark
            # Fine grain so large flat areas are not perfectly uniform.
            g = ((x * 73856093 ^ y * 19349663) % 17) - 8
            row += [max(0, min(255, ch + g)) for ch in c]
        rows.append(row)
    return png_bytes(size, size, rows)


def panel_normal_texture(size=256, panel=64):
    # Shallow grooves between armour panels, encoded as a tangent-space normal map.
    def height(x, y):
        dx = min(x % panel, panel - x % panel)
        dy = min(y % panel, panel - y % panel)
        d = min(dx, dy)
        return -1.0 if d < 2 else 0.0

    rows = []
    for y in range(size):
        row = []
        for x in range(size):
            hx = height((x + 1) % size, y) - height((x - 1) % size, y)
            hy = height(x, (y + 1) % size) - height(x, (y - 1) % size)
            n = (-hx * 0.5, -hy * 0.5, 1.0)
            ln = math.sqrt(n[0] ** 2 + n[1] ** 2 + n[2] ** 2)
            row += [int((c / ln * 0.5 + 0.5) * 255 + 0.5) for c in n]
        rows.append(row)
    return png_bytes(size, size, rows)


# ----------------------------------------------------------------------------- geometry

class Geometry:
    def __init__(self):
        self.pos, self.nrm, self.uv, self.idx = [], [], [], []

    def quad(self, a, b, c, d):
        # a b c d counter-clockwise when seen from outside.
        e1 = [b[i] - a[i] for i in range(3)]
        e2 = [d[i] - a[i] for i in range(3)]
        n = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
        ln = math.sqrt(sum(c * c for c in n)) or 1.0
        n = [c / ln for c in n]
        axis = max(range(3), key=lambda i: abs(n[i]))
        u_axis, v_axis = [(2, 1), (0, 2), (0, 1)][axis]
        base = len(self.pos)
        for p in (a, b, c, d):
            self.pos.append(list(p))
            self.nrm.append(n)
            self.uv.append([p[u_axis] / UV_METRES, p[v_axis] / UV_METRES])
        self.idx += [base, base + 1, base + 2, base, base + 2, base + 3]

    def hexa(self, bottom, top):
        """bottom/top: 4 corners each, ordered (-x,-z), (+x,-z), (+x,+z), (-x,+z)."""
        b0, b1, b2, b3 = bottom
        t0, t1, t2, t3 = top
        self.quad(t0, t3, t2, t1)  # top (+y)
        self.quad(b0, b1, b2, b3)  # bottom (-y)
        self.quad(b3, b2, t2, t3)  # front (+z)
        self.quad(b1, b0, t0, t1)  # back (-z)
        self.quad(b2, b1, t1, t2)  # right (+x)
        self.quad(b0, b3, t3, t0)  # left (-x)

    def box(self, x0, x1, y0, y1, z0, z1):
        self.hexa([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
                  [(x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)])

    def tapered(self, xb, zb0, zb1, xt, zt0, zt1, y0, y1, zshift=0.0):
        """Box whose top is narrower than its bottom (turrets, sloped hulls)."""
        self.hexa([(-xb, y0, zb0), (xb, y0, zb0), (xb, y0, zb1), (-xb, y0, zb1)],
                  [(-xt, y1, zt0 + zshift), (xt, y1, zt0 + zshift), (xt, y1, zt1 + zshift), (-xt, y1, zt1 + zshift)])

    def cylinder(self, centre, axis, radius, length, segments=12):
        """Cylinder starting at `centre` and extending `length` along +axis ('x', 'y' or 'z')."""
        ai = "xyz".index(axis)
        u, v = [i for i in range(3) if i != ai]

        def point(angle, t):
            p = list(centre)
            p[ai] += t
            p[u] += radius * math.cos(angle)
            p[v] += radius * math.sin(angle)
            return p

        for s in range(segments):
            a0 = 2 * math.pi * s / segments
            a1 = 2 * math.pi * (s + 1) / segments
            base = len(self.pos)
            for ang, t in ((a0, 0), (a1, 0), (a1, length), (a0, length)):
                p = point(ang, t)
                n = [0.0, 0.0, 0.0]
                n[u], n[v] = math.cos(ang), math.sin(ang)
                self.pos.append(p)
                self.nrm.append(n)
                self.uv.append([ang * radius / UV_METRES, t / UV_METRES])
            self.idx += [base, base + 1, base + 2, base, base + 2, base + 3]
        for t, sign in ((0, -1), (length, 1)):
            base = len(self.pos)
            c = list(centre)
            c[ai] += t
            n = [0.0, 0.0, 0.0]
            n[ai] = float(sign)
            self.pos.append(c)
            self.nrm.append(n)
            self.uv.append([0, 0])
            for s in range(segments):
                p = point(2 * math.pi * s / segments, t)
                self.pos.append(p)
                self.nrm.append(n)
                self.uv.append([0, 0])
            for s in range(segments):
                self.idx += [base, base + 1 + s, base + 1 + (s + 1) % segments]
        # Winding of cylinder faces depends on the axis; the engine draws both sides, which is fine for stand-ins.


# ----------------------------------------------------------------------------- glTF writer

MATERIALS = {
    "camo": {"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 0.75},
             "normalTexture": {"index": 1, "scale": 1.0}},
    "team_paint": {"pbrMetallicRoughness": {"baseColorFactor": [0.85, 0.85, 0.85, 1], "metallicFactor": 0.0, "roughnessFactor": 0.5}},
    "rubber_tracks": {"pbrMetallicRoughness": {"baseColorFactor": [0.05, 0.05, 0.045, 1], "metallicFactor": 0.0, "roughnessFactor": 0.95}},
    "gun_metal": {"pbrMetallicRoughness": {"baseColorFactor": [0.12, 0.13, 0.12, 1], "metallicFactor": 0.6, "roughnessFactor": 0.6}},
    "uniform": {"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "baseColorFactor": [1.1, 1.1, 1.0, 1],
                                         "metallicFactor": 0.0, "roughnessFactor": 0.95}},
    "skin": {"pbrMetallicRoughness": {"baseColorFactor": [0.55, 0.40, 0.31, 1], "metallicFactor": 0.0, "roughnessFactor": 0.7}},
}


class GlbWriter:
    def __init__(self):
        self.bin = bytearray()
        self.views, self.accessors, self.meshes, self.nodes = [], [], [], []
        self.material_names = list(MATERIALS)

    def _view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        view = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            view["target"] = target
        self.bin += data
        self.views.append(view)
        return len(self.views) - 1

    def _accessor(self, values, comps, kind, target, ctype=5126, minmax=False):
        flat = [c for v in values for c in v] if comps > 1 else values
        fmt = "<%d%s" % (len(flat), "f" if ctype == 5126 else "I")
        acc = {"bufferView": self._view(struct.pack(fmt, *flat), target), "componentType": ctype,
               "count": len(values), "type": kind}
        if minmax:
            acc["min"] = [min(v[i] for v in values) for i in range(comps)]
            acc["max"] = [max(v[i] for v in values) for i in range(comps)]
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def mesh(self, parts):
        prims = []
        for mat, g in parts.items():
            if not g.idx:
                continue
            prims.append({
                "attributes": {
                    "POSITION": self._accessor(g.pos, 3, "VEC3", 34962, minmax=True),
                    "NORMAL": self._accessor(g.nrm, 3, "VEC3", 34962),
                    "TEXCOORD_0": self._accessor(g.uv, 2, "VEC2", 34962),
                },
                "indices": self._accessor(g.idx, 1, "SCALAR", 34963, ctype=5125),
                "material": self.material_names.index(mat),
            })
        self.meshes.append({"primitives": prims})
        return len(self.meshes) - 1

    def node(self, name, translation=(0, 0, 0), parts=None, children=()):
        n = {"name": name}
        if any(translation):
            n["translation"] = list(translation)
        if parts:
            n["mesh"] = self.mesh(parts)
        if children:
            n["children"] = list(children)
        self.nodes.append(n)
        return len(self.nodes) - 1

    def save(self, path, root):
        images = [self._view(camo_texture()), self._view(panel_normal_texture())]
        gltf = {
            "asset": {"version": "2.0", "generator": "make_placeholder_models.py"},
            "scene": 0,
            "scenes": [{"nodes": [root]}],
            "nodes": self.nodes,
            "meshes": self.meshes,
            "materials": [dict(name=k, **v) for k, v in MATERIALS.items()],
            "textures": [{"sampler": 0, "source": 0}, {"sampler": 0, "source": 1}],
            "images": [{"bufferView": images[0], "mimeType": "image/png"}, {"bufferView": images[1], "mimeType": "image/png"}],
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "accessors": self.accessors,
            "bufferViews": self.views,
            "buffers": [{"byteLength": len(self.bin)}],
        }
        js = json.dumps(gltf, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        binary = bytes(self.bin) + b"\x00" * (-len(self.bin) % 4)
        total = 12 + 8 + len(js) + 8 + len(binary)
        with open(path, "wb") as f:
            f.write(struct.pack("<III", 0x46546C67, 2, total))
            f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
            f.write(struct.pack("<II", len(binary), 0x004E4942) + binary)


def parts(*names):
    return {n: Geometry() for n in names}


# ----------------------------------------------------------------------------- units

def tracks(p, half_width, length, wheel_count, wheel_radius=0.36):
    for side in (-1, 1):
        x0, x1 = sorted((side * (half_width - 0.5), side * half_width))
        p["rubber_tracks"].box(x0, x1, 0.0, 0.85, -length / 2, length / 2)
        # Road wheels on the outside of the track, under the side skirt.
        for i in range(wheel_count):
            z = -length / 2 + 0.55 + i * (length - 1.1) / (wheel_count - 1)
            x = half_width + 0.0 if side > 0 else -half_width - 0.08
            p["gun_metal"].cylinder((x, 0.42, z), "x", wheel_radius, 0.08, 10)


def make_tank(path):
    w = GlbWriter()
    # Hull: sloped glacis at the front, side skirts, team stripe on the skirts.
    hull = parts("camo", "rubber_tracks", "gun_metal", "team_paint")
    tracks(hull, 1.8, 6.8, 6)
    hull["camo"].tapered(1.25, -3.4, 3.0, 1.25, -3.3, 2.3, 0.45, 1.3)          # lower hull with glacis
    hull["camo"].box(-1.85, 1.85, 1.0, 1.32, -3.5, 3.2)                          # fenders
    for side in (-1, 1):
        x0, x1 = sorted((side * 1.8, side * 1.88))
        hull["camo"].box(x0, x1, 0.5, 1.3, -3.4, 3.1)                            # side skirts
        x0, x1 = sorted((side * 1.88, side * 1.9))
        hull["team_paint"].box(x0, x1, 0.8, 1.05, -1.6, 1.4)                     # team stripe
    hull["camo"].box(-0.9, 0.9, 1.0, 1.42, -3.55, -3.0)                          # engine deck

    barrel_parts = parts("gun_metal", "camo")
    barrel_parts["gun_metal"].cylinder((0, 0, 0), "z", 0.11, 5.0, 12)
    barrel_parts["gun_metal"].cylinder((0, 0, 2.4), "z", 0.14, 0.7, 12)          # bore evacuator
    barrel_parts["camo"].box(-0.32, 0.32, -0.25, 0.25, -0.3, 0.35)               # mantlet
    muzzle = w.node("muzzle", (0, 0, 5.0))
    barrel = w.node("barrel", (0, 0.42, 1.25), barrel_parts, [muzzle])

    turret_parts = parts("camo", "team_paint", "gun_metal")
    turret_parts["camo"].tapered(1.45, -1.7, 1.3, 1.1, -1.4, 0.8, 0.0, 0.72)    # main turret
    turret_parts["camo"].box(-1.0, 1.0, 0.1, 0.62, -2.3, -1.6)                   # rear bustle
    turret_parts["team_paint"].box(-0.5, 0.5, 0.72, 0.76, -1.2, -0.3)            # roof plate seen from above
    turret_parts["gun_metal"].cylinder((0.55, 0.72, -0.6), "y", 0.3, 0.22, 10)   # commander's cupola
    turret = w.node("turret", (0, 1.32, -0.3), turret_parts, [barrel])

    root = w.node("mbt_heavy", parts=hull, children=[turret])
    w.save(path, root)


def make_ifv(path):
    w = GlbWriter()
    hull = parts("camo", "rubber_tracks", "gun_metal", "team_paint")
    tracks(hull, 1.55, 6.2, 6, 0.32)
    hull["camo"].tapered(1.5, -3.3, 2.9, 1.45, -3.3, 1.9, 0.45, 2.0)              # tall boxy troop hull
    for side in (-1, 1):
        x0, x1 = sorted((side * 1.5, side * 1.6))
        hull["camo"].box(x0, x1, 0.55, 1.2, -3.2, 2.9)                           # side skirts
        x0, x1 = sorted((side * 1.6, side * 1.62))
        hull["team_paint"].box(x0, x1, 0.75, 1.0, -2.6, 0.6)
    hull["team_paint"].box(-0.6, 0.6, 2.0, 2.04, -2.9, -2.1)                     # rear roof hatch plate
    hull["gun_metal"].box(-0.8, 0.8, 0.5, 1.9, -3.36, -3.3)                      # rear ramp

    gun = parts("gun_metal")
    gun["gun_metal"].cylinder((0, 0, 0), "z", 0.05, 2.4, 8)
    muzzle = w.node("muzzle", (0, 0, 2.4))
    barrel = w.node("barrel", (0, 0.25, 0.7), gun, [muzzle])
    turret_parts = parts("camo", "team_paint")
    turret_parts["camo"].tapered(0.85, -0.9, 0.8, 0.65, -0.7, 0.5, 0.0, 0.5)
    turret_parts["team_paint"].box(-0.45, 0.45, 0.5, 0.53, -0.5, 0.2)
    turret = w.node("turret", (0, 2.0, 0.3), turret_parts, [barrel])

    root = w.node("ifv", parts=hull, children=[turret])
    w.save(path, root)


def make_rifleman(path):
    w = GlbWriter()
    p = parts("uniform", "skin", "gun_metal", "team_paint", "camo")
    for side in (-1, 1):
        x0, x1 = sorted((side * 0.03, side * 0.2))
        p["uniform"].box(x0, x1, 0.0, 0.88, -0.1, 0.12)                          # legs
    p["uniform"].box(-0.23, 0.23, 0.86, 1.46, -0.14, 0.14)                       # torso
    p["camo"].box(-0.25, 0.25, 1.0, 1.42, -0.17, 0.17)                           # plate carrier
    p["uniform"].box(-0.34, -0.23, 1.0, 1.42, -0.06, 0.12)                       # left arm
    p["uniform"].box(0.23, 0.34, 1.0, 1.42, -0.06, 0.12)                         # right arm
    p["uniform"].box(-0.3, 0.3, 1.18, 1.3, 0.1, 0.4)                             # forearms forward
    p["skin"].box(-0.1, 0.1, 1.48, 1.68, -0.1, 0.1)                              # head
    p["camo"].tapered(0.15, -0.16, 0.15, 0.12, -0.12, 0.12, 1.6, 1.78)          # helmet
    p["team_paint"].box(-0.08, 0.08, 1.78, 1.8, -0.08, 0.08)                     # helmet top patch
    p["team_paint"].box(-0.2, 0.2, 1.1, 1.38, -0.19, -0.17)                      # back panel
    p["gun_metal"].box(-0.03, 0.03, 1.2, 1.3, 0.05, 0.95)                        # rifle
    muzzle = w.node("muzzle", (0, 1.25, 0.95))
    root = w.node("rifleman", parts=p, children=[muzzle])
    w.save(path, root)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "assets", "models", "varkov")
    os.makedirs(out, exist_ok=True)
    for name, fn in (("mbt_heavy", make_tank), ("ifv", make_ifv), ("rifleman", make_rifleman)):
        path = os.path.join(out, name + ".glb")
        fn(path)
        print("wrote", os.path.normpath(path), os.path.getsize(path), "bytes")


if __name__ == "__main__":
    main()
