"""Native contact shapes for the independently launched recovery stage and ship."""

from copy import copy
import math

from UnityPy.enums import ClassIDType
from UnityPy.helpers.Tpk import get_typetree_node
from UnityPy.helpers.TypeTreeNode import TypeTreeNode

from sfs_bundle import pointer, xy, xyz


# Stock Android SFS leaves these physics layer slots unused. Restrict both colliders
# explicitly so the game collision matrix cannot make them catch other parts.
CONTACT_LAYERS = {"hook": (20, 21), "pad": (21, 20)}
ALL_LAYERS = (1 << 32) - 1
BOX_COLLIDER_TYPE_HASH = bytes.fromhex("0d7211f1ee0256943ff4da7c2843df0d")


def box_collider_template(builder):
    if "BoxCollider2D" in builder.templates:
        return builder.templates["BoxCollider2D"]
    # The Android donor contains a CircleCollider2D. Supply the Unity 6000.2
    # BoxCollider2D class and the native type hash from the stock Android build.
    template = copy(builder.templates["CircleCollider2D"])
    native_type = copy(template.serialized_type)
    class_id = ClassIDType.BoxCollider2D
    native_type.class_id = class_id.value
    native_type.old_type_hash = BOX_COLLIDER_TYPE_HASH
    native_schema = get_typetree_node(class_id.value, template.version)
    fields = []
    for node in native_schema.traverse():
        field = node.to_dict()
        field.pop("m_Children", None)
        field.update(m_TypeFlags=0, m_RefTypeHash=0)
        fields.append(field)
    native_type.node = TypeTreeNode.from_list(fields)
    template.class_id = class_id.value
    template.type = class_id
    template.serialized_type = native_type
    builder.templates["BoxCollider2D"] = template
    return template


def add_recovery_contact(builder, parent_transform, role, bounds, *, active=True, layers=None):
    """Attach a contact box in the supplied transform basis and return its transform."""
    left, bottom, right, top = bounds
    if not all(math.isfinite(value) for value in bounds) or left >= right or bottom >= top:
        raise ValueError("Recovery contact bounds must be finite and have positive area.")
    layer, peer_layer = CONTACT_LAYERS[role] if layers is None else layers
    peer_mask = 1 << peer_layer
    owner, transform = builder.game_object(
        f"Recovery {role} contact", parent=parent_transform,
        position=xyz((left + right) / 2, (bottom + top) / 2),
    )
    builder.update(owner, m_Layer=layer, m_IsActive=bool(active))
    box_collider_template(builder)
    collider = builder.add("BoxCollider2D", {
        "m_GameObject": pointer(owner),
        "m_Enabled": True,
        "m_Density": 1.,
        "m_Material": pointer(),
        "m_IncludeLayers": {"m_Bits": peer_mask},
        "m_ExcludeLayers": {"m_Bits": ALL_LAYERS ^ peer_mask},
        "m_LayerOverridePriority": 10,
        "m_ForceSendLayers": {"m_Bits": peer_mask},
        "m_ForceReceiveLayers": {"m_Bits": peer_mask},
        "m_ContactCaptureLayers": {"m_Bits": peer_mask},
        "m_CallbackLayers": {"m_Bits": 0},
        "m_IsTrigger": False,
        "m_UsedByEffector": False,
        "m_CompositeOperation": 0,
        "m_CompositeOrder": 0,
        "m_Offset": xy(),
        "m_SpriteTilingProperty": {
            "border": {"x": 0., "y": 0., "z": 0., "w": 0.},
            "pivot": xy(.5, .5),
            "oldSize": xy(),
            "newSize": xy(),
            "adaptiveTilingThreshold": .5,
            "drawMode": 0,
            "adaptiveTiling": False,
        },
        "m_AutoTiling": False,
        "m_Size": xy(right - left, top - bottom),
        "m_EdgeRadius": 0.,
    })
    builder.attach(owner, collider)
    return transform


