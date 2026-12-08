#!/usr/bin/env python3
"""Builds the Varkov Union stand-in unit models as .glb files.

These are detailed stand-ins so the game shows convincing tanks, IFVs and soldiers with real PBR
materials while the final models are made in Blender. They follow the art style guide:
real size in metres, +Y up, facing +Z, origin on the ground at the centre, moving parts as named
nodes (hull, turret, barrel), a `muzzle` empty, and a `team_paint` material that the engine tints
with the player's colour.

What makes them read as "real" at RTS distance:
  * bevelled armour plates (every hard edge catches the sun),
  * many small parts that break up the silhouette (ERA blocks, smoke launchers, stowage, antennas),
  * procedurally painted 512 px textures: three-colour camo with chipped paint, panel seams and
    rivets in the normal map, track links, woven camo fabric,
  * baked vertex colours: mud on the lower hull and ambient occlusion in creases.

Usage:  python3 tools/models/make_placeholder_models.py [output_dir]
Default output_dir is assets/models/varkov in this repository. Needs Python 3.9+ and numpy.
"""

import json
import math
import os
import struct
import sys
import zlib

import numpy as np

TEX = 512


# ============================================================================ textures

def png_bytes(img):
    """img: HxWx3 or HxWx4 uint8 array."""
    h, w, c = img.shape
    raw = b"".join(b"\x00" + img[y].tobytes() for y in range(h))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    color_type = 2 if c == 3 else 6
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, color_type, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def value_noise(size, freq, rng):
    """Tileable smooth noise in [0, 1] with `freq` cells across the texture."""
    grid = rng.random((freq, freq))
    t = np.arange(size) * freq / size
    i0 = np.floor(t).astype(int)
    f = t - i0
    f = f * f * (3 - 2 * f)
    i1 = (i0 + 1) % freq
    a = grid[np.ix_(i0, i0)]
    b = grid[np.ix_(i0, i1)]
    c = grid[np.ix_(i1, i0)]
    d = grid[np.ix_(i1, i1)]
    fy = f[:, None]
    fx = f[None, :]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def fbm(size, base, octaves, seed, gain=0.5):
    rng = np.random.default_rng(seed)
    total = np.zeros((size, size))
    amp, norm = 1.0, 0.0
    for o in range(octaves):
        total += amp * value_noise(size, base * 2 ** o, rng)
        norm += amp
        amp *= gain
    return total / norm


