"""Build a multi-part SFS Android pack from an editor artwork snapshot."""

from dataclasses import dataclass, replace
from hashlib import sha256
import math

import UnityPy

from export_solar import (ASSEMBLY_FORMAT, Artwork, Bounds, InvalidProject, MAX_SPRITES, Project, SolarPack, Track,
                          animation_curve, artwork, name, number, read_frames, record)
from sfs_bundle import calls, event, label, links, point, pointer, reference, saved_double, value, xy, xyz

INTERACTIVE = {"docking", "parachute", "engine", "rcs", "separator", "solar"}
MAX_ATTACHMENTS = 128
BUILD_FACE_CLEARANCE = .002
# Deterministic asset ID used by Android packs built with the toolkit's Liquid_Fuel.
STOCK_FUEL_ID = -3274095825749798273
Position = tuple[float, float]
Edge = tuple[Position, Position]


@dataclass(frozen=True)
class ArtworkLayer:
    point_index: int | None
    art: Artwork
    order: int = 0


@dataclass
class Assembly:
    id: str
    art: Project
    mass: float
    polygon: list[tuple[float, float]]
    systems: dict
    activation: dict[str, list[tuple[float, float]]]
    layers: tuple[ArtworkLayer, ...]
    frame_angle: float = 0.
    snaps: tuple[Position, ...] = ()
    attachment_edges: tuple[Edge, ...] = ()
    separator_edge: Edge | None = None
    build_outline: list[Position] | None = None


def coordinates(raw, path):
    raw = record(raw, path)
    return number(raw.get("x"), f"{path}.x"), number(raw.get("y"), f"{path}.y")


def config_point(config, path, default):
    if "position" in config:
        return coordinates(config["position"], path + ".position")
    if "x" in config or "y" in config:
        return coordinates(config, path)
    return default


def docking_frame(raw):
    raw = record(raw, "docking.edge")
    ax, ay = coordinates(raw.get("start"), "docking.edge.start")
    bx, by = coordinates(raw.get("end"), "docking.edge.end")
    normal_x, normal_y = coordinates(raw.get("normal"), "docking.edge.normal")
    dx, dy = bx - ax, by - ay
    width = math.hypot(dx, dy)
    if not math.isfinite(width) or width < .05 - 1e-8:
        raise InvalidProject("docking.edge must be at least 0.05 m for native surface overlap.")
    normal_length = math.hypot(normal_x, normal_y)
    if not math.isfinite(normal_length) or normal_length <= 0:
        raise InvalidProject("docking.edge.normal must be a nonzero outward vector.")
    normal_dot = (-dy / width * (normal_x / normal_length) + dx / width * (normal_y / normal_length))
    if abs(normal_dot) < .999:
        raise InvalidProject("docking.edge.normal must be perpendicular to the selected edge.")
    # Extract the exact face normal from the endpoints; the supplied normal picks its outward side.
    side = 1 if normal_dot > 0 else -1
    angle = math.atan2(side * -dy, side * dx)
    return (ax + dx / 2, ay + dy / 2), max(.05, width), angle


def rotate(position, angle):
    if not angle:
        return position
    x, y = position
    cosine, sine = math.cos(angle), math.sin(angle)
    return x * cosine - y * sine, x * sine + y * cosine


def has_docking_attachment(polygon, width):
    # A matching physical edge already participates in the normal native attachment system.
    half, epsilon = width / 2, 1e-6
    return any(abs(ay) <= epsilon and abs(by) <= epsilon
               and min(ax, bx) <= -half + epsilon and max(ax, bx) >= half - epsilon
               for (ax, ay), (bx, by) in zip(polygon, polygon[1:] + polygon[:1]))


def authored_attachments(raw, x, y):
    data = {} if raw is None else record(raw, "attachments")
    snaps, edges = data.get("snaps", []), data.get("edges", [])
    for key, items in (("snaps", snaps), ("edges", edges)):
        if not isinstance(items, list) or len(items) > MAX_ATTACHMENTS:
            raise InvalidProject(f"attachments.{key} must be an array with up to {MAX_ATTACHMENTS} entries.")

    def local(raw_point, field):
        wx, wy = coordinates(raw_point, field)
        location = wx - x, wy - y
        if not all(math.isfinite(value) for value in location):
            raise InvalidProject(f"{field} is outside the usable part coordinates.")
        return location

    snap_points = tuple(dict.fromkeys(local(item, f"attachments.snaps[{i}]") for i, item in enumerate(snaps)))
    seen = set()
    lines = []
    normals = {}
    for index, item in enumerate(edges):
        path = f"attachments.edges[{index}]"
        item = record(item, path)
        start, end = (local(item.get(key), f"{path}.{key}") for key in ("start", "end"))
        length = math.dist(start, end)
        if not math.isfinite(length) or length < .05 - 1e-8:
            raise InvalidProject(f"{path} must be at least 0.05 m for native surface overlap.")
        key = frozenset((start, end))
        if key not in seen:
            seen.add(key)
            lines.append((start, end))
        if item.get("normal") is not None:
            nx, ny = coordinates(item["normal"], f"{path}.normal")
            magnitude = math.hypot(nx, ny)
            perpendicular = (start[1] - end[1]) / length, (end[0] - start[0]) / length
            if not math.isfinite(magnitude) or magnitude <= 0:
                raise InvalidProject(f"{path}.normal must be a nonzero outward vector.")
            alignment = nx / magnitude * perpendicular[0] + ny / magnitude * perpendicular[1]
            if abs(alignment) < .999:
                raise InvalidProject(f"{path}.normal must be perpendicular to the selected edge.")
            normals.setdefault(key, perpendicular if alignment > 0 else (-perpendicular[0], -perpendicular[1]))
    return snap_points, tuple(lines), normals


def trimmed_build_outline(polygon, edges, normals):
    trimmed = polygon
    for edge in edges:
        normal = normals.get(frozenset(edge))
        if normal is None:
            continue
        nx, ny = normal
        ax, ay = edge[0]

        def distance(vertex):
            return (vertex[0] - ax) * nx + (vertex[1] - ay) * ny + BUILD_FACE_CLEARANCE

        clipped = []
        previous = trimmed[-1]
        before = distance(previous)
        for vertex in trimmed:
            after = distance(vertex)
            if (before <= 0) != (after <= 0):
                ratio = before / (before - after)
                clipped.append(tuple(a + (b - a) * ratio for a, b in zip(previous, vertex)))
            if after <= 0:
                clipped.append(vertex)
            previous, before = vertex, after
        trimmed = [vertex for i, vertex in enumerate(clipped)
                   if math.dist(vertex, clipped[i - 1]) > 1e-9]
        if len(trimmed) < 3:
            return None
    if trimmed == polygon:
        return None
    try:
        return outline([xy(*vertex) for vertex in trimmed], "build outline", 0, 0)
    except InvalidProject:
        # A concave hull can split into separate islands under a plane. Keep its original build polygon.
        return None


