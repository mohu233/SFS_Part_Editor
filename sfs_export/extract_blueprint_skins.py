"""Extract stock skin channels, paint options and compatible mesh metadata.

Run against the same local Android 1.7.00.0 (1129) APK as the part catalogue.
This script writes JSON metadata only.
"""

import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
from zipfile import ZipFile

from extract_blueprint_parts import (
    APK_SHA256, EXCLUDED_PREFABS, GameAssets, curve_stations, evaluate, mono_fields,
    native_variables, palette_variants, polygon_fields, standalone_values,
)

DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "editor" / "blueprint-skins.json"
FAIRINGS = {"Fairing", "Fairing Cone", "Fairing Cone Round"}


def follow(game, file, pointer):
    file_id, path_id = pointer
    if not path_id:
        return None
    return (game.file(file.externals[file_id - 1].path) if file_id else file).objects[path_id]


def name(obj):
    return obj.read_typetree(check_read=False)["m_Name"]


def resolve_name(game, file, pointer):
    obj = follow(game, file, pointer)
    return name(obj) if obj is not None else None


def skip_part_texture(reader):
    for _ in range(reader.count()):
        reader.pointer()  # source texture
        reader.read("f")  # ideal width
        reader.pointer()  # optional tint mask
    reader.read("fiffif")   # bottom and top borders
    reader.read("iiffi")    # centre
    reader.read("ifiii")    # fixed width, light flips and metallic
    reader.pointer()        # picker icon


def color_hex(rgb):
    return "#" + "".join(f"{round(max(0, min(1, value)) * 255):02x}" for value in rgb[:3])


def texture_options(game):
    manager = game.file("globalgamemanagers")
    resource = next(obj for obj in manager.objects.values() if obj.type.name == "ResourceManager")
    options = {"ColorTexture": {}, "ShapeTexture": {}}
    for key, ref in resource.read_typetree()["m_Container"]:
        if not key.startswith("part textures/"):
            continue
        obj = follow(game, manager, (ref["m_FileID"], ref["m_PathID"]))
        if not obj or obj.type.name != "MonoBehaviour" or game.script(obj) not in options:
            continue
        asset_type = game.script(obj)
        reader = mono_fields(obj)
        reader.boolean()       # multi-segment flag
        for _ in range(reader.count()):
            reader.read("f")
            skip_part_texture(reader)
        skip_part_texture(reader)
        option = {"id": name(obj)}
        if asset_type == "ShapeTexture":
            option["shadow"] = resolve_name(game, obj.assets_file, reader.pointer())
        option["tags"] = [reader.string() for _ in range(reader.count())]
        option["redstone"] = reader.boolean()
        if asset_type == "ColorTexture":
            option["tintable"] = reader.boolean()
            option["twoTone"] = reader.boolean()
            option["defaultColorA"] = color_hex(reader.read("ffff"))
            option["defaultColorB"] = color_hex(reader.read("ffff"))
        if reader.offset != len(reader.raw):
            raise ValueError(f"Unexpected texture fields after {option['id']}")
        options[asset_type][option["id"]] = option
    return (list(options[key].values()) for key in ("ColorTexture", "ShapeTexture"))


def skin_slots(game, file, skin, strings):
    reader = mono_fields(skin)
    tag = reader.string()
    refs = [reader.pointer() for _ in range(reader.count())]
    references = []
    for _ in range(2):
        key = reader.string()
        reader.pointer()  # owner VariablesModule
        default = reader.string()
        references.append((key, default))
    slots = {}
    for channel, (key, default) in zip(("color", "shape"), references):
        disabled = reader.boolean()
        if key and not disabled:
            slots[channel] = {"key": key, "reset": strings.get(key, default)}
    if reader.offset != len(reader.raw):
        raise ValueError(f"Unexpected SkinModule fields ({skin.path_id})")
    return tag, slots, [follow(game, file, ref) for ref in refs]