def normal_map(height, strength):
    dx = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5
    dy = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5
    n = np.stack([-dx * strength, dy * strength, np.ones_like(height)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)


def to_u8(rgb):
    return np.clip(rgb * 255 + 0.5, 0, 255).astype(np.uint8)


def srgb(c):
    return np.array(c, dtype=float) / 255.0


def soft_step(x, edge, width):
    return np.clip((x - edge) / width + 0.5, 0, 1)


def tex_camo_paint():
    """Varkov three-colour camo: olive base, brown and black-green blotches, chipped paint."""
    n1 = fbm(TEX, 3, 5, 11)
    n2 = fbm(TEX, 3, 5, 23)
    olive, brown, dark = srgb((92, 98, 60)), srgb((98, 76, 50)), srgb((40, 44, 34))
    m_brown = soft_step(n1, 0.56, 0.02)[..., None]
    m_dark = soft_step(n2, 0.60, 0.02)[..., None]
    col = olive * (1 - m_brown) + brown * m_brown
    col = col * (1 - m_dark) + dark * m_dark
    # Faded, uneven paint and fine grime speckle.
    fade = fbm(TEX, 4, 4, 31)[..., None]
    col *= 0.88 + 0.22 * fade
    speck = fbm(TEX, 64, 2, 37)[..., None]
    col *= 0.94 + 0.12 * speck
    # Chipped paint exposing dark primer and bare steel.
    chip = fbm(TEX, 32, 3, 41)
    m_chip = soft_step(chip, 0.73, 0.015)
    m_steel = soft_step(chip, 0.79, 0.01)
    primer, steel = srgb((52, 50, 44)), srgb((120, 118, 112))
    col = col * (1 - m_chip[..., None]) + primer * m_chip[..., None]
    col = col * (1 - m_steel[..., None]) + steel * m_steel[..., None]

    # Packed metallic-roughness: G = roughness, B = metallic.
    rough = 0.62 + 0.22 * fbm(TEX, 8, 4, 43) - 0.25 * m_steel
    metal = 0.85 * m_steel
    mr = np.stack([np.zeros_like(rough), rough, metal], axis=-1)

    # Height: armour panel seams every 1.25 m (256 px), weld beads, rivet rows, cast-steel roughness.
    y, x = np.mgrid[0:TEX, 0:TEX]
    px, py = x % 256, y % 256
    seam = np.minimum(np.minimum(px, 256 - px), np.minimum(py, 256 - py))
    height = -np.exp(-(seam / 1.6) ** 2) * 1.0
    weld = np.minimum(np.abs(px - 128), np.abs(py - 128))
    height += np.exp(-(weld / 2.5) ** 2) * 0.35 * (fbm(TEX, 128, 1, 47) * 0.6 + 0.7)
    rx, ry = (x % 32) - 16, np.minimum(py, 256 - py) - 10
    rivet = np.exp(-((rx ** 2 + ry ** 2) / 6.0))
    height += rivet * 0.8
    height += (fbm(TEX, 32, 4, 53) - 0.5) * 0.35
    height -= m_chip * 0.25
    return to_u8(col), to_u8(mr), normal_map(height, 2.2)


def tex_tracks():
    """Steel track links with rubber pads; links run along V (0.156 m each at 2.5 m per tile)."""
    y, x = np.mgrid[0:TEX, 0:TEX]
    link = (y % 32) / 32.0
    pad = ((x % 128) > 20) & ((x % 128) < 108) & (link > 0.18) & (link < 0.82)
    gap = (link < 0.06) | (link > 0.94)
    steel, rubber, rust = srgb((78, 74, 68)), srgb((30, 30, 29)), srgb((96, 66, 44))
    col = np.where(pad[..., None], rubber, steel)
    col = np.where(gap[..., None], srgb((14, 13, 12)), col)
    rustm = soft_step(fbm(TEX, 16, 3, 61), 0.6, 0.1)[..., None]
    col = col * (1 - rustm * 0.6) + rust * rustm * 0.6
    mud = soft_step(fbm(TEX, 8, 4, 67), 0.5, 0.2)[..., None]
    col = col * (1 - mud * 0.5) + srgb((82, 68, 50)) * mud * 0.5
    rough = np.where(pad, 0.9, 0.45) + 0.2 * mud[..., 0]
    metal = np.where(pad | gap, 0.0, 0.75) * (1 - mud[..., 0])
    mr = np.stack([np.zeros_like(rough), np.clip(rough, 0, 1), metal], axis=-1)
    height = np.where(gap, -1.0, 0.0) + np.where(pad, -0.3, 0.2) + (x % 128 < 6) * 0.5
    return to_u8(col), to_u8(mr), normal_map(height.astype(float), 3.0)


def tex_fabric():
    """Four-colour woodland camo cloth with a visible weave (0.6 m per tile on soldiers)."""
    base = srgb((96, 102, 70))
    cols = [srgb((70, 80, 52)), srgb((112, 96, 68)), srgb((40, 42, 34))]
    col = np.broadcast_to(base, (TEX, TEX, 3)).copy()
    for i, c in enumerate(cols):
        m = soft_step(fbm(TEX, 6, 4, 71 + i * 7), 0.6, 0.02)[..., None]
        col = col * (1 - m) + c * m
    y, x = np.mgrid[0:TEX, 0:TEX]
    weave = (np.sin(x * math.pi / 2) * np.sin(y * math.pi / 2))
    col *= (0.93 + 0.05 * weave)[..., None]
    col *= (0.9 + 0.15 * fbm(TEX, 4, 3, 97))[..., None]
    rough = 0.92 + 0.05 * weave
    mr = np.stack([np.zeros_like(rough), rough, np.zeros_like(rough)], axis=-1)
    return to_u8(col), to_u8(mr), normal_map(weave * 0.5 + (fbm(TEX, 32, 3, 101) - 0.5), 1.2)


# ============================================================================ geometry

def rot_matrix(rx=0.0, ry=0.0, rz=0.0):
    rx, ry, rz = (math.radians(a) for a in (rx, ry, rz))
    cx, sx, cy, sy, cz, sz = math.cos(rx), math.sin(rx), math.cos(ry), math.sin(ry), math.cos(rz), math.sin(rz)
    mx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    my = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    mz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    return my @ mx @ mz


def xf(points, rot=(0, 0, 0), pos=(0, 0, 0)):
    p = np.asarray(points, dtype=float)
    return p @ rot_matrix(*rot).T + np.asarray(pos, dtype=float)


def convex_hull(points):
    """Incremental 3D convex hull. Returns (points, outward-facing triangles)."""
    pts = np.unique(np.round(np.asarray(points, dtype=float), 6), axis=0)
    n = len(pts)
    # Initial tetrahedron from extreme, non-degenerate points.
    i0 = int(np.argmin(pts[:, 0]))
    i1 = int(np.argmax(np.linalg.norm(pts - pts[i0], axis=1)))
    line = pts[i1] - pts[i0]
    d = np.linalg.norm(np.cross(pts - pts[i0], line), axis=1)
    i2 = int(np.argmax(d))
    nrm = np.cross(pts[i1] - pts[i0], pts[i2] - pts[i0])
    i3 = int(np.argmax(np.abs((pts - pts[i0]) @ nrm)))
    centre = pts[[i0, i1, i2, i3]].mean(axis=0)

    def oriented(a, b, c):
        nn = np.cross(pts[b] - pts[a], pts[c] - pts[a])
        return (a, b, c) if np.dot(nn, pts[a] - centre) > 0 else (a, c, b)

    faces = [oriented(i0, i1, i2), oriented(i0, i1, i3), oriented(i0, i2, i3), oriented(i1, i2, i3)]
    scale = max(np.ptp(pts, axis=0).max(), 1e-9)
    eps = 1e-9 * scale
    for p in range(n):
        if p in (i0, i1, i2, i3):
            continue
        visible = []
        for f in faces:
            a, b, c = f
            nn = np.cross(pts[b] - pts[a], pts[c] - pts[a])
            ln = np.linalg.norm(nn)
            if ln > 0 and np.dot(nn / ln, pts[p] - pts[a]) > eps:
                visible.append(f)
        if not visible:
            continue
        edges = set()
        for a, b, c in visible:
            for e in ((a, b), (b, c), (c, a)):
                if (e[1], e[0]) in edges:
                    edges.remove((e[1], e[0]))
                else:
                    edges.add(e)
        vis = set(visible)
        faces = [f for f in faces if f not in vis] + [(a, b, p) for a, b in edges]
    return pts, faces


def bevel_corners(corners, b):
    """Replace each corner of a convex block by three points pulled toward the centre along each axis."""
    corners = np.asarray(corners, dtype=float)
    c = corners.mean(axis=0)
    out = []
    for p in corners:
        for axis in range(3):
            q = p.copy()
            q[axis] += math.copysign(min(b, abs(c[axis] - p[axis]) * 0.45), c[axis] - p[axis])
            out.append(q)
    return np.array(out)


def block(x0, x1, y0, y1, z0, z1, bevel=0.03):
    corners = [(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)]
    return bevel_corners(corners, bevel) if bevel > 0 else np.array(corners, dtype=float)


def frustum(bottom, top, bevel=0.03):
    """bottom/top: (y, x_half, z0, z1). A block with a narrower or shifted top (turrets, hull tops)."""
    (yb, xb, zb0, zb1), (yt, xt, zt0, zt1) = bottom, top
    corners = [(sx * xb, yb, z) for sx in (-1, 1) for z in (zb0, zb1)] + [(sx * xt, yt, z) for sx in (-1, 1) for z in (zt0, zt1)]
    return bevel_corners(corners, bevel)


def ring(centre, axis, radius, segments=16, phase=0.0):
    c = np.asarray(centre, dtype=float)
    ax = np.asarray(axis, dtype=float)
    ax /= np.linalg.norm(ax)
    u = np.cross(ax, [0, 1, 0] if abs(ax[1]) < 0.9 else [1, 0, 0])
    u /= np.linalg.norm(u)
    v = np.cross(ax, u)
    a = np.arange(segments) * 2 * math.pi / segments + phase
    return c + radius * (np.cos(a)[:, None] * u + np.sin(a)[:, None] * v)


def limb(p0, p1, r0, r1, segments=8):
    p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
    ax = p1 - p0
    return np.vstack([ring(p0, ax, r0, segments), ring(p1, ax, r1, segments)])


def ellipsoid(centre, radii, rings=6, segments=10, y_min=-1.0):
    pts = []
    for i in range(rings + 1):
        t = -math.pi / 2 + math.pi * i / rings
        if math.sin(t) < y_min:
            continue
        for j in range(segments):
            a = 2 * math.pi * j / segments
            pts.append((radii[0] * math.cos(t) * math.cos(a), radii[1] * math.sin(t), radii[2] * math.cos(t) * math.sin(a)))
    if y_min > -1:
        for j in range(segments):
            a = 2 * math.pi * j / segments
            t = math.asin(y_min)
            pts.append((radii[0] * math.cos(t) * math.cos(a), radii[1] * y_min, radii[2] * math.cos(t) * math.sin(a)))
    return np.asarray(pts) + np.asarray(centre)


class Geometry:
    def __init__(self, uv_metres=2.5, uv_mode="planar"):
        self.pos, self.nrm, self.uv, self.idx = [], [], [], []
        self.uv_metres = uv_metres
        self.uv_mode = uv_mode

    def _uv(self, p, n):
        s = 1.0 / self.uv_metres
        if self.uv_mode == "track":  # links run along z on every face
            u = p[0] if abs(n[1]) >= abs(n[0]) else p[1]
            return [u * s, p[2] * s]
        axis = int(np.argmax(np.abs(n)))
        a, b = [(2, 1), (0, 2), (0, 1)][axis]
        return [p[a] * s, -p[b] * s]

    def convex(self, points):
        """Adds the convex hull of `points` with flat-shaded faces (hard-surface look)."""
        pts, faces = convex_hull(points)
        for a, b, c in faces:
            pa, pb, pc = pts[a], pts[b], pts[c]
            nn = np.cross(pb - pa, pc - pa)
            ln = np.linalg.norm(nn)
            if ln < 1e-12:
                continue
            nn /= ln
            base = len(self.pos)
            for p in (pa, pb, pc):
                self.pos.append(p.tolist())
                self.nrm.append(nn.tolist())
                self.uv.append(self._uv(p, nn))
            self.idx += [base, base + 1, base + 2]

    def cylinder(self, p0, p1, r0, r1=None, segments=16):
        """Smooth-sided cylinder or cone from p0 to p1 with flat caps."""
        r1 = r0 if r1 is None else r1
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        ax = p1 - p0
        length = np.linalg.norm(ax)
        ax /= length
        a0 = ring(p0, ax, r0, segments)
        a1 = ring(p1, ax, r1, segments)
        circ = 2 * math.pi * max(r0, r1)
        for s in range(segments):
            t = (s + 1) % segments
            base = len(self.pos)
            for p, c, u, v in ((a0[s], p0, s, 0), (a0[t], p0, s + 1, 0), (a1[t], p1, s + 1, 1), (a1[s], p1, s, 1)):
                n = p - c
                n -= ax * np.dot(n, ax)
                n /= np.linalg.norm(n)
                self.pos.append(p.tolist())
                self.nrm.append(n.tolist())
                self.uv.append([u / segments * circ / self.uv_metres, v * length / self.uv_metres])
            self.idx += [base, base + 1, base + 2, base, base + 2, base + 3]
        for rim, c, sign in ((a0, p0, -1), (a1, p1, 1)):
            base = len(self.pos)
            n = (ax * sign).tolist()
            self.pos.append(c.tolist())
            self.nrm.append(n)
            self.uv.append([0.0, 0.0])
            for p in rim:
                self.pos.append(p.tolist())
                self.nrm.append(n)
                self.uv.append(self._uv(p, ax * sign))
            for s in range(segments):
                self.idx += [base, base + 1 + s, base + 1 + (s + 1) % segments]

    @property
    def triangles(self):
        return len(self.idx) // 3


# ============================================================================ glTF writer

class Model:
    """Collects nodes, meshes, materials and textures, then writes a .glb."""

    def __init__(self, uv_metres=2.5):
        self.bin = bytearray()
        self.views, self.accessors, self.meshes, self.nodes = [], [], [], []
        self.materials, self.material_index = [], {}
        self.images, self.textures = [], []
        self.uv_metres = uv_metres
        self.texture_cache = {}

    # --- materials -----------------------------------------------------------
    def texture(self, key, png):
        if key not in self.texture_cache:
            self.images.append({"bufferView": self._view(png), "mimeType": "image/png"})
            self.textures.append({"sampler": 0, "source": len(self.images) - 1})
            self.texture_cache[key] = len(self.textures) - 1
        return self.texture_cache[key]

    def material(self, name, color=(1, 1, 1), metal=0.0, rough=0.8, maps=None, normal_scale=1.0):
        if name in self.material_index:
            return self.material_index[name]
        pbr = {"baseColorFactor": list(color) + [1.0], "metallicFactor": metal, "roughnessFactor": rough}
        mat = {"name": name, "pbrMetallicRoughness": pbr}
        if maps:
            key, (base, mr, nrm) = maps
            pbr["baseColorTexture"] = {"index": self.texture(key + "_base", png_bytes(base))}
            pbr["metallicRoughnessTexture"] = {"index": self.texture(key + "_mr", png_bytes(mr))}
            mat["normalTexture"] = {"index": self.texture(key + "_normal", png_bytes(nrm)), "scale": normal_scale}
        self.materials.append(mat)
        self.material_index[name] = len(self.materials) - 1
        return self.material_index[name]

    # --- binary --------------------------------------------------------------
    def _view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        view = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            view["target"] = target
        self.bin += data
        self.views.append(view)
        return len(self.views) - 1

    def _accessor(self, array, kind, target, minmax=False):
        array = np.ascontiguousarray(array)
        ctype = 5125 if array.dtype == np.uint32 else 5126
        acc = {"bufferView": self._view(array.tobytes(), target), "componentType": ctype,
               "count": int(array.shape[0]), "type": kind}
        if minmax:
            acc["min"] = array.min(axis=0).tolist()
            acc["max"] = array.max(axis=0).tolist()
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def mesh(self, parts, shade):
        """parts: {material_index: Geometry}. shade(pos, nrm) -> RGBA vertex colours."""
        prims = []
        for mat, g in parts.items():
            if not g.idx:
                continue
            pos = np.asarray(g.pos, dtype=np.float32)
            nrm = np.asarray(g.nrm, dtype=np.float32)
            prims.append({
                "attributes": {
                    "POSITION": self._accessor(pos, "VEC3", 34962, minmax=True),
                    "NORMAL": self._accessor(nrm, "VEC3", 34962),
                    "TEXCOORD_0": self._accessor(np.asarray(g.uv, dtype=np.float32), "VEC2", 34962),
                    "COLOR_0": self._accessor(shade(pos, nrm).astype(np.float32), "VEC4", 34962),
                },
                "indices": self._accessor(np.asarray(g.idx, dtype=np.uint32), "SCALAR", 34963),
                "material": mat,
            })
        self.meshes.append({"primitives": prims})
        return len(self.meshes) - 1

    def node(self, name, translation=(0, 0, 0), mesh=None, children=()):
        n = {"name": name}
        if any(translation):
            n["translation"] = [float(t) for t in translation]
        if mesh is not None:
            n["mesh"] = mesh
        if children:
            n["children"] = list(children)
        self.nodes.append(n)
        return len(self.nodes) - 1

    def save(self, path, root):
        gltf = {
            "asset": {"version": "2.0", "generator": "make_placeholder_models.py"},
            "scene": 0,
            "scenes": [{"nodes": [root]}],
            "nodes": self.nodes,
            "meshes": self.meshes,
            "materials": self.materials,
            "textures": self.textures,
            "images": self.images,
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "accessors": self.accessors,
            "bufferViews": self.views,
            "buffers": [{"byteLength": len(self.bin)}],
        }
        js = json.dumps(gltf, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        binary = bytes(self.bin) + b"\x00" * (-len(self.bin) % 4)
        with open(path, "wb") as f:
            f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary)))
            f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
            f.write(struct.pack("<II", len(binary), 0x004E4942) + binary)