def closest_attachment(edges, anchor):
    def distance(edge):
        (ax, ay), (bx, by) = edge
        dx, dy = bx - ax, by - ay
        length = math.hypot(dx, dy)
        tx, ty = dx / length, dy / length
        rx, ry = anchor[0] - ax, anchor[1] - ay
        along = min(length, max(0., rx * tx + ry * ty))
        return math.hypot(rx - tx * along, ry - ty * along), abs(ty)

    return min(edges, key=distance)


def attachment_normal(edge, inside):
    (ax, ay), (bx, by) = edge
    length = math.dist(*edge)
    nx, ny = (ay - by) / length, (bx - ax) / length
    toward_inside = (inside[0] - ax) * nx + (inside[1] - ay) * ny
    if toward_inside > 1e-8 or (abs(toward_inside) <= 1e-8 and ny < 0):
        return -nx, -ny
    return nx, ny


def without_dock_overlap(edge, dock_width):
    if dock_width is None or any(abs(y) > 1e-6 for _, y in edge):
        return (edge,)
    # Docking retains its native centered surface. Keep authored extensions beyond either end.
    (ax, ay), (bx, by) = edge
    low, high = sorted((ax, bx))
    half = dock_width / 2
    if low >= half or high <= -half:
        return (edge,)
    slices = ((low, min(-half, high)), (max(half, low), high))
    return tuple(((a, 0.), (b, 0.)) if ax < bx else ((b, 0.), (a, 0.))
                 for a, b in slices if b - a > 1e-6)


def explicit_rails(assembly):
    dock_width = assembly.systems.get("docking", {}).get("width")
    return tuple(remaining for edge in assembly.attachment_edges for remaining in without_dock_overlap(edge, dock_width))


def enabled_system(systems, kind):
    config = systems.get(kind)
    if config is None or config is False:
        return None
    return {} if config is True else record(config, kind)


def outline(raw, path, x, y):
    if isinstance(raw, dict):
        raw = raw.get("polygon", raw.get("points"))
    if not isinstance(raw, list):
        raise InvalidProject(f"{path} must be a polygon.")
    points = [(a - x, b - y) for a, b in (coordinates(vertex, path) for vertex in raw)]
    if len(points) > 1 and points[0] == points[-1]:
        points.pop()
    if len(points) < 3 or len(set(points)) != len(points) or abs(polygon_area(points)) < 1e-9:
        raise InvalidProject(f"{path} must have at least three distinct vertices and nonzero area.")
    for index, a in enumerate(points):
        b = points[(index + 1) % len(points)]
        for other in range(index + 2, len(points)):
            if index == 0 and other == len(points) - 1:
                continue
            if segments_intersect(a, b, points[other], points[(other + 1) % len(points)]):
                raise InvalidProject(f"{path} must not intersect itself.")
    if polygon_area(points) > 0:
        points.reverse()
    return points


def segments_intersect(a, b, c, d):
    for axis in (0, 1):
        if max(a[axis], b[axis]) < min(c[axis], d[axis]) or max(c[axis], d[axis]) < min(a[axis], b[axis]):
            return False
    def turn(p, q, r):
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
    return turn(a, b, c) * turn(a, b, d) <= 0 and turn(c, d, a) * turn(c, d, b) <= 0


def shifted_bounds(bounds, x, y):
    return Bounds(bounds.min_x - x, bounds.min_y - y, bounds.max_x - x, bounds.max_y - y)


def polygon_area(points):
    return .5 * sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(points, points[1:] + points[:1]))


def convex_hull(points):
    def half(sequence):
        result = []
        for point in sequence:
            while len(result) > 1:
                a, b = result[-2:]
                turn = (b[0] - a[0]) * (point[1] - a[1]) - (b[1] - a[1]) * (point[0] - a[0])
                if turn > 0:
                    break
                result.pop()
            result.append(point)
        return result[:-1]

    ordered = sorted(set(points))
    return half(ordered) + half(reversed(ordered))


def alpha_polygon(body, *, allow_empty=False):
    alpha = body.image.getchannel("A")
    solid_mask = alpha.point(lambda channel: 255 if channel >= 64 else 0)
    solid = solid_mask.getbbox()
    if not solid:
        solid_mask = alpha
        solid = alpha.getbbox()
    if not solid:
        if allow_empty:
            return []
        raise ValueError("Static body has no visible artwork.")
    left, top, right, bottom = solid
    image_width, image_height = body.image.size
    bounds = body.bounds
    dx, dy = bounds.width / image_width, bounds.height / image_height
    points = []
    for row in range(top, bottom):
        span = solid_mask.crop((left, row, right, row + 1)).getbbox()
        if not span:
            continue
        row_left, _, row_right, _ = span
        for x in (left + row_left, left + row_right):
            points.extend((bounds.min_x + x * dx, bounds.max_y - y * dy) for y in (row, row + 1))
    if not points:
        return [(bounds.min_x + left * dx, bounds.max_y - bottom * dy),
                (bounds.min_x + left * dx, bounds.max_y - top * dy),
                (bounds.min_x + right * dx, bounds.max_y - top * dy),
                (bounds.min_x + right * dx, bounds.max_y - bottom * dy)]
    return convex_hull(points)


def rect_polygon(x, y, half=.1):
    return [(x-half,y-half),(x-half,y+half),(x+half,y+half),(x+half,y-half)]


def envelope(poly):
    xs, ys = zip(*poly)
    return Bounds(min(xs), min(ys), max(xs), max(ys))


def read_track(data, ppu):
    data = record(data, "track")
    art = artwork(data, "track", ppu)
    x, y = coordinates(data.get("hinge"), "track.hinge")
    if not (art.bounds.min_x - 1e-7 <= x <= art.bounds.max_x + 1e-7
            and art.bounds.min_y - 1e-7 <= y <= art.bounds.max_y + 1e-7):
        raise ValueError("Track hinge lies outside its PNG bounds.")
    frames = read_frames(data.get("frames"), "track.frames")
    return Track(name(data.get("name"), "track.name"), art, (x, y), frames)


def shift_art(art, x, y):
    return replace(art, bounds=shifted_bounds(art.bounds, x, y))


def local_track(track, x, y):
    return replace(track, art=shift_art(track.art, x, y), hinge=(track.hinge[0] - x, track.hinge[1] - y),
                   frames=tuple(replace(frame, x=frame.x - x, y=frame.y - y) for frame in track.frames))


def gimbal_points(raw):
    if raw is None or raw is False:
        return []
    points = record(raw, "engine.gimbal").get("points", [])
    if not isinstance(points, list) or len(points) > 16:
        raise InvalidProject("engine.gimbal.points must contain up to 16 pivots.")
    return points


def read_artwork_layers(raw, pivots, ppu):
    preferred = raw.get("gimbalArtworkLayers")
    if preferred is not None:
        if not isinstance(preferred, list) or len(preferred) > MAX_SPRITES - 17:
            raise InvalidProject("gimbalArtworkLayers must be an array of artwork runs.")
        layers = []
        for index, item in enumerate(preferred):
            path = f"gimbalArtworkLayers[{index}]"
            item = record(item, path)
            point_index = item.get("pointIndex")
            if point_index is not None and (type(point_index) is not int or not 0 <= point_index < len(pivots)):
                raise InvalidProject(f"{path}.pointIndex must refer to an existing gimbal pivot.")
            layers.append(ArtworkLayer(point_index, artwork(item, path, ppu)))
        return layers, True

    layers = []
    for index, point_data in enumerate(pivots):
        path = f"engine.gimbal.points[{index}]"
        item = record(point_data, path)
        if item.get("artwork") is not None:
            layers.append(ArtworkLayer(index, artwork(item["artwork"], path + ".artwork", ppu)))
    return layers, False


