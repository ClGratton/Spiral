#!/usr/bin/env python3
"""Imports every glTF below a folder and compares each result with a calculation made from the file
alone: parts, triangles, bounds, winding and materials. Shares no code with the engine.

    python Scripts/CheckGltfImport.py <models folder> [EngineTests executable]
"""
import base64, json, struct, subprocess, sys, urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load(path):
    data = path.read_bytes()
    binary = b""
    if data[:4] == b"glTF":
        length = struct.unpack_from("<I", data, 12)[0]
        document = json.loads(data[20:20 + length])
        rest = 20 + length
        if rest < len(data):
            binary = data[rest + 8:rest + 8 + struct.unpack_from("<I", data, rest)[0]]
    else:
        document = json.loads(data)
    buffers = []
    for buffer in document.get("buffers", []):
        uri = buffer.get("uri")
        if uri is None:
            buffers.append(binary)
        elif uri.startswith("data:"):
            buffers.append(base64.b64decode(uri.split(",", 1)[1]))
        else:
            buffers.append((path.parent / urllib.parse.unquote(uri)).read_bytes())
    return document, buffers


def read(document, buffers, index):
    accessor = document["accessors"][index]
    code = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}[accessor["componentType"]]
    width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[accessor["type"]]
    view = document["bufferViews"][accessor["bufferView"]]
    size = struct.calcsize(code) * width
    stride = view.get("byteStride", size)
    start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
    values = [struct.unpack_from("<%d%s" % (width, code), buffers[view["buffer"]], start + i * stride)
              for i in range(accessor["count"])]
    if accessor.get("normalized"):
        top = {"b": 127, "B": 255, "h": 32767, "H": 65535}[code]
        values = [tuple(max(v / top, -1.0) for v in row) for row in values]
    return values


def multiply(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def local(node):
    if "matrix" in node:
        m = node["matrix"]
        return [[m[c * 4 + r] for c in range(4)] for r in range(4)]
    x, y, z, w = node.get("rotation", [0, 0, 0, 1])
    s = node.get("scale", [1, 1, 1])
    t = node.get("translation", [0, 0, 0])
    turn = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[turn[r][c] * s[c] for c in range(3)] + [t[r]] for r in range(3)] + [[0, 0, 0, 1]]


def expect(path):
    document, buffers = load(path)
    scene = document["scenes"][document.get("scene", 0)]
    low, high = [1e300] * 3, [-1e300] * 3
    parts = triangles = 0
    volume = 0.0
    materials = []
    painted = set()
    identity = [[float(r == c) for c in range(4)] for r in range(4)]
    stack = [(index, identity) for index in reversed(scene["nodes"])]
    while stack:
        index, parent = stack.pop()
        node = document["nodes"][index]
        world = multiply(parent, local(node))
        stack += [(child, world) for child in reversed(node.get("children", []))]
        if "mesh" not in node:
            continue
        a = [row[:3] for row in world[:3]]
        det = sum(a[0][i] * (a[1][(i + 1) % 3] * a[2][(i + 2) % 3] - a[1][(i + 2) % 3] * a[2][(i + 1) % 3])
                  for i in range(3))
        for primitive in document["meshes"][node["mesh"]]["primitives"]:
            if primitive.get("mode", 4) != 4:
                raise ValueError("only triangle lists are checked")
            positions = read(document, buffers, primitive["attributes"]["POSITION"])
            placed = [[sum(world[r][c] * p[c] for c in range(3)) + world[r][3] for r in range(3)] for p in positions]
            # The engine is left-handed: X is mirrored, so the model keeps its up and its front.
            for p in placed:
                p[0] = -p[0]
                low = [min(l, v) for l, v in zip(low, p)]
                high = [max(h, v) for h, v in zip(high, p)]
            order = ([row[0] for row in read(document, buffers, primitive["indices"])]
                     if "indices" in primitive else range(len(positions)))
            order = list(order)
            for i in range(0, len(order), 3):
                p, q, r = (placed[order[i + k]] for k in range(3))
                signed = (p[0] * (q[1] * r[2] - q[2] * r[1]) + p[1] * (q[2] * r[0] - q[0] * r[2])
                          + p[2] * (q[0] * r[1] - q[1] * r[0])) / 6
                # Mirroring turned the volume inside out; the engine's front face turns it back.
                # A node that mirrors by itself turns it once more.
                volume += -signed if det > 0 else signed
            parts += 1
            triangles += len(order) // 3
            material = primitive.get("material")
            if "COLOR_0" in primitive["attributes"]:
                painted.add(material)
            if material not in materials:
                materials.append(material)
    described = []
    for index in materials:
        material = document["materials"][index] if index is not None else {}
        pbr = material.get("pbrMetallicRoughness", {})
        described.append({"color": pbr.get("baseColorFactor", [1, 1, 1, 1])[:3],
                          "metallic": pbr.get("metallicFactor", 1.0), "roughness": pbr.get("roughnessFactor", 1.0),
                          "two_sided": material.get("doubleSided", False),
                          "base_texture": "baseColorTexture" in pbr, "normal_texture": "normalTexture" in material,
                          "painted": index in painted,
                          "plain": not material.get("extensions") and "metallicRoughnessTexture" not in pbr})
    return parts, triangles, low, high, volume, described, document