def pipe_points(game, obj, values):
    kind = game.script(obj)
    reader = mono_fields(obj)
    reader.read("iiiiii")     # collider and raycast flags
    base_depth = reader.read("f")
    reader.composed()
    reader.boolean()
    depth = reader.read("f")
    advanced_cut = reader.boolean()
    cut = reader.read("f")
    cuts = [reader.read("ff") for _ in range(reader.count())]
    reader.boolean()          # collider resolution
    if kind == "SimplePipe":
        a, b, ya, yb = (evaluate(reader.composed(), values) for _ in range(4))
        x = reader.read("f")
        stations = [(x, ya, a, 0), (x, yb, b, 0)]
    elif kind == "CurvePipe":
        stations = []
        for point in curve_stations(reader, values):
            # CurvePipe omits the first sample after each joined quadratic segment.
            if not stations or point != stations[-1]:
                stations.append(point)
    elif kind == "CustomPipe":
        reader.pointer()      # Composed_Pipe
        stations = []
        for _ in range(reader.count()):
            reader.pointer()  # Composed_PipePoint
            x, y = (evaluate(expr, values) for expr in reader.vector())
            w, dy = (evaluate(expr, values) for expr in reader.vector())
            stations.append((x, y, w, dy))
    elif kind == "CopyPipe":
        source = follow(game, obj.assets_file, reader.pointer())
        stations, _, _, _ = pipe_points(game, source, values)
    else:
        raise ValueError(f"Unsupported pipe type {kind}")
    low = min(1, max(0, cut / 2))
    high = min(1, max(0, 1 + cut / 2))
    clip = (cuts * len(stations) if len(cuts) == 1 else cuts) if advanced_cut else [(low, high)] * len(stations)
    return stations, clip, base_depth, depth


def transforms(file, scripts):
    by_owner = {}
    by_id = {}
    expressions = {}
    for obj in file.objects.values():
        if obj.type.name == "Transform":
            data = obj.read_typetree()
            by_owner[data["m_GameObject"]["m_PathID"]] = data
            by_id[obj.path_id] = data["m_GameObject"]["m_PathID"]
        elif scripts.get(obj.path_id) in {"PositionModule", "ScaleModule", "RotationModule"}:
            own = obj.read_typetree(check_read=False)["m_GameObject"]["m_PathID"]
            r = mono_fields(obj)
            kind = scripts[obj.path_id]
            expr = r.composed() if kind == "RotationModule" else r.vector()
            expressions.setdefault(own, {})[kind] = expr
    return by_owner, by_id, expressions


def mesh_transform(file, transforms_data, owner, root, values):
    by_owner, by_id, expressions = transforms_data
    chain = []
    while owner != root:
        obj = file.objects.get(owner)
        raw = by_owner.get(owner)
        if not raw or not obj or not obj.read_typetree()["m_IsActive"]:
            return None
        pos, scale, rot = (raw[k] for k in ("m_LocalPosition", "m_LocalScale", "m_LocalRotation"))
        px, py, sx, sy = pos["x"], pos["y"], scale["x"], scale["y"]
        rx, ry, rz, rw = (rot[k] for k in "xyzw")
        expr = expressions.get(owner, {})
        if "PositionModule" in expr:
            px, py = (evaluate(value, values) for value in expr["PositionModule"])
        if "ScaleModule" in expr:
            sx, sy = (evaluate(value, values) for value in expr["ScaleModule"])
        if "RotationModule" in expr:
            angle = math.radians(evaluate(expr["RotationModule"], values)) / 2
            rx, ry, rz, rw = 0, 0, math.sin(angle), math.cos(angle)
        chain.append((
            (1 - 2 * (ry**2 + rz**2)) * sx, 2 * (rx * ry + rz * rw) * sx,
            2 * (rx * ry - rz * rw) * sy, (1 - 2 * (rx**2 + rz**2)) * sy, px, py,
        ))
        owner = by_id.get(raw["m_Father"]["m_PathID"])

    def point(x, y):
        for a, b, c, d, px, py in chain:
            x, y = a * x + c * y + px, b * x + d * y + py
        return x, y

    return point