def initial_track_outline(track):
    first = track.frames[0]
    if not first.visible or first.scale_x == 0:
        return []
    angle = math.radians(first.rotation % 360)
    cosine, sine = math.cos(angle), math.sin(angle)
    hx, hy = track.hinge
    points = []
    for x, y in alpha_polygon(track.art, allow_empty=True):
        dx, dy = (x - hx) * first.scale_x, y - hy
        points.append((first.x + dx * cosine - dy * sine, first.y + dx * sine + dy * cosine))
    return points


def local_gimbal(raw, bounds, origin_x, origin_y, exhausts, nozzle_bottoms):
    points = gimbal_points(raw)
    if not points:
        return None
    max_angle = number(raw.get("maxAngle", 5.), "engine.gimbal.maxAngle")
    if not 0 <= max_angle <= 30:
        raise InvalidProject("engine.gimbal.maxAngle must be between 0 and 30 degrees.")
    pivots = []
    default_width = max(.08, min(.75, bounds.width / len(points)))
    for index, entry in enumerate(points):
        path = f"engine.gimbal.points[{index}]"
        pivot_x, pivot_y = coordinates(entry, path)
        exit_x = number(entry.get("exitX", pivot_x), path + ".exitX")
        exit_y = number(entry.get("exitY", nozzle_bottoms.get(index, bounds.min_y + origin_y)),
                        path + ".exitY")
        width = exhausts[index].get("width", default_width) if index < len(exhausts) else default_width
        width = number(entry.get("width", width), path + ".width", positive=True)
        pivots.append({"x": pivot_x - origin_x, "y": pivot_y - origin_y,
                       "exitX": exit_x - origin_x, "exitY": exit_y - origin_y, "width": width})
    return {"maxAngle": max_angle, "points": pivots}


def local_system(raw, kind, bounds, x, y, nozzle_bottoms):
    config = dict(raw)
    cx, cy = bounds.center
    defaults = {
        "engine": {"nozzle": (cx, bounds.min_y), "mount": (cx, bounds.max_y)},
        "rcs": {"position": (cx, cy)},
    }[kind]
    config["bounds"] = {"minX": bounds.min_x, "minY": bounds.min_y, "maxX": bounds.max_x, "maxY": bounds.max_y}
    for key, fallback in defaults.items():
        if key in config:
            wx, wy = coordinates(config[key], f"{kind}.{key}")
        elif key == "nozzle" or key == "position":
            wx, wy = config_point(config, kind, (fallback[0] + x, fallback[1] + y))
        else:
            wx, wy = fallback[0] + x, fallback[1] + y
        config[key] = xy(wx - x, wy - y)
    for key in ("exhausts", "nozzles"):
        if key not in config:
            continue
        if not isinstance(config[key], list):
            raise InvalidProject(f"{kind}.{key} must be an array.")
        converted = []
        for item in config[key]:
            wx, wy = coordinates(item, f"{kind}.{key}")
            converted.append({**item, "x": wx - x, "y": wy - y})
        config[key] = converted
    if kind == "engine":
        config.pop("mountEdge", None)
        config.pop("mountNormal", None)
        config.setdefault("mountWidth", max(.1, bounds.width))
        gimbal = local_gimbal(config.pop("gimbal", None), bounds, x, y, config.get("exhausts", []), nozzle_bottoms)
        if gimbal:
            config["gimbal"] = gimbal
    if kind == "rcs" and not config.get("nozzles"):
        point = config["position"]
        spacing = max(.1, min(bounds.width, bounds.height) * .3)
        config["nozzles"] = [
            {"x": point["x"], "y": point["y"] + spacing, "dx": 1, "dy": 0},
            {"x": point["x"], "y": point["y"] - spacing, "dx": -1, "dy": 0},
            {"x": point["x"] + spacing, "y": point["y"], "dx": 0, "dy": 1},
            {"x": point["x"] - spacing, "y": point["y"], "dx": 0, "dy": -1},
        ]
    return config


def activation_polygons(raw, systems, interactive, x, y):
    custom = dict(record(raw.get("activation") or {}, "activation"))
    for kind, config in systems.items():
        if kind in interactive and isinstance(config, dict) and config.get("activation") is not None:
            custom.setdefault(kind, config["activation"])
    zones = {}
    for kind, points in custom.items():
        if points is None:
            continue
        if kind not in interactive:
            raise InvalidProject(f"activation.{kind} requires an active clickable module.")
        zones[kind] = outline(points, f"activation.{kind}", x, y)
    return zones


