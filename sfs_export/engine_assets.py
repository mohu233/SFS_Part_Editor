"""Relocatable Android asset donors for native SFS engine and RCS exhausts."""

from copy import copy
from functools import lru_cache
from math import isfinite
from pathlib import Path

import UnityPy

from sfs_bundle import pointer, xyz


ASSETS = Path(__file__).resolve().with_name("native_assets")
PLUME_COMPONENTS = {"GameObject", "Transform", "MeshFilter", "MeshRenderer", "MonoBehaviour"}


def rcs_plume():
    return ASSETS / "rcs-plume.png"


def remap_links(value, resolve):
    if isinstance(value, dict):
        if "m_FileID" in value and "m_PathID" in value:
            path = value["m_PathID"]
            return pointer(resolve(value["m_FileID"], path) if path else 0)
        return {key: remap_links(item, resolve) for key, item in value.items()}
    if isinstance(value, list):
        return [remap_links(item, resolve) for item in value]
    if isinstance(value, tuple):
        return tuple(remap_links(item, resolve) for item in value)
    return value


def append_serialized(builder, identifier, source, fields, nodes=None):
    """Append a donor object with its original Unity Android schema."""
    source_type = source.serialized_type
    script_ref = fields.get("m_Script")
    script = script_ref["m_PathID"] if script_ref is not None else None
    type_key = ("Frontier P2", source.type.name, source_type.old_type_hash, script)
    if type_key not in builder.type_indices:
        target_type = copy(source_type)
        target_type.node = nodes or source._get_typetree_node()
        target_type.type_dependencies = ()
        if script is not None:
            ref = copy(builder.serial.script_types[0])
            ref.local_serialized_file_index = 0
            ref.local_identifier_in_file = script
            target_type.script_type_index = len(builder.script_types)
            builder.script_types.append(ref)
        builder.type_indices[type_key] = len(builder.types)
        builder.types.append(target_type)

    obj = copy(source)
    obj.path_id = identifier
    obj.assets_file = builder.serial
    obj.type_id = builder.type_indices[type_key]
    obj.serialized_type = builder.types[obj.type_id]
    obj.save_typetree(fields)
    builder.entries[identifier] = obj
    builder.records[identifier] = fields


VACUUM_STYLE = "vacuum"
PLUME_STYLES = {"frontier": "frontier-p2", "valiant": "valiant", VACUUM_STYLE: "valiant"}
ORANGE_ESCAPE_STYLE = "valiant-orange"

# Frontier's warm RGB palette on the Valiant plume and glow. Keep the donor alpha.
ORANGE_PLUME_COLORS = {
    "_FlameColor": (1., .762, .325),
    "_OuterColor": (.962, .645, .458),
    "_TailColor": (1., .358, 0.),
}
ORANGE_GLOW_COLORS = {
    "groundData": ((1., .779, .524), (1., .571, .250)),
    "vacuumData": ((1., .780, .525), (1., .579, .297)),
}


@lru_cache(maxsize=len(PLUME_STYLES))
def engine_donor(style):
    try:
        name = PLUME_STYLES[style]
    except KeyError as error:
        raise ValueError(f"Unsupported exhaust style: {style}") from error
    source = UnityPy.load((ASSETS / (name + ".bundle")).read_bytes())
    root, = (ptr.deref() for path, ptr in source.container.items() if path.endswith("/" + name + ".prefab"))
    objects = root.assets_file.objects
    members = (objects[item["component"]["m_PathID"]] for item in root.read_typetree()["m_Component"])
    kinds = {member.type.name: member for member in members}
    transform = kinds["Transform"]
    effects = kinds["MonoBehaviour"]
    plume, = transform.read_typetree()["m_Children"]
    return objects, root.path_id, transform.path_id, effects.path_id, plume["m_PathID"]


def frontier_donor():
    return engine_donor("frontier")


