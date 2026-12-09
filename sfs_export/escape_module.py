"""Export an SFS 1.7 launch escape controller and an independent solid booster."""

from copy import copy
from math import isfinite, radians

from UnityPy.helpers.TypeTreeNode import TypeTreeNode

from engine_assets import ORANGE_ESCAPE_STYLE, add_engine_effects
from engine_module import FALSE_BOOLEAN, positive
from sfs_bundle import event, label, point, pointer, reference, saved_double, value, xyz


LES_SCHEMA = (
    "34415336a74870dd87cbc7f564f9625a", "6d56d538c90b4037998d7d81c0276277",
    (("EngineModule", "engineOn", "autoDetach"),),
)
BOOSTER_SCHEMA = (
    "505e0fb34ad071085c5769c3903aad4a", "f16877e49f82c93104031040d38ef86c",
    (
        ("DetachModule", "separationSurface", "surfaceForCover"),
        ("ResourceModule", "resourceType", "resourceType"),
        ("EngineModule", "ISP", "ISP"),
        ("EngineModule", "thrustPosition", "thrustVector"),
        ("EngineModule", "thrustPosition", "thrustPosition"),
        ("EngineModule", "ISP", "wetMass"),
        ("EngineModule", "ISP", "dryMassPercent"),
        ("ResourceModule", "resourcePercent", "fuelPercent"),
        ("EngineModule", "engineOn", "boosterPrimed"),
        ("EngineModule", "engineOn", "boosterOn"),
        ("EngineModule", "throttle_Out", "throttle_Out"),
        ("ResourceModule", "mass", "mass_Out"),
        ("ResourceModule", "showDescription", "setDensity"),
        ("ResourceModule", "showDescription", "showDescription"),
    ),
)


def flat_nodes(nodes):
    return [{key: value for key, value in node.to_dict().items() if key != "m_Children"} for node in nodes]


def register_type(builder, name, schema):
    if name in builder.templates:
        return
    script_hash, type_hash, members = schema
    properties_hash = bytes.fromhex(type_hash)
    template = copy(builder.templates["Part"])
    unity_type = copy(template.serialized_type)
    root = unity_type.node
    layout = flat_nodes([root])
    for field in root.m_Children[:4]:
        layout.extend(flat_nodes(field.traverse()))
    for donor, source_name, target_name in members:
        root = builder.templates[donor].serialized_type.node
        source = next(field for field in root.m_Children if field.m_Name == source_name)
        fields = flat_nodes(source.traverse())
        fields[0]["m_Name"] = target_name
        layout.extend(fields)
    for index, node in enumerate(layout):
        node["m_Index"] = index
    unity_type.node = TypeTreeNode.from_list(layout)
    unity_type.script_id = bytes.fromhex(script_hash)
    unity_type.old_type_hash = properties_hash
    template.serialized_type = unity_type
    builder.templates[name] = template
    builder.ids[name] = builder.add("MonoScript", {
        "m_Name": name, "m_ClassName": name, "m_Namespace": "SFS.Parts.Modules",
        "m_AssemblyName": "Assembly-CSharp", "m_ExecutionOrder": 0,
        "m_PropertiesHash": {f"bytes[{i}]": code for i, code in enumerate(properties_hash)},
    })


def solid_fuel(builder):
    asset = getattr(builder, "escape_solid_fuel", None)
    if asset is None:
        asset = builder.mono("ResourceType", m_Name="Launch Escape Solid Fuel", displayName=label("固体燃料"),
                             resourceUnit={"TranslatableName": "Mass_Unit", "plainText": 0},
                             resourceMass=1., transferRate=0.)
        builder.escape_solid_fuel = asset
    return asset


def add_escape(builder, owner, transform, variables, config, dry_mass):
    """Return separate capsule abort and booster ignition calls, plus the changing tower mass."""
    thrust = positive(config["thrust"], "launch escape thrust")
    isp = positive(config["isp"], "launch escape specific impulse")
    propellant = positive(config["propellant"], "launch escape propellant")
    wet_mass = positive(dry_mass, "launch escape dry mass") + propellant
    x, y = config["position"]
    if not all(isfinite(element) for element in (x, y)):
        raise ValueError("Launch escape thrust position must be finite.")

    register_type(builder, "LES_Module", LES_SCHEMA)
    register_type(builder, "BoosterModule", BOOSTER_SCHEMA)
    field = builder.records[variables]
    true_payload = list(FALSE_BOOLEAN)
    true_payload[-2] = 1
    numeric = [saved_double(name, current) for name, current in (
        ("escape_fuel_percent", 1.), ("escape_throttle", 0.), ("escape_mass", wet_mass),
    )]
    builder.update(variables, doubleVariables={"saves": [*field["doubleVariables"]["saves"], *numeric]},
                   boolVariables={"saves": [*field["boolVariables"]["saves"],
                                            {"name": "escape_auto_detach", "save": 1, "data": true_payload}]})
    auto_detach = reference(1, variables, "escape_auto_detach")
    throttle = reference(0., variables, "escape_throttle")
    escape = builder.mono("LES_Module", owner, autoDetach=auto_detach)
    motor = builder.mono(
        "BoosterModule", owner, surfaceForCover=pointer(), resourceType=pointer(solid_fuel(builder)),
        ISP=value(isp, variables), thrustVector=point(0., thrust, variables), thrustPosition=point(x, y, variables),
        wetMass=value(wet_mass, variables), dryMassPercent=value(dry_mass / wet_mass, variables),
        fuelPercent=reference(1., variables, "escape_fuel_percent"), boosterPrimed=reference(0, variables),
        boosterOn=reference(0, variables), throttle_Out=throttle, mass_Out=reference(wet_mass, variables, "escape_mass"),
        setDensity=0, showDescription=1,
    )
    builder.attach(owner, escape, motor)
    outlets = []
    for index, outlet in enumerate(config.get("exhausts", []), 1):
        coordinates = outlet["x"], outlet["y"], outlet.get("angle", 0.)
        if not all(isfinite(element) for element in coordinates):
            raise ValueError("Launch escape plume coordinates and angle must be finite.")
        x, y, angle = coordinates
        width = positive(outlet["width"], "launch escape plume width")
        _, parent = builder.game_object(f"Escape nozzle {index}", parent=transform, position=xyz(x, y),
                                        rotation=radians(angle))
        outlets.append((0., 0., width / 2., parent))
    if outlets:
        style = ORANGE_ESCAPE_STYLE if config.get("orangeFlame") else "valiant"
        add_engine_effects(builder, owner, transform, throttle, outlets, style=style)
    return {**event(escape, "Activate"), "m_Mode": 0}, event(motor, "Fire_Instantly"), {
        "input": "escape_mass", "variables": pointer(variables),
    }