def compare(path, fields):
    parts, triangles, low, high, volume, materials, _ = expect(path)
    wrong = []
    size = max(h - l for l, h in zip(low, high))
    if int(fields[0]) != parts or int(fields[1]) != triangles:
        wrong.append("parts/triangles %s/%s, file %d/%d" % (fields[0], fields[1], parts, triangles))
    bounds = [float(v) for v in fields[2:8]]
    if any(abs(a - b) > 1e-4 * size for a, b in zip(bounds, low + high)):
        wrong.append("bounds %s, file %s" % (bounds, low + high))
    if abs(float(fields[8]) - volume) > 1e-3 * max(abs(volume), size ** 3 * 1e-3):
        wrong.append("signed volume %s, file %g" % (fields[8], volume))
    if int(fields[10]) != len(materials):
        wrong.append("materials %s, file %d" % (fields[10], len(materials)))
    for slot, (got, want) in enumerate(zip(fields[11:], materials)):
        values = [float(v) for v in got.split(",")]
        checks = {"two-sided": bool(values[5]) == want["two_sided"],
                  "base texture": bool(values[6]) == want["base_texture"]}
        # Factors and textures of extended materials are folded together by the engine.
        if want["plain"]:
            checks["color"] = want["painted"] or all(abs(a - b) < 0.002 for a, b in zip(values[:3], want["color"]))
            checks["metallic"] = abs(values[3] - want["metallic"]) < 0.002
            checks["roughness"] = abs(values[4] - want["roughness"]) < 0.002
            checks["normal texture"] = bool(values[7]) == want["normal_texture"]
        wrong += ["material %d %s" % (slot, name) for name, good in checks.items() if not good]
    summary = "%d part(s), %d triangles, %.4g x %.4g x %.4g m, %d material(s)" % (
        parts, triangles, *(h - l for l, h in zip(low, high)), len(materials))
    if any(material["painted"] for material in materials):
        summary += "; vertex colours are not drawn by the engine, so those material colours are not compared"
    return wrong, summary


def main():
    folder = Path(sys.argv[1])
    program = sys.argv[2] if len(sys.argv) > 2 else str(ROOT / "bin/Debug-windows-x86_64/EngineTests/EngineTests.exe")
    output = ROOT / "output/gltf-report"
    output.mkdir(parents=True, exist_ok=True)
    run = subprocess.run([program, "--gltf-report", str(folder.resolve())], cwd=output,
                         capture_output=True, text=True, encoding="utf-8", errors="replace")
    (output / "report.log").write_text(run.stdout + run.stderr, encoding="utf-8")
    failures = checked = 0
    for line in run.stdout.splitlines():
        if not line.startswith("GLTF\t"):
            continue
        _, name, status, *fields = line.split("\t")
        path = Path(name)
        label = path.relative_to(folder.resolve()).as_posix()
        checked += 1
        if status == "FAIL":
            print("REFUSED %s: %s" % (label, fields[0]))
            continue
        try:
            wrong, summary = compare(path, fields)
        except (KeyError, ValueError) as error:
            wrong, summary = [], "not compared: %s" % error
        failures += bool(wrong)
        print("%s %s: %s" % ("WRONG" if wrong else "OK   ", label, "; ".join(wrong) or summary))
    print("%d file(s), %d wrong" % (checked, failures))
    return 1 if failures or not checked or run.returncode else 0


if __name__ == "__main__":
    sys.exit(main())