def normalize_part(raw, ppu):
    raw = record(raw, "part")
    part_id = name(raw.get("id") or raw.get("name"), "part.id")
    title = name(raw.get("name"), "part.name")
    body = artwork(raw["body"], "body", ppu) if raw.get("body") is not None else None
    tracks = raw.get("tracks", [])
    if not isinstance(tracks, list) or len(tracks) > MAX_SPRITES:
        raise InvalidProject(f"{title} has an invalid list of animated tracks.")
    world_tracks = tuple(read_track(track, ppu) for track in tracks)
    systems = record(raw.get("systems", {}), "systems")
    engine = enabled_system(systems, "engine")
    pivots = gimbal_points(engine.get("gimbal")) if engine is not None else []
    world_layers, ordered_layers = read_artwork_layers(raw, pivots, ppu)
    if not body and not world_tracks and not world_layers:
        raise InvalidProject(f"{title} needs body, animated track or gimbal artwork.")
    if world_layers and len(world_layers) + len(world_tracks) > MAX_SPRITES - 17:
        raise InvalidProject(f"{title} has too many artwork layers and tracks for native sorting.")

    dock = enabled_system(systems, "docking")
    chute = enabled_system(systems, "parachute")
    nozzle_bottoms = {}
    visual_polygon = None
    if world_layers:
        visible = alpha_polygon(body, allow_empty=True) if body else []
        for layer in world_layers:
            layer_outline = alpha_polygon(layer.art, allow_empty=True)
            visible.extend(layer_outline)
            if layer.point_index is not None and layer_outline:
                bottom = min(y for _, y in layer_outline)
                previous = nozzle_bottoms.get(layer.point_index, bottom)
                nozzle_bottoms[layer.point_index] = min(previous, bottom)
        for track in world_tracks:
            visible.extend(initial_track_outline(track))
        if visible:
            visual_polygon = convex_hull(visible)

    collision = raw.get("collision")
    if collision is not None:
        world_polygon = outline(collision, "collision", 0, 0)
    elif visual_polygon:
        world_polygon = visual_polygon
    elif body:
        world_polygon = alpha_polygon(body)
    elif world_tracks:
        folded = world_tracks[0].frames[0]
        world_polygon = rect_polygon(folded.x, folded.y)
    else:
        raise InvalidProject(f"{title} has no visible gimbal artwork or collision outline.")
    physical = envelope(world_polygon)
    visual = envelope(visual_polygon) if visual_polygon else physical
    if raw.get("origin") is not None:
        requested_origin = coordinates(raw["origin"], "origin")
    elif world_layers:
        requested_origin = visual.center
    elif body:
        requested_origin = body.bounds.center
    else:
        requested_origin = world_tracks[0].hinge
    dock_edge = dock.get("edge") if dock is not None else None
    frame_angle = 0.
    if dock_edge is not None:
        # Native docking aligns Part origins and Part +Y axes, even if its trigger is on a child.
        (x, y), edge_width, frame_angle = docking_frame(dock_edge)
    elif dock is not None:
        x, y = config_point(dock, "docking", (physical.center[0], physical.max_y))
    else:
        x, y = requested_origin
    snaps, authored_edges, normals = authored_attachments(raw.get("attachments"), x, y)
    separator_edge = None
    polygon = [(a - x, b - y) for a, b in world_polygon]
    area = polygon_area(polygon)
    if area > 0:
        polygon.reverse()
    bounds = envelope(polygon)
    native = {}
    if dock is not None:
        native["docking"] = {
            "width": edge_width if dock_edge is not None else number(
                dock.get("width", max(.1, bounds.width * .35)), "docking.width", positive=True),
            "dockDistance": number(dock.get("dockDistance", .03), "docking.dockDistance", positive=True),
            "pullDistance": number(dock.get("pullDistance", 3.), "docking.pullDistance", positive=True),
            "pullForce": number(dock.get("pullForce", .5), "docking.pullForce", positive=True),
        }
        if dock_edge is not None:
            native_polygon = [rotate(vertex, frame_angle) for vertex in polygon]
            native["docking"]["attachment"] = not has_docking_attachment(native_polygon, edge_width)
    if chute is not None:
        cx, cy = config_point(chute, "parachute", (physical.center[0], physical.max_y))
        native["parachute"] = {
            "position": (cx - x, cy - y),
            "height": number(chute.get("maxDeployHeight", 2500.), "parachute.maxDeployHeight", positive=True),
            "velocity": number(chute.get("maxDeployVelocity", 250.), "parachute.maxDeployVelocity", positive=True),
        }
    control = enabled_system(systems, "control")
    if control is not None:
        native["control"] = number(control.get("torque", systems.get("torque", 2.8)), "control.torque", positive=True)
    separator = enabled_system(systems, "separator")
    if separator is not None:
        sx, sy = config_point(separator, "separator", (physical.center[0], physical.max_y))
        width = number(separator.get("width", bounds.width), "separator.width", positive=True)
        raw_force = separator.get("force", .25)
        force = coordinates(raw_force, "separator.force") if isinstance(raw_force, dict) else (0, number(raw_force, "separator.force"))
        if authored_edges:
            separator_edge = closest_attachment(authored_edges, (sx - x, sy - y))
            if not isinstance(raw_force, dict):
                nx, ny = normals.get(frozenset(separator_edge)) or attachment_normal(separator_edge, bounds.center)
                magnitude = force[1]
                force = nx * magnitude, ny * magnitude
        native["separator"] = (sx - x, sy - y, width, force)
    fuel = enabled_system(systems, "fuel")
    if fuel is not None:
        capacity = number(fuel.get("capacity", 12.), "fuel.capacity", positive=True)
        amount = number(fuel.get("amount", capacity), "fuel.amount")
        if not 0 <= amount <= capacity:
            raise InvalidProject("fuel.amount must be between zero and capacity.")
        native["fuel"] = (capacity, amount)
    shield = enabled_system(systems, "heatShield")
    if shield is not None or ("heatShield" not in systems and dock is not None and chute is not None):
        config = shield or {}
        tolerance = config.get("heatTolerance", config.get("tolerance", 2))
        if type(tolerance) not in (int, float) or tolerance not in (0, 1, 2):
            raise InvalidProject("heatShield.heatTolerance must be 0, 1, or 2.")
        native["heatShield"] = int(tolerance)
    for kind in ("engine", "rcs"):
        config = engine if kind == "engine" else enabled_system(systems, kind)
        if config is not None:
            layout = shifted_bounds(visual, x, y) if kind == "engine" and world_layers else bounds
            native[kind] = local_system(config, kind, layout, x, y, nozzle_bottoms)
            if kind == "engine" and authored_edges:
                mount = native[kind]["mount"]
                edge = closest_attachment(authored_edges, (mount["x"], mount["y"]))
                native[kind]["mountEdge"] = edge
                native[kind]["mountNormal"] = normals.get(frozenset(edge)) or attachment_normal(edge, layout.center)
    if body:
        body = shift_art(body, x, y)
    duration = number(raw.get("duration", 2), "duration", positive=True)
    track_objects = tuple(local_track(track, x, y) for track in world_tracks)
    first_order = (6 if "rcs" in native else 1) if ordered_layers else -len(world_layers)
    layers = tuple(ArtworkLayer(layer.point_index, shift_art(layer.art, x, y), first_order + index)
                   for index, layer in enumerate(world_layers))
    mass = number(raw.get("mass", 2.9 if dock is not None else max(.15, abs(area) * .12)), "mass", positive=True)
    clickable = set(native) & INTERACTIVE
    if track_objects:
        clickable.add("solar")
    activation = activation_polygons(raw, systems, clickable, x, y)
    snap_points = tuple(rotate(point, frame_angle) for point in snaps)
    structural_edges = tuple(tuple(rotate(point, frame_angle) for point in edge) for edge in authored_edges)
    trimmed = trimmed_build_outline(polygon, authored_edges, normals) if normals else None
    build_outline = [rotate(point, frame_angle) for point in trimmed] if trimmed else None
    return Assembly(part_id, Project(title, duration, ppu, body, track_objects), mass, polygon, native,
                    activation, layers, frame_angle, snap_points, structural_edges, separator_edge, build_outline)


def use_event(module, method):
    return {**event(module,method),"m_Mode":0}


def root_name(export_id, assembly_id):
    suffix = sha256((export_id + "\0" + assembly_id).encode()).hexdigest()[:12]
    return "AssemblyPart_" + suffix


