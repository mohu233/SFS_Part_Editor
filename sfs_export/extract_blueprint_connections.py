"""Read the stock Android palette's attachment geometry without writing game files."""

import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
from zipfile import ZipFile

from extract_blueprint_parts import (
    APK_SHA256, EXCLUDED_PREFABS, GameAssets, evaluate, mono_fields, native_variables,
    palette_variants, polygon_fields, shape_points, standalone_values,
)
from extract_blueprint_skins import edge_outline, follow, pipe_outline, pipe_points, transforms


DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "editor" / "blueprint-connections.json"
PIPE_TYPES = {"SimplePipe", "CurvePipe", "CustomPipe", "CopyPipe", "EdgePipe"}
POLYGON_TYPES = {"BoxPolygon", "CustomPolygon", "ModelColliderModule"} | PIPE_TYPES
MODULE_TYPES = {"MagnetModule", "CustomSurfaces", "PipeSurface"} | POLYGON_TYPES
N = {"width", "width_a", "width_b", "width_original", "height", "length", "size"}
B = {"state", "open", "deployed", "expanded", "truss_interstage", "occupied_a", "occupied_b"}


class Values(dict):
    def __init__(self, initial):
        super().__init__(initial)
        self.read = set()

    def __getitem__(self, key):
        self.read.add(key)
        return super().__getitem__(key)


def vector(reader, values):
    return tuple(evaluate(expr, values) for expr in reader.vector())


def vertex(point):
    if not all(math.isfinite(value) for value in point):
        raise ValueError("Non-finite geometry")
    return tuple(round(value, 6) or 0 for value in point)


def owner(obj):
    raw = obj.read_typetree(check_read=False)
    return raw["m_GameObject"]["m_PathID"]


def transform_for(file, transforms_data, owner_id, root, values):
    by_owner, by_id, expressions = transforms_data
    chain = []
    active = True
    while owner_id != root:
        data = by_owner.get(owner_id)
        obj = file.objects.get(owner_id)
        if not data or not obj:
            return None, False
        active &= obj.read_typetree()["m_IsActive"]
        pos, scale, rotation = (data[key] for key in ("m_LocalPosition", "m_LocalScale", "m_LocalRotation"))
        px, py = pos["x"], pos["y"]
        sx, sy = scale["x"], scale["y"]
        rx, ry, rz, rw = (rotation[key] for key in "xyzw")
        expr = expressions.get(owner_id, {})
        if "PositionModule" in expr:
            px, py = (evaluate(text, values) for text in expr["PositionModule"])
        if "ScaleModule" in expr:
            sx, sy = (evaluate(text, values) for text in expr["ScaleModule"])
        if "RotationModule" in expr:
            angle = math.radians(evaluate(expr["RotationModule"], values)) / 2
            rx, ry, rz, rw = 0, 0, math.sin(angle), math.cos(angle)
        chain.append(((1 - 2 * (ry**2 + rz**2)) * sx, 2 * (rx * ry + rz * rw) * sx,
                      2 * (rx * ry - rz * rw) * sy, (1 - 2 * (rx**2 + rz**2)) * sy, px, py))
        owner_id = by_id.get(data["m_Father"]["m_PathID"])

    def convert(point):
        x, y = point
        for a, b, c, d, px, py in chain:
            x, y = a * x + c * y + px, b * x + d * y + py
        return vertex((x, y))

    return convert, active


def literal_polygon(game, obj, kind, values):
    if kind == "EdgePipe":
        return [edge_outline(game, obj, values)]
    if kind in PIPE_TYPES:
        stations, clips, _, _ = pipe_points(game, obj, values)
        return [pipe_outline(stations, clips)]
    if kind == "ModelColliderModule":
        reader, _, _ = polygon_fields(obj)
        reader.pointer()
        reader.pointer()
        reader.read("ff")
        return [[reader.read("ff") for _ in range(reader.count())] for _ in range(reader.count())]
    return [shape_points(obj, kind, values)[0]]


def custom_surfaces(reader, values):
    legacy = [vector(reader, values) for _ in range(reader.count())]
    legacy_loop = reader.boolean()
    paths = [([vector(reader, values) for _ in range(reader.count())], reader.boolean())
             for _ in range(reader.count())]
    return paths or [(legacy, legacy_loop)]


def pipe_surfaces(game, obj, reader, values):
    pipe = follow(game, obj.assets_file, reader.pointer())
    top, left, bottom, right = (reader.boolean() for _ in range(4))
    vertices = literal_polygon(game, pipe, game.script(pipe), values)[0]
    half = len(vertices) // 2
    return pipe, [points for enabled, points in (
        (top, vertices[half - 1:half + 1]), (left, vertices[:half]),
        (bottom, [vertices[-1], vertices[0]]), (right, vertices[half:]),
    ) if enabled]