def add_engine_effects(builder, owner, transform, throttle, exhausts, *,
                       style="frontier", width_scale=1., length_scale=1.):
    """Attach an original effects driver with one plume under each nozzle transform."""
    positions = []
    for position in exhausts:
        x, y, radius, *parent = position
        if len(parent) > 1 or not all(isfinite(value) for value in (x, y, radius)) or radius <= 0:
            raise ValueError("A plume needs finite local coordinates and positive radius.")
        positions.append((x, y, radius, parent[0] if parent else transform))
    if not positions or any(not isfinite(scale) or scale <= 0 for scale in (width_scale, length_scale)):
        raise ValueError("An engine exhaust needs positive width and length scales.")

    orange_escape = style == ORANGE_ESCAPE_STYLE
    donor_style = "valiant" if orange_escape else style
    objects, donor_root, donor_transform, donor_effects, donor_plume = engine_donor(donor_style)
    effects = objects[donor_effects]
    fields = effects.read_typetree()
    source_meshes, source_glows = fields["flameMeshes"], fields["flameGlows"]
    mesh_ids = {ref["m_PathID"] for ref in source_meshes}
    glow_ids = {ref["m_PathID"] for ref in source_glows}
    shared_by_style = getattr(builder, "_engine_plume_assets", None)
    if shared_by_style is None:
        shared_by_style = builder._engine_plume_assets = {}
    shared_assets = shared_by_style.setdefault(style, {})

    def copy_node(file_id, path_id, plume_assets, position):
        if file_id:
            raise ValueError("The packaged engine donor must be self-contained.")
        source = objects[path_id]
        assets = plume_assets if source.type.name in PLUME_COMPONENTS else shared_assets
        if path_id in assets:
            return assets[path_id]
        identifier = assets[path_id] = builder.reserve()
        fields = remap_links(source.read_typetree(),
                             lambda file, path: copy_node(file, path, plume_assets, position))
        if path_id == donor_plume:
            x, y, radius, parent = position
            width, length = radius * width_scale, radius * length_scale
            fields.update(m_LocalPosition=xyz(x, y), m_LocalScale=xyz(width, length, width))
        if style == VACUUM_STYLE and path_id in mesh_ids:
            # The stock shader opens the jet as the game atmosphere thins.
            fields["exitPressure"] = 1.0
            fields["vacuumData"]["additiveBlend"] = 1.0
        if orange_escape and source.type.name == "Material":
            for key, color in fields["m_SavedProperties"]["m_Colors"]:
                if key in ORANGE_PLUME_COLORS:
                    color.update(zip("rgb", ORANGE_PLUME_COLORS[key]))
        if orange_escape and path_id in glow_ids:
            for environment, (glow, exit_glow) in ORANGE_GLOW_COLORS.items():
                data = fields[environment]
                data["color"].update(zip("rgb", glow))
                data["exitColor"].update(zip("rgb", exit_glow))
                for highlight in data["highlights"]:
                    highlight["color"].update(zip("rgb", (1., .833, .638)))
        append_serialized(builder, identifier, source, fields)
        return identifier

    meshes, glows, children = [], [], {}
    for position in positions:
        parent = position[3]
        plume_assets = {donor_root: owner, donor_transform: parent}
        children.setdefault(parent, []).append(pointer(copy_node(0, donor_plume, plume_assets, position)))
        meshes.extend(remap_links(source_meshes,
                                  lambda file, path: copy_node(file, path, plume_assets, position)))
        glows.extend(remap_links(source_glows,
                                 lambda file, path: copy_node(file, path, plume_assets, position)))

    script = fields["m_Script"]
    script_id = copy_node(script["m_FileID"], script["m_PathID"], {}, positions[0])
    fields.update(m_GameObject=pointer(owner), m_Script=pointer(script_id),
                  engineThrottle=throttle, flameMeshes=meshes, flameGlows=glows)
    identifier = builder.reserve()
    append_serialized(builder, identifier, effects, fields)
    for parent, plumes in children.items():
        builder.update(parent, m_Children=builder.records[parent]["m_Children"] + plumes)
    builder.attach(owner, identifier)
    return identifier


def add_frontier_effects(builder, owner, transform, throttle, exhausts):
    return add_engine_effects(builder, owner, transform, throttle, exhausts)
