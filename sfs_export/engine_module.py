"""Build game-native thrust, fuel flow, and stock plumes for an authored engine."""

from math import isfinite

from engine_assets import add_frontier_effects
from sfs_bundle import event, point, pointer, reference, saved_double, value, xyz

THRUST = 105.
ISP = 280.
FALSE_BOOLEAN = bytes.fromhex(
    "0001000000ffffffff010000000000000004010000000e53797374656d2e426f6f6c65616e"
    "01000000076d5f76616c75650001000b"
)


def positive(value, field):
    if type(value) not in (int, float) or not isfinite(value) or value <= 0:
        raise ValueError(f"{field} must be positive")
    return value


def position(config, key):
    point_data = config[key]
    x, y = float(point_data["x"]), float(point_data["y"])
    if not (isfinite(x) and isfinite(y)):
        raise ValueError(f"Invalid engine {key} position")
    return x, y


def flame_options(raw):
    if raw is None:
        return None
    if not isinstance(raw, dict):
        raise ValueError("Engine flame settings must be an object")
    style = raw.get("style", "frontier")
    if style not in ("frontier", "valiant"):
        raise ValueError("Engine flame style must be Frontier or Valiant")
    width = positive(raw.get("widthScale", 1.), "engine flame width scale")
    length = positive(raw.get("lengthScale", 1.), "engine flame length scale")
    if not .1 <= width <= 5 or not .1 <= length <= 5:
        raise ValueError("Engine flame width and length scales must be between 0.1 and 5")
    return style, width, length


def add_effects(builder, owner, transform, throttle, positions, options):
    if options is None and all(len(position) == 3 for position in positions):
        return add_frontier_effects(builder, owner, transform, throttle, positions)

    from engine_assets import add_engine_effects
    style, width, length = options or ("frontier", 1., 1.)
    return add_engine_effects(builder, owner, transform, throttle, positions,
                              style=style, width_scale=width, length_scale=length)


def create_mount(builder, owner, variables, config):
    authored = config.get("mountEdge")
    if authored:
        rail = list(authored)
        nx, ny = config["mountNormal"]
        intake = rail + [(x - .35 * nx, y - .35 * ny) for x, y in reversed(rail)]
    else:
        mount_x, mount_y = position(config, "mount")
        mount_width = positive(config.get("mountWidth", 1), "engine mount width")
        left, right = mount_x - mount_width / 2, mount_x + mount_width / 2
        rail = [(left, mount_y), (right, mount_y)]
        intake = rail + [(right, mount_y - .35), (left, mount_y - .35)]

    def surface(vertices, attachment):
        return builder.mono("CustomSurfaces", owner, attachmentSurfaces=attachment, dragSurfaces=0,
                            edit=1, view=0, gridSize=.1, loop=0, points=[],
                            pointsArray=[{"loop": 0, "points": [point(x, y, variables) for x, y in vertices]}])

    # The authored structural rail is already exported once at the Part root.
    return surface(rail, int(not authored)), surface(intake, 0)


def create_flow(builder, owner, variables, intake, fuel):
    return builder.mono("FlowModule", owner, sources=[{
        "flowPercent": 1.0, "flowRate": reference(0, variables), "flowType": 0,
        "resourceType": pointer(fuel), "sourceSearchMode": 1, "sources": [],
        "state": {"value": 0}, "surface": pointer(intake),
    }])


def create_engine(builder, owner, variables, thrust, isp, position, flow, throttle, gimbal=0):
    return builder.mono(
        "EngineModule", owner, thrust=value(thrust, variables),
        ISP=value(isp, variables), thrustNormal=point(0, 1, variables),
        thrustPosition=point(*position, variables), source=pointer(flow), hasGimbal=int(bool(gimbal)),
        gimbalOn=reference(1, variables, "gimbal_on") if gimbal else reference(0, variables),
        gimbal=pointer(gimbal), engineOn=reference(0, variables, "engine_on"), throttle_Out=throttle,
        heatOn=reference(0, variables), heatHolder=pointer(), oldMass=float("nan"),
    )