def segments(vertices, closed=False):
    end = [*vertices[1:], vertices[0]] if closed and vertices else vertices[1:]
    return (tuple(sorted((a, b))) for a, b in zip(vertices, end) if a != b)


def counterclockwise(vertices):
    # The native partitioner normalizes the collider before applying the module's signed transform.
    area = sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(vertices, vertices[1:] + vertices[:1]))
    return vertices[::-1] if area < 0 else vertices


def prefab_geometry(game, file, root, modules, transforms_data, state):
    values = Values({**state["N"], **state["B"]})
    lines, points, colliders = set(), set(), []
    complete = True
    for obj, kind in modules:
        try:
            reader = mono_fields(obj)
            if not struct.unpack_from("<i", reader.raw, 12)[0]:
                continue
            flags = () if kind == "MagnetModule" else reader.read("ii")
            polygon_flags = reader.read("iiii") if kind in POLYGON_TYPES else ()
            attaches = flags and flags[0]
            collider = polygon_flags and polygon_flags[0] and polygon_flags[1]
            if kind != "MagnetModule" and not (attaches or collider):
                continue
            point, active = transform_for(file, transforms_data, owner(obj), root, values)
            if not point or not active:
                continue
            if kind == "MagnetModule":
                points.update(point(vector(reader, values)) for _ in range(reader.count()))
            elif kind == "CustomSurfaces":
                for path, closed in custom_surfaces(reader, values):
                    lines.update(segments([point(v) for v in path], closed))
            elif kind == "PipeSurface":
                pipe, paths = pipe_surfaces(game, obj, reader, values)
                point, _ = transform_for(file, transforms_data, owner(pipe), root, values)
                for path in paths:
                    lines.update(segments([point(v) for v in path]))
            else:
                for vertices in literal_polygon(game, obj, kind, values):
                    polygon = [point(v) for v in vertices]
                    if attaches:
                        lines.update(segments(polygon, True))
                    if collider and len(set(polygon)) >= 3:
                        colliders.append([point(v) for v in counterclockwise(vertices)])
        except (ValueError, TypeError, KeyError, AttributeError, IndexError, SyntaxError, struct.error, ArithmeticError):
            complete = False
    return {"lines": sorted(lines), "points": sorted(points), "colliders": colliders,
            "vars": {kind: {key: state[kind][key] for key in sorted(keys | values.read) if key in state[kind]}
                     for kind, keys in (("N", N), ("B", B))}, "complete": complete}


def make_catalog(game):
    tags = {ref: (key, "") for key, ref in game.index.items() if key.startswith("pick categories/")}
    result = {}
    for key, (file_name, root) in game.index.items():
        if not key.startswith("parts/") or key.startswith(EXCLUDED_PREFABS):
            continue
        file = game.file(file_name)
        obj = file.objects[root]
        if obj.type.name != "GameObject":
            continue
        raw = obj.read_typetree()
        scripts = {obj.path_id: game.script(obj) for obj in file.objects.values() if obj.type.name == "MonoBehaviour"}
        part = next((file.objects[ref["m_PathID"]] for record in raw["m_Component"]
                     if not (ref := record["component"])["m_FileID"] and scripts.get(ref["m_PathID"]) == "Part"), None)
        if part is None:
            continue
        _, _, _, variables, variants = palette_variants(part, tags)
        if not variants:
            continue
        values, _ = native_variables(file.objects.get(variables[1]))
        modules = [(file.objects[path], script) for path, script in scripts.items() if script in MODULE_TYPES]
        transforms_data = transforms(file, scripts)
        for group, variant, overrides, _ in variants:
            state = standalone_values(raw["m_Name"], values, overrides)
            result[f"{raw['m_Name']}:{group}:{variant}"] = prefab_geometry(game, file, root, modules, transforms_data, state)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    # The serialized layouts in this extractor correspond to the verified 1129 APK.
    digest = sha256()
    with args.apk.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    if digest.hexdigest() != APK_SHA256:
        parser.error("Use the verified stock Android 1.7.00.0 (1129) base APK.")
    with ZipFile(args.apk) as archive:
        data = make_catalog(GameAssets(archive))
    lines = [f"  {json.dumps(key)}:{json.dumps(value, separators=(',', ':'), allow_nan=False)}"
             for key, value in sorted(data.items())]
    args.out.write_text("{\n" + ",\n".join(lines) + "\n}\n", encoding="utf-8")
    print(f"{len(data)} part variants, {sum(row['complete'] for row in data.values())} parsed completely")


if __name__ == "__main__":
    main()