def mesh_shape(game, file, obj, paint_palette, transforms_data, root, values, interior=False):
    reader = mono_fields(obj)
    render_order = reader.read("i")
    pipe = follow(game, file, reader.pointer())
    mode = reader.read("i")
    color = resolve_name(game, file, reader.pointer())
    shape = resolve_name(game, file, reader.pointer())
    for _ in range(reader.count()):
        reader.pointer()
        reader.pointer()
        reader.read("f")
    width_mode = reader.read("i")
    nominal_expr = reader.composed()
    color_mode, color_source = reader.read("ii")
    tint = color_hex(reader.read("ffff"))
    color_module = follow(game, file, reader.pointer())
    if color_mode != 0 or mode != 0 or not color or not shape or not pipe:
        return None
    if color_source != 0:
        # The stock separator color module chooses between build and world color.
        if not color_module or game.script(color_module) != "SeparatorColor":
            return None
        native_colors = mono_fields(color_module)
        build_tint = color_hex(native_colors.read("ffff"))
        world_tint = color_hex(native_colors.read("ffff"))
        tint = world_tint if build_tint != world_tint else build_tint
    owner = obj.read_typetree(check_read=False)["m_GameObject"]["m_PathID"]
    point = mesh_transform(file, transforms_data, owner, root, values)
    if point is None:
        return None
    stations, clips, base_depth, depth = pipe_points(game, pipe, values)
    if len(stations) < 2 or any(abs(x - stations[0][0]) > 1e-5 or abs(wy) > 1e-5 for x, _, _, wy in stations):
        return None
    # The game picker shows the exterior. Fairing backs have an authored negative depth.
    if depth < 0 and not interior:
        return None
    sign_x = -1 if stations[0][2] < 0 else 1
    sign_y = -1 if stations[-1][1] < stations[0][1] else 1
    ox, oy = point(stations[0][0], 0)
    px, py = point(stations[0][0] + sign_x, 0)
    qx, qy = point(stations[0][0], sign_y)
    profile = [{"y": round(y * sign_y, 6), "width": round(w * sign_x, 6)} for _, y, w, _ in stations]
    if any(b["y"] <= a["y"] for a, b in zip(profile, profile[1:])) or any(item["width"] < 0 for item in profile):
        return None
    output = {
        "color": color, "shape": shape, "shadow": paint_palette.get(shape, {}).get("shadow"), "tint": tint,
        "transform": [round(value, 6) or 0 for value in (px-ox, py-oy, qx-ox, qy-oy, ox, oy)],
        "stations": profile, "depthMultiplier": round(depth, 6), "sort": render_order + round(base_depth, 4),
    }
    if width_mode == 1:
        output["nominalWidth"] = round(evaluate(nominal_expr, values), 6)
    if any(clip != (0, 1) for clip in clips):
        output["clip"] = [[round(v, 6) for v in clip] for clip in clips]
    return output


def mesh_owner(obj):
    return obj.read_typetree(check_read=False)["m_GameObject"]["m_PathID"]


def ancestors(transforms_data, owner, root):
    by_owner, by_id, _ = transforms_data
    while owner != root and owner in by_owner:
        yield owner
        owner = by_id.get(by_owner[owner]["m_Father"]["m_PathID"])


def interior_meshes(file, scripts, transforms_data, root):
    interior = {mesh_owner(file.objects[pid]) for pid, kind in scripts.items()
                if kind == "InteriorModule" and mono_fields(file.objects[pid]).read("i") == 0}
    return [file.objects[pid] for pid, kind in scripts.items()
            if kind in {"PipeMesh", "PolygonMesh"} and any(
                parent in interior for parent in ancestors(transforms_data, mesh_owner(file.objects[pid]), root))]


def pipe_outline(stations, clips):
    sides = [[(x + (clip[side] - .5) * width, y + (clip[side] - .5) * dy)
              for (x, y, width, dy), clip in zip(stations, clips)] for side in (0, 1)]
    return sides[0] + list(reversed(sides[1]))


def pipe_surface_points(game, surface, values):
    reader = mono_fields(surface)
    reader.read("ii")  # attachment and drag flags
    source = follow(game, surface.assets_file, reader.pointer())
    top, left, bottom, right = (reader.boolean() for _ in range(4))
    stations, clips, _, _ = pipe_points(game, source, values)
    vertices = pipe_outline(stations, clips)
    half = len(vertices) // 2
    sections = [
        vertices[:half] if left else None,
        vertices[half - 1:half + 1] if top else None,
        vertices[half:] if right else None,
        [vertices[-1], vertices[0]] if bottom else None,
    ]
    for index in range(4):
        next_index = (index + 1) % 4
        current, following = sections[index], sections[next_index]
        if current is not None and following is not None and current is not following:
            current.extend(following[1:])
            sections[next_index] = current
    return next(section for section in sections if section)


