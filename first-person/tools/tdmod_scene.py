#!/usr/bin/env python3
"""Reader/writer for the engine's compressed binary scene (assets/bin/*.bin format).

Layout (little endian), as established from the built-in maps and the
Map Foundry v0.2 converter:

  header      104 fixed bytes, skybox cstring, 130 fixed bytes, ambience
              cstring, f32 volume, u32 n, n * (f32 x, f32 z) boundary polygon,
              34 fixed bytes
  u32 palette count, then per palette 10753 bytes (material i = 34 bytes at i*34:
              type u8, rgb f32 x3 at +1, alpha f32 at +13, emissive f32 at +29)
  u32 registry count, then count * (cstring key, cstring value)
  u32 root count, then entities:
              u8 type (1 body, 2 shape, 3 light, 4 location, 5 water, 7 joint,
              8 vehicle, 9 wheel, 11 trigger), u32 id, u8 ntags,
              ntags * (cstring, cstring), cstring name, payload, u32 child
              count, children, u32 0xbeefbeef
  body payload 56 bytes; light payload 99 bytes + cstring + 8 bytes;
  shape payload 66-byte header (u8 version, f32 pos[3], f32 quat xyzw[4], ...,
              u32 palette at +41, f32 pos copy at +45), u8 mode (1 = RLE), u32
              dims x3, u32 rle length, rle (count-1, value) byte pairs, u32 palette,
              f32 voxel scale, 8 bytes.
  location / water / joint (ball, hinge, prismatic, rope) / vehicle / wheel /
              trigger payloads: LAYOUTS below, decoded from the engine's own
              reader (docs/SCENE-ENTITIES.md).

Enemy (6), screen (10) and script (12) entities are refused, not guessed; scripts
are never loaded. .tdmod scenes (validate) still allow only bodies, shapes and
lights until the other types have been checked in the engine (MOD_TYPES).
"""
import base64
import math
import struct
import zlib

import numpy as np

MAX_COMPRESSED = 256 * 1024 ** 2
MAX_RAW = int(__import__("os").environ.get("TDMOD_MAX_RAW_MIB", "512")) * 1024 ** 2
MAX_SHAPES = 100000  # the engine reads a list (an entity's children too) of at most 100,000
MAX_PALETTES = 8192  # the engine loads 8,194 (tested); the scene stores a u32 index
MAX_LIGHTS = 128
MAX_DENSE = 24 * 1024 ** 2
MAX_DEPTH = 64
SENTINEL = 0xBEEFBEEF
SHAPE_PHYSICAL = 0x10  # shape header +31 flags: Visible 0x20, Physical 0x10, Small 8, Large 4, Dynamic 2, Static 1
PALETTE_SIZE = 10753
HEAD_PRE = 104
HEAD_MID = 130
HEAD_TAIL = 34

_PALETTE_Z = (
    "eNrt2ndwlEUYx/GAKPaKvaGiomLvyu1GRUXF3lBRsffesQUUCAhJaCEECBBCDxAghBBaQEqAgAECUkILAUJVQTCEAH6fl9k/"
    "1H0uMxkdHTxmPjAjv9zdu+XZZ0+ioir7VSM+7mib0vNM2y3pFNskvrqV/zgnv1HIBarVWFNcbEaNHGkG9O9vag2r6UnIzyd1"
    "PdkuLHxESXRNTDR7KipMzx49TFRUzJ8SMbZajTaxseanrVvN+nXrlNcYkZFhxmRlBa/jT8grZY662rpX/eu7yO/J3U4Nk1gw"
    "f77p1PF426d3b88nlXcZm51t9u3da9q3a6ckhqanmw2lpaZ5TIyS6JuaalauWGG2bH5TfY16ZvWqVWbQwLpKghkzozMzTZfO"
    "tZRE85io4FNK0p/YtHFjMOoTxtdXEjOmTw/G44e5c5XE1i1v2cm50WZExhVKIneStfIp+6XVURI9up9u28QeauYVFIT8CZn5"
    "HxctMr/8/K6SmDvnXjtyxJVW1qo/MaD/BTaxy4lWVrI/8V3bw23rVofYJYsbK4k5+fnBqA8aODDM+pDV06VzZyXRLy0tmJc9"
    "FV8oiU4dO5odv35o9M8hPyv7TZ+59CGX2PbtjrRDBg9WEml9z7OxrWtaWY3+hOwmGTF9THPG3mhbtTzYylP7E10TT2I8F4cZ"
    "j+3bthn5lBtKX1US8v4yHvoKWl5UJGtD5kVZH/IOY7NvCLOCZExbfluD2autJOYVPGBm5uWF2Jn1/Ynd5eXBjpo9a5bySWVX"
    "LywsDFaRvucmjB9veqWkKAmpto7+Go4/MXzYMONoa72RcfwJ2bOOPh6OPyHni+NPMOLGqeqzyAnk+BO7yj41jj8hK8fRxiM2"
    "5PgT43Jusql9zrHftKiuzFzG8MttQvwxYfZt715nW9ap7Z6crCTk1aVS6RXm+ylTgrGQGuJPdEhIMMuLmoQ5PVavahqcT+xu"
    "5WlHZ15j5BTqlpQU0udWuoKZeQ3D1CDpMOTM1Z7l1iAxbepUJSFVTk4wffbljJNdqT9t39RzrZxA1FS1rtexa0tKeJ4zwtRk"
    "qXYyLno9dfyJ7smnWUfdldbxJ6RCOf6E1C/Hn5AT0PEn5BR0tPO2rXG0d6lrHe1daltH7ZSs40/I+eRUdTykYjt6D+P4E9Om"
    "NjCOvhukR/Z30q6HkV5Z7y1ln0iV009TOYk7JBzLeZkd0nrLmBA7O0TnV18b08ZG+kJ9rVe+Cls0r2YdfTxkBUqV8XT00ft7"
    "S+mn5Nz2v4bUUqmUepVatnRpUCl5HiUxOTc3mDX9bJCuU/oP/WyQnlDqKZVXSawteTGoLuwoJSEVSn5efxbp1qTP1nttZl7O"
    "F2VMXS2Uz6Gf+1mjr7UyHvoak1uBrFG9u/jjVVUbUxk1uT3q4+FU9V3kWRy9Ssl5q9/4uB1ZufHFx8WFqadyourni+xq2U36"
    "zPG3VnaTfs5V/rR/R0JmXnqQuPZHKSO2dMkTwYmu18Ipk2+RW6PV15isU0fr6CuMo/UfDe3ECSE7Jus6q69Tmd9eKWdZfX3I"
    "WSt3/qr2llIZHH2NySqSO64/kTfjTlu44OFAVWdu+rTbreNPsO+to92SCoyj1bESI32Q3Nr0Tmloej0rf1Z1V06aODE4W/R5"
    "kW9qpDLon7TyzmBcTo5xtI4t2Tj/3PrYVVYWcqp6f6l8fWzf9n6wAqlFymvs3PGRlVsO91wlUfbbJ1Z2lX6+lO/6zMrO1Dvp"
    "vXu+lO8brX5/ke8bpNOhFlntzI4OKrZ+s5DbgNxM9JvngvkPybdFVuqZP7FyxTN2TfHztmTNC0qiaNlTjFZTW7z6OauPx+7y"
    "ZgF/YvOmN6j8bwf8idL1r1hH7dis40/I6SW3PXZU6N88XyKJAzQR/R9JROYlkogkIolIIpKIJA6ghNyg5ban3F+i938DL3dT"
    "5f9GRu//VwT5s++x8s2inpCOXvn+42/rP2Js2ES14HdUx0Hyzz1wMA5BTRyKw3A4jsCROApH4xgci+NwPE5ALZyIk3AyTsGp"
    "OA2n4wycibNwNmrjHJyL81AH5+MCXIi6uAgX4xLUw6W4DJfjClyJq3A1rsG1uA7X4wbciJtwM+pDHp+Ji5LhiMYtuBW3oQFu"
    "xx24Ew1xF+7GPWiEe3Ef7scDeBAP4WE8gkfxGB5HYzyBJ/EUmuBpPINn0RTP4Xm8gBfxEl7GK3gVr+F1vIE38Rbexjt4F+/h"
    "fXyAD/ERPsYn+BSfoRk+xxf4El/ha1kTaI4W+AbfoiVaoTVi0QZt8R3aoT3iEI8EdEBHdEJndEEiuiIJ3ZCM7uiBnkhBL/RG"
    "H6SiL9LQD/0xAAMxCIMxBOkYimEYjgyMwEiMQiZGIwtjkI2xyME4jMcETMQk5GIypuB7TMU0TMcM5GEmZmE28mUHYS5+QAHm"
    "YT4WoBALsQg/YjGWYCmWoQjLsQIrsQqrUYw1KMFarMN6lGIDNmITNmMLtuIn/IxfsA3b8St2YCd+Qxl2oRy7UYE92It9rgpE"
    "9n9k/0f2//9y//8ON2sRbg=="
)

