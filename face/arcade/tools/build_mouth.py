#!/usr/bin/env python3
"""Pack the v2 mouth series and the v3 per-frame mouth placement.

Reads the motion packs, writes two files next to the strips:
  assets/kanso/mouth_series.bin
  assets/kanso/mouth_xf.bin

The series file is the voice-trace polylines (head-local).
The placement file is the SVG matrix that puts that trace on the head
for each body frame. The face multiplies them at draw time.
"""
import json, os, re, struct, sys, zipfile

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(here)
v2 = sys.argv[1] if len(sys.argv) > 1 else "/home/bob/Downloads/Kanso_Assistant_Motion_v2"
v3 = sys.argv[2] if len(sys.argv) > 2 else "/home/bob/Downloads/Kanso_Assistant_Motion_v3.zip"
out = os.path.join(root, "assets", "kanso")

SERIES = ["quiet", "soft", "talk", "emphasis", "chirp", "thinking", "sleep"]
mouth = json.load(open(os.path.join(v2, "mouth.json")))

series = bytearray()
records = bytearray()
data = bytearray()
# Offsets are from the start of the file. Header is 8 bytes plus one
# 12-byte record per series, then the point data.
data_base = 8 + len(SERIES) * 12
for name in SERIES:
    clip = mouth[name]
    frames = clip["frames"]
    off = data_base + len(data)
    records += struct.pack("<HHHHI", len(frames), int(clip["fps"]), 1 if clip["loop"] else 0, 17, off)
    for frame in frames:
        if len(frame) != 17:
            raise SystemExit("%s frame has %d points" % (name, len(frame)))
        for x, y in frame:
            data += struct.pack("<hh", int(round(x * 10)), int(round(y * 10)))
series += b"MSN1" + struct.pack("<HH", len(SERIES), 0) + records + data

z = zipfile.ZipFile(v3)
clips = json.loads(z.read("Kanso_Assistant_Motion_v3/clips.json"))["clips"]
names = list(clips)
TOK = re.compile(r"<(/?)(g|path)([^>]*?)(/?)>")
ATT = re.compile(r'([\w-]+)="([^"]*)"')


def mul(m, n):
    a, b, c, d, e, f = m
    A, B, C, D, E, F = n
    return (a * A + c * B, b * A + d * B, a * C + c * D, b * C + d * D, a * E + c * F + e, b * E + d * F + f)


def mouth_matrix(svg):
    stack = [(1, 0, 0, 1, 0, 0)]
    for close, tag, raw, single in TOK.findall(svg):
        if close:
            if stack:
                stack.pop()
            continue
        attrs = dict(ATT.findall(raw))
        m = stack[-1]
        if "transform" in attrs and attrs["transform"].startswith("matrix"):
            nums = tuple(float(x) for x in attrs["transform"][7:-1].split())
            if len(nums) == 6:
                m = mul(m, nums)
        if tag == "path" and attrs.get("id") == "voice-trace":
            return m
        if not single:
            stack.append(m)
    return None


def i16(v):
    v = int(v)
    if v > 32767:
        v = 32767
    if v < -32768:
        v = -32768
    return v


mats = bytearray()
counts = []
for name in names:
    n = clips[name]["frames"]
    counts.append(n)
    for i in range(n):
        svg = z.read("Kanso_Assistant_Motion_v3/clips/%s/%03d.svg" % (name, i)).decode()
        m = mouth_matrix(svg)
        if m is None:
            mats += struct.pack("<6h", 0, 0, 0, 0, 0, 0)
            continue
        a, b, c, d, e, f = m
        mats += struct.pack("<6h", i16(round(a * 1000)), i16(round(b * 1000)),
                            i16(round(c * 1000)), i16(round(d * 1000)),
                            i16(round(e * 10)), i16(round(f * 10)))

header = bytearray()
cursor = 8 + len(names) * 8
for n in counts:
    header += struct.pack("<HHI", n, 0, cursor)
    cursor += n * 12
xf = b"MXF1" + struct.pack("<HH", len(names), 0) + header + mats
os.makedirs(out, exist_ok=True)
open(os.path.join(out, "mouth_series.bin"), "wb").write(series)
open(os.path.join(out, "mouth_xf.bin"), "wb").write(xf)
print("series", len(series), "xf", len(xf), "clips", len(names), "frames", sum(counts))
print(" ".join(names))