def intersection(origin, tangent, other, other_tangent):
    x, y = tangent
    u, v = other_tangent
    cross = x * v - y * u
    if abs(cross) < 1e-8:
        return None
    t = ((other[0] - origin[0]) * v - (other[1] - origin[1]) * u) / cross
    return origin[0] + x * t, origin[1] + y * t


def edge_outline(game, obj, values):
    reader, _, _ = polygon_fields(obj, pipe=True)
    surface = follow(game, obj.assets_file, reader.pointer())
    width = reader.read("f")
    flat_start, flat_end = reader.boolean(), reader.boolean()
    outer = pipe_surface_points(game, surface, values)
    normals = []
    for (x, y), (next_x, next_y) in zip(outer, outer[1:]):
        dx, dy = next_x - x, next_y - y
        length = math.hypot(dx, dy)
        normals.append((-dy / length, dx / length) if length else (0, 0))
    inner = []
    for index, (x, y) in enumerate(outer):
        nx, ny = normals[max(0, index - 1)]
        offset = (x + nx * width, y + ny * width)
        tangent = (-ny, nx)
        if 0 < index < len(outer) - 1:
            m, n = normals[index]
            meet = intersection(offset, tangent, (x + m * width, y + n * width), (-n, m))
        elif (index == 0 and flat_start) or (index == len(outer) - 1 and flat_end):
            meet = intersection((x, y), (1, 0), offset, tangent)
        else:
            meet = None
        mx, my = meet or offset
        # EdgePipe uses AddPoint_SideAnchor with the silhouette as the positive endpoint.
        inner.append((2 * x - mx, 2 * y - my))
    return inner + list(reversed(outer))


def baked_polygon(points, point, fill, role):
    return {"polygon": [[round(x, 6), round(y, 6)] for x, y in
                        (point(x, y) for x, y in points)], "fill": fill, "role": role}


def fairing_interior(game, file, root, skin_meshes, shape_options, transforms_data, values, scripts, supports):
    layers = []
    for obj in interior_meshes(file, scripts, transforms_data, root):
        point = mesh_transform(file, transforms_data, mesh_owner(obj), root, values)
        if point is None:
            continue
        if scripts[obj.path_id] == "PolygonMesh":
            reader = mono_fields(obj)
            reader.read("i")  # PolygonMesh/BaseMesh layer order
            source = follow(game, file, reader.pointer())
            stations, clips, _, _ = pipe_points(game, source, values)
            layers.append(baked_polygon(pipe_outline(stations, clips), point, "#6a6a6a", "rim"))
            continue
        reader = mono_fields(obj)
        reader.read("i")
        pipe = follow(game, file, reader.pointer())
        if game.script(pipe) == "EdgePipe":
            layers.append(baked_polygon(edge_outline(game, pipe, values), point, "#6a6a6a", "rim"))
            continue
        layer = mesh_shape(game, file, obj, shape_options, transforms_data, root, values, interior=True)
        if layer:
            paint = obj.path_id in skin_meshes
            layers.append({**layer, "role": "back", "paintColor": paint, "paintShape": paint})
    if supports:
        for pid, kind in scripts.items():
            if kind != "PipeMesh":
                continue
            owner = mesh_owner(file.objects[pid])
            if not any(name(file.objects[parent]) == "Attachment Points Bottom"
                       for parent in ancestors(transforms_data, owner, root)):
                continue
            point = mesh_transform(file, transforms_data, owner, root, values)
            if point is None:
                continue
            reader = mono_fields(file.objects[pid])
            reader.read("i")
            pipe = follow(game, file, reader.pointer())
            stations, clips, _, _ = pipe_points(game, pipe, values)
            layers.append(baked_polygon(pipe_outline(stations, clips), point, "#6a6a6a", "support"))
    # The solid gray edges use flat original layers: Color_Gray 110, Flat R=129, Flat_Shadow 255.
    # The cylinder's PolygonMesh uses Color_White with the equivalent CustomColor tint of 110/255.
    return sorted(layers, key=lambda layer: layer.get("sort", 0))