def close_components(data, **expected):
    return all(math.isclose(data[key], value, rel_tol=1e-6, abs_tol=1e-6)
               for key, value in expected.items())


def verify_recovery_contacts(objects, root_transform_reader, contact, move_modules):
    root = root_transform_reader.read_typetree()
    frames = [objects[ref["m_PathID"]].read_typetree() for ref in root["m_Children"]]
    frames = [frame for frame in frames if
              objects[frame["m_GameObject"]["m_PathID"]].read_typetree()["m_Name"] == "Recovery contact frame"]
    if len(frames) != 2 or len(contact.boxes) != 2:
        raise ValueError("Recovery contact must export exactly two native contact frames.")

    layer, peer_layer = CONTACT_LAYERS[contact.role]
    peer_mask = 1 << peer_layer
    active = contact.deploy_at is None
    for frame, (x, y, width, height, angle) in zip(frames, contact.boxes):
        if (not close_components(frame["m_LocalPosition"], x=x, y=y, z=0.)
                or not close_components(frame["m_LocalRotation"], x=0., y=0.,
                                        z=math.sin(angle / 2), w=math.cos(angle / 2))
                or not close_components(frame["m_LocalScale"], x=1., y=1., z=1.)
                or len(frame["m_Children"]) != 1):
            raise ValueError("Recovery contact frame has an incorrect position, rotation, or child count.")
        child_id = frame["m_Children"][0]["m_PathID"]
        child = objects[child_id].read_typetree()
        owner = objects[child["m_GameObject"]["m_PathID"]].read_typetree()
        colliders = [objects[ref["component"]["m_PathID"]] for ref in owner["m_Component"]
                     if objects[ref["component"]["m_PathID"]].type == ClassIDType.BoxCollider2D]
        if (owner["m_Name"] != f"Recovery {contact.role} contact" or owner["m_Layer"] != layer
                or bool(owner["m_IsActive"]) != active or len(owner["m_Component"]) != 2 or len(colliders) != 1
                or not close_components(child["m_LocalPosition"], x=0., y=0., z=0.)):
            raise ValueError("Recovery contact lost its native collision body or deployment state.")
        collider = colliders[0].read_typetree()
        peer_fields = ("m_IncludeLayers", "m_ForceSendLayers", "m_ForceReceiveLayers", "m_ContactCaptureLayers")
        if (not collider["m_Enabled"] or collider["m_IsTrigger"] or collider["m_LayerOverridePriority"] <= 0
                or any(collider[key]["m_Bits"] != peer_mask for key in peer_fields)
                or collider["m_ExcludeLayers"]["m_Bits"] != ALL_LAYERS ^ peer_mask
                or collider["m_CallbackLayers"]["m_Bits"] != 0
                or not close_components(collider["m_Size"], x=width, y=height)
                or not close_components(collider["m_Offset"], x=0., y=0.)):
            raise ValueError("Recovery contact lost its exclusive native collision or its dimensions.")

        motion = [element for module in move_modules for element in module["animationElements"]
                  if element["transform"]["m_PathID"] == child_id]
        if active:
            if motion:
                raise ValueError("Recovery cable pads should remain active throughout flight.")
            continue
        keys = [(0., 0.), (contact.deploy_at, 1.)]
        if contact.deploy_at < 1.:
            keys.append((1., 1.))
        if len(motion) != 1 or motion[0]["type"] != 7 or motion[0]["offset"] != 0.:
            raise ValueError("Recovery hook contact must be controlled by its native deployment animation.")
        curve = motion[0]["X"]["m_Curve"]
        if (len(curve) != len(keys) or not all(close_components(key, time=time, value=value)
                                              for key, (time, value) in zip(curve, keys))
                or any(key["outSlope"] != math.inf for key in curve[:-1])):
            raise ValueError("Recovery hook contacts must activate when the hook finishes deploying.")