def weathering(origin_y, mud_height, top_height):
    """Vertex colours: mud tint low on the model, darker undersides and creases near the ground."""
    mud = np.array([0.70, 0.60, 0.46])

    def shade(pos, nrm):
        y = pos[:, 1] + origin_y
        m = np.clip(1.0 - y / mud_height, 0, 1) ** 1.5 * 0.75
        rgb = (1 - m)[:, None] + mud[None, :] * m[:, None]
        down = np.clip(-nrm[:, 1], 0, 1)
        ao = 1.0 - 0.55 * down - 0.25 * np.clip(1.0 - y / (top_height * 0.25), 0, 1)
        ao *= 0.9 + 0.1 * np.clip(y / top_height, 0, 1)  # a little darker toward the bottom overall
        return np.hstack([rgb, np.clip(ao, 0.3, 1.0)[:, None]])

    return shade


# ============================================================================ shared parts

TEXTURES = {}


def textures():
    if not TEXTURES:
        TEXTURES["camo"] = tex_camo_paint()
        TEXTURES["tracks"] = tex_tracks()
        TEXTURES["fabric"] = tex_fabric()
    return TEXTURES


def vehicle_materials(m):
    t = textures()
    return {
        "camo": m.material("camo_paint", maps=("camo", t["camo"])),
        "team": m.material("team_paint", (0.7, 0.7, 0.7), 0.0, 0.75),
        "tracks": m.material("track_links", maps=("tracks", t["tracks"]), normal_scale=1.0),
        "rubber": m.material("rubber", (0.045, 0.045, 0.042), 0.0, 0.92),
        "metal": m.material("gun_metal", (0.11, 0.115, 0.11), 0.65, 0.5),
        "glass": m.material("optics_glass", (0.02, 0.04, 0.06), 0.0, 0.06),
        "gear": m.material("stowage_canvas", (0.38, 0.36, 0.26), 0.0, 0.95, maps=("fabric", t["fabric"])),
    }