class AssemblyPack(SolarPack):
    def __init__(self, template):
        super().__init__(template)
        self.fuel_asset = None
        self.use_stock_fuel = False

    def liquid_fuel(self):
        if self.fuel_asset is None:
            display = {"TranslatableName": "Liquid_Fuel", "plainText": 0} if self.use_stock_fuel else label("液体燃料")
            identifier = STOCK_FUEL_ID if self.use_stock_fuel else None
            self.fuel_asset = self.mono("ResourceType", identifier=identifier, m_Name="Liquid_Fuel",
                                        displayName=display, resourceUnit={"TranslatableName": "Mass_Unit", "plainText": 0},
                                        resourceMass=1., transferRate=1.)
        return self.fuel_asset

    def add_fuel(self, owner, variables, spec, dry_mass):
        capacity,amount=spec
        wet_mass=dry_mass+capacity
        resource=self.mono("ResourceModule",owner,children=[],flowModules=[],parent=pointer(),
                           resourceType=pointer(self.liquid_fuel()),showDescription=1,setMass=1,
                           wetMass=reference(wet_mass,variables),dryMassPercent=reference(dry_mass/wet_mass,variables),
                           resourcePercent=reference(amount/capacity,variables,"fuel_percent"),
                           mass=reference(dry_mass+amount,variables,"fuel_mass"))
        self.attach(owner,resource)

    def native_component(self, kind, owner, **attributes):
        fields = self.templates[kind].read_typetree()
        for link in links(fields):
            link.update(pointer())
        fields.update(m_GameObject=pointer(owner), **attributes)
        return self.add(kind,fields)

    def collision_polygon(self, owner, variables, polygon, *, depth=1., physical=True):
        mark=int(physical)
        return self.mono("CustomPolygon",owner, attachmentSurfaces=mark, dragSurfaces=mark,
                         attachByOverlap=mark, colliderArea=mark, clickArea=1, physicsCollider=0,
                         baseDepth=depth, composedBaseDepth=value(0,variables), isComposedDepth=0,
                         polygonVertices=[xy(*vertex) for vertex in polygon])

    def add_detachment_surface(self, owner, variables, x, y, width, force=(0, .25), show=False, attachment=False,
                               edge=None):
        endpoints = edge if edge is not None else ((x-width/2,y),(x+width/2,y))
        surface=self.mono("CustomSurfaces",owner,attachmentSurfaces=int(attachment),dragSurfaces=0,points=[],
                          pointsArray=[{"loop":0,"points":[point(*vertex,variables) for vertex in endpoints]}],
                          loop=0,edit=0,view=0,gridSize=.125)
        detach=self.mono("DetachModule",owner,activatedByLES=0,cannotDetachIfSurfaceCovered=0,
                         forceMultiplier=reference(.5,variables),onDetach=calls(),
                         separationForce=point(*force, variables),separationSurface=pointer(surface),
                         showDescription=int(show),showForceMultiplier=int(show),surfaceForCover=pointer(),
                         useForceMultiplierEvenIfNotShown=0)
        self.attach(owner,surface,detach)
        return surface,detach

    def add_docking(self, owner, transform, variables, config, explicit_attachments=False):
        surface,detach=self.add_detachment_surface(owner,variables,0,0,config["width"],
                                                   attachment=explicit_attachments or config.get("attachment",False))
        trigger_owner, _=self.game_object("Docking Trigger",parent=transform)
        self.update(trigger_owner,m_Layer=30)
        trigger_id=self.reserve()
        dock=self.mono("DockingPortModule",owner,trigger=pointer(trigger_id),occupationSurface=pointer(surface),
                       dockDistance=config["dockDistance"],pullDistance=config["pullDistance"],
                       pullForce=config["pullForce"],forceMultiplier=reference(.5,variables),
                       isOccupied={"value":0},isOnCooldown={"value":0},isDockable={"value":1})
        self.mono("DockingPortTrigger",trigger_owner,identifier=trigger_id,dockingPort=pointer(dock))
        rigid=self.native_component("Rigidbody2D",trigger_owner,m_BodyType=1,m_GravityScale=0.)
        circle=self.native_component("CircleCollider2D",trigger_owner,m_IsTrigger=True,m_Offset=xy(),m_Radius=config["pullDistance"])
        self.attach(trigger_owner,rigid,circle,trigger_id)
        self.attach(owner,dock)
        return use_event(detach,"Detach")

    def canopy_image(self):
        for obj in self.serial.objects.values():
            if obj.type.name != "Sprite":
                continue
            fields=obj.read_typetree()
            if fields["m_Name"]=="ParachuteCanopy":
                texture=fields["m_RD"]["texture"]["m_PathID"]
                return self.serial.objects[texture].parse_as_object().image.convert("RGBA")
        raise ValueError("Parachute canopy is missing from the native template.")

    def move_element(self, kind, transform, x, y=(), stepped=False):
        return {**self.element_defaults,"type":kind,"offset":0.,"transform":pointer(transform),
                "X":animation_curve(x,stepped=stepped),"Y":animation_curve(y),
                "boolVariable":reference(0),"floatVariable":reference(0.)}

    def add_chute(self, owner, transform, variables, config, material, prefix):
        canopy, hinge=self.game_object("Parachute Canopy",parent=transform,position=xyz(*config["position"]))
        self.update(canopy,m_IsActive=False)
        self.update(hinge,m_LocalScale=xyz(.04,.04,1))
        self.draw_sprite(canopy,self.canopy_image(),prefix+"_canopy",64,material,pivot=(.5,.0125),sort=2)
        state=reference(0.,variables,"chute_state")
        target=reference(0.,variables,"chute_target")
        move=self.mono("MoveModule",owner,time=state,targetTime=target,animationTime=2.,unscaledTime=0,
                       animationElements=[
                           self.move_element(1,hinge,[(0,.04),(1,.48),(2,1),(3,1)],[(0,.04),(1,.62),(2,1),(3,1)]),
                           self.move_element(7,hinge,[(0,0),(.05,1),(3,0)],stepped=True),
                       ])
        parachute=self.mono("ParachuteModule",owner,maxDeployHeight=config["height"],maxDeployVelocity=config["velocity"],
                            drag=animation_curve([(0,0),(1,25),(2,250),(3,0)]),
                            parachute=pointer(hinge),state=state,targetState=target,onDeploy=calls())
        self.attach(owner,move,parachute)
        return use_event(parachute,"DeployParachute")

    def draw_artwork_layer(self, layer, parent, ppu, material, layer_name, pivot=(0., 0.)):
        x, y = layer.art.bounds.center
        sprite_owner, _ = self.game_object(layer_name, parent=parent, position=xyz(x - pivot[0], y - pivot[1]))
        self.draw_sprite(sprite_owner, layer.art.image, layer_name, ppu, material, sort=layer.order)

    def add_solar(self, owner, transform, variables, art, material, prefix, sort_offset=0):
        motion=[]
        count=len(art.tracks)
        for index,track in enumerate(art.tracks):
            first=track.frames[0]
            holder,hinge=self.game_object(track.name,parent=transform,position=xyz(first.x,first.y),
                                          rotation=math.radians(first.rotation % 360))
            self.update(holder,m_IsActive=first.visible)
            self.update(hinge,m_LocalScale=xyz(first.scale_x,1,0))
            self.draw_sprite(holder,track.art.image,f"{prefix}_wing_{index+1}",art.ppu,material,
                             track.art.bounds.pivot(*track.hinge),sort=index-count+sort_offset)
            motion.extend(self.element(kind,hinge,track.frames,field,other,stepped=kind==7)
                          for kind,field,other in [(2,"x","y"),(0,"rotation",None),
                                                   (1,"scale_x",None),(7,"visible",None)])
        animator=self.mono("MoveModule",owner,time=reference(0.,variables,"solar_position"),
                           targetTime=reference(0.,variables,"solar_target"),animationTime=art.duration,
                           unscaledTime=0,animationElements=motion)
        toggle=self.mono("ToggleModule",owner,label=label("展开 / 收起太阳翼"),state=pointer(animator))
        self.attach(owner,animator,toggle)
        return event(animator,"Toggle")

    def add_attachments(self, owner, variables, assembly):
        if assembly.snaps:
            magnets = self.mono("MagnetModule", owner, points=[
                {"position": point(*location, variables)} for location in assembly.snaps
            ])
            self.attach(owner, magnets)
        edges = explicit_rails(assembly)
        if edges:
            rails = self.mono("CustomSurfaces", owner, attachmentSurfaces=1, dragSurfaces=0, points=[],
                              pointsArray=[{"loop": 0, "points": [point(*vertex, variables) for vertex in edge]}
                                           for edge in edges], loop=0, edit=0, view=0, gridSize=.125)
            self.attach(owner, rails)

    def add_assembly(self, assembly, category, material, export_id):
        art=assembly.art
        prefix = root_name(export_id, assembly.id)
        owner, transform=self.game_object(prefix)
        art_owner, art_transform = owner, transform
        if assembly.frame_angle:
            # Keep authored artwork, motion and direction-bearing components in their original basis.
            art_owner, art_transform = self.game_object("Authored Axes",parent=transform,rotation=assembly.frame_angle)
        systems=assembly.systems
        saved=[]
        if art.tracks:
            saved.extend((saved_double("solar_position",0.),saved_double("solar_target",0.)))
        if "parachute" in systems:
            saved.extend((saved_double("chute_state",0.),saved_double("chute_target",0.)))
        if "fuel" in systems:
            capacity,amount=systems["fuel"]
            saved.extend((saved_double("fuel_percent",amount/capacity),saved_double("fuel_mass",assembly.mass+amount)))
        if "heatShield" in systems:
            saved.append(saved_double("shield_temp",0.))
        variables=self.mono("VariablesModule",owner,boolVariables={"saves":[]},stringVariables={"saves":[]},
                            doubleVariables={"saves":saved})
        orient=self.mono("OrientationModule",owner,orientation={"value":xyz(1,1,0)})
        vertices = [rotate(vertex, assembly.frame_angle) for vertex in assembly.polygon]
        polygon=self.collision_polygon(owner,variables,vertices)
        if assembly.attachment_edges:
            self.update(polygon,attachmentSurfaces=0,attachByOverlap=0)
        collider=self.mono("PolygonCollider",owner,impactTolerance=1,polygon=pointer(polygon),ownEngineNozzle=pointer())
        self.attach(owner,variables,orient,polygon,collider)
        if assembly.build_outline:
            self.update(polygon,colliderArea=0)
            build=self.collision_polygon(owner,variables,assembly.build_outline)
            self.update(build,attachmentSurfaces=0,dragSurfaces=0,attachByOverlap=0,clickArea=0)
            self.attach(owner,build)
        self.add_attachments(owner, variables, assembly)
        if "rcs" in systems and "rcs" not in assembly.activation:
            overlay_click=self.collision_polygon(owner,variables,vertices,depth=12.,physical=False)
            self.attach(owner,overlay_click)
        if art.body:
            body_owner,_=self.game_object("Assembly artwork",parent=art_transform,position=xyz(*art.body.bounds.center))
            self.draw_sprite(body_owner,art.body.image,prefix+"_body",art.ppu,material,sort=5 if "rcs" in systems else 0)
        moving_layers = {}
        for index, layer in enumerate(assembly.layers, 1):
            layer_name = f"{prefix}_art_{index}"
            if layer.point_index is None:
                self.draw_artwork_layer(layer, art_transform, art.ppu, material, layer_name)
            else:
                moving_layers.setdefault(layer.point_index, []).append((layer_name, layer))
        actions = {}
        if "docking" in systems:
            actions["docking"] = [self.add_docking(owner, transform, variables, systems["docking"],
                                                   explicit_attachments=bool(assembly.attachment_edges))]
        if "parachute" in systems:
            actions["parachute"] = [self.add_chute(owner, art_transform, variables, systems["parachute"], material, prefix)]
        if art.tracks:
            highest_layer = max((layer.order for layer in assembly.layers), default=-1)
            sort_offset = highest_layer + len(art.tracks) + 1 if highest_layer >= 0 else 0
            actions["solar"] = [self.add_solar(owner, art_transform, variables, art, material, prefix, sort_offset)]
        if "separator" in systems:
            _, detach = self.add_detachment_surface(art_owner, variables, *systems["separator"], show=True,
                                                    edge=assembly.separator_edge)
            actions["separator"] = [use_event(detach, "Detach")]
        part_mass=value(assembly.mass,variables)
        if "fuel" in systems:
            self.add_fuel(owner,variables,systems["fuel"],assembly.mass)
            part_mass={"input":"fuel_mass","variables":pointer(variables)}
        if "heatShield" in systems:
            shield=self.mono("HeatModule",owner,heatTolerance=systems["heatShield"],isHeatShield=1,useCustomName=1,
                             customName=label("隔热底板"),temperature=reference(0.,variables,"shield_temp"))
            self.attach(owner,shield)
        if "control" in systems:
            control=self.mono("ControlModule",owner,hasControl=reference(1,variables))
            torque=self.mono("TorqueModule",owner,enabled=reference(1,variables),showDescription=1,
                             torque=value(systems["control"],variables))
            self.attach(owner,control,torque)
        if "engine" in systems:
            from engine_module import add_engine
            actions["engine"] = add_engine(self, art_owner, art_transform, variables, systems["engine"],
                                           artwork_layers=moving_layers, ppu=art.ppu, material=material)
        if "rcs" in systems:
            from rcs_module import add_rcs
            actions["rcs"] = add_rcs(self, art_owner, art_transform, variables, {**systems["rcs"], "material": material})
        on_click = self.part_click(owner, variables, actions, assembly)
        functionality=[]
        docking_label = "对接" if "attachment" in systems.get("docking", {}) else "前端对接"
        for key,text in (("docking",docking_label),("parachute","点击舱体部署降落伞"),
                         ("engine","主发动机"),("rcs","姿态控制"),("control","飞船操控"),
                         ("fuel","液体燃料"),("separator","点击分离"),("heatShield","防热底板")):
            if key in systems:
                functionality.append(text)
        if art.tracks:
            functionality.append("点击展开或收起")
        center = rotate(envelope(assembly.polygon).center, assembly.frame_angle)
        part=self.mono("Part",owner,centerOfMass=point(*center,variables),
                       density=.65,description=label(" / ".join(functionality) or "蓝图装配零件"),
                       displayName=label(art.name),mass=part_mass,onPartUsed=on_click,
                       orientation=pointer(orient),temperature=float("-inf"),variablesModule=pointer(variables),
                       variants=[{"tags":[],"variants":[{"changes":[],"cost":0.,
                                  "tags":[{"priority":0,"tag":pointer(category)}]}]}])
        self.attach(owner,part)
        self.assets.append((prefix.lower()+".prefab",owner))

    def part_click(self, owner, variables, actions, assembly):
        outlines = {kind: [rotate(vertex, assembly.frame_angle) for vertex in outline]
                    for kind, outline in assembly.activation.items()}
        if "docking" in actions and "docking" not in outlines:
            half = assembly.systems["docking"]["width"] / 2
            outlines["docking"] = [(-half, 0), (half, 0), (half, -.28), (-half, -.28)]
        fallback = calls(*(event for kind, events in actions.items() if kind not in outlines for event in events))
        if not outlines:
            return fallback

        zones = []
        for index, (kind, outline) in enumerate(outlines.items()):
            # The game's click test dispatches by the winning polygon. Earlier authored zones are in front.
            depth = 20. + len(outlines) - index
            polygon = self.collision_polygon(owner, variables, outline, depth=depth, physical=False)
            self.attach(owner, polygon)
            zones.append({"polygons": [pointer(polygon)], "onPartUsed": calls(*actions[kind])})
        # The explicit click regions govern mouse clicks. Staging retains ordinary actions.
        staging = calls(*(event for kind, events in actions.items() if kind != "docking" for event in events))
        activation = self.mono("ActivationZoneModule", owner, activationZones=zones,
                               onPartUsed_Default=fallback, overwriteOnStage=1, onPartUsed_Staging=staging)
        self.attach(owner, activation)
        return calls(use_event(activation, "OnPartUsed"))

    def build_assemblies(self, title, assemblies, export_id):
        self.use_stock_fuel = not any("fuel" in assembly.systems for assembly in assemblies)
        metadata=self.mono("PackData",m_Name="AssemblyData_"+export_id,DisplayName=title,Version="1.0.0",
                           Author="",Description="Parts exported from the artwork project.",ShowIcon=0,Icon=pointer())
        category=self.mono("PickCategory",m_Name="AssemblyCategory_"+export_id,displayName=label(title))
        self.assets.extend((("packdata.asset",metadata),("category.asset",category)))
        material=self.material()
        for assembly in assemblies:
            self.add_assembly(assembly,category,material,export_id)
        for identifier, item in self.entries.items():
            if item.type.name == "SpriteRenderer":
                self.update(identifier, m_SortingOrder=self.records[identifier]["m_SortingOrder"] + 11)
        return self.android_payload("qt_assembly_parts_"+export_id)


