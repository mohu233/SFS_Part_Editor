"""Extract the build palette from the local SFS Android 1.7.00.0 (1129) APK.

Requires UnityPy from requirements.txt. Run with the stock base APK as the
first argument; no APK, Unity binaries, or artwork are written to this repo.
"""

import argparse
import ast
from collections import Counter
from functools import lru_cache
from hashlib import sha256
import json
import math
import operator
from pathlib import Path
import struct
from zipfile import ZipFile

import UnityPy

APK_SHA256 = "d0374b1a037cb293e0f8f732d12b913d2d737e5f35ccade04908a503931e66de"
DATA_ROOT = "assets/bin/Data/"
DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "editor" / "blueprint-parts.json"
PALETTE_ORDER = ["Basic", "Engines", "Boosters", "Structural", "Fairings", "Aero", "Other",
                 "Small", "6 wide", "8 wide", "10 wide", "12 wide", "RA", "Saturn V", "SLS", "Starship"]


class Reader:
    """Unity serialized fields in Android's little-endian player files."""

    def __init__(self, raw, offset=0):
        self.raw = raw
        self.offset = offset

    def read(self, fmt):
        values = struct.unpack_from("<" + fmt, self.raw, self.offset)
        self.offset += struct.calcsize("<" + fmt)
        return values[0] if len(values) == 1 else values

    def count(self, max_value=1000):
        count = self.read("i")
        if not 0 <= count <= max_value:
            raise ValueError(f"Invalid array length {count} at byte {self.offset - 4}")
        return count

    def data(self):
        count = self.count(len(self.raw))
        start = self.offset
        self.offset += (count + 3) & ~3
        if self.offset > len(self.raw):
            raise ValueError("Truncated byte array")
        return self.raw[start:start + count]

    def string(self):
        return self.data().decode("utf-8")

    def text(self):
        text = self.string()
        return text, self.boolean()

    def boolean(self):
        value = self.read("i")
        if value not in (0, 1):
            raise ValueError(f"Expected a padded Unity bool, got {value}")
        return bool(value)

    def pointer(self):
        return self.read("iq")

    def composed(self):
        self.pointer()
        return self.string()

    def vector(self):
        self.pointer()
        return self.composed(), self.composed()


def mono_fields(obj):
    reader = Reader(obj.get_raw_data())
    reader.pointer()
    reader.read("i")              # enabled flag
    reader.pointer()               # script
    reader.string()                # MonoBehaviour name
    return reader


class GameAssets:
    def __init__(self, archive):
        self.archive = archive
        manager = self.file("globalgamemanagers")
        resource = next(obj for obj in manager.objects.values() if obj.type.name == "ResourceManager")
        self.index = {
            key: (manager.externals[ref["m_FileID"] - 1].path, ref["m_PathID"])
            for key, ref in resource.read_typetree()["m_Container"] if ref["m_FileID"]
        }
        self.scripts = {
            obj.path_id: obj.read_typetree()["m_ClassName"]
            for obj in self.file("globalgamemanagers.assets").objects.values()
            if obj.type.name == "MonoScript"
        }

    @lru_cache(maxsize=150)
    def file(self, name):
        key = DATA_ROOT + name
        if key in self.archive.NameToInfo:
            raw = self.archive.read(key)
        else:
            chunks = sorted((n for n in self.archive.namelist() if n.startswith(key + ".split")),
                            key=lambda n: int(n.rsplit(".split", 1)[1]))
            if not chunks:
                raise KeyError(key)
            raw = b"".join(self.archive.read(part) for part in chunks)
        file, = UnityPy.load(raw).files.values()
        return file

    def resource(self, key):
        name, path_id = self.index[key]
        return self.file(name).objects[path_id]

    def script(self, obj):
        raw = obj.read_typetree(check_read=False)
        script = raw["m_Script"]
        return self.scripts.get(script["m_PathID"])

    def translations(self, language):
        source = self.resource("translations/" + language).read_typetree()["m_Script"]
        return dict(row.strip().split("=", 1) for row in source.splitlines()
                    if "=" in row and not row.lstrip().startswith("#"))


