"""Build native attitude thrusters with the stock RCS exhaust sprite."""
from math import atan2, hypot, isfinite, pi
from pathlib import Path

from PIL import Image

from engine_assets import rcs_plume
from export_solar import animation_curve
from sfs_bundle import event, label, links, pointer, reference, saved_double, xy, xyz


_PPU = 100


def _finite(item, key, default=None, *, positive=False):
    value = item.get(key, default)
    if type(value) not in (int, float) or not isfinite(value) or (positive and value <= 0):
        raise ValueError(f"Invalid RCS {key}: {value!r}")
    return float(value)


def _exhaust_texture(config):
    supplied = config.get("exhaustTexture")
    if supplied:
        return Path(supplied)
    return rcs_plume()


def _add_resource(builder, owner, variables, config):
    fuel = builder.mono(
        "ResourceType",
        m_Name=f"AssemblyAttitudePropellant_{owner}",
        displayName=label("姿控推进剂"),
        resourceUnit=label("t"),
        resourceMass=1.0,
        transferRate=1.0,
    )
    field = "doubleVariables"
    old = builder.records[variables][field]["saves"]
    fraction = "capsule_rcs_propellant"
    builder.update(variables, **{field: {"saves": [*old, saved_double(fraction, 1.0)]}})
    tank = builder.mono(
        "ResourceModule",
        owner,
        children=[],
        dryMassPercent=reference(0.0, variables),
        flowModules=[],
        mass=reference(0.0, variables),
        parent=pointer(),
        resourcePercent=reference(1.0, variables, fraction),
        resourceType=pointer(fuel),
        setMass=0,
        showDescription=1,
        wetMass=reference(_finite(config, "propellant", 0.14, positive=True), variables),
    )
    builder.attach(owner, tank)
    return fuel


def _attach_sprite(builder, owner, sprite, material, art, layer):
    fields = builder.templates["SpriteRenderer"].read_typetree()
    for link in links(fields):
        link.update(pointer())
    fields.update(
        m_GameObject=pointer(owner),
        m_Sprite=pointer(sprite),
        m_Materials=[pointer(material)],
        m_Color={"r": 1.0, "g": 1.0, "b": 1.0, "a": 0.85},
        m_Size=xy(art.width / _PPU, art.height / _PPU),
        m_SortingOrder=layer,
    )
    builder.attach(owner, builder.add("SpriteRenderer", fields))


def _element(builder, element_type, effect_transform, x_values, y_values=()):
    return {
        **builder.element_defaults,
        "type": element_type,
        "offset": 0.0,
        "transform": pointer(effect_transform),
        "X": animation_curve(x_values),
        "Y": animation_curve(y_values),
        "boolVariable": reference(0),
        "floatVariable": reference(0.0),
    }


def add_rcs(builder, owner, transform, variables, config):
    """Attach each local nozzle with game force direction (dx, dy), and return its stock tap action."""
    params = config.get("nozzles")
    if not isinstance(params, list) or not params:
        raise ValueError("The RCS part requires local nozzle positions and force directions")
    torque_angle = _finite(config, "torqueAngleThreshold", 35.0)
    if not 0.0 <= torque_angle <= 90.0:
        raise ValueError("The RCS torque angle threshold must be between 0 and 90 degrees")
    nozzles = []
    for index, nozzle in enumerate(params, 1):
        x, y = _finite(nozzle, "x"), _finite(nozzle, "y")
        dx, dy = _finite(nozzle, "dx"), _finite(nozzle, "dy")
        magnitude = hypot(dx, dy)
        if magnitude <= 1e-8:
            raise ValueError(f"RCS nozzle {index} has no force direction")
        width = _finite(nozzle, "width", 0.18, positive=True)
        length = _finite(nozzle, "length", 0.58, positive=True)
        thrust = _finite(nozzle, "thrust", _finite(config, "thrust", 0.18, positive=True), positive=True)
        nozzles.append((x, y, dx / magnitude, dy / magnitude, width, length, thrust))

    with Image.open(_exhaust_texture(config)) as source:
        art = source.convert("RGBA")
    sprite = builder.sprite(art, f"AssemblyRcsExhaust_{owner}", _PPU, pivot=(0.5, 1.0))
    material = config.get("material") or builder.material()
    sorting = int(_finite(config, "sort", 4))
    fuel = _add_resource(builder, owner, variables, config)
    isp = _finite(config, "isp", 120.0, positive=True)

    first_module = None
    for index, (x, y, dx, dy, width, length, thrust) in enumerate(nozzles, 1):
        # The official sprite is anchored at its top edge and extends along local -Y.
        # Point local +Y with the force so that the drawn gas goes the opposite way.
        rotation = atan2(dy, dx) - pi / 2
        exhaust_owner, exhaust_transform = builder.game_object(
            f"RCS Exhaust {index}", parent=transform, position=xyz(x, y), rotation=rotation
        )
        builder.update(exhaust_owner, m_IsActive=False)
        sx, sy = width * _PPU / art.width, length * _PPU / art.height
        builder.update(exhaust_transform, m_LocalScale=xyz(sx * 0.5, sy * 0.15, 1))
        _attach_sprite(builder, exhaust_owner, sprite, material, art, sorting)
        effect = builder.mono(
            "MoveModule", owner,
            animationTime=0.12,
            unscaledTime=0,
            time=reference(0.0),
            targetTime=reference(0.0),
            animationElements=[
                _element(builder, 7, exhaust_transform, [(0.0, 0.0), (1.0, 1.0)]),
                _element(builder, 1, exhaust_transform, [(0.0, sx * 0.5), (1.0, sx)],
                         [(0.0, sy * 0.15), (1.0, sy)]),
            ],
        )
        flow = builder.mono(
            "FlowModule", owner,
            sources=[{
                "flowPercent": 1.0,
                "flowRate": reference(0.0),
                "flowType": 0,
                "resourceType": pointer(fuel),
                "sourceSearchMode": 2,
                "sources": [],
                "state": {"value": 0},
                "surface": pointer(),
            }],
        )
        rcs = builder.mono(
            "RcsModule", owner,
            ISP=isp,
            directionAngleThreshold=45.0,
            source=pointer(flow),
            thrust=thrust,
            thrustPosition=xy(x, y),
            thrusters=[{"effect": pointer(effect), "thrustNormal": xy(dx, dy)}],
            torqueAngleThreshold=torque_angle,
        )
        builder.attach(owner, effect, flow, rcs)
        if first_module is None:
            first_module = rcs

    # RCS_On is shared by the rocket. A single dynamic call toggles every nozzle.
    return [{**event(first_module, "ToggleRCS"), "m_Mode": 0}]