def geos(mats, uv_metres=2.5):
    g = {k: Geometry(uv_metres) for k in mats}
    g["tracks"].uv_mode = "track"
    return g


def running_gear(g, half_track, track_width, length, wheels, wheel_r, sprocket_z, idler_z):
    """Tracks, road wheels, sprocket and idler on both sides."""
    for side in (-1, 1):
        xc = side * half_track
        x0, x1 = xc - track_width / 2, xc + track_width / 2
        zb, zf = sprocket_z, idler_z
        # Ground run and return run of the track, plus wraps around the sprocket and idler.
        g["tracks"].convex(block(x0, x1, 0.0, 0.09, zb + 0.15, zf - 0.15, 0.015))
        top = wheel_r * 2 + 0.06
        g["tracks"].convex(block(x0, x1, top, top + 0.09, zb, zf, 0.015))
        for zc, sign in ((zf, 1), (zb, -1)):
            yc = wheel_r + 0.13
            arc = []
            for k in range(9):
                a = -math.pi / 2 + math.pi * k / 8
                for x in (x0, x1):
                    arc.append((x, yc + (wheel_r + 0.12) * math.sin(a), zc + sign * (wheel_r + 0.12) * math.cos(a)))
                    arc.append((x, yc + (wheel_r + 0.03) * math.sin(a), zc + sign * (wheel_r + 0.03) * math.cos(a)))
            g["tracks"].convex(arc)
        # Road wheels: rubber tyre, painted disc, hub.
        for i in range(wheels):
            z = zb + 0.75 + i * (zf - zb - 1.4) / (wheels - 1)
            y = wheel_r + 0.02
            xo = xc + side * track_width * 0.5
            g["rubber"].cylinder((xo - side * 0.42, y, z), (xo + side * 0.02, y, z), wheel_r, segments=18)
            g["camo"].cylinder((xo + side * 0.02, y, z), (xo + side * 0.05, y, z), wheel_r * 0.78, segments=18)
            g["metal"].cylinder((xo + side * 0.05, y, z), (xo + side * 0.11, y, z), wheel_r * 0.25, segments=10)
        # Sprocket (toothed) and idler.
        for zc, r, teeth in ((zb, wheel_r * 0.95, 12), (zf, wheel_r * 0.85, 0)):
            y = wheel_r + 0.13
            xo = xc + side * track_width * 0.5
            g["metal"].cylinder((xo - side * 0.4, y, zc), (xo + side * 0.06, y, zc), r, segments=18)
            for k in range(teeth):
                a = 2 * math.pi * k / teeth
                c = np.array([xo - side * 0.1, y + r * math.sin(a), zc + r * math.cos(a)])
                g["metal"].convex(xf(block(-0.05, 0.05, -0.05, 0.05, -0.04, 0.04, 0), (math.degrees(-a), 0, 0), c))
            g["camo"].cylinder((xo + side * 0.06, y, zc), (xo + side * 0.12, y, zc), r * 0.35, segments=10)


def smoke_launchers(g, x, y, z, side, count=4, yaw=0.0):
    for k in range(count):
        p = np.array([x, y + 0.03 * (k % 2), z - k * 0.11])
        d = xf([(0, 0, 0.32)], (-35, yaw + side * 50, 0))[0]
        g["metal"].cylinder(p, p + d, 0.045, segments=8)


def antenna(g, x, y, z, h):
    g["metal"].cylinder((x, y, z), (x, y + 0.12, z), 0.05, segments=8)
    g["metal"].cylinder((x, y + 0.12, z), (x, y + h, z), 0.012, 0.006, segments=5)


# ============================================================================ units