def verify(payload, assemblies, export_id):
    bundle=UnityPy.load(payload)
    objects={obj.path_id:obj for obj in bundle.objects}
    if len(bundle.container) != len(assemblies)+2:
        raise ValueError("Unexpected number of exported prefab assets.")
    schemas={}
    by_root={}
    for obj in objects.values():
        if obj.type.name!="MonoBehaviour":
            continue
        data=obj.read_typetree()
        script_id=data["m_Script"]["m_PathID"]
        script=schemas.get(script_id)
        if not script:
            script=objects[script_id].read_typetree()["m_ClassName"]
            schemas[script_id]=script
        owner=data["m_GameObject"]["m_PathID"]
        by_root.setdefault(owner,{}).setdefault(script,[]).append(data)
    roots = {objects[owner].read_typetree()["m_Name"]: owner
             for owner, modules in by_root.items() if "Part" in modules}
    if set(roots) != {root_name(export_id, assembly.id) for assembly in assemblies}:
        raise ValueError("Native Part roots are incomplete.")
    for assembly in assemblies:
        owner = roots[root_name(export_id, assembly.id)]
        modules = by_root[owner]
        art_owner = owner
        available_modules = set(modules)
        if assembly.frame_angle:
            children = transform_of(objects, owner).read_typetree()["m_Children"]
            for child in children:
                fields = objects[child["m_PathID"]].read_typetree()
                candidate = fields["m_GameObject"]["m_PathID"]
                if objects[candidate].read_typetree()["m_Name"] == "Authored Axes":
                    art_owner = candidate
                    rotation = fields["m_LocalRotation"]
                    expected = (math.sin(assembly.frame_angle / 2), math.cos(assembly.frame_angle / 2))
                    if not all(math.isclose(rotation[key], value, abs_tol=1e-6)
                               for key, value in zip(("z", "w"), expected)):
                        raise ValueError("The authored artwork basis lost its docking rotation.")
                    break
            if art_owner == owner:
                raise ValueError("A rotated docking port has no authored artwork basis.")
            available_modules.update(by_root.get(art_owner, {}))
        if modules["Part"][0]["displayName"]["TranslatableName"] != assembly.art.name:
            raise ValueError("A native Part lost its display name.")
        required={"Part","PolygonCollider","OrientationModule","VariablesModule"}
        required.update({"docking":"DockingPortModule","parachute":"ParachuteModule","engine":"EngineModule",
                         "rcs":"RcsModule","control":"ControlModule","fuel":"ResourceModule",
                         "separator":"DetachModule","heatShield":"HeatModule"}[kind] for kind in assembly.systems)
        if assembly.art.tracks:
            required.update(("MoveModule","ToggleModule"))
        if assembly.activation or "docking" in assembly.systems:
            required.add("ActivationZoneModule")
        if assembly.snaps:
            required.add("MagnetModule")
        gimbal = assembly.systems.get("engine", {}).get("gimbal")
        nozzle_transforms = []
        if gimbal:
            required.remove("EngineModule")
            nozzle_transforms = verify_gimbals(objects, by_root, art_owner, gimbal)
        if assembly.layers:
            verify_artwork_layers(objects, art_owner, nozzle_transforms, assembly.layers, root_name(export_id, assembly.id))
        missing=required-available_modules
        if missing:
            raise ValueError(f"{assembly.art.name}: missing {sorted(missing)}")
        if "DockingPortModule" in modules:
            dock=modules["DockingPortModule"][0]
            if any(not dock[name]["m_PathID"] for name in ("occupationSurface","trigger")):
                raise ValueError("Docking trigger or surface is unbound.")
            config = assembly.systems["docking"]
            if "attachment" in config or assembly.attachment_edges:
                verify_edge_docking(objects, owner, modules, dock, config, bool(assembly.attachment_edges))
        if assembly.snaps or assembly.attachment_edges:
            verify_attachments(objects, modules, assembly)
        if "ParachuteModule" in modules:
            chute=modules["ParachuteModule"][0]
            if not chute["parachute"]["m_PathID"] or len(chute["drag"]["m_Curve"])!=4:
                raise ValueError("Parachute has no drag or active canopy.")
        if assembly.art.tracks and not any(len(move["animationElements"])>=4*len(assembly.art.tracks)
                                          for move in modules["MoveModule"]):
            raise ValueError("Solar sequence lost native animation elements.")
    return len(roots)


