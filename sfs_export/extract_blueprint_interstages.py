"""Extract the adaptive attachment rules from the stock Android 1129 part prefabs."""

import argparse
import ast
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
from zipfile import ZipFile

from extract_blueprint_connections import owner
from extract_blueprint_parts import (
    APK_SHA256, EXCLUDED_PREFABS, GameAssets, expression, mono_fields,
    native_variables, palette_variants,
)
from extract_blueprint_skins import transforms


DEFAULT_OUTPUT = Path(__file__).resolve().parents[1] / "editor" / "blueprint-interstages.json"
OPERATORS = {ast.Add: "+", ast.Sub: "-", ast.Mult: "*", ast.Div: "/", ast.Pow: "^", ast.Mod: "%"}
FUNCTIONS = {"abs", "min", "max", "sqrt", "sign"}


def serialized_number(number):
    if not math.isfinite(number):
        raise ValueError("Non-finite adaptation field")
    return round(number, 7) or 0


class Rules:
    def __init__(self, variables):
        self.variables = variables
        self.used = {"N": set(), "B": set()}

    def reference(self, reader, kind):
        name = reader.string()
        pointer = reader.pointer()
        value = reader.boolean() if kind == "B" else serialized_number(reader.read("d"))
        if pointer != (0, 0) and name in self.variables[kind]:
            self.used[kind].add(name)
            return name
        return value

    def number(self, text):
        def visit(node):
            if isinstance(node, ast.Constant) and type(node.value) in (int, float):
                return serialized_number(node.value)
            if isinstance(node, ast.Name) and node.id in self.variables["N"]:
                self.used["N"].add(node.id)
                return node.id
            if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
                operand = visit(node.operand)
                if isinstance(node.op, ast.UAdd):
                    return operand
                if isinstance(operand, (int, float)):
                    return -operand
                return ["-", 0, operand]
            if isinstance(node, ast.BinOp) and type(node.op) in OPERATORS:
                return [OPERATORS[type(node.op)], visit(node.left), visit(node.right)]
            if isinstance(node, ast.Call) and isinstance(node.func, ast.Name):
                name = node.func.id.lower()
                if name in FUNCTIONS and not node.keywords:
                    return [name, *(visit(arg) for arg in node.args)]
            raise ValueError(f"Unsupported adaptation expression {text!r}")

        return visit(expression(text)) if text.strip() else 0

    def vector(self, source):
        return [self.number(item) for item in source]

    def transform(self, data, owner_id, root):
        by_owner, by_id, expressions = data
        chain = []
        while owner_id != root:
            raw = by_owner[owner_id]
            position, scale, quaternion = (raw[key] for key in ("m_LocalPosition", "m_LocalScale", "m_LocalRotation"))
            expr = expressions.get(owner_id, {})
            if "RotationModule" in expr:
                angle = self.number(expr["RotationModule"])
            else:
                qx, qy, qz, qw = (quaternion[key] for key in "xyzw")
                if max(abs(qx), abs(qy)) > 1e-6:
                    raise ValueError("Adaptation transform rotates outside the blueprint plane")
                angle = serialized_number(math.degrees(2 * math.atan2(qz, qw)))
            position = self.vector(expr["PositionModule"]) if "PositionModule" in expr else [
                serialized_number(position[axis]) for axis in "xy"]
            scale = self.vector(expr["ScaleModule"]) if "ScaleModule" in expr else [
                serialized_number(scale[axis]) for axis in "xy"]
            if position != [0, 0] or scale != [1, 1] or angle:
                chain.append({"position": position, "scale": scale, "angle": angle})
            owner_id = by_id[raw["m_Father"]["m_PathID"]]
        return chain


def trigger_fields(reader, rules, transform, module):
    points = []
    for _ in range(reader.count()):
        toggle = reader.boolean()
        enabled = rules.reference(reader, "B")
        point = {
            "position": rules.vector(reader.vector()),
            "normal": [serialized_number(v) for v in reader.read("ff")],
            "type": reader.read("i"),
            "output": rules.number(reader.composed()),
            "offset": serialized_number(reader.read("f")),
            "enabled": enabled if toggle else True,
        }
        shared = reader.boolean()
        share_index = reader.read("i")
        if shared:
            point.update(module=module, shareIndex=share_index)
        if transform:
            point["transform"] = transform
        points.append(point)
    return points