_REGISTRY_Z = (
    "eNp1k91OxCAQhedRfAK0/ntlsonx1ugTUDoWshQqUHf37aVL2QLFmwa+OXNmBugrAPR0wPAlI3U8WZJRW7ghNwuR9IQG0g3h"
    "SKVPaXINGQXbC9VDTntD23aLHTf6sMWzxy9ywSQWEUbVbFXRO2p6dFv5ZNFpLaEpA0I5NJRVUmKk3sJcrEPL8tMQnZznyKv4"
    "2nUPH7DMIKryPOZOlVYYL8ILu6iJVtkuXsPlqjocpT7FHOkbkKIDh9Yl5HzZHXX0+rz1XyTHQQaFP4GfyQ8pNe3iQMyfBqxL"
    "woWzscZAR7isCCrayrXpGX3TDtcGzzOuS8L0pBw0SZQ0YL1FjwlawIYQNT/hr1J+C3Y09ORHSTMiqrDFZ5t0B3h0/monYbn/"
    "BdZAhv/hwfWtbnAPrdQHpw3jCV1ZDQbDXSXvASzXrp+ygReyRcu4m4xH8C9R7RMS9iUI+R+F9glGMWKrhzbVR1Rhi43fXRVZ"
    "z5A3VoxxGeE9U71AYVMWXovucqF/f0azPbqELWBDgsFniP4BIrvT9w=="
)

_TEMPLATE_HEADER = bytes.fromhex("00000000000048430000c84200004843000000000000c842000000000000000000000000000000000000803f0000000000009041000034420000000000000000000000000000803f00000000db0f49c00000000000000000000000000000803f0000803f00000000646174612f656e762f6461772e646473000000803f0000803f0000803f0000803f00000000f3fca53ef3fca53ef5d8203e0000000017b7513f73d7123f0000803f00000000000020423333333f0000803f010000803f0000003f3333d33f85eb513f85eb513f1f85eb3e0ad7a33e000000000000dc420000fa43cdcccc3e0000804000000000000000000ad7a33c00000000016f7574646f6f722f6669656c642e6f6767000000803f040000000000d2c20000d2c20000d2420000d2c20000d2420000d2420000d2c20000d24201000000ca090000c6cb4c3d2c33d33f6166263f0000204100000000000000000000")
_MID = {
    "day": bytes.fromhex("0000803f0000803f0000803f0000803f00000000f3fca53ef3fca53ef5d8203e0000000017b7513f73d7123f0000803f00000000000020420000803f0000803f010000803f0000803f0000a0400000803f52b81e3fec51383f9a99593f0000000000004842000016430000803f0000804000000000000000000ad7a33c0000000001"),
    "dawn": bytes.fromhex("0000803f0000803f0000803f0000803f00000000f3fca53ef3fca53ef5d8203e0000000017b7513f73d7123f0000803f00000000000020423333333f0000803f010000803f0000003f3333d33f85eb513f85eb513f1f85eb3e0ad7a33e000000000000dc420000fa43cdcccc3e0000804000000000000000000ad7a33c0000000001"),
    "sunset": bytes.fromhex("cdcc4c3fcdcc4c3f0000803f0000803ff3665fc0f3fca53ef3fca53ef5d8203e6de2b33e200ac73d8d626e3f0000803f00000000000020420000003f0000803f010000803f0000803f0000a0400000803f0000003fcdcccc3e9a99993e0000000000004842000016430000803f0000804000000000000000000ad7a33c0000000001"),
}
_SKY = {"day": "data/env/day.dds", "dawn": "data/env/daw.dds", "sunset": "data/env/sunset.dds"}
_SHAPE_HDR = bytes.fromhex("009a9999c0000000009a99c9c00000000000000000000000000000803f000035000000803f0000803f000000009a9999c0000000009a99c9c0000000000000803f00")
_BODY = bytes.fromhex("000000000000000000000000000000000000000000000000000000803f000000000000000000000000000000000000000000000000000000")
_LIGHT = bytes.fromhex("0101cdcc0c416666b640cdccacc10000000000000000000000000000803f00001041000050409a99593f0000803f3333f340ae47613e0000000000000000000000000000000000000000cdcc4c3e0000004100000000000000000000000000cdcc4c3e000000000000000000")