def translated(value, chinese, english, fallback):
    key, plain = value
    if not key:
        return fallback
    return (key if plain else (chinese.get(key) or english.get(key) or fallback)).strip()


def native_variables(module):
    variables = {kind: {} for kind in "NBT"}
    saved = {kind: {} for kind in "NBT"}
    if module is None:
        return variables, saved
    reader = mono_fields(module)
    for kind in variables:
        for _ in range(reader.count()):
            key = reader.string()
            persistent = reader.boolean()
            blob = reader.data()
            if not blob:
                continue             # unset string, uses null prefab default
            if blob[-1] != 11:
                raise ValueError(f"Invalid Odin record for {key}")
            if kind == "N":
                value = struct.unpack("<d", blob[-9:-1])[0]
                if not math.isfinite(value):
                    continue        # e.g. temperature starts at -Infinity in the separate `t` field
            elif kind == "B":
                value = bool(blob[-2])
            else:
                char_width, count = struct.unpack_from("<iB", blob, 18)
                unit = 1 if char_width else 2
                data = blob[23:-1]
                if len(data) != count * unit:
                    raise ValueError(f"Unsupported Odin string for {key}")
                value = data.decode("latin-1" if unit == 1 else "utf-16-le")
            variables[kind][key] = value
            if persistent:
                saved[kind][key] = value
    if reader.offset != len(reader.raw):
        raise ValueError("Unexpected fields after VariablesModule")
    return variables, saved


def palette_variants(part, categories):
    reader = mono_fields(part)
    label = reader.text()
    reader.text()                   # description
    reader.composed()               # mass
    reader.vector()                 # centerOfMass
    reader.read("f")                # density
    orientation = reader.pointer()
    variables = reader.pointer()
    for _ in range(reader.count()):
        reader.pointer()             # ignoredHeatboxes
    section = reader.text()
    variants = []

    def read_tags():
        tags = {}
        for _ in range(reader.count()):
            file_id, path_id = reader.pointer()
            priority = reader.read("i")
            if file_id:
                key = (part.assets_file.externals[file_id - 1].path, path_id)
                if key in categories:
                    tags[categories[key][0]] = priority
        return tags

    for group_index in range(reader.count()):
        entries = []
        for variant_index in range(reader.count()):
            overrides = {kind: {} for kind in "NBT"}
            for _ in range(reader.count()):
                key = reader.string()
                value_type = reader.read("i")
                values = (reader.read("d"), reader.boolean(), reader.string())
                overrides["NBT"[value_type]][key] = values[value_type]
            tags = read_tags()
            reader.read("d")         # career cost
            entries.append((variant_index, overrides, tags))
        group_tags = read_tags()
        for variant_index, overrides, tags in entries:
            placement = {**tags, **group_tags}
            if placement:
                variants.append((group_index, variant_index, overrides, placement))
    return label, section, orientation, variables, variants


ARITHMETIC = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul,
              ast.Div: operator.truediv, ast.Pow: operator.pow, ast.Mod: operator.mod}


@lru_cache(maxsize=4096)
def expression(text):
    return ast.parse(text.strip().replace("^", "**"), mode="eval").body


def evaluate(text, values):
    def visit(node):
        if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)):
            return node.value
        if isinstance(node, ast.Name):
            return values[node.id]
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
            value = visit(node.operand)
            return -value if isinstance(node.op, ast.USub) else value
        if isinstance(node, ast.BinOp) and type(node.op) in ARITHMETIC:
            return ARITHMETIC[type(node.op)](visit(node.left), visit(node.right))
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name):
            functions = {"abs": abs, "min": min, "max": max, "sqrt": math.sqrt,
                         "sign": lambda a: math.copysign(1, a) if a else 0}
            return functions[node.func.id.lower()](*(visit(arg) for arg in node.args))
        raise ValueError(f"Unsupported shape expression {text!r}")

    return visit(expression(text)) if text.strip() else 0.0