def receiver_fields(reader, rules, transform):
    points = []
    for _ in range(reader.count()):
        point = {
            "kind": reader.read("i"),
            "position": rules.vector(reader.vector()),
            "normal": [serialized_number(value) for value in reader.read("ff")],
            "range": [rules.number(reader.composed()), rules.number(reader.composed())],
            "type": reader.read("i"),
        }
        point["extraTypes"] = [
            {"enabled": rules.reference(reader, "B"), "type": reader.read("i"),
             "outputOffset": serialized_number(reader.read("f"))}
            for _ in range(reader.count())
        ]
        point["priorities"] = [reader.read("i") for _ in range(reader.count())]
        reader.pointer()
        area = reader.vector() + reader.vector()
        if point["kind"] == 1:
            point["area"] = rules.vector(area)
        point.update(defaultOutput=rules.number(reader.composed()),
                     outputOffset=serialized_number(reader.read("f")))
        for field, kind in (("output", "N"), ("occupied", "B"), ("differenceX", "N"), ("differenceY", "N")):
            target = rules.reference(reader, kind)
            if isinstance(target, str):
                point[field + "Variable"] = target
        if transform:
            point["transform"] = transform
        points.append(point)
    flags = {
        "ignoreOccupied": reader.boolean(),
        "applySeparatorFix": reader.boolean(),
        "applyFairingConeFix": reader.boolean(),
    }
    original = rules.reference(reader, "N")
    width = rules.reference(reader, "N")
    if flags["applyFairingConeFix"]:
        flags.update(originalVariable=original, widthVariable=width)
    for point in points:
        point.update(flags)
    return points


def adaptation_modules(file, scripts, data, owner_id):
    by_owner, by_id, _ = data
    # Unity collects children depth first, retaining each GameObject's component order.
    for record in file.objects[owner_id].read_typetree()["m_Component"]:
        component = record["component"]
        path_id = component["m_PathID"]
        if not component["m_FileID"] and scripts.get(path_id) in {"AdaptModule", "AdaptTriggerModule"}:
            yield path_id, scripts[path_id]
    for child in by_owner[owner_id]["m_Children"]:
        yield from adaptation_modules(file, scripts, data, by_id[child["m_PathID"]])


def make_catalog(game):
    parts = {}
    incomplete = {}
    categories = {ref: (key, "") for key, ref in game.index.items() if key.startswith("pick categories/")}
    for key, (file_name, root) in game.index.items():
        if not key.startswith("parts/") or key.startswith(EXCLUDED_PREFABS):
            continue
        file = game.file(file_name)
        root_object = file.objects[root]
        if root_object.type.name != "GameObject":
            continue
        root_fields = root_object.read_typetree()
        part_name = root_fields["m_Name"]
        scripts = {obj.path_id: game.script(obj) for obj in file.objects.values() if obj.type.name == "MonoBehaviour"}
        if not {"AdaptModule", "AdaptTriggerModule"}.intersection(scripts.values()):
            continue
        part = next((file.objects[ref["m_PathID"]] for record in root_fields["m_Component"]
                     if not (ref := record["component"])["m_FileID"] and scripts.get(ref["m_PathID"]) == "Part"), None)
        if part is None:
            continue
        _, _, _, variables_ref, _ = palette_variants(part, categories)
        variables, _ = native_variables(file.objects.get(variables_ref[1]))
        rules = Rules(variables)
        data = transforms(file, scripts)
        result = {"triggers": [], "receivers": []}
        for module_id, name in adaptation_modules(file, scripts, data, root):
            obj = file.objects[module_id]
            reader = mono_fields(obj)
            try:
                transform = rules.transform(data, owner(obj), root)
                if name == "AdaptModule":
                    target, points = "receivers", receiver_fields(reader, rules, transform)
                else:
                    target, points = "triggers", trigger_fields(reader, rules, transform, module_id)
                if reader.offset != len(reader.raw):
                    raise ValueError(f"{len(reader.raw) - reader.offset} unread serialized bytes")
                result[target].extend(points)
            except (ValueError, KeyError, SyntaxError, struct.error) as error:
                incomplete.setdefault(part_name, []).append(f"{name} {module_id}: {error}")
        if any(result.values()):
            result["defaults"] = {
                kind: {name: variables[kind][name] for name in sorted(names)}
                for kind, names in rules.used.items()
            }
            parts[part_name] = result
    return {"version": 1, "parts": parts, "incomplete": incomplete}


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
        catalog = make_catalog(GameAssets(archive))
    lines = [f"    {json.dumps(key)}: {json.dumps(value, separators=(',', ':'), allow_nan=False)}"
             for key, value in sorted(catalog["parts"].items())]
    incomplete = json.dumps(catalog["incomplete"], ensure_ascii=False, separators=(",", ":"))
    content = '{\n  "version": 1,\n  "parts": {\n' + ",\n".join(lines) + '\n  },\n  "incomplete": ' + incomplete + '\n}\n'
    args.out.write_text(content, encoding="utf-8")
    print(f"{len(catalog['parts'])} part types, {len(catalog['incomplete'])} incomplete")


if __name__ == "__main__":
    main()