def make_tank(path):
    """Varkov heavy main battle tank: low hull, wedge turret, ERA, 125 mm-class gun. ~9.8 m with gun."""
    m = Model()
    mats = vehicle_materials(m)
    hull = geos(mats)

    running_gear(hull, 1.53, 0.58, 7.0, 6, 0.36, -3.15, 3.05)

    # Lower hull between the tracks with a sharp nose.
    hull["camo"].convex(np.vstack([
        block(-1.22, 1.22, 0.42, 1.12, -3.35, 2.6, 0.04),
        [(sx * 1.15, 0.95, 3.55) for sx in (-1, 1)], [(sx * 1.05, 0.55, 3.25) for sx in (-1, 1)]]))
    # Upper hull: deck with long upper glacis.
    glacis_top, glacis_bottom = (1.62, 1.75), (1.0, 3.6)
    hull["camo"].convex(bevel_corners([(sx * 1.62, y, z) for sx in (-1, 1) for (y, z) in
                                       ((1.08, -3.5), (1.58, -3.5), (1.62, 1.75), (1.0, 3.6), (1.08, 3.3))], 0.04))
    # Fenders over the tracks.
    for side in (-1, 1):
        x0, x1 = sorted((side * 1.6, side * 1.86))
        hull["camo"].convex(block(x0, x1, 1.06, 1.14, -3.45, 3.45, 0.02))
        # Segmented side skirts with a rubber mud flap at the front.
        for k in range(6):
            z0 = -3.35 + k * 1.1
            xa, xb = sorted((side * 1.84, side * 1.9))
            hull["camo"].convex(block(xa, xb, 0.62, 1.12, z0, z0 + 1.06, 0.015))
        hull["rubber"].convex(block(min(side * 1.84, side * 1.89), max(side * 1.84, side * 1.89), 0.5, 1.1, 3.25, 3.48, 0.01))
        # Team stripe along the skirts and stowage bins on the rear fenders.
        xa, xb = sorted((side * 1.9, side * 1.915))
        hull["team"].convex(block(xa, xb, 0.86, 0.98, -2.2, 1.6, 0.0))
        for k in range(2):
            z0 = -3.3 + k * 0.85
            xa, xb = sorted((side * 1.62, side * 1.84))
            hull["camo"].convex(block(xa, xb, 1.14, 1.42, z0, z0 + 0.78, 0.03))
    # ERA bricks on the upper glacis (two rows of six), laid on the slope.
    slope = math.degrees(math.atan2(glacis_top[0] - glacis_bottom[0], glacis_bottom[1] - glacis_top[1]))
    for row in range(2):
        for col in range(6):
            t = 0.25 + row * 0.38
            z = glacis_top[1] + (glacis_bottom[1] - glacis_top[1]) * t
            y = glacis_top[0] + (glacis_bottom[0] - glacis_top[0]) * t + 0.06
            x = -1.25 + col * 0.5
            hull["camo"].convex(xf(block(-0.22, 0.22, -0.05, 0.05, -0.27, 0.27, 0.015), (slope, 0, 0), (x, y, z)))
    # Headlights with guards, tow hooks.
    for sx in (-1, 1):
        hull["glass"].cylinder((sx * 1.3, 1.25, 3.0), (sx * 1.3, 1.25, 3.12), 0.08, segments=10)
        hull["metal"].convex(block(sx * 1.3 - 0.12, sx * 1.3 + 0.12, 1.12, 1.4, 3.1, 3.16, 0.01))
        hull["metal"].convex(block(sx * 0.7 - 0.08, sx * 0.7 + 0.08, 0.55, 0.7, 3.3, 3.45, 0.02))
    # Engine deck: grille slats, exhaust, two external fuel drums on the rear.
    for k in range(7):
        z = -3.3 + k * 0.17
        hull["metal"].convex(block(-1.0, 1.0, 1.58, 1.63, z, z + 0.1, 0.01))
    hull["metal"].convex(block(1.25, 1.6, 1.15, 1.35, -3.5, -2.8, 0.03))
    for sx in (-1, 1):
        hull["camo"].cylinder((sx * 0.1, 1.38, -3.72), (sx * 0.95, 1.38, -3.72), 0.29, segments=16)
        hull["metal"].convex(block(sx * 0.5 - 0.05, sx * 0.5 + 0.05, 1.05, 1.42, -3.62, -3.5, 0.0))

    # ---------------- turret
    tur = geos(mats)
    tur["camo"].convex(bevel_corners([
        (-1.12, 0.05, -2.0), (1.12, 0.05, -2.0), (-1.05, 0.62, -1.95), (1.05, 0.62, -1.95),
        (-1.62, 0.0, -0.5), (1.62, 0.0, -0.5), (-1.42, 0.76, -0.45), (1.42, 0.76, -0.45),
        (-1.3, 0.05, 0.9), (1.3, 0.05, 0.9), (-1.05, 0.7, 0.85), (1.05, 0.7, 0.85),
        (-0.55, 0.15, 1.55), (0.55, 0.15, 1.55), (-0.5, 0.58, 1.5), (0.5, 0.58, 1.5)], 0.05))
    # Cheek ERA: three bricks on each angled front face.
    for side in (-1, 1):
        a = math.atan2(1.3 - 0.55, 1.55 - 0.9)
        for k in range(3):
            t = (k + 0.5) / 3
            x = side * (0.55 + (1.3 - 0.55) * t + 0.05)
            z = 1.55 + (0.9 - 1.55) * t + 0.04
            tur["camo"].convex(xf(block(-0.2, 0.2, -0.17, 0.17, -0.05, 0.05, 0.015), (0, side * math.degrees(a) * 0.9, 0), (x, 0.42, z)))
        # Smoke grenade launchers and a stowage box on each side.
        smoke_launchers(tur, side * 1.35, 0.55, 0.55, side)
        xa, xb = sorted((side * 1.3, side * 1.55))
        tur["camo"].convex(block(xa, xb, 0.12, 0.5, -1.6, -0.7, 0.03))
    # Rear bustle rack with stowed canvas.
    for x in (-1.1, 1.1):
        tur["metal"].convex(block(x - 0.03, x + 0.03, 0.2, 0.6, -2.45, -1.95, 0.0))
    tur["metal"].convex(block(-1.13, 1.13, 0.57, 0.62, -2.48, -2.42, 0.0))
    tur["gear"].convex(bevel_corners([(sx * 0.95, y, z) for sx in (-1, 1) for y in (0.25, 0.55) for z in (-2.4, -2.0)], 0.1))
    tur["gear"].cylinder((-0.9, 0.7, -2.15), (0.9, 0.7, -2.15), 0.13, segments=12)
    # Commander's cupola with hatch and heavy machine gun; gunner's sight.
    tur["metal"].cylinder((0.62, 0.72, -0.6), (0.62, 0.92, -0.6), 0.38, 0.34, segments=18)
    tur["team"].cylinder((0.62, 0.92, -0.6), (0.62, 0.96, -0.6), 0.27, segments=16)
    tur["metal"].convex(block(0.45, 0.7, 0.95, 1.12, -0.35, 0.05, 0.02))
    tur["metal"].cylinder((0.58, 1.05, 0.05), (0.58, 1.05, 1.15), 0.025, segments=6)
    tur["camo"].convex(block(-0.95, -0.55, 0.72, 1.0, 0.25, 0.75, 0.03))
    tur["glass"].convex(block(-0.9, -0.6, 0.78, 0.95, 0.75, 0.78, 0.0))
    # Loader's hatch (team colour, visible from above), snorkel, antennas.
    tur["team"].cylinder((-0.55, 0.76, -1.0), (-0.55, 0.8, -1.0), 0.3, segments=16)
    tur["metal"].cylinder((-1.0, 0.55, -1.9), (-1.0, 0.55, -0.6), 0.09, segments=10)
    antenna(tur, -0.95, 0.62, -1.75, 2.4)
    antenna(tur, 0.95, 0.62, -1.75, 1.6)

    # ---------------- gun
    gun = geos(mats)
    gun["camo"].convex(block(-0.45, 0.45, -0.3, 0.3, -0.25, 0.42, 0.06))       # mantlet
    gun["camo"].cylinder((0, 0, 0.42), (0, 0, 1.6), 0.17, 0.15, segments=16)   # thermal sleeve sections
    gun["camo"].cylinder((0, 0, 1.62), (0, 0, 2.4), 0.15, 0.14, segments=16)
    gun["metal"].cylinder((0, 0, 2.4), (0, 0, 3.1), 0.19, 0.19, segments=16)   # bore evacuator
    gun["camo"].cylinder((0, 0, 3.1), (0, 0, 4.3), 0.13, 0.12, segments=16)
    gun["camo"].cylinder((0, 0, 4.32), (0, 0, 5.3), 0.12, 0.11, segments=16)
    gun["metal"].convex(block(-0.04, 0.04, 0.11, 0.18, 5.1, 5.28, 0.0))         # muzzle reference sensor

    shade = weathering(0.0, 1.3, 2.4)
    muzzle = m.node("muzzle", (0, 0, 5.3))
    barrel = m.node("barrel", (0, 0.42, 1.3), m.mesh({mats[k]: g for k, g in gun.items()}, weathering(1.98, 1.3, 2.4)), [muzzle])
    turret = m.node("turret", (0, 1.56, -0.45), m.mesh({mats[k]: g for k, g in tur.items()}, weathering(1.56, 1.3, 2.4)), [barrel])
    root = m.node("mbt_heavy", mesh=m.mesh({mats[k]: g for k, g in hull.items()}, shade), children=[turret])
    m.save(path, root)


