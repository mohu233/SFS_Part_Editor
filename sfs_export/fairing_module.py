"""Stock SFS Android 1.7 fairing split for an explicitly authored standalone shell."""

from copy import copy
from dataclasses import replace
from math import isclose

from UnityPy.helpers.TypeTreeNode import TypeTreeNode

from engine_module import FALSE_BOOLEAN
from escape_module import flat_nodes
from export_solar import Bounds, InvalidProject
from sfs_bundle import calls, event, point, pointer, reference, saved_double

SCRIPT_ID = "171edcc863a93456fcc6ce47728e72a0"
TYPE_HASH = "effe62fb251e204342aa0f7256dcdfd8"
FRAGMENT = "fairing_fragment"
MASS = "fairing_mass"
TIME = "fairing_split_time"
DETACH = "fairing_detach_edges"
HOLDER_NAMES = ("Fairing left half", "Fairing right half")
MOUNT_NAME = "Fairing intact mounts"


def register_split_module(builder):
    if "SplitModule" in builder.templates:
        return

    def field(donor, source, rename=None, level=1, data_type=None):
        root = builder.templates[donor].serialized_type.node
        node = next(node for node in root.m_Children if node.m_Name == source)
        result = flat_nodes(node.traverse())
        for entry in result:
            entry["m_Level"] += level - 1
        if rename:
            result[0]["m_Name"] = rename
        if data_type:
            result[0]["m_Type"] = data_type
        return result

    def node(level, kind, name, size=-1, *, array=0, flag=32768):
        return dict(m_Level=level, m_Type=kind, m_Name=name, m_ByteSize=size, m_Version=1,
                    m_TypeFlags=array, m_MetaFlag=flag, m_Index=0, m_RefTypeHash=0)

    def array_fields(level, kind, name):
        return [node(level, kind, name), node(level + 1, "Array", "Array", array=1),
                node(level + 2, "int", "size", 4, flag=0)]

    template = copy(builder.templates["Part"])
    native = copy(template.serialized_type)
    layout = flat_nodes([native.node])
    for header in native.node.m_Children[:4]:
        layout.extend(flat_nodes(header.traverse()))
    layout.extend(field("DetachModule", "separationSurface", "prefab", data_type="PPtr<$SplitModule>"))
    layout.extend(array_fields(1, "Fragment", "fragments"))
    layout.append(node(3, "Fragment", "data"))
    layout.extend(field("Part", "m_Name", "fragmentName", level=4))
    for label, donor, source, kind in (
        ("toEnable", "Part", "m_GameObject", "PPtr<$GameObject>"),
        ("toDisable", "Part", "m_GameObject", "PPtr<$GameObject>"),
        ("attachmentSurfaces", "DetachModule", "separationSurface", "PPtr<$SurfaceData>"),
    ):
        layout.extend(array_fields(4, kind, label))
        layout.extend(field(donor, source, "data", level=6, data_type=kind))
    layout.extend(field("DetachModule", "separationForce", level=4))
    for label in ("showDescription", "showForceMultiplier", "forceMultiplier"):
        layout.extend(field("DetachModule", label))
    layout.extend(field("DetachModule", "showDescription", "fairing"))
    layout.extend(field("EngineModule", "gimbalOn", "detachEdges"))
    string_ref = field("DetachModule", "forceMultiplier", "fragmentName", data_type="String_Reference")
    assert string_ref[-1]["m_Name"] == "localValue"
    layout.extend(string_ref[:-1])
    layout.extend(field("Part", "m_Name", "localValue", level=2))
    layout.extend(field("DetachModule", "onDetach", "onDeploy"))
    for index, entry in enumerate(layout):
        entry["m_Index"] = index
    properties_hash = bytes.fromhex(TYPE_HASH)
    native.node = TypeTreeNode.from_list(layout)
    native.script_id = bytes.fromhex(SCRIPT_ID)
    native.old_type_hash = properties_hash
    template.serialized_type = native
    builder.templates["SplitModule"] = template
    builder.ids["SplitModule"] = builder.add("MonoScript", {
        "m_Name": "SplitModule", "m_ClassName": "SplitModule", "m_Namespace": "SFS.Parts.Modules",
        "m_AssemblyName": "Assembly-CSharp", "m_ExecutionOrder": 0,
        "m_PropertiesHash": {f"bytes[{i}]": byte for i, byte in enumerate(properties_hash)},
    })


def clip_half(polygon, axis, side):
    from export_assembly import outline

    clipped = []
    previous = polygon[-1]
    for current in polygon:
        before = (previous[0] - axis) * side
        after = (current[0] - axis) * side
        if (before < 0) != (after < 0):
            fraction = before / (before - after)
            clipped.append((axis, previous[1] + fraction * (current[1] - previous[1])))
        if after >= 0:
            clipped.append(current)
        previous = current
    points = [point for i, point in enumerate(clipped)
              if not isclose(point[0], clipped[i - 1][0], abs_tol=1e-9)
              or not isclose(point[1], clipped[i - 1][1], abs_tol=1e-9)]
    return outline([{"x": x, "y": y} for x, y in points], "fairing half", 0, 0) if len(points) >= 3 else None