def save_engine_variables(builder, variables, *, gimballed):
    saved = builder.records[variables]["doubleVariables"]["saves"]
    if all(item["name"] != "throttle" for item in saved):
        builder.update(variables, doubleVariables={"saves": [*saved, {**saved_double("throttle", 0), "save": 0}]})

    saved_bools = builder.records[variables]["boolVariables"]["saves"]
    known = {item["name"] for item in saved_bools}
    additions = []
    for name, enabled in (("engine_on", False), ("gimbal_on", gimballed)):
        if name in known or (name == "gimbal_on" and not gimballed):
            continue
        data = bytearray(FALSE_BOOLEAN)
        data[-2] = int(enabled)
        additions.append({"name": name, "save": 1, "data": list(data)})
    if additions:
        builder.update(variables, boolVariables={"saves": [*saved_bools, *additions]})


def add_gimballed_engine(builder, owner, transform, variables, config, flame, artwork_layers, ppu, material):
    gimbal = config["gimbal"]
    pivots = gimbal["points"]
    max_angle = gimbal["maxAngle"]
    thrust = positive(config.get("thrust", THRUST), "engine thrust") / len(pivots)
    isp = positive(config.get("isp", ISP), "engine specific impulse")
    attachment, intake = create_mount(builder, owner, variables, config)
    fuel = builder.liquid_fuel()
    throttle = reference(0, variables, "throttle")
    save_engine_variables(builder, variables, gimballed=True)
    builder.attach(owner, attachment, intake)

    plumes = []
    first_engine = None
    for index, pivot in enumerate(pivots, 1):
        x, y = pivot["x"], pivot["y"]
        exit_position = (pivot["exitX"] - x, pivot["exitY"] - y)
        engine_owner, hinge = builder.game_object(f"Engine gimbal {index}", parent=transform, position=xyz(x, y))
        rotation = builder.move_element(0, hinge, [(-1., -max_angle), (1., max_angle)])
        movement = builder.mono("MoveModule", engine_owner, time=reference(0), targetTime=reference(0),
                                animationTime=.1, unscaledTime=0, animationElements=[rotation])
        flow = create_flow(builder, owner, variables, intake, fuel)
        engine = create_engine(builder, engine_owner, variables, thrust, isp, exit_position, flow, throttle, movement)
        builder.attach(owner, flow)
        builder.attach(engine_owner, movement, engine)
        for layer_name, layer in artwork_layers.get(index - 1, ()):
            builder.draw_artwork_layer(layer, hinge, ppu, material, layer_name, pivot=(x, y))
        if first_engine is None:
            first_engine = engine
        plumes.append((*exit_position, pivot["width"] / 2, hinge))

    add_effects(builder, owner, transform, throttle, plumes, flame)
    return [event(first_engine, "ToggleEngine")]


def add_engine(builder, owner, transform, variables, config, *, artwork_layers=None, ppu=None, material=None):
    """Attach one fixed motor or a shared group of independently mounted gimbals."""
    flame = flame_options(config.get("flame"))
    if config.get("gimbal"):
        return add_gimballed_engine(builder, owner, transform, variables, config, flame,
                                    artwork_layers or {}, ppu, material)

    nozzle = position(config, "nozzle")
    exhausts = []
    for item in config.get("exhausts") or [{**config["nozzle"], "width": .75}]:
        nozzle_x, nozzle_y = position({"nozzle": item}, "nozzle")
        width = float(item["width"])
        if not isfinite(width) or width <= 0:
            raise ValueError("An engine exhaust requires a positive width")
        exhausts.append((nozzle_x, nozzle_y, width / 2))

    thrust = positive(config.get("thrust", THRUST), "engine thrust")
    isp = positive(config.get("isp", ISP), "engine specific impulse")
    attachment, intake = create_mount(builder, owner, variables, config)
    fuel = builder.liquid_fuel()
    flow = create_flow(builder, owner, variables, intake, fuel)
    throttle = reference(0, variables, "throttle")
    engine = create_engine(builder, owner, variables, thrust, isp, nozzle, flow, throttle)
    save_engine_variables(builder, variables, gimballed=False)
    builder.attach(owner, attachment, intake, flow, engine)
    add_effects(builder, owner, transform, throttle, exhausts, flame)
    return [event(engine, "ToggleEngine")]