def make_ifv(path):
    """Varkov tracked infantry fighting vehicle: tall troop hull, small turret with autocannon and ATGM."""
    m = Model()
    mats = vehicle_materials(m)
    hull = geos(mats)
    running_gear(hull, 1.35, 0.5, 6.4, 6, 0.33, -3.0, 2.85)

    # Boat-shaped lower hull and the troop compartment above the tracks.
    hull["camo"].convex(np.vstack([block(-1.08, 1.08, 0.42, 1.05, -3.2, 2.5, 0.04),
                                   [(sx * 1.0, 1.05, 3.45) for sx in (-1, 1)], [(sx * 0.95, 0.6, 3.1) for sx in (-1, 1)]]))
    hull["camo"].convex(bevel_corners([(sx * x, y, z) for sx in (-1, 1) for (x, y, z) in
                                       ((1.62, 1.0, -3.3), (1.48, 2.02, -3.3), (1.48, 2.02, 1.7), (1.62, 1.0, 3.5),
                                        (1.2, 1.15, 3.55))], 0.05))
    # Trim vane (folded) on the bow, headlights.
    hull["camo"].convex(xf(block(-1.2, 1.2, -0.03, 0.03, -0.35, 0.35, 0.01), (62, 0, 0), (0, 1.45, 2.95)))
    for sx in (-1, 1):
        hull["glass"].cylinder((sx * 1.25, 1.35, 3.3), (sx * 1.25, 1.35, 3.42), 0.07, segments=10)
    for side in (-1, 1):
        for k in range(5):
            z0 = -3.2 + k * 1.25
            xa, xb = sorted((side * 1.62, side * 1.67))
            hull["camo"].convex(block(xa, xb, 0.6, 1.02, z0, z0 + 1.2, 0.012))
        xa, xb = sorted((side * 1.67, side * 1.685))
        hull["team"].convex(block(xa, xb, 0.74, 0.88, -2.4, 0.9, 0.0))
        # Side stowage boxes and firing-port blisters.
        xa, xb = sorted((side * 1.48, side * 1.62))
        hull["camo"].convex(block(xa, xb, 1.55, 1.9, -3.1, -2.2, 0.03))
        for k in range(3):
            hull["metal"].cylinder((side * 1.55, 1.55, -1.5 + k * 0.9), (side * 1.62, 1.55, -1.5 + k * 0.9), 0.07, segments=8)
    # Rear doors with team stripe, roof hatches, periscopes.
    for sx in (-1, 1):
        hull["camo"].convex(block(sx * 0.08 if sx > 0 else -0.68, 0.68 if sx > 0 else -0.08, 0.6, 1.85, -3.4, -3.3, 0.02))
        hull["team"].convex(block(sx * 0.2 if sx > 0 else -0.55, 0.55 if sx > 0 else -0.2, 1.3, 1.42, -3.42, -3.4, 0.0))
        for k in range(2):
            z0 = -2.9 + k * 1.0
            hull["camo"].convex(block(sx * 0.15 if sx > 0 else -1.05, 1.05 if sx > 0 else -0.15, 2.02, 2.07, z0, z0 + 0.8, 0.015))
    for k in range(4):
        x = -1.05 + k * 0.7
        hull["glass"].convex(block(x - 0.08, x + 0.08, 2.0, 2.1, 1.55, 1.62, 0.0))
    hull["metal"].convex(block(-1.3, -0.9, 1.6, 2.0, -3.4, -2.9, 0.03))  # exhaust

    # ---------------- turret
    tur = geos(mats)
    tur["camo"].convex(bevel_corners([
        (-0.9, 0.0, -0.95), (0.9, 0.0, -0.95), (-0.75, 0.52, -0.85), (0.75, 0.52, -0.85),
        (-0.95, 0.0, 0.45), (0.95, 0.0, 0.45), (-0.7, 0.5, 0.5), (0.7, 0.5, 0.5),
        (-0.45, 0.08, 1.0), (0.45, 0.08, 1.0), (-0.38, 0.42, 0.95), (0.38, 0.42, 0.95)], 0.04))
    tur["team"].cylinder((-0.35, 0.5, -0.45), (-0.35, 0.55, -0.45), 0.24, segments=14)
    tur["camo"].convex(block(0.25, 0.6, 0.5, 0.78, -0.2, 0.25, 0.03))                # gunner's sight
    tur["glass"].convex(block(0.3, 0.55, 0.55, 0.72, 0.25, 0.27, 0.0))
    # ATGM launcher on the left side.
    tur["camo"].convex(block(-1.25, -0.95, 0.2, 0.48, -0.5, 0.75, 0.03))
    tur["glass"].convex(block(-1.22, -0.98, 0.26, 0.42, 0.75, 0.77, 0.0))
    for side in (-1, 1):
        smoke_launchers(tur, side * 0.85, 0.35, 0.2, side, count=3)
    antenna(tur, 0.7, 0.5, -0.8, 2.0)

    gun = geos(mats)
    gun["camo"].convex(block(-0.18, 0.18, -0.16, 0.16, -0.15, 0.3, 0.03))
    gun["metal"].cylinder((0, 0, 0.3), (0, 0, 2.3), 0.045, 0.04, segments=10)
    gun["metal"].cylinder((0, 0, 2.3), (0, 0, 2.5), 0.065, segments=10)            # muzzle brake
    gun["metal"].cylinder((0.12, -0.05, 0.3), (0.12, -0.05, 0.9), 0.018, segments=6)  # coaxial MG

    shade = weathering(0.0, 1.2, 2.5)
    muzzle = m.node("muzzle", (0, 0, 2.5))
    barrel = m.node("barrel", (0.15, 0.28, 0.85), m.mesh({mats[k]: g for k, g in gun.items()}, weathering(2.33, 1.2, 2.5)), [muzzle])
    turret = m.node("turret", (0, 2.05, 0.4), m.mesh({mats[k]: g for k, g in tur.items()}, weathering(2.05, 1.2, 2.5)), [barrel])
    root = m.node("ifv", mesh=m.mesh({mats[k]: g for k, g in hull.items()}, shade), children=[turret])
    m.save(path, root)