def polygon_fields(obj, pipe=False):
    reader = mono_fields(obj)
    flags = [reader.boolean() for _ in range(6)]
    reader.read("f")                 # base depth
    reader.composed()
    reader.boolean()                  # isComposedDepth
    if pipe:
        reader.read("f")             # depth multiplier
        reader.boolean()             # advanced cut
        cut = reader.read("f")
        for _ in range(reader.count()):
            reader.read("ff")        # per-station advanced clip
        reader.boolean()             # reduce resolution

        return reader, flags, cut
    return reader, flags, 0.0


def curve_stations(reader, values):
    controls = [tuple(evaluate(expr, values) for expr in reader.vector()) for _ in range(reader.count())]
    samples = [reader.count() for _ in range(reader.count())]
    scale_x, scale_y = (evaluate(expr, values) for expr in reader.vector())
    stations = []
    for segment, count in enumerate(samples):
        if count < 2:
            continue
        a, b, c = controls[segment * 2:segment * 2 + 3]
        for index in range(count):
            t = index / (count - 1)
            s = 1 - t
            x, y = (s * s * start + 2 * s * t * middle + t * t * end
                    for start, middle, end in zip(a, b, c))
            stations.append((0, y * scale_y, 2 * x * scale_x, 0))
    return stations


def shape_points(module, script, values):
    reader, flags, cut = polygon_fields(module, script.endswith("Pipe"))
    if script == "ModelColliderModule":
        reader.pointer()              # outline source mesh
        reader.pointer()              # ignored heat collider
        reader.read("ff")            # simplification tolerance and merge distance
        loops = [[reader.read("ff") for _ in range(reader.count())] for _ in range(reader.count())]
        return [point for loop in loops for point in loop], any(flags)
    if script == "CustomPolygon":
        return [reader.read("ff") for _ in range(reader.count())], any(flags)
    if script == "BoxPolygon":
        ax, ay, bx, by = reader.read("ffff")
        return [(ax, ay), (ax, by), (bx, by), (bx, ay)], any(flags)
    if script == "SimplePipe":
        wa, wb, ya, yb = (evaluate(reader.composed(), values) for _ in range(4))
        dx = reader.read("f")
        stations = [(dx, ya, wa, 0), (dx, yb, wb, 0)]
    elif script == "CurvePipe":
        stations = curve_stations(reader, values)
    else:
        reader.pointer()              # Composed_Pipe base fields
        stations = []
        for _ in range(reader.count()):
            reader.pointer()          # Composed_PipePoint base fields
            x, y = (evaluate(expr, values) for expr in reader.vector())
            wx, wy = (evaluate(expr, values) for expr in reader.vector())
            stations.append((x, y, wx, wy))
    low = min(1.0, max(0.0, cut / 2)) - .5
    high = min(1.0, max(0.0, 1 + cut / 2)) - .5
    left = [(x + low * wx, y + low * wy) for x, y, wx, wy in stations]
    right = [(x + high * wx, y + high * wy) for x, y, wx, wy in reversed(stations)]
    return left + right, any(flags)


def read_shapes(game, file, part_owner):
    transforms = {obj.path_id: obj.read_typetree() for obj in file.objects.values() if obj.type.name == "Transform"}
    by_owner = {raw["m_GameObject"]["m_PathID"]: path_id for path_id, raw in transforms.items()}
    shapes = []
    for obj in file.objects.values():
        if obj.type.name != "MonoBehaviour":
            continue
        script = game.script(obj)
        if script not in {"SimplePipe", "CustomPipe", "CurvePipe", "CustomPolygon", "BoxPolygon", "ModelColliderModule"}:
            continue
        owner = obj.read_typetree(check_read=False)["m_GameObject"]["m_PathID"]
        chain = []
        while owner != part_owner:
            transform = transforms.get(by_owner.get(owner))
            game_object = file.objects.get(owner)
            if not transform or not game_object or not game_object.read_typetree()["m_IsActive"]:
                break
            chain.append(transform)
            parent = transforms.get(transform["m_Father"]["m_PathID"])
            owner = parent["m_GameObject"]["m_PathID"] if parent else 0
        if owner == part_owner:
            name = file.objects[obj.read_typetree(check_read=False)["m_GameObject"]["m_PathID"]].read_typetree()["m_Name"]
            if name.casefold() not in {"exhaust", "exaust", "effect", "flame"}:
                shapes.append((obj, script, chain))
    return shapes