def crop_half(art, axis, side):
    left, right = art.bounds.min_x, art.bounds.max_x
    width, height = art.image.size
    seam = round((axis - left) * width / (right - left))
    if not 0 < seam < width:
        raise InvalidProject("The fairing split axis must run between both visible halves.")
    start, stop = (0, seam) if side < 0 else (seam, width)
    cropped = art.image.crop((start, 0, stop, height))
    if not cropped.getchannel("A").getbbox():
        raise InvalidProject("Each fairing fragment needs visible exterior and interior artwork.")
    bounds = Bounds(left + start * (right - left) / width, art.bounds.min_y,
                    left + stop * (right - left) / width, art.bounds.max_y)
    return replace(art, bounds=bounds, image=cropped)


def fairing_halves(assembly):
    from export_assembly import CollisionPiece, FairingArtwork

    axis = assembly.systems["fairing"]["axisX"]
    for side, holder in zip((-1, 1), HOLDER_NAMES):
        hulls = []
        for piece in assembly.hulls:
            contour = clip_half(piece.polygon, axis, side)
            if contour:
                build = clip_half(piece.build_outline, axis, side) if piece.build_outline else None
                hulls.append(CollisionPiece(contour, build))
        if not hulls:
            raise InvalidProject("Each fairing fragment needs a physical collision polygon.")
        artwork = FairingArtwork(*(crop_half(art, axis, side) for art in
            (assembly.fairing_artwork.exterior, assembly.fairing_artwork.interior)))
        yield holder, artwork, hulls


def add_fairing_split(builder, owner, transform, variables, assembly, prefix, material):
    register_split_module(builder)
    part_mass = assembly.mass
    state = reference(0., variables, TIME)
    mass_curve = builder.move_element(12, 0, [(0., part_mass), (1., part_mass / 2)])
    mass_curve["floatVariable"] = reference(part_mass, variables, MASS)
    mass_driver = builder.mono("MoveModule", owner, time=state, targetTime=state, animationTime=0,
                               unscaledTime=0, animationElements=[mass_curve])
    stored = builder.records[variables]
    true_data = list(FALSE_BOOLEAN)
    true_data[-2] = 1
    builder.update(variables,
        doubleVariables={"saves": [*stored["doubleVariables"]["saves"], saved_double(MASS, part_mass), saved_double(TIME, 0)]},
        boolVariables={"saves": [*stored["boolVariables"]["saves"], {"name": DETACH, "save": 1, "data": true_data}]},
        stringVariables={"saves": [*stored["stringVariables"]["saves"], {"name": FRAGMENT, "save": 1,
            "data": list(bytes.fromhex("0001000000ffffffff01000000000000000601000000000b"))}]})
    mount, _ = builder.game_object(MOUNT_NAME, parent=transform)
    builder.add_attachments(mount, variables, assembly)
    halves = []
    for index, (label, artwork, hulls) in enumerate(fairing_halves(assembly)):
        half_owner, child = builder.game_object(label, parent=transform)
        halves.append(half_owner)
        for hull in hulls:
            builder.add_collision_piece(half_owner, variables, assembly, hull)
        builder.add_fairing_artwork(artwork, child, assembly.art.ppu, material,
                                   f"{prefix}_half_{index}", assembly.fairing_exterior_sort)

    force = assembly.systems["fairing"]["force"]
    fragments = [{
        "fragmentName": label, "toEnable": [pointer(halves[index])],
        "toDisable": [pointer(halves[1 - index]), pointer(mount)], "attachmentSurfaces": [],
        "separationForce": point(force * side, 0, variables),
    } for index, (label, side) in enumerate(zip(("left", "right"), (-1, 1)))]
    on_deploy = event(mass_driver, "SetTime")
    on_deploy["m_Mode"] = 4
    on_deploy["m_Arguments"]["m_FloatArgument"] = 1.
    identifier = builder.reserve()
    split = builder.mono("SplitModule", owner, identifier=identifier,
        prefab=pointer(identifier), fragments=fragments, showDescription=1, showForceMultiplier=0,
        forceMultiplier=reference(.5), fairing=1, detachEdges=reference(1, variables, DETACH),
        fragmentName=reference("", variables, FRAGMENT), onDeploy=calls(on_deploy))
    builder.attach(owner, mass_driver, split)
    return {**event(split, "Split"), "m_Mode": 0}, mount, {"input": MASS, "variables": pointer(variables)}