def make_rifleman(path, launcher=False):
    """Varkov rifleman in plate carrier and helmet, rifle at the low ready. 1.80 m tall.

    With launcher=True: the anti-tank soldier, with a reusable rocket launcher on the right shoulder
    and a rocket bag on the back instead of the bedroll."""
    m = Model()
    t = textures()
    mats = {
        "uniform": m.material("uniform_fabric", maps=("fabric", t["fabric"]), normal_scale=0.8),
        "gear": m.material("gear_webbing", (0.62, 0.6, 0.45), 0.0, 0.9, maps=("fabric", t["fabric"])),
        "helmet": m.material("helmet_paint", maps=("camo", t["camo"]), normal_scale=0.3),
        "skin": m.material("skin", (0.56, 0.41, 0.32), 0.0, 0.65),
        "boots": m.material("boots", (0.09, 0.075, 0.06), 0.0, 0.75),
        "metal": m.material("gun_metal", (0.07, 0.072, 0.07), 0.55, 0.45),
        "team": m.material("team_paint", (0.7, 0.7, 0.7), 0.0, 0.8),
        "glass": m.material("optics_glass", (0.02, 0.04, 0.06), 0.0, 0.06),
    }
    g = {k: Geometry(0.6) for k in mats}

    # Legs: slight stride so the silhouette reads as a person, not a post.
    for side, stride in ((-1, 0.08), (1, -0.06)):
        x = side * 0.105
        hip, knee, ankle = (x, 0.93, 0.0), (x * 1.05, 0.5, stride + 0.04), (x * 1.08, 0.1, stride)
        g["uniform"].convex(limb(hip, knee, 0.085, 0.065))
        g["uniform"].convex(limb(knee, ankle, 0.065, 0.05))
        g["gear"].convex(xf(block(-0.065, 0.065, -0.05, 0.05, -0.05, 0.05, 0.015), (0, 0, 0), (knee[0], knee[1], knee[2] + 0.05)))
        g["boots"].convex(block(ankle[0] - 0.065, ankle[0] + 0.065, 0.0, 0.14, ankle[2] - 0.09, ankle[2] + 0.17, 0.025))
    # Pelvis and torso.
    g["uniform"].convex(block(-0.18, 0.18, 0.86, 1.04, -0.11, 0.11, 0.04))
    g["uniform"].convex(np.vstack([ring((0, 1.0, 0), (0, 1, 0), 0.16, 10) * [1, 1, 0.65] + [0, 0, 0],
                                   ring((0, 1.36, 0), (0, 1, 0), 0.2, 10) * [1, 1, 0.62],
                                   ring((0, 1.47, 0), (0, 1, 0), 0.19, 10) * [1, 1, 0.5]]))
    # Plate carrier with magazine pouches, backpack with bedroll.
    g["gear"].convex(block(-0.19, 0.19, 1.04, 1.4, 0.06, 0.15, 0.025))
    g["gear"].convex(block(-0.19, 0.19, 1.04, 1.42, -0.15, -0.06, 0.025))
    for k in range(3):
        x = -0.12 + k * 0.12
        g["gear"].convex(block(x - 0.05, x + 0.05, 1.06, 1.2, 0.15, 0.21, 0.015))
    g["gear"].convex(block(-0.16, 0.16, 1.0, 1.4, -0.33, -0.15, 0.04))
    g["gear"].cylinder((-0.17, 1.45, -0.23), (0.17, 1.45, -0.23), 0.07, segments=10)
    g["team"].convex(block(-0.12, 0.12, 1.22, 1.34, -0.335, -0.33, 0.0))   # back patch, visible from behind/above
    # Neck, head, helmet with NVG mount and a team-colour top patch.
    g["skin"].cylinder((0, 1.47, 0.0), (0, 1.56, 0.01), 0.055, segments=8)
    g["skin"].convex(ellipsoid((0, 1.65, 0.02), (0.085, 0.11, 0.1), 5, 10))
    g["helmet"].convex(ellipsoid((0, 1.66, 0.0), (0.135, 0.13, 0.15), 6, 12, y_min=-0.05))
    g["metal"].convex(block(-0.03, 0.03, 1.69, 1.74, 0.13, 0.17, 0.01))
    g["team"].cylinder((0, 1.78, -0.01), (0, 1.795, -0.01), 0.07, segments=10)
    # Arms holding the rifle at the low ready.
    rs, re, rh = (0.22, 1.42, 0.0), (0.25, 1.16, 0.06), (0.1, 1.12, 0.28)
    ls, le, lh = (-0.22, 1.42, 0.0), (-0.22, 1.2, 0.12), (-0.05, 1.2, 0.48)
    for s, e, h in ((rs, re, rh), (ls, le, lh)):
        g["uniform"].convex(limb(s, e, 0.058, 0.048))
        g["uniform"].convex(limb(e, h, 0.046, 0.038))
        g["boots"].convex(ellipsoid(h, (0.045, 0.05, 0.055), 3, 6))   # gloves
    for sx in (-1, 1):
        g["team"].convex(limb((sx * 0.235, 1.34, 0.0), (sx * 0.24, 1.26, 0.02), 0.06, 0.055, 8))
    # Rifle: stock, receiver, magazine, handguard, barrel, optic.
    parts = [
        block(-0.022, 0.022, -0.05, 0.03, -0.33, -0.08, 0.008),   # stock
        block(-0.026, 0.026, -0.04, 0.05, -0.08, 0.2, 0.008),     # receiver
        block(-0.024, 0.024, -0.03, 0.035, 0.2, 0.42, 0.008),     # handguard
        xf(block(-0.018, 0.018, -0.17, 0.0, -0.035, 0.035, 0.006), (20, 0, 0), (0, -0.03, 0.08)),  # magazine
        xf(block(-0.015, 0.015, -0.1, 0.0, -0.02, 0.02, 0.005), (-15, 0, 0), (0, -0.03, -0.05)),   # grip
    ]
    rot, origin = (8, 4, 0), np.array([0.04, 1.17, 0.3])
    for p in parts:
        g["metal"].convex(xf(p, rot, origin))
    b0 = xf([(0, 0.005, 0.42)], rot, origin)[0]
    b1 = xf([(0, 0.005, 0.68)], rot, origin)[0]
    g["metal"].cylinder(b0, b1, 0.011, segments=6)
    g["metal"].convex(xf(block(-0.02, 0.02, 0.05, 0.1, 0.02, 0.16, 0.006), rot, origin))
    g["glass"].convex(xf(block(-0.015, 0.015, 0.06, 0.09, 0.16, 0.165, 0.0), rot, origin))
    muzzle_pos = b1
    if launcher:
        # Launcher tube resting on the right shoulder, pointing forward, with sight and grip.
        t0, t1 = np.array([0.2, 1.53, -0.55]), np.array([0.2, 1.53, 0.62])
        g["gear"].cylinder(tuple(t0), tuple(t1), 0.055, segments=12)
        g["metal"].cylinder(tuple(t1), tuple(t1 + [0, 0, 0.05]), 0.065, segments=12)
        g["metal"].cylinder(tuple(t0 - [0, 0, 0.05]), tuple(t0), 0.07, segments=12)
        g["metal"].convex(block(0.12, 0.17, 1.55, 1.63, 0.05, 0.2, 0.01))
        g["glass"].convex(block(0.125, 0.165, 1.57, 1.61, 0.2, 0.205, 0.0))
        g["metal"].convex(block(0.18, 0.22, 1.4, 1.5, 0.1, 0.16, 0.01))
        # Two spare rockets in a bag on the back.
        for sx in (-0.07, 0.07):
            g["gear"].cylinder((sx, 1.05, -0.3), (sx, 1.6, -0.3), 0.05, segments=8)
            g["team"].convex(ellipsoid((sx, 1.62, -0.3), (0.045, 0.06, 0.045), 3, 8))
        muzzle_pos = tuple(t1 + [0, 0, 0.05])

    def shade(pos, nrm):
        base = weathering(0.0, 0.35, 1.8)(pos, nrm)
        base[:, 3] = np.clip(base[:, 3] + 0.15, 0.4, 1.0)   # people are small: keep creases light
        return base

    muzzle = m.node("muzzle", tuple(muzzle_pos))
    root = m.node("at_soldier" if launcher else "rifleman", mesh=m.mesh({mats[k]: gg for k, gg in g.items()}, shade), children=[muzzle])
    m.save(path, root)