def verify_edge_docking(objects, owner, modules, dock, config, explicit_attachments=False):
    surface_id = dock["occupationSurface"]["m_PathID"]
    surface = objects[surface_id].read_typetree()
    results = [(float(entry["x"]["input"]), float(entry["y"]["input"]))
               for entry in surface["pointsArray"][0]["points"]]
    half = config["width"] / 2
    if (len(results) != 2 or not math.isclose(results[0][0], -half, rel_tol=1e-8)
            or not math.isclose(results[1][0], half, rel_tol=1e-8) or results[0][1] or results[1][1]
            or surface["m_GameObject"]["m_PathID"] != owner
            or bool(surface["attachmentSurfaces"]) != (explicit_attachments or config.get("attachment",False))):
        raise ValueError("A selected docking edge is not centered on the native +Y face.")
    trigger = objects[dock["trigger"]["m_PathID"]].read_typetree()
    trigger_transform = transform_of(objects, trigger["m_GameObject"]["m_PathID"]).read_typetree()
    if (trigger_transform["m_Father"]["m_PathID"] != transform_of(objects, owner).path_id
            or any(trigger_transform["m_LocalPosition"].values())):
        raise ValueError("A docking capture trigger is displaced from its mating face.")
    if not any(detach["separationSurface"]["m_PathID"] == surface_id for detach in modules.get("DetachModule", [])):
        raise ValueError("The native detach action does not use the selected docking face.")