# Header "mid" blocks taken from built-in maps. Offsets are relative to the start
# of the mid block. Identified by comparing the built-in scenes (see report):
# fog colour f32x3 at +69 and fogParams (start, end, amount, exponent) at +89.
MID_FOG_COLOR = 81
MID_FOG_PARAMS = 97
MID_SCALAR = 56      # 1.0 day, 0.7 dawn, 0.5 sunset (meaning not identified)
SPAWN_POS = 44       # header offsets (pre block)
SPAWN_QUAT = 56
_ENV_CACHE = {}


class SceneError(Exception):
    pass


def template_palette():
    return zlib.decompress(base64.b64decode(_PALETTE_Z))


def template_registry():
    """Registry block bytes including the leading count."""
    return zlib.decompress(base64.b64decode(_REGISTRY_Z))


def cstr(s):
    return s.encode("utf-8") + b"\0"


def quat_from_matrix(m):
    """Row-major 3x3 -> (x, y, z, w), same formula as the Map Foundry converter."""
    t = m[0] + m[4] + m[8]
    if t > 0:
        s = math.sqrt(t + 1) * 2
        return [(m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, s / 4]
    if m[0] > m[4] and m[0] > m[8]:
        s = math.sqrt(1 + m[0] - m[4] - m[8]) * 2
        return [s / 4, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s]
    if m[4] > m[8]:
        s = math.sqrt(1 + m[4] - m[0] - m[8]) * 2
        return [(m[1] + m[3]) / s, s / 4, (m[5] + m[7]) / s, (m[2] - m[6]) / s]
    s = math.sqrt(1 + m[8] - m[0] - m[4]) * 2
    return [(m[2] + m[6]) / s, (m[5] + m[7]) / s, s / 4, (m[3] - m[1]) / s]


def matrix_from_quat(q):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    return [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
            2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
            2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]


# ---------------------------------------------------------------- RLE
def rle_encode(dense):
    """dense: 1-D uint8 array -> bytes of (count-1, value) pairs, runs capped at 256."""
    d = np.ascontiguousarray(dense, dtype=np.uint8).ravel()
    n = d.size
    if n == 0:
        raise SceneError("empty voxel array")
    starts = np.flatnonzero(np.concatenate(([True], d[1:] != d[:-1])))
    lens = np.diff(np.concatenate((starts, [n])))
    vals = d[starts]
    chunks = (lens + 255) // 256
    rv = np.repeat(vals, chunks)
    first = np.cumsum(chunks) - chunks
    rl = np.full(rv.size, 256, dtype=np.int64)
    last = first + chunks - 1
    rl[last] = lens - (chunks - 1) * 256
    out = np.empty(rv.size * 2, dtype=np.uint8)
    out[0::2] = (rl - 1).astype(np.uint8)
    out[1::2] = rv
    return out.tobytes()


def rle_decode(rle, volume):
    a = np.frombuffer(rle, dtype=np.uint8)
    if a.size % 2:
        raise SceneError("RLE length is odd")
    counts = a[0::2].astype(np.int64) + 1
    if int(counts.sum()) != volume:
        raise SceneError("RLE expands to %d voxels but dims need %d" % (int(counts.sum()), volume))
    return np.repeat(a[1::2], counts)


# ---------------------------------------------------------------- model
class Header:
    def __init__(self, pre, sky, mid, ambience, volume, poly, tail):
        self.pre, self.sky, self.mid = bytearray(pre), sky, bytearray(mid)
        self.ambience, self.volume, self.poly, self.tail = ambience, volume, list(poly), bytes(tail)

    def pack(self):
        out = [bytes(self.pre), cstr(self.sky), bytes(self.mid), cstr(self.ambience),
               struct.pack("<fI", self.volume, len(self.poly))]
        out += [struct.pack("<ff", x, z) for x, z in self.poly]
        out.append(self.tail)
        return b"".join(out)

    def f(self, off):
        return struct.unpack_from("<f", self.pre, off)[0]

    @property
    def spawn_pos(self):
        return list(struct.unpack_from("<3f", self.pre, SPAWN_POS))

    @spawn_pos.setter
    def spawn_pos(self, v):
        struct.pack_into("<3f", self.pre, SPAWN_POS, *v)

    @property
    def spawn_quat(self):
        return list(struct.unpack_from("<4f", self.pre, SPAWN_QUAT))

    @spawn_quat.setter
    def spawn_quat(self, v):
        struct.pack_into("<4f", self.pre, SPAWN_QUAT, *v)

    @property
    def fog_color(self):
        return list(struct.unpack_from("<3f", self.mid, MID_FOG_COLOR))

    @fog_color.setter
    def fog_color(self, v):
        struct.pack_into("<3f", self.mid, MID_FOG_COLOR, *v)

    @property
    def fog_params(self):
        return list(struct.unpack_from("<4f", self.mid, MID_FOG_PARAMS))

    @fog_params.setter
    def fog_params(self, v):
        struct.pack_into("<4f", self.mid, MID_FOG_PARAMS, *v)

    @property
    def mid_scalar(self):
        return struct.unpack_from("<f", self.mid, MID_SCALAR)[0]

    @mid_scalar.setter
    def mid_scalar(self, v):
        struct.pack_into("<f", self.mid, MID_SCALAR, v)


class Entity:
    def __init__(self, type_, id_, tags=None, name="", payload=b"", children=None):
        self.type, self.id, self.tags, self.name = type_, id_, list(tags or []), name
        self.payload = payload
        self.children = list(children or [])

    def pack(self):
        out = [bytes([self.type]), struct.pack("<I", self.id), bytes([len(self.tags)])]
        for k, v in self.tags:
            out += [cstr(k), cstr(v)]
        out.append(cstr(self.name))
        out.append(self.payload)
        out.append(struct.pack("<I", len(self.children)))
        out += [c.pack() for c in self.children]
        out.append(struct.pack("<I", SENTINEL))
        return b"".join(out)

    def walk(self):
        yield self
        for c in self.children:
            yield from c.walk()


class Shape(Entity):
    """type 2. payload is rebuilt from hdr / dims / rle / palette / scale."""

    def __init__(self, id_, hdr, dims, rle, palette, scale, tail=b"\xff" * 8, tags=None, name=""):
        super().__init__(2, id_, tags, name)
        self.hdr, self.dims, self.rle, self.palette, self.scale, self.tail = bytearray(hdr), tuple(dims), rle, palette, scale, tail

    @property
    def pos(self):
        return list(struct.unpack_from("<3f", self.hdr, 1))

    @property
    def quat(self):
        return list(struct.unpack_from("<4f", self.hdr, 13))

    @property
    def volume(self):
        return self.dims[0] * self.dims[1] * self.dims[2]

    def voxels(self):
        """uint8 array shaped (dz, dy, dx)."""
        dx, dy, dz = self.dims
        return rle_decode(self.rle, self.volume).reshape(dz, dy, dx)

    def set_voxels(self, arr):
        self.rle = rle_encode(arr)

    @property
    def payload(self):
        return (bytes(self.hdr) + b"\x01" + struct.pack("<3I", *self.dims) + struct.pack("<I", len(self.rle))
                + self.rle + (struct.pack("<I", self.palette) if self.rle else b"")
                + struct.pack("<f", self.scale) + self.tail)

    @payload.setter
    def payload(self, _v):
        pass


# ------------------------------------------- payloads of locations, water, joints, cars
# Decoded 2026-11-20 from the engine's reader (readEntity, x86_64 0x15b530): the reader
# cursor was traced while the real engine parsed test.bin (tools/harness/entity_trace.cpp)
# and every such entity in test.bin re-serialises byte for byte. Field meanings, what the
# engine ignores and the XML each field comes from: docs/SCENE-ENTITIES.md.
# Kinds: u8, u32, f32, vec2, vec3, vec4 (quaternion x y z w, or RGBA), str (NUL-ended),
# ("list", kind) = u32 count, then that many items (kind may be a field list).
LOCATION, WATER, ENEMY, JOINT, VEHICLE, WHEEL, SCREEN, TRIGGER, SCRIPT = 4, 5, 6, 7, 8, 9, 10, 11, 12
TYPE_NAMES = {1: "body", 2: "shape", 3: "light", 4: "location", 5: "water", 6: "enemy", 7: "joint",
              8: "vehicle", 9: "wheel", 10: "screen", 11: "trigger", 12: "script"}
BALL, HINGE, PRISMATIC, ROPE = 1, 2, 3, 4
# Allowed in .tdmod scenes (validate): bodies, shapes, lights and, since obey mode (map
# loader rewrite step 2), locations, water, joints/ropes, vehicles and wheels. Triggers,
# screens and scripts drive mod Lua, which never runs; enemies are not a valid type.
MOD_TYPES = (1, 2, 3, LOCATION, WATER, JOINT, VEHICLE, WHEEL)
MAX_LIST = 100000      # the engine refuses longer lists (count < 0x186a1)
MAX_STR = 4096         # and longer strings
# Caps for those types in mods (test.bin: 435 joints, ropes up to 212 knots, a semi with
# 12 wheels; the shim's car code handles 255 cars of up to 32 wheels; the engine loads 300).
MAX_JOINTS = 20000
MAX_KNOTS = 1024
MAX_VEHICLES = 255
MAX_WHEELS = 32
MAX_WATERS = 64
MAX_WATER_VERTICES = 4096
MAX_LOCATIONS = 10000

_TRANSFORM = [("pos", "vec3"), ("rot", "vec4")]
LAYOUTS = {
    LOCATION: [("flags", "u8")] + _TRANSFORM,
    WATER: [("flags", "u8")] + _TRANSFORM + [
        ("depth", "f32"), ("wave", "f32"), ("ripple", "f32"), ("motion", "f32"), ("foam", "f32"),
        ("vertices", ("list", "vec2"))],
    JOINT: [
        ("joint_type", "u32"), ("shape_a", "u32"), ("shape_b", "u32"), ("pos_a", "vec3"), ("pos_b", "vec3"),
        ("axis_a", "vec3"), ("axis_b", "vec3"), ("connected", "u8"), ("collide", "u8"),
        ("rot_strength", "f32"), ("rot_spring", "f32"), ("hinge_rot", "vec4"), ("limit_min", "f32"),
        ("limit_max", "f32"), ("max_velocity", "f32"), ("strength", "f32"), ("size", "f32")],
    VEHICLE: [("flags", "u8"), ("body", "u32")] + _TRANSFORM + [
        ("pos2", "vec3"), ("rot2", "vec4"), ("wheels", ("list", "u32")),
        ("topspeed", "f32"), ("reverse_speed", "f32"), ("spring", "f32"), ("damping", "f32"),
        ("acceleration", "f32"), ("strength", "f32"), ("friction", "f32"), ("max_steer", "f32"),
        ("handbrake", "u8"), ("antispin", "f32"), ("steerassist", "f32"), ("assist_multiplier", "f32"),
        ("antiroll", "f32"), ("sound", "str"), ("sound_pitch", "f32"),
        ("camera", "vec3"), ("player", "vec3"), ("exit", "vec3"), ("propeller", "vec3"),
        ("difflock", "f32"), ("health", "f32"), ("voxel_count", "u32"), ("refs", ("list", "u32")),
        ("exhausts", ("list", _TRANSFORM)),
        ("vitals", ("list", [("body", "u32"), ("pos", "vec3"), ("radius", "f32"), ("voxel_count", "u32")])),
        ("bounds", "f32")],
    WHEEL: [("flags", "u8"), ("vehicle", "u32"), ("vehicle_body", "u32"), ("body", "u32"), ("shape", "u32")]
    + _TRANSFORM + [
        ("pos2", "vec3"), ("rot2", "vec4"), ("steer", "f32"), ("drive", "f32"), ("travel_min", "f32"),
        ("travel_max", "f32"), ("radius", "f32"), ("width", "f32"), ("angular_speed", "f32"),
        ("extra_a", "f32"), ("extra_b", "f32")],
    TRIGGER: [("flags", "u8")] + _TRANSFORM + [
        ("trigger_type", "u32"), ("radius", "f32"), ("size", "vec3"), ("height", "f32"),
        ("points", ("list", "vec2")), ("sound", "str"), ("sound_ramp", "f32"), ("trigger_flag", "u8"),
        ("sound_volume", "f32")],
}
# Joint type 4 (rope) continues with these.
ROPE_LAYOUT = [
    ("color", "vec4"), ("rope_unused", "f32"), ("rope_strength", "f32"), ("rope_maxstretch", "f32"),
    ("rope_length", "f32"), ("segment_length", "f32"), ("rope_active", "u8"),
    ("knots", ("list", [("pos", "vec3"), ("old_pos", "vec3")]))]
_FMT = {"u8": ("<B", 1), "u32": ("<I", 4), "f32": ("<f", 4), "vec2": ("<2f", 8), "vec3": ("<3f", 12), "vec4": ("<4f", 16)}


def _fixed_size(kind):
    if isinstance(kind, list):
        sizes = [_fixed_size(k) for _, k in kind]
        return None if None in sizes else sum(sizes)
    if isinstance(kind, tuple) or kind == "str":
        return None
    return _FMT[kind][1]


def _read_kind(r, kind, where):
    if isinstance(kind, list):
        return _read_fields(r, kind, where)
    if isinstance(kind, tuple):
        n = r.u32()
        if n > MAX_LIST:
            raise SceneError("%s lists %d items (the engine allows %d)" % (where, n, MAX_LIST))
        size = _fixed_size(kind[1])
        r.need(n * (size or 1))
        return [_read_kind(r, kind[1], where) for _ in range(n)]
    if kind == "str":
        s = r.cstr()
        if len(s.encode("utf-8")) >= MAX_STR:
            raise SceneError("%s is longer than %d bytes" % (where, MAX_STR))
        return s
    fmt, size = _FMT[kind]
    v = struct.unpack(fmt, r.take(size))
    if kind in ("u8", "u32"):
        return v[0]
    if not all(math.isfinite(x) for x in v):
        raise SceneError("%s is not a finite number" % where)
    return v[0] if kind == "f32" else list(v)


def _read_fields(r, layout, where):
    return {name: _read_kind(r, kind, where + " " + name) for name, kind in layout}


def _pack_kind(kind, v):
    if isinstance(kind, list):
        return _pack_fields(kind, v)
    if isinstance(kind, tuple):
        if len(v) > MAX_LIST:
            raise SceneError("a list of %d items is over the engine's %d" % (len(v), MAX_LIST))
        return struct.pack("<I", len(v)) + b"".join(_pack_kind(kind[1], x) for x in v)
    if kind == "str":
        return cstr(v)
    return struct.pack(_FMT[kind][0], *(v if isinstance(v, (list, tuple)) else (v,)))


def _pack_fields(layout, f):
    return b"".join(_pack_kind(kind, f[name]) for name, kind in layout)


def read_payload(r, typ, ident):
    where = "%s %d" % (TYPE_NAMES[typ], ident)
    f = _read_fields(r, LAYOUTS[typ], where)
    if typ == JOINT:
        if f["joint_type"] not in (BALL, HINGE, PRISMATIC, ROPE):
            raise SceneError("%s has joint type %d (known: 1 ball, 2 hinge, 3 prismatic, 4 rope)" % (where, f["joint_type"]))
        if f["joint_type"] == ROPE:
            f.update(_read_fields(r, ROPE_LAYOUT, where))
    return f


def pack_payload(typ, f):
    out = _pack_fields(LAYOUTS[typ], f)
    if typ == JOINT and f["joint_type"] == ROPE:
        out += _pack_fields(ROPE_LAYOUT, f)
    return out


class Record(Entity):
    """Types in LAYOUTS (location, water, joint, vehicle, wheel, trigger). The payload is
    packed from the field dict self.f; field names are the LAYOUTS / ROPE_LAYOUT names."""

    def __init__(self, type_, id_, fields, tags=None, name="", children=None):
        super().__init__(type_, id_, tags, name, children=children)
        self.f = fields

    @property
    def payload(self):
        return pack_payload(self.type, self.f)

    @payload.setter
    def payload(self, _v):
        pass


def reference_problems(scene):
    """Entity ids a joint, wheel or vehicle points at must exist with the right type
    (a joint end may be 0: not attached). Returns a list of messages."""
    kind = {e.id: e.type for e in scene.entities()}
    out = []

    def need(e, field, ident, typ, zero_ok=False):
        if ident == 0 and zero_ok:
            return
        if kind.get(ident) != typ:
            out.append("%s %d: %s %d is not a %s in this scene" % (TYPE_NAMES[e.type], e.id, field, ident, TYPE_NAMES[typ]))

    for e in scene.entities():
        if not isinstance(e, Record):
            continue
        f = e.f
        if e.type == JOINT:
            need(e, "shape_a", f["shape_a"], 2, True)
            need(e, "shape_b", f["shape_b"], 2, True)
        elif e.type == WHEEL:
            need(e, "vehicle", f["vehicle"], VEHICLE)
            need(e, "vehicle_body", f["vehicle_body"], 1)
            need(e, "body", f["body"], 1)
            need(e, "shape", f["shape"], 2)
        elif e.type == VEHICLE:
            need(e, "body", f["body"], 1)
            for w in f["wheels"]:
                need(e, "wheel", w, WHEEL)
            for b in f["refs"]:
                need(e, "ref", b, 1)
            for v in f["vitals"]:
                need(e, "vital body", v["body"], 1)
    return out


def _finite(v):
    if isinstance(v, float):
        return math.isfinite(v)
    if isinstance(v, (list, tuple)):
        return all(_finite(x) for x in v)
    if isinstance(v, dict):
        return all(_finite(x) for x in v.values())
    return True


def mod_entity_problems(scene):
    """Rules a .tdmod scene's locations, water, joints, vehicles and wheels must also meet:
    finite numbers, the caps above, and the tree the game's own scenes use (test.bin):
    water, locations, joints and vehicles are roots; a vehicle's chassis body is its
    child; a wheel is a child of its chassis body and holds exactly its own body, which
    holds its shape. Returns a list of messages."""
    out = []
    parent = {}
    for r in scene.roots:
        for e in r.walk():
            for c in e.children:
                parent[c.id] = e
    byid = {e.id: e for e in scene.entities()}
    count = {}
    for e in scene.entities():
        if not isinstance(e, Record):
            continue
        name = "%s %d" % (TYPE_NAMES[e.type], e.id)
        f = e.f
        count[e.type] = count.get(e.type, 0) + 1
        if not _finite(f):
            out.append(name + ": a number is not finite")
        if e.type in (LOCATION, WATER, JOINT, VEHICLE) and e.id in parent:
            out.append(name + ": must be a root entity")
        if e.type == JOINT and f["joint_type"] == ROPE and len(f["knots"]) > MAX_KNOTS:
            out.append("%s has %d knots (limit %d)" % (name, len(f["knots"]), MAX_KNOTS))
        elif e.type == WATER and len(f["vertices"]) > MAX_WATER_VERTICES:
            out.append("%s has %d vertices (limit %d)" % (name, len(f["vertices"]), MAX_WATER_VERTICES))
        elif e.type == VEHICLE:
            if len(f["wheels"]) > MAX_WHEELS:
                out.append("%s has %d wheels (limit %d)" % (name, len(f["wheels"]), MAX_WHEELS))
            if parent.get(f["body"]) is not e:
                out.append(name + ": its chassis body must be its child")
        elif e.type == WHEEL:
            p = parent.get(e.id)
            if p is None or p.id != f["vehicle_body"]:
                out.append(name + ": must be a child of its chassis body")
            if [c.id for c in e.children] != [f["body"]]:
                out.append(name + ": its only child must be its own body")
            elif f["shape"] not in [c.id for c in e.children[0].children]:
                out.append(name + ": its shape must be in its body")
            veh = byid.get(f["vehicle"])
            if isinstance(veh, Record) and e.id not in veh.f["wheels"]:
                out.append(name + ": its vehicle does not list it")
    for typ, cap in ((JOINT, MAX_JOINTS), (VEHICLE, MAX_VEHICLES), (WATER, MAX_WATERS), (LOCATION, MAX_LOCATIONS)):
        if count.get(typ, 0) > cap:
            out.append("scene has %d %ss (limit %d)" % (count[typ], TYPE_NAMES[typ], cap))
    return out


class Scene:
    def __init__(self, header, palettes, registry, roots):
        self.header, self.palettes, self.registry, self.roots = header, palettes, registry, roots

    def entities(self):
        for r in self.roots:
            yield from r.walk()

    def shapes(self):
        return [e for e in self.entities() if e.type == 2]

    def pack(self):
        out = [self.header.pack(), struct.pack("<I", len(self.palettes))] + list(self.palettes)
        out.append(struct.pack("<I", len(self.registry)))
        for k, v in self.registry:
            out += [cstr(k), cstr(v)]
        out.append(struct.pack("<I", len(self.roots)))
        out += [r.pack() for r in self.roots]
        return b"".join(out)

    def stats(self):
        ents = list(self.entities())
        shapes = [e for e in ents if e.type == 2]
        st = {"entities": len(ents), "bodies": sum(e.type == 1 for e in ents), "shapes": len(shapes),
              "lights": sum(e.type == 3 for e in ents), "palettes": len(self.palettes),
              "voxel_cells": sum(s.volume for s in shapes)}
        for t in sorted(LAYOUTS):  # only listed when present
            n = sum(e.type == t for e in ents)
            if n:
                st[TYPE_NAMES[t] + "s"] = n
        ropes = sum(e.type == JOINT and e.f["joint_type"] == ROPE for e in ents)
        if ropes:
            st["ropes"] = ropes
        return st


# ---------------------------------------------------------------- reading
class _R:
    def __init__(self, b):
        self.b, self.p = b, 0

    def need(self, n):
        if n < 0 or self.p + n > len(self.b):
            raise SceneError("scene is truncated at byte %d (needs %d more bytes)" % (self.p, n))

    def take(self, n):
        self.need(n)
        s = self.b[self.p:self.p + n]
        self.p += n
        return s

    def u8(self):
        return self.take(1)[0]

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]

    def f32(self):
        return struct.unpack("<f", self.take(4))[0]

    def cstr(self):
        e = self.b.find(b"\0", self.p)
        if e < 0:
            raise SceneError("unterminated string at byte %d" % self.p)
        s = self.b[self.p:e]
        self.p = e + 1
        try:
            return s.decode("utf-8")
        except UnicodeDecodeError:
            raise SceneError("string at byte %d is not valid UTF-8" % (e - len(s)))