def make_spg(path):
    """Varkov 152 mm self-propelled gun: long tracked hull, big boxy rear turret, very long barrel."""
    m = Model()
    mats = vehicle_materials(m)
    hull = geos(mats)
    running_gear(hull, 1.5, 0.55, 7.2, 7, 0.34, -3.5, 3.3)

    # Lower hull and a flat upper deck; the engine sits at the front, the fighting compartment at the rear.
    hull["camo"].convex(np.vstack([block(-1.2, 1.2, 0.42, 1.1, -3.7, 3.0, 0.04),
                                   [(sx * 1.1, 1.05, 3.85) for sx in (-1, 1)], [(sx * 1.0, 0.6, 3.5) for sx in (-1, 1)]]))
    hull["camo"].convex(bevel_corners([(sx * x, y, z) for sx in (-1, 1) for (x, y, z) in
                                       ((1.62, 1.05, -3.8), (1.6, 1.62, -3.8), (1.6, 1.62, 2.2), (1.62, 1.05, 3.9),
                                        (1.2, 1.3, 3.95))], 0.05))
    for side in (-1, 1):
        for k in range(6):
            z0 = -3.7 + k * 1.2
            xa, xb = sorted((side * 1.62, side * 1.67))
            hull["camo"].convex(block(xa, xb, 0.62, 1.05, z0, z0 + 1.15, 0.012))
        xa, xb = sorted((side * 1.67, side * 1.685))
        hull["team"].convex(block(xa, xb, 0.76, 0.9, -2.8, 1.5, 0.0))
        hull["glass"].cylinder((side * 1.2, 1.4, 3.7), (side * 1.2, 1.4, 3.82), 0.07, segments=10)
    # Engine grilles, spade at the rear, travel lock on the bow for the barrel.
    for k in range(6):
        z = 2.4 + k * 0.2
        hull["metal"].convex(block(-0.9, 0.9, 1.6, 1.65, z, z + 0.12, 0.01))
    hull["metal"].convex(block(-1.3, 1.3, 0.3, 0.9, -4.0, -3.85, 0.02))
    hull["metal"].convex(block(-0.12, 0.12, 1.6, 2.4, 3.45, 3.6, 0.02))
    hull["metal"].convex(block(-0.25, 0.25, 2.3, 2.45, 3.4, 3.65, 0.02))

    # ---------------- turret: tall armoured box with a sloped front and a rear stowage basket.
    tur = geos(mats)
    tur["camo"].convex(bevel_corners([(sx * x, y, z) for sx in (-1, 1) for (x, y, z) in
                                      ((1.55, 0.0, -2.2), (1.45, 1.35, -2.2), (1.55, 0.0, 1.0), (1.4, 1.35, 0.6),
                                       (1.0, 0.0, 1.6), (0.9, 0.9, 1.5))], 0.06))
    tur["team"].cylinder((0.75, 1.35, -0.8), (0.75, 1.4, -0.8), 0.32, segments=16)
    tur["team"].cylinder((-0.75, 1.35, -1.3), (-0.75, 1.4, -1.3), 0.28, segments=16)
    tur["metal"].cylinder((0.75, 1.4, -0.8), (0.75, 1.6, -0.8), 0.3, 0.27, segments=16)
    tur["metal"].cylinder((0.75, 1.62, -0.55), (0.75, 1.62, 0.55), 0.025, segments=6)   # roof machine gun
    for side in (-1, 1):
        smoke_launchers(tur, side * 1.4, 1.0, 0.4, side, count=4)
        xa, xb = sorted((side * 1.5, side * 1.7))
        tur["camo"].convex(block(xa, xb, 0.25, 0.9, -1.8, -0.4, 0.03))
    for x in (-1.3, 1.3):
        tur["metal"].convex(block(x - 0.03, x + 0.03, 0.4, 0.95, -2.75, -2.2, 0.0))
    tur["metal"].convex(block(-1.33, 1.33, 0.92, 0.97, -2.78, -2.72, 0.0))
    tur["gear"].convex(bevel_corners([(sx * 1.2, y, z) for sx in (-1, 1) for y in (0.45, 0.85) for z in (-2.7, -2.25)], 0.1))
    antenna(tur, -1.2, 1.35, -2.0, 2.6)

    # ---------------- gun: long 152 mm barrel with a big double-baffle muzzle brake.
    gun = geos(mats)
    gun["camo"].convex(block(-0.55, 0.55, -0.4, 0.4, -0.3, 0.5, 0.06))
    gun["camo"].cylinder((0, 0, 0.5), (0, 0, 2.5), 0.22, 0.2, segments=18)
    gun["metal"].cylinder((0, 0, 2.5), (0, 0, 3.3), 0.24, 0.24, segments=18)
    gun["camo"].cylinder((0, 0, 3.3), (0, 0, 6.4), 0.17, 0.16, segments=18)
    gun["metal"].convex(block(-0.3, 0.3, -0.2, 0.2, 6.4, 6.9, 0.04))
    for z in (6.5, 6.75):
        gun["metal"].convex(block(-0.32, 0.32, -0.22, 0.22, z, z + 0.06, 0.01))

    muzzle = m.node("muzzle", (0, 0, 6.9))
    barrel = m.node("barrel", (0, 0.8, 1.2), m.mesh({mats[k]: g for k, g in gun.items()}, weathering(2.55, 1.3, 3.2)), [muzzle])
    turret = m.node("turret", (0, 1.62, -1.6), m.mesh({mats[k]: g for k, g in tur.items()}, weathering(1.62, 1.3, 3.2)), [barrel])
    root = m.node("spg", mesh=m.mesh({mats[k]: g for k, g in hull.items()}, weathering(0.0, 1.3, 3.2)), children=[turret])
    m.save(path, root)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "assets", "models", "varkov")
    os.makedirs(out, exist_ok=True)
    models = (("mbt_heavy", make_tank), ("ifv", make_ifv), ("rifleman", make_rifleman),
              ("at_soldier", lambda p: make_rifleman(p, launcher=True)), ("spg", make_spg))
    for name, fn in models:
        path = os.path.join(out, name + ".glb")
        fn(path)
        print("wrote", os.path.normpath(path), os.path.getsize(path) // 1024, "KB")


if __name__ == "__main__":
    main()