def parent_point(point, chain):
    x, y = point
    for transform in chain:
        quat, pos, scale = (transform[k] for k in ("m_LocalRotation", "m_LocalPosition", "m_LocalScale"))
        xx, yy = x * scale["x"], y * scale["y"]
        # XY portion of the Unity quaternion matrix also covers x/y mirrored children.
        x = pos["x"] + xx * (1 - 2 * (quat["y"] ** 2 + quat["z"] ** 2)) + yy * 2 * (quat["x"] * quat["y"] - quat["z"] * quat["w"])
        y = pos["y"] + xx * 2 * (quat["x"] * quat["y"] + quat["z"] * quat["w"]) + yy * (1 - 2 * (quat["x"] ** 2 + quat["z"] ** 2))
    return x, y


def estimate_bounds(shapes, values, default):
    physical, art = [], []
    for obj, script, chain in shapes:
        try:
            points, has_flags = shape_points(obj, script, values)
            points = [parent_point(point, chain) for point in points]
            if not all(math.isfinite(v) and abs(v) < 100 for point in points for v in point):
                continue
            (physical if has_flags else art).extend(points)
        except (ValueError, KeyError, SyntaxError, struct.error, ArithmeticError):
            continue
    points = physical or art
    if points:
        xs, ys = zip(*points)
        bounds = (min(xs), min(ys), max(xs), max(ys))
        if bounds[2] - bounds[0] > .02 and bounds[3] - bounds[1] > .02:
            return bounds
    return default


def standalone_values(part_id, values, overrides):
    values = {kind: {**data, **overrides[kind]} for kind, data in values.items()}
    numeric = values["N"]
    changed = overrides["N"]
    # Build mode's AdaptModule initializes dependent dimensions to the chosen
    # unconnected width. These persisted parameters then follow neighboring parts.
    if part_id in {"Fuel Tank", "Fairing"} and "width_original" in changed:
        numeric["width_a"] = numeric["width_b"] = changed["width_original"]
    if part_id in {"Fairing Cone", "Fairing Cone Round", "Heat Shield", "Heat Shield Hollow"} and "width_original" in changed:
        numeric["width"] = changed["width_original"]
    if part_id in {"Separator", "Separator New"} and "width" in changed:
        numeric["width_b"] = changed["width"]
    return values


def palette_shape(key, part_id):
    name = part_id.casefold()
    if "solar" in name:
        return "solar"
    if "wheel" in name:
        return "wheel"
    if "capsule" in name or "probe" in name or name == "lander can":
        return "capsule"
    if "dock" in name or "separator" in name or "heat shield" in name:
        return "separator"
    if "booster" in name or "tank" in name or "strut" in name or "fuselage" in name or name == "fairing":
        return "tank"
    if "engine" in name or "/engines/" in key and "rcs" not in key or name == "placeholder ion":
        return "engine"
    if "cone" in name or name == "ra les":
        return "fairing"
    return "generic"


def dims_label(label, family_count, values, bounds, part_id):
    if family_count <= 1:
        return label
    number = values["N"]
    width = number.get("width_original", number.get("width"))
    height = number.get("height")
    if width and height:
        return f"{label} {width:g}×{height:g} 米"
    if width and part_id not in {"Side Separator", "Strut"}:
        return f"{label} {width:g} 米"
    w, h = bounds[2] - bounds[0], bounds[3] - bounds[1]
    return f"{label} {w:g}×{h:g} 米"