def merge_halves(meshes):
    remaining = list(meshes)
    merged = []
    while remaining:
        mesh = remaining.pop(0)
        clip = mesh.get("clip")
        if not clip or any(interval not in ([0, .5], [.5, 1]) for interval in clip):
            merged.append(mesh)
            continue
        complement = [[.5, 1] if interval == [0, .5] else [0, .5] for interval in clip]
        solid = {k: v for k, v in mesh.items() if k != "clip"}
        other = next((item for item in remaining if item.get("clip") == complement and
                      {k: v for k, v in item.items() if k != "clip"} == solid), None)
        if other:
            remaining.remove(other)
            merged.append(solid)
        else:
            merged.append(mesh)
    return sorted(merged, key=lambda mesh: mesh["sort"])


def extract(game):
    colors, shapes = texture_options(game)
    shape_options = {entry["id"]: entry for entry in shapes}
    categories = {ref: (key, key) for key, ref in game.index.items() if key.startswith("pick categories/")}
    parts = {}
    interior_parts = {}
    for key, (file_name, root_id) in game.index.items():
        if not key.startswith("parts/") or key.startswith(EXCLUDED_PREFABS):
            continue
        file = game.file(file_name)
        root = file.objects[root_id]
        if root.type.name != "GameObject":
            continue
        scripts = {obj.path_id: game.script(obj) for obj in file.objects.values() if obj.type.name == "MonoBehaviour"}
        part_id = name(root)
        if "InteriorModule" in scripts.values():
            visual = interior_meshes(file, scripts, transforms(file, scripts), root_id)
            interior_parts[part_id] = "visual" if visual else "hitboxes"
        skin = next((file.objects[pid] for pid, kind in scripts.items() if kind == "SkinModule"), None)
        if skin is None:
            continue
        part = next((file.objects[item["component"]["m_PathID"]] for item in root.read_typetree()["m_Component"]
                     if scripts.get(item["component"]["m_PathID"]) == "Part"), None)
        if part is None:
            continue
        _, _, _, variables_ref, variants = palette_variants(part, categories)
        values, saved = native_variables(follow(game, file, variables_ref))
        tag, slots, meshes = skin_slots(game, file, skin, values["T"])
        if not slots or not meshes:
            continue
        row = {"tag": tag, "slots": slots, "variants": {}}
        for idx, channel in enumerate(("color", "shape")):
            if channel in slots:
                r = mono_fields(meshes[0])
                r.read("i")
                r.pointer()
                r.read("i")
                refs = [r.pointer(), r.pointer()]
                slots[channel]["default"] = resolve_name(game, file, refs[idx])
                if slots[channel]["key"] not in saved["T"]:
                    raise ValueError(f"{part_id} skin slot is absent from the native saved variables")
        transforms_data = transforms(file, scripts)
        if part_id in FAIRINGS:
            row["interiorVariants"] = {}
            skin_meshes = {mesh.path_id for mesh in meshes}
        for a, b, overrides, _ in variants:
            preset = standalone_values(part_id, values, overrides)
            number = preset["N"]
            layers = []
            for mesh in meshes:
                layer = mesh_shape(game, file, mesh, shape_options, transforms_data, root_id, number)
                if layer:
                    layers.append(layer)
            if layers:
                row["variants"][f"{part_id}:{a}:{b}"] = merge_halves(layers)
            if part_id in FAIRINGS:
                supports = part_id == "Fairing" and number["height"] > .3 and not preset["B"].get("occupied_a")
                row["interiorVariants"][f"{part_id}:{a}:{b}"] = fairing_interior(
                    game, file, root_id, skin_meshes, shape_options, transforms_data, number, scripts, supports)
        parts[part_id] = row
    return {"version": "1.7.00.0", "androidVersionCode": 1129, "parts": parts, "interiorParts": interior_parts,
            "colors": colors, "shapes": shapes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    with args.apk.open("rb") as stream:
        digest = sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    if digest.hexdigest() != APK_SHA256:
        parser.error("Use the verified stock Android 1.7.00.0 (1129) base APK.")
    with ZipFile(args.apk) as archive:
        data = extract(GameAssets(archive))
    args.out.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":"), allow_nan=False) + "\n", encoding="utf-8")
    print(f"{len(data['parts'])} paintable families, {len(data['colors'])} color textures, {len(data['shapes'])} shape textures")


if __name__ == "__main__":
    main()