def verify_attachments(objects, modules, assembly):
    def points_equal(native, expected):
        return len(native) == len(expected) and all(
            all(math.isclose(float(point[axis]["input"]), coordinate, rel_tol=1e-8, abs_tol=1e-8)
                for axis, coordinate in zip(("x", "y"), canonical))
            for point, canonical in zip(native, expected))

    if assembly.snaps:
        snaps = modules["MagnetModule"][0]["points"]
        if not points_equal([snap["position"] for snap in snaps], assembly.snaps):
            raise ValueError("Native magnet points are displaced from the authored positions.")
    if assembly.attachment_edges:
        collider = objects[modules["PolygonCollider"][0]["polygon"]["m_PathID"]].read_typetree()
        if collider["attachmentSurfaces"] or collider["attachByOverlap"]:
            raise ValueError("The hull still creates joints outside the authored rails.")
        if assembly.build_outline:
            candidates = [path for path in modules["CustomPolygon"] if path["colliderArea"]]
            if (collider["colliderArea"] or not collider["clickArea"] or not collider["dragSurfaces"]
                    or len(candidates) != 1 or any(candidates[0][key] for key in ("clickArea", "dragSurfaces", "physicsCollider"))):
                raise ValueError("The part's trimmed build outline must not change clicks, drag, or flight collision.")
            exported = candidates[0]["polygonVertices"]
            if len(exported) != len(assembly.build_outline) or not all(
                    math.isclose(vertex[axis], value, rel_tol=1e-6, abs_tol=1e-7)
                    for vertex, expected in zip(exported, assembly.build_outline)
                    for axis, value in zip(("x", "y"), expected)):
                raise ValueError("The trimmed native build outline does not match its authored attachment planes.")
        expected = explicit_rails(assembly)
        if expected and not any(
                len(surface["pointsArray"]) == len(expected) and surface["attachmentSurfaces"]
                and all(points_equal(line["points"], edge) for line, edge in zip(surface["pointsArray"], expected))
                for surface in modules.get("CustomSurfaces", [])):
            raise ValueError("Custom native structural rails are missing or displaced.")


def object_components(objects, game_object):
    return [objects[item["component"]["m_PathID"]]
            for item in objects[game_object].read_typetree()["m_Component"]]


def transform_of(objects, game_object):
    return next(item for item in object_components(objects, game_object) if item.type.name == "Transform")


def verify_gimbals(objects, modules, owner, gimbal):
    stations = []
    for child in transform_of(objects, owner).read_typetree()["m_Children"]:
        transform = objects[child["m_PathID"]]
        game_object = transform.read_typetree()["m_GameObject"]["m_PathID"]
        attached = modules.get(game_object, {})
        if "EngineModule" in attached:
            stations.append((transform, attached["EngineModule"][0]))

    if len(stations) != len(gimbal["points"]):
        raise ValueError("One native engine is required for each gimbal pivot.")
    for transform, engine in stations:
        movement = objects[engine["gimbal"]["m_PathID"]].read_typetree()
        elements = movement["animationElements"]
        angle = gimbal["maxAngle"]
        if not engine["hasGimbal"] or not engine["gimbalOn"]["localValue"] or len(elements) != 1:
            raise ValueError("An exported pivot has no enabled native gimbal.")
        element = elements[0]
        expected = [(-1., -angle), (1., angle)]
        keys = [(key["time"], key["value"]) for key in element["X"]["m_Curve"]]
        if (element["type"] != 0 or element["transform"]["m_PathID"] != transform.path_id
                or len(keys) != 2 or not all(math.isclose(a, b, rel_tol=1e-7, abs_tol=1e-7)
                                             for key, want in zip(keys, expected) for a, b in zip(key, want))):
            raise ValueError("An exported gimbal has an invalid native rotation curve.")
    return [transform for transform, _ in stations]


def verify_artwork_layers(objects, owner, nozzles, layers, prefix):
    part_transform = transform_of(objects, owner)
    holders = {}
    for parent in [part_transform, *nozzles]:
        parent_fields = parent.read_typetree()
        for child in parent_fields["m_Children"]:
            transform = objects[child["m_PathID"]].read_typetree()
            game_object = transform["m_GameObject"]["m_PathID"]
            label = objects[game_object].read_typetree()["m_Name"]
            if label.startswith(prefix + "_art_"):
                holder = next(item for item in object_components(objects, game_object) if item.type.name == "SpriteRenderer")
                holders[label] = (transform, holder.read_typetree(), parent_fields["m_LocalPosition"])
    for index, layer in enumerate(layers, 1):
        layer_name = f"{prefix}_art_{index}"
        if layer_name not in holders:
            raise ValueError("A nozzle artwork layer is missing its native sprite.")
        transform, renderer, parent_position = holders[layer_name]
        parent = part_transform if layer.point_index is None else nozzles[layer.point_index]
        if transform["m_Father"]["m_PathID"] != parent.path_id or renderer["m_SortingOrder"] != layer.order + 11:
            raise ValueError("An artwork layer lost its pivot or sorting order.")
        center = layer.art.bounds.center
        for axis, coordinate in zip(("x", "y"), center):
            expected = coordinate - parent_position[axis]
            actual = transform["m_LocalPosition"][axis]
            if not math.isclose(actual, expected, rel_tol=1e-7, abs_tol=3e-5):
                raise ValueError("An artwork layer is displaced from its authored position.")
        sprite = objects[renderer["m_Sprite"]["m_PathID"]].read_typetree()
        if (sprite["m_Rect"]["width"], sprite["m_Rect"]["height"]) != layer.art.image.size:
            raise ValueError("A native artwork sprite has the wrong raster dimensions.")


def build_pack(data, template):
    data = record(data, "Project")
    if data.get("format") != ASSEMBLY_FORMAT:
        raise InvalidProject(f"Expected format {ASSEMBLY_FORMAT}.")
    title = name(data.get("name"), "name")
    ppu = number(data.get("pixelsPerMeter"), "pixelsPerMeter", positive=True)
    rows = data.get("parts")
    if not isinstance(rows, list) or not rows:
        raise InvalidProject("A pack needs at least one assembly.")
    assemblies = [normalize_part(row, ppu) for row in rows]
    if len({assembly.id for assembly in assemblies}) != len(assemblies):
        raise InvalidProject("Assembly IDs must be unique.")
    export_id = sha256(title.encode()).hexdigest()[:16]
    payload = AssemblyPack(template).build_assemblies(title, assemblies, export_id)
    verify(payload, assemblies, export_id)
    return payload, sum(len(assembly.art.tracks) for assembly in assemblies)