EXCLUDED_PREFABS = ("parts/engines/engines/nah/", "parts/engines/base/")


def make_catalog(game):
    chinese = game.translations("chinese")
    english = game.translations("english")
    categories = {}
    for key, ref in game.index.items():
        if key.startswith("pick categories/"):
            obj = game.resource(key)
            name = obj.read_typetree(check_read=False)["m_Name"]
            categories[ref] = name, translated(mono_fields(obj).text(), chinese, english, name)
    category_labels = dict(categories.values())
    results = []
    for key, (file_name, resource_id) in game.index.items():
        if not key.startswith("parts/") or key.startswith(EXCLUDED_PREFABS):
            continue
        file = game.file(file_name)
        root = file.objects[resource_id]
        if root.type.name != "GameObject":
            continue
        owner = root.read_typetree()
        part_id = owner["m_Name"]
        modules = [file.objects[p["component"]["m_PathID"]] for p in owner["m_Component"]
                   if not p["component"]["m_FileID"]]
        part = next((obj for obj in modules if obj.type.name == "MonoBehaviour" and game.script(obj) == "Part"), None)
        if part is None:
            continue
        try:
            name, section, _, variables_ref, variants = palette_variants(part, categories)
        except (ValueError, IndexError, struct.error) as error:
            raise ValueError(f"Cannot read native palette for {part_id}: {error}") from error
        if not variants:
            continue
        values, saved = native_variables(file.objects.get(variables_ref[1]))
        shapes = read_shapes(game, file, resource_id)
        for group, variant, overrides, tags in variants:
            state = standalone_values(part_id, values, overrides)
            numeric = state["N"]
            w = numeric.get("width_original", numeric.get("width", 1.0))
            h = numeric.get("height", .5)
            fallback = (-abs(w) / 2, 0.0, abs(w) / 2, abs(h))
            bounds = estimate_bounds(shapes, numeric, fallback)
            if part_id == "Strut 2":
                # StrutTexModule rescales the authored tiled model to the requested size.
                bounds = (0.0, bounds[1], numeric["size"], bounds[3])
            bounds = tuple(round(value, 3) or 0.0 for value in bounds)
            w, h = round(bounds[2] - bounds[0], 3), round(bounds[3] - bounds[1], 3)
            tags = dict(sorted(tags.items(), key=lambda pair: PALETTE_ORDER.index(pair[0])
                               if pair[0] in PALETTE_ORDER else len(PALETTE_ORDER)))
            category = next(iter(tags))
            defaults = {kind: {name: value for name, value in data.items()
                               if name in saved[kind] or name in overrides[kind]} for kind, data in state.items()}
            label = translated(name, chinese, english, part_id)
            label = dims_label(label, len(variants), state, bounds, part_id)
            results.append({"key": f"{part_id}:{group}:{variant}", "id": part_id, "label": label,
                            "category": category, "categoryLabel": category_labels[category],
                            "categories": list(tags), "priority": tags[category],
                            "section": translated(section, chinese, english, ""),
                            "w": w, "h": h, "shape": palette_shape(key, part_id), "bounds": dict(zip(("minX", "minY", "maxX", "maxY"), bounds)),
                            "defaults": {kind: data for kind, data in defaults.items() if data}})
    results.sort(key=lambda item: (PALETTE_ORDER.index(item["category"]) if item["category"] in PALETTE_ORDER else len(PALETTE_ORDER),
                                   item["priority"], item["id"], tuple(map(int, item["key"].rsplit(":", 2)[1:]))))
    if len({item["key"] for item in results}) != len(results):
        raise ValueError("Duplicate native part and variant key")
    return results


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
        results = make_catalog(GameAssets(archive))
    args.out.write_text(json.dumps(results, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    print(f"{len(results)} palette entries, {len(set(row['id'] for row in results))} native IDs")
    print(dict(Counter(item["category"] for item in results)))


if __name__ == "__main__":
    main()