def parse_header(r):
    pre = r.take(HEAD_PRE)
    sky = r.cstr()
    mid = r.take(HEAD_MID)
    amb = r.cstr()
    vol = r.f32()
    n = r.u32()
    if n > 4096:
        raise SceneError("boundary polygon has %d points (limit 4096); header layout not recognised" % n)
    poly = [struct.unpack("<ff", r.take(8)) for _ in range(n)]
    tail = r.take(HEAD_TAIL)
    for name, s in (("skybox", sky), ("ambience", amb)):
        if len(s) > 200 or not all(32 <= ord(c) < 127 for c in s):
            raise SceneError("header %s path %r is not a plain ASCII path; header layout not recognised" % (name, s))
    vals = list(struct.unpack_from("<%df" % (HEAD_PRE // 4), pre)) + [vol] + [c for p in poly for c in p]
    if not all(math.isfinite(v) for v in vals):
        raise SceneError("header contains a non-finite number")
    return Header(pre, sky, mid, amb, vol, poly, tail)


def _read_entity(r, seen, depth, counts, types=None):
    if depth > MAX_DEPTH:
        raise SceneError("entities are nested deeper than %d levels" % MAX_DEPTH)
    start = r.p
    typ = r.u8()
    ident = r.u32()
    ntags = r.u8()
    if ident in seen:
        raise SceneError("duplicate entity id %d at byte %d" % (ident, start))
    seen.add(ident)
    tags = [(r.cstr(), r.cstr()) for _ in range(ntags)]
    name = r.cstr()
    if types is not None and typ not in types:
        raise SceneError("entity %d is a %s (type %d), which is not allowed here (allowed: %s)"
                         % (ident, TYPE_NAMES.get(typ, "unknown entity"), typ,
                            ", ".join(TYPE_NAMES[t] for t in types)))
    if typ == 1:
        ent = Entity(1, ident, tags, name, r.take(56))
    elif typ == 3:
        a = r.take(99)
        s = r.cstr()
        b = r.take(8)
        ent = Entity(3, ident, tags, name, a + cstr(s) + b)
    elif typ == 2:
        hdr = r.take(66)
        tr = struct.unpack_from("<7f", hdr, 1)
        if not all(math.isfinite(v) for v in tr):
            raise SceneError("shape %d has a non-finite transform" % ident)
        if r.u8() != 1:
            raise SceneError("shape %d uses a voxel storage mode other than RLE (1), which this tool cannot read" % ident)
        dims = (r.u32(), r.u32(), r.u32())
        vol = dims[0] * dims[1] * dims[2]
        # (0, 0, 0) is an empty shape (test.bin has one); validate() refuses them in mods
        if (min(dims) < 1 and dims != (0, 0, 0)) or vol > MAX_DENSE:
            raise SceneError("shape %d grid %s is empty or larger than %d MiB" % (ident, dims, MAX_DENSE >> 20))
        ln = r.u32()
        rle = r.take(ln)
        if ln % 2 or sum(rle[0::2]) + ln // 2 != vol:
            raise SceneError("shape %d: RLE does not add up to its %dx%dx%d grid" % ((ident,) + dims))
        pal = r.u32() if ln else None  # the engine reads no palette for an empty shape
        scale = r.f32()
        tail = r.take(8)
        if not math.isfinite(scale) or (scale <= 0 and vol):
            raise SceneError("shape %d has an invalid voxel scale" % ident)
        ent = Shape(ident, hdr, dims, rle, pal, scale, tail, tags, name)
    elif typ in LAYOUTS:
        ent = Record(typ, ident, read_payload(r, typ, ident), tags, name)
    elif typ == SCRIPT:
        raise SceneError("entity %d is a script: scripts are never loaded" % ident)
    else:
        raise SceneError("entity type %d (%s, id %d, byte %d) is not supported: its layout is not decoded"
                         % (typ, TYPE_NAMES.get(typ, "unknown"), ident, start))
    counts[typ] = counts.get(typ, 0) + 1
    nch = r.u32()
    if nch > MAX_LIST:
        raise SceneError("entity %d claims %d children" % (ident, nch))
    for _ in range(nch):
        ent.children.append(_read_entity(r, seen, depth + 1, counts, types))
    if r.u32() != SENTINEL:
        raise SceneError("missing 0xbeefbeef sentinel after entity %d" % ident)
    return ent


def parse_raw(raw, types=None):
    """Decompressed scene bytes -> Scene. types: entity types allowed (None = all decoded)."""
    r = _R(raw)
    header = parse_header(r)
    pc = r.u32()
    if not 1 <= pc <= MAX_PALETTES:
        raise SceneError("palette count %d is outside 1..%d" % (pc, MAX_PALETTES))
    palettes = [r.take(PALETTE_SIZE) for _ in range(pc)]
    reg_n = r.u32()
    if reg_n > 10000:
        raise SceneError("registry has %d entries (limit 10000)" % reg_n)
    registry = [(r.cstr(), r.cstr()) for _ in range(reg_n)]
    nroots = r.u32()
    if nroots > MAX_LIST:
        raise SceneError("scene claims %d root entities" % nroots)
    seen, counts = set(), {}
    roots = [_read_entity(r, seen, 0, counts, types) for _ in range(nroots)]
    if r.p != len(raw):
        raise SceneError("%d unparsed bytes follow the last entity" % (len(raw) - r.p))
    scene = Scene(header, palettes, registry, roots)
    for e in scene.entities():
        if e.type == 2 and e.palette is not None and e.palette >= pc:
            raise SceneError("shape %d uses palette %d but the scene has %d palettes" % (e.id, e.palette, pc))
    bad = reference_problems(scene)
    if bad:
        raise SceneError(bad[0] + ("" if len(bad) == 1 else " (and %d more)" % (len(bad) - 1)))
    return scene


def decompress(data, limit=MAX_RAW):
    if len(data) > MAX_COMPRESSED:
        raise SceneError("scene.bin is %d bytes, over the %d MiB limit" % (len(data), MAX_COMPRESSED >> 20))
    d = zlib.decompressobj()
    try:
        raw = d.decompress(data, limit + 1)
    except zlib.error as e:
        raise SceneError("scene.bin is not a valid zlib stream (%s)" % e)
    if len(raw) > limit:
        raise SceneError("scene expands past %d MiB" % (limit >> 20))
    if not d.eof:
        raise SceneError("scene.bin zlib stream is truncated (no end marker)")
    if d.unused_data:
        raise SceneError("scene.bin has %d trailing bytes after the zlib stream" % len(d.unused_data))
    return raw


def load(data):
    """Compressed scene bytes -> Scene. Raises SceneError."""
    return parse_raw(decompress(data))


def dump(scene, level=6):
    raw = scene.pack()
    if len(raw) > MAX_RAW:
        raise SceneError("scene expands to %d bytes, over the %d MiB limit" % (len(raw), MAX_RAW >> 20))
    out = zlib.compress(raw, level)
    if len(out) > MAX_COMPRESSED:
        raise SceneError("compressed scene is %d bytes, over the %d MiB limit" % (len(out), MAX_COMPRESSED >> 20))
    return out


def validate(data):
    """Full structural validation of compressed scene bytes. Returns a stats dict.
    Raises SceneError with one specific message."""
    raw = decompress(data)
    scene = parse_raw(raw, MOD_TYPES)
    for s in scene.shapes():
        if not s.volume:
            raise SceneError("shape %d grid %s is empty" % (s.id, s.dims))
    bad = mod_entity_problems(scene)
    if bad:
        raise SceneError(bad[0] + ("" if len(bad) == 1 else " (and %d more)" % (len(bad) - 1)))
    st = scene.stats()
    if st["shapes"] > MAX_SHAPES:
        raise SceneError("scene has %d shapes (limit %d): convert at a coarser voxel size" % (st["shapes"], MAX_SHAPES))
    if st["lights"] > MAX_LIGHTS:
        raise SceneError("scene has %d lights (limit %d)" % (st["lights"], MAX_LIGHTS))
    if scene.pack() != raw:
        raise SceneError("scene does not re-serialise to identical bytes")
    st["expanded_bytes"] = len(raw)
    st["compressed_bytes"] = len(data)
    return st


# ---------------------------------------------------------------- building


def new_shape_header(pos, quat, palette, density=1.0, collide=True):
    """density: the float at +33, which the engine multiplies into the body's mass. collide=False
    clears Physical (0x10) in the shape flags at +31 (Teardown's collide="false"; test.bin's
    background mountains carry 0x25)."""
    h = bytearray(_SHAPE_HDR)
    if not collide:
        h[31] &= ~SHAPE_PHYSICAL
    struct.pack_into("<3f", h, 1, *pos)
    struct.pack_into("<4f", h, 13, *quat)
    struct.pack_into("<f", h, 33, density)
    struct.pack_into("<I", h, 41, palette)
    struct.pack_into("<3f", h, 45, *pos)
    return h


def new_body(id_, children):
    return Entity(1, id_, payload=_BODY, children=children)


def new_dynamic_body(id_, pos, quat, children):
    """A loose body: payload byte 53 = dynamic, 54 = awake at load (left 0; checked on the
    x86_64 engine: such a body falls under gravity; shape positions are local to it)."""
    b = bytearray(_BODY)
    struct.pack_into("<3f", b, 1, *pos)
    struct.pack_into("<4f", b, 13, *quat)
    b[53] = 1
    b[54] = 0  # asleep at load, as placed; wakes when shot, hit or blasted
    return Entity(1, id_, payload=bytes(b), children=children)


def new_light(id_, pos, quat, color):
    b = bytearray(_LIGHT)
    struct.pack_into("<3f", b, 2, *pos)
    struct.pack_into("<4f", b, 14, *quat)
    struct.pack_into("<3f", b, 30, *[max(0.0, min(12.0, c)) for c in color])
    struct.pack_into("<f", b, 46, 7.6)
    struct.pack_into("<f", b, 50, 0.2)
    return Entity(3, id_, payload=bytes(b))


def make_material(rgb, alpha=1.0, emissive=0.0, mtype=4):
    m = bytearray(34)
    m[0] = mtype
    struct.pack_into("<3f", m, 1, *rgb)
    struct.pack_into("<f", m, 13, alpha)
    struct.pack_into("<f", m, 29, emissive)
    return bytes(m)


def material(pal, i):
    """(type, (r,g,b), alpha, emissive) of palette entry i."""
    b = pal[i * 34:(i + 1) * 34]
    return b[0], struct.unpack_from("<3f", b, 1), struct.unpack_from("<f", b, 13)[0], struct.unpack_from("<f", b, 29)[0]


def set_material(pal, i, m):
    pal = bytearray(pal)
    pal[i * 34:(i + 1) * 34] = m
    return bytes(pal)


def template_header(boundary, env="dawn", ambience=None):
    """Header of the confirmed-working v0.2 template with another lighting preset and boundary."""
    h = parse_header(_R(_TEMPLATE_HEADER + b"\0" * 8))
    if env not in _MID:
        raise SceneError("unknown environment preset %r (use one of %s)" % (env, ", ".join(sorted(_MID))))
    h.sky, h.mid = _SKY[env], bytearray(_MID[env])
    if ambience:
        h.ambience = ambience
    h.poly = [tuple(p) for p in boundary]
    return h
