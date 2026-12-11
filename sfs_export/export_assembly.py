"""Build a multi-part SFS Android pack from an editor artwork snapshot."""

from copy import copy
from dataclasses import dataclass, replace
from hashlib import sha256
import math
import re

import UnityPy
from UnityPy.helpers.TypeTreeNode import TypeTreeNode

from export_solar import (ASSEMBLY_FORMAT, Artwork, Bounds, InvalidProject, MAX_SPRITES, Project, SolarPack, Track,
                          animation_curve, artwork, name, number, read_frames, read_side_faces, record)
from sfs_bundle import calls, event, label, links, point, pointer, reference, saved_double, value, xy, xyz

INTERACTIVE = {"docking", "parachute", "engine", "escapeTower", "fairing", "rcs", "separator", "solar"}
MAX_ATTACHMENTS = 128
MAX_ACTIVATION_POLYGONS = 128
SNAP_DEDUP_DISTANCE = .001
BUILD_FACE_CLEARANCE = .002
ASSEMBLY_SORT_OFFSET = 11
FAIRING_INTERIOR_ORDER = -1
FAIRING_EXTERIOR_ORDER = 1
MAX_ARTWORK_SORT = 128
MAX_BODY_SORT = 16
# Deterministic asset ID used by Android packs built with the toolkit's Liquid_Fuel.
STOCK_FUEL_ID = -3274095825749798273
Position = tuple[float, float]
Edge = tuple[Position, Position]


@dataclass(frozen=True)
class ArtworkLayer:
    point_index: int | None
    art: Artwork
    order: int = 0


@dataclass(frozen=True)
class FairingArtwork:
    exterior: Artwork
    interior: Artwork


@dataclass(frozen=True)
class CollisionPiece:
    polygon: list[Position]
    build_outline: list[Position] | None


@dataclass(frozen=True)
class ActivationAreas:
    polygons: tuple[list[Position], ...] = ()
    closed: tuple[list[Position], ...] = ()
    opened: tuple[list[Position], ...] = ()
    whole_part: bool = False


@dataclass(frozen=True)
class RecoveryContact:
    role: str
    boxes: tuple[tuple[float, float, float, float, float], ...]
    deploy_at: float | None
    mount_only: bool
    motion_control_id: str | None = None


@dataclass(frozen=True)
class MotionControl:
    id: str
    label: str
    track_indices: tuple[int, ...]
    duration: float
    zones: tuple[list[Position], ...]

    @property
    def action(self):
        return f"motion:{self.id}"

    @property
    def variable_prefix(self):
        return f"motion_{self.id}"


@dataclass
class Assembly:
    id: str
    art: Project
    mass: float
    polygon: list[tuple[float, float]]
    systems: dict
    activation: dict[str, ActivationAreas]
    layers: tuple[ArtworkLayer, ...]
    frame_angle: float = 0.
    snaps: tuple[Position, ...] = ()
    attachment_edges: tuple[Edge, ...] = ()
    separator_edge: Edge | None = None
    build_outline: list[Position] | None = None
    fairing_artwork: FairingArtwork | None = None
    foreground_artwork: Artwork | None = None
    foreground_sort: int | None = None
    body_sort: int | None = None
    collision_pieces: tuple[CollisionPiece, ...] = ()
    fairing_exterior_sort: int = FAIRING_EXTERIOR_ORDER
    separator_activated_by_les: bool = False
    skip_build_collider: bool = False
    recovery_contact: RecoveryContact | None = None
    motion_controls: tuple[MotionControl, ...] = ()

    @property
    def body_order(self):
        return self.body_sort if self.body_sort is not None else (5 if "rcs" in self.systems else 0)

    @property
    def foreground_order(self):
        if self.foreground_sort is not None:
            return self.foreground_sort
        body_order = self.body_order if self.art.body else 0
        return 1 + max(self.fairing_exterior_sort, body_order, *(layer.order for layer in self.layers))

    @property
    def hulls(self):
        return (CollisionPiece(self.polygon, self.build_outline), *self.collision_pieces)

    @property
    def mount_only(self):
        return self.recovery_contact is not None and self.recovery_contact.mount_only


def coordinates(raw, path):
    raw = record(raw, path)
    return number(raw.get("x"), f"{path}.x"), number(raw.get("y"), f"{path}.y")


def recovery_contact(raw, origin_x, origin_y, tracks):
    if raw is None:
        return None
    raw = record(raw, "recoveryContact")
    role, boxes = raw.get("role"), raw.get("boxes")
    if role not in ("hook", "pad") or not isinstance(boxes, list) or len(boxes) != 2:
        raise InvalidProject("Recovery contact requires two hook or cable contact boxes.")
    mount_only = raw.get("mountOnly", False)
    if type(mount_only) is not bool or (mount_only and role != "pad"):
        raise InvalidProject("Only a standalone cable can use build-only mounting shapes.")
    deploy_at = None
    if role == "hook":
        deploy_at = number(raw.get("deployAt"), "recoveryContact.deployAt", positive=True)
        if deploy_at > 1 or not tracks:
            raise InvalidProject("Hook contact requires a deployment time on an existing animation.")
    contacts = []
    for box in boxes:
        x, y = coordinates(box, "recoveryContact.box")
        width = number(box.get("width"), "recoveryContact.box.width", positive=True)
        height = number(box.get("height"), "recoveryContact.box.height", positive=True)
        angle = math.radians(number(box.get("rotation", 0), "recoveryContact.box.rotation"))
        contacts.append((x - origin_x, y - origin_y, width, height, angle))
    return RecoveryContact(role, tuple(contacts), deploy_at, mount_only, raw.get("motionControlId"))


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

    snap_points = []
    for index, item in enumerate(snaps):
        position = local(item, f"attachments.snaps[{index}]")
        # Two colocated native magnets mark each other occupied, even when they belong to this same part.
        if not any(math.dist(position, existing) <= SNAP_DEDUP_DISTANCE + 1e-9 for existing in snap_points):
            snap_points.append(position)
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
    return tuple(snap_points), tuple(lines), normals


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


def contacting_rails(polygon, edges, normals):
    for edge in edges:
        normal = normals.get(frozenset(edge))
        if normal is None:
            continue
        (ax, ay), (bx, by) = edge
        nx, ny = normal
        tx, ty = bx - ax, by - ay
        length_squared = tx * tx + ty * ty
        distances = [(x - ax) * nx + (y - ay) * ny for x, y in polygon]
        spans = [(x - ax) * tx + (y - ay) * ty for x, y in polygon]
        if (min(distances) < 0 <= max(distances) + BUILD_FACE_CLEARANCE
                and max(spans) > 0 and min(spans) < length_squared):
            yield edge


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
    side_faces = read_side_faces(data.get("sideFaces", []), "track.sideFaces")
    return Track(name(data.get("name"), "track.name"), art, (x, y), frames, side_faces)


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
    if not first.visible or (first.matrix is None and first.scale_x == 0):
        return []
    hx, hy = track.hinge
    points = []
    for x, y in alpha_polygon(track.art, allow_empty=True):
        dx, dy = first.offset(x - hx, y - hy)
        points.append((first.x + dx, first.y + dy))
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
        if "groups" in config:
            config["groups"] = local_engine_groups(config["groups"], len(gimbal["points"]) if gimbal else 0, x, y)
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
    for kind, geometry in custom.items():
        if geometry is None:
            continue
        path = f"activation.{kind}"
        if kind not in interactive:
            raise InvalidProject(f"{path} requires an active clickable module.")
        if isinstance(geometry, dict) and "wholePart" in geometry:
            if geometry != {"wholePart": True} or geometry["wholePart"] is not True:
                raise InvalidProject(f"{path}.wholePart must be true and cannot be combined with polygons.")
            zones[kind] = ActivationAreas(whole_part=True)
        elif isinstance(geometry, dict) and {"closed", "open"} & geometry.keys():
            if kind != "solar" or geometry.keys() - {"closed", "open"}:
                raise InvalidProject(f"{path} accepts closed and open areas only for solar motion.")
            closed = geometry.get("closed")
            opened = geometry.get("open")
            zones[kind] = ActivationAreas(
                closed=activation_outlines(opened if closed is None else closed, path + ".closed", x, y),
                opened=activation_outlines(closed if opened is None else opened, path + ".open", x, y),
            )
        else:
            zones[kind] = ActivationAreas(polygons=activation_outlines(geometry, path, x, y))
    return zones


def activation_outlines(geometry, path, x, y):
    if isinstance(geometry, list) and geometry and isinstance(geometry[0], list):
        if len(geometry) > MAX_ACTIVATION_POLYGONS:
            raise InvalidProject(f"{path} accepts at most {MAX_ACTIVATION_POLYGONS} polygons.")
        return tuple(outline(item, f"{path}[{index}]", x, y) for index, item in enumerate(geometry))
    return (outline(geometry, path, x, y),)


def motion_controls(raw, track_count, x, y):
    if not isinstance(raw, list) or len(raw) > 16:
        raise InvalidProject("motionControls must contain at most 16 groups.")
    if not raw:
        return ()
    controls, ids, assigned = [], set(), set()
    for index, item in enumerate(raw):
        path = f"motionControls[{index}]"
        item = record(item, path)
        key = item.get("id")
        if not isinstance(key, str) or not re.fullmatch(r"[a-z][a-z0-9_]{0,31}", key) or key in ids:
            raise InvalidProject(f"{path}.id must identify a distinct motion control.")
        indices = item.get("trackIndices")
        if (not isinstance(indices, list) or not indices or
                any(type(i) is not int or not 0 <= i < track_count or i in assigned for i in indices) or
                len(set(indices)) != len(indices)):
            raise InvalidProject(f"{path}.trackIndices must reference distinct unassigned tracks.")
        ids.add(key)
        assigned.update(indices)
        controls.append(MotionControl(key, name(item.get("name", key), path + ".name"), tuple(indices),
                                      number(item.get("duration"), path + ".duration", positive=True),
                                      activation_outlines(item.get("zones"), path + ".zones", x, y)))
    if len(assigned) != track_count:
        raise InvalidProject("Every exported track must belong to one motion control.")
    return tuple(controls)


def engine_group_action(group_id):
    return f"engine:{group_id}"


def local_engine_groups(raw, point_count, x, y):
    if not isinstance(raw, list) or not 1 <= len(raw) <= point_count:
        raise InvalidProject("engine.groups must contain groups covering all gimbal pivots.")
    groups = []
    ids = set()
    remaining = set(range(point_count))
    for index, data in enumerate(raw):
        path = f"engine.groups[{index}]"
        data = record(data, path)
        group_id = name(data.get("id"), path + ".id")
        if group_id in ids or len(group_id) > 128:
            raise InvalidProject(f"{path}.id must be unique and contain at most 128 characters.")
        ids.add(group_id)
        indices = data.get("pointIndices")
        if (not isinstance(indices, list) or not indices or
                any(type(index) is not int or index not in remaining for index in indices) or
                len(set(indices)) != len(indices)):
            raise InvalidProject(f"{path}.pointIndices must refer to distinct, unassigned gimbal pivots.")
        remaining.difference_update(indices)
        outlines = data.get("activation")
        if not isinstance(outlines, list) or not outlines:
            raise InvalidProject(f"{path}.activation must contain at least one click polygon.")
        groups.append({
            "id": group_id,
            "name": name(data.get("name", group_id), path + ".name"),
            "pointIndices": indices,
            "thrust": number(data.get("thrust"), path + ".thrust", positive=True),
            "activation": activation_outlines(outlines, path + ".activation", x, y),
        })
    if remaining:
        raise InvalidProject("engine.groups must assign every gimbal pivot exactly once.")
    return groups


def assembly_activation(assembly):
    areas = dict(assembly.activation)
    if "docking" in assembly.systems and "docking" not in areas:
        half = assembly.systems["docking"]["width"] / 2
        areas["docking"] = ActivationAreas(polygons=([(-half, 0), (half, 0), (half, -.28), (-half, -.28)],))
    return areas


def animated_click_count(assembly):
    solar = assembly.activation.get("solar")
    if not solar or not solar.whole_part:
        return 0
    return sum(bool(track.art.image.getchannel("A").getbbox()) + len(track.side_faces) for track in assembly.art.tracks)


def normalize_escape(config, physical, x, y):
    px, py = config_point(config, "escapeTower", physical.center)
    powered_jettison = config.get("poweredJettison", False)
    if type(powered_jettison) is not bool:
        raise InvalidProject("escapeTower.poweredJettison must be a boolean.")
    orange_flame = config.get("orangeFlame", False)
    if type(orange_flame) is not bool:
        raise InvalidProject("escapeTower.orangeFlame must be a boolean.")
    exhausts = config.get("exhausts", [])
    if not isinstance(exhausts, list) or len(exhausts) > 16:
        raise InvalidProject("escapeTower.exhausts must contain up to 16 plumes.")
    plumes = []
    for plume in exhausts:
        ex, ey = coordinates(plume, "escapeTower.exhaust")
        plumes.append({"x": ex - x, "y": ey - y,
                       "width": number(plume.get("width", .5), "escapeTower.exhaust.width", positive=True),
                       "angle": number(plume.get("angle", 0), "escapeTower.exhaust.angle")})
    return {
        "thrust": number(config.get("thrust", 35), "escapeTower.thrust", positive=True),
        "isp": number(config.get("isp", 200), "escapeTower.isp", positive=True),
        "propellant": number(config.get("propellant", .55), "escapeTower.propellant", positive=True),
        "position": (px - x, py - y),
        "exhausts": plumes,
        "poweredJettison": powered_jettison,
        "orangeFlame": orange_flame,
    }


def normalize_part(raw, ppu):
    raw = record(raw, "part")
    if "pixelsPerMeter" in raw:
        ppu = number(raw["pixelsPerMeter"], "part.pixelsPerMeter", positive=True)
    part_id = name(raw.get("id") or raw.get("name"), "part.id")
    title = name(raw.get("name"), "part.name")
    body = artwork(raw["body"], "body", ppu) if raw.get("body") is not None else None
    body_sort = None
    if "bodySort" in raw:
        body_sort = raw["bodySort"]
        if type(body_sort) is not int or not -MAX_BODY_SORT <= body_sort <= MAX_BODY_SORT:
            raise InvalidProject(f"bodySort must be an integer from {-MAX_BODY_SORT} to {MAX_BODY_SORT}.")
    fairing_sort = raw.get("fairingExteriorSort", FAIRING_EXTERIOR_ORDER)
    if type(fairing_sort) is not int or not 0 <= fairing_sort <= MAX_ARTWORK_SORT:
        raise InvalidProject(f"fairingExteriorSort must be an integer from 0 to {MAX_ARTWORK_SORT}.")
    foreground = artwork(raw["foregroundArtwork"], "foregroundArtwork", ppu) if "foregroundArtwork" in raw else None
    if foreground and not foreground.image.getchannel("A").getbbox():
        raise InvalidProject("foregroundArtwork must contain visible pixels.")
    foreground_sort = None
    if "foregroundSort" in raw:
        foreground_sort = raw["foregroundSort"]
        if type(foreground_sort) is not int or not 0 <= foreground_sort <= MAX_ARTWORK_SORT:
            raise InvalidProject(f"foregroundSort must be an integer from 0 to {MAX_ARTWORK_SORT}.")
        if foreground is None:
            raise InvalidProject("foregroundSort requires foregroundArtwork.")
    fairing = None
    if "fairingArtwork" in raw:
        pair = record(raw["fairingArtwork"], "fairingArtwork")
        fairing = FairingArtwork(*(artwork(pair.get(side), f"fairingArtwork.{side}", ppu)
                                   for side in ("exterior", "interior")))
        if not all(art.image.getchannel("A").getbbox() for art in (fairing.exterior, fairing.interior)):
            raise InvalidProject("Both fairing artwork layers must contain visible pixels.")
    tracks = raw.get("tracks", [])
    if not isinstance(tracks, list) or len(tracks) > MAX_SPRITES:
        raise InvalidProject(f"{title} has an invalid list of animated tracks.")
    world_tracks = tuple(read_track(track, ppu) for track in tracks)
    systems = record(raw.get("systems", {}), "systems")
    engine = enabled_system(systems, "engine")
    pivots = gimbal_points(engine.get("gimbal")) if engine is not None else []
    world_layers, ordered_layers = read_artwork_layers(raw, pivots, ppu)
    if not any((body, world_tracks, world_layers, fairing, foreground)):
        raise InvalidProject(f"{title} needs visible artwork.")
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
    gimbal_polygon = visual_polygon
    if fairing:
        exterior = alpha_polygon(fairing.exterior)
        ordinary = visual_polygon or (alpha_polygon(body, allow_empty=True) if body else [])
        visual_polygon = convex_hull([*exterior, *ordinary]) if ordinary else exterior
    if foreground:
        front = alpha_polygon(foreground)
        ordinary = visual_polygon or (alpha_polygon(body, allow_empty=True) if body else [])
        visual_polygon = convex_hull([*front, *ordinary]) if ordinary else front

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
    raw_pieces = raw.get("collisionPieces", [])
    if not isinstance(raw_pieces, list):
        raise InvalidProject("collisionPieces must be an array of polygons.")
    world_pieces = [outline(piece, f"collisionPieces[{i}]", 0, 0) for i, piece in enumerate(raw_pieces)]
    physical = envelope([*world_polygon, *(vertex for piece in world_pieces for vertex in piece)])
    visual = envelope(gimbal_polygon) if gimbal_polygon else physical
    if raw.get("origin") is not None:
        requested_origin = coordinates(raw["origin"], "origin")
    elif world_layers:
        requested_origin = visual.center
    elif body:
        requested_origin = body.bounds.center
    elif fairing:
        requested_origin = fairing.exterior.bounds.center
    elif foreground:
        requested_origin = foreground.bounds.center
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
    pieces = [[(a - x, b - y) for a, b in piece] for piece in world_pieces]
    bounds = shifted_bounds(physical, x, y)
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
        count = chute.get("canopyCount", 1)
        if type(count) is not int or not 1 <= count <= 3:
            raise InvalidProject("parachute.canopyCount must be an integer between 1 and 3.")
        scale = number(chute.get("canopyScale", 1.), "parachute.canopyScale", positive=True)
        if not .25 <= scale <= 3.:
            raise InvalidProject("parachute.canopyScale must be between 0.25 and 3.")
        native["parachute"] = {
            "position": (cx - x, cy - y), "count": count, "scale": scale,
            "height": number(chute.get("maxDeployHeight", 2500.), "parachute.maxDeployHeight", positive=True),
            "velocity": number(chute.get("maxDeployVelocity", 250.), "parachute.maxDeployVelocity", positive=True),
        }
    control = enabled_system(systems, "control")
    if control is not None:
        native["control"] = number(control.get("torque", systems.get("torque", 2.8)), "control.torque", positive=True)
    separator = enabled_system(systems, "separator")
    separator_activated_by_les = False
    if separator is not None:
        separator_activated_by_les = separator.get("activatedByLES", False)
        if type(separator_activated_by_les) is not bool:
            raise InvalidProject("separator.activatedByLES must be a boolean.")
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
    escape = enabled_system(systems, "escapeTower")
    if escape is not None:
        if "fuel" in native or "engine" in native:
            raise InvalidProject("An escape tower needs an independent solid motor.")
        native["escapeTower"] = normalize_escape(escape, physical, x, y)
    if body:
        body = shift_art(body, x, y)
    if fairing:
        fairing = FairingArtwork(shift_art(fairing.exterior, x, y), shift_art(fairing.interior, x, y))
    if foreground:
        foreground = shift_art(foreground, x, y)
    duration = number(raw.get("duration", 2), "duration", positive=True)
    track_objects = tuple(local_track(track, x, y) for track in world_tracks)
    first_order = (6 if "rcs" in native else 1) if ordered_layers else -len(world_layers)
    layers = tuple(ArtworkLayer(layer.point_index, shift_art(layer.art, x, y), first_order + index)
                   for index, layer in enumerate(world_layers))
    total_area = abs(area) + sum(abs(polygon_area(piece)) for piece in pieces)
    mass = number(raw.get("mass", 2.9 if dock is not None else max(.15, total_area * .12)), "mass", positive=True)
    split_fairing = enabled_system(systems, "fairing")
    if split_fairing is not None:
        if not fairing or body or foreground or world_layers or world_tracks or native:
            raise InvalidProject("Fairing jettison requires a standalone shell, with no body, artwork tracks or other systems.")
        native["fairing"] = {
            "force": number(split_fairing.get("force", mass * 5), "fairing.force", positive=True),
            "axisX": number(split_fairing.get("axisX", x), "fairing.axisX") - x,
        }
    clickable = set(native) & INTERACTIVE
    if track_objects:
        clickable.add("solar")
    activation = activation_polygons(raw, systems, clickable, x, y)
    controls = motion_controls(raw.get("motionControls", []), len(track_objects), x, y)
    if controls and "solar" in activation:
        raise InvalidProject("With independent motion controls, set click areas on each control.")
    activation.update((control.action, ActivationAreas(polygons=control.zones)) for control in controls)
    if split_fairing is not None and activation.get("fairing", ActivationAreas(whole_part=True)).whole_part:
        # The hollow collision walls leave the visible center uncovered by normal click geometry.
        activation["fairing"] = ActivationAreas(polygons=(alpha_polygon(fairing.exterior),))
    engine_groups = native.get("engine", {}).get("groups", [])
    if engine_groups and "engine" in activation:
        raise InvalidProject("Set the click area on each engine group instead of on the combined engine.")
    activation.update((engine_group_action(group["id"]), ActivationAreas(polygons=group["activation"]))
                      for group in engine_groups)
    if "escapeTower" in native and any(not activation.get(kind, ActivationAreas()).polygons
                                       for kind in ("escapeTower", "separator")):
        raise InvalidProject("Set separate ignition and jettison activation areas for the escape tower.")
    snap_points = tuple(rotate(point, frame_angle) for point in snaps)
    structural_edges = tuple(tuple(rotate(point, frame_angle) for point in edge) for edge in authored_edges)
    skip_build_collider = raw.get("skipBuildCollider", False)
    if type(skip_build_collider) is not bool:
        raise InvalidProject("skipBuildCollider must be a boolean.")
    def build_mask(shape):
        if skip_build_collider:
            return None
        rails = contacting_rails(shape, authored_edges, normals) if pieces else authored_edges
        trimmed = trimmed_build_outline(shape, rails, normals) if normals else None
        return [rotate(point, frame_angle) for point in trimmed] if trimmed else None

    contact = recovery_contact(raw.get("recoveryContact"), x, y, track_objects)
    if contact and contact.role == "hook" and (contact.motion_control_id is not None or controls):
        if not any(control.id == contact.motion_control_id for control in controls):
            raise InvalidProject("Hook contact needs to follow its independent motion control.")
    return Assembly(part_id, Project(title, duration, ppu, body, track_objects), mass, polygon, native,
                    activation, layers, frame_angle, snap_points, structural_edges, separator_edge, build_mask(polygon),
                    fairing_artwork=fairing, foreground_artwork=foreground, foreground_sort=foreground_sort,
                    body_sort=body_sort,
                    collision_pieces=tuple(CollisionPiece(piece, build_mask(piece)) for piece in pieces),
                    fairing_exterior_sort=fairing_sort, separator_activated_by_les=separator_activated_by_les,
                    skip_build_collider=skip_build_collider,
                    recovery_contact=contact, motion_controls=controls)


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

    def register_interior_module(self):
        if "InteriorModule" in self.templates:
            return
        # Android 1.7's built-in InteriorModule stores one signed enum after the MonoBehaviour header.
        properties_hash = bytes.fromhex("b770bd4c81294f8dd97edf4ad2a4e8d2")
        template = copy(self.templates["Part"])
        native_type = copy(template.serialized_type)
        header = []
        for node in native_type.node.traverse():
            if node.m_Level == 1 and node.m_Name not in {"m_GameObject", "m_Enabled", "m_Script", "m_Name"}:
                break
            fields = node.to_dict()
            fields.pop("m_Children", None)
            header.append(fields)
        enum = dict(m_Level=1, m_Type="int", m_Name="layerType", m_ByteSize=4, m_Version=1,
                    m_TypeFlags=0, m_MetaFlag=0, m_Index=len(header), m_RefTypeHash=0)
        native_type.node = TypeTreeNode.from_list([*header, enum])
        native_type.script_id = bytes.fromhex("ff870ed2667393e44aae6703eca4d03e")
        native_type.old_type_hash = properties_hash
        template.serialized_type = native_type
        self.templates["InteriorModule"] = template
        self.ids["InteriorModule"] = self.add("MonoScript", {
            "m_Name": "InteriorModule", "m_ClassName": "InteriorModule", "m_ExecutionOrder": 1400,
            "m_Namespace": "SFS.Parts.Modules", "m_AssemblyName": "Assembly-CSharp",
            "m_PropertiesHash": {f"bytes[{i}]": value for i, value in enumerate(properties_hash)},
        })

    def add_fairing_artwork(self, artwork, parent, ppu, material, prefix, exterior_order=FAIRING_EXTERIOR_ORDER):
        self.register_interior_module()
        for kind, art, layer, order in (("interior", artwork.interior, 0, FAIRING_INTERIOR_ORDER),
                                       ("exterior", artwork.exterior, 1, exterior_order)):
            name = f"{prefix}_fairing_{kind}"
            # Both nodes start active so Unity runs Awake on each InteriorModule before the first toggle.
            owner, _ = self.game_object(name, parent=parent, position=xyz(*art.bounds.center))
            self.attach(owner, self.mono("InteriorModule", owner, layerType=layer))
            self.draw_sprite(owner, art.image, name, ppu, material, sort=order)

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

    def add_collision_piece(self, owner, variables, assembly, piece):
        vertices = [rotate(vertex, assembly.frame_angle) for vertex in piece.polygon]
        polygon = self.collision_polygon(owner, variables, vertices)
        if assembly.attachment_edges:
            self.update(polygon, attachmentSurfaces=0, attachByOverlap=0)
        if assembly.skip_build_collider or piece.build_outline:
            self.update(polygon, colliderArea=0)
        self.attach(owner, polygon)
        if not assembly.mount_only:
            collider = self.mono("PolygonCollider", owner, impactTolerance=1, polygon=pointer(polygon),
                                 ownEngineNozzle=pointer())
            self.attach(owner, collider)
        if piece.build_outline:
            build = self.collision_polygon(owner, variables, piece.build_outline)
            self.update(build, attachmentSurfaces=0, dragSurfaces=0, attachByOverlap=0, clickArea=0)
            self.attach(owner, build)
        return vertices

    def add_detachment_surface(self, owner, variables, x, y, width, force=(0, .25), show=False, attachment=False,
                               edge=None, activated_by_les=False):
        endpoints = edge if edge is not None else ((x-width/2,y),(x+width/2,y))
        surface=self.mono("CustomSurfaces",owner,attachmentSurfaces=int(attachment),dragSurfaces=0,points=[],
                          pointsArray=[{"loop":0,"points":[point(*vertex,variables) for vertex in endpoints]}],
                          loop=0,edit=0,view=0,gridSize=.125)
        detach=self.mono("DetachModule",owner,activatedByLES=int(activated_by_les),cannotDetachIfSurfaceCovered=0,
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
        count, scale = config["count"], config["scale"]
        self.update(canopy,m_IsActive=False)
        self.update(hinge,m_LocalScale=xyz(.04 * scale,.04 * scale,1))
        image = self.canopy_image()
        sprite = self.sprite(image, prefix+"_canopy", 64, (.5,.0125))
        size = xy(image.width / 64, image.height / 64)
        angles = [math.radians((index - (count - 1) / 2) * 48.) for index in range(count)]
        for index, angle in enumerate(angles):
            sprite_owner = canopy
            if count > 1:
                # The cable tips share the original anchor. The native hinge rotates the full group.
                sprite_owner, _ = self.game_object(f"Main canopy {index + 1}", parent=hinge, rotation=angle)
            self.draw_sprite_reference(sprite_owner, sprite, size, material, sort=3 if count > 1 and not angle else 2)

        # Scale the stock drag curve by the combined canopy area projected onto the airflow.
        drag_multiplier = scale ** 2 * sum(math.cos(angle) for angle in angles)
        x_scale = [(0,.04 * scale),(1,.48 * scale),(2,scale),(3,scale)]
        y_scale = [(0,.04 * scale),(1,.62 * scale),(2,scale),(3,scale)]
        state=reference(0.,variables,"chute_state")
        target=reference(0.,variables,"chute_target")
        move=self.mono("MoveModule",owner,time=state,targetTime=target,animationTime=2.,unscaledTime=0,
                       animationElements=[
                           self.move_element(1,hinge,x_scale,y_scale),
                           self.move_element(7,hinge,[(0,0),(.05,1),(3,0)],stepped=True),
                       ])
        parachute=self.mono("ParachuteModule",owner,maxDeployHeight=config["height"],maxDeployVelocity=config["velocity"],
                            drag=animation_curve([(0,0),(1,25 * drag_multiplier),(2,250 * drag_multiplier),(3,0)]),
                            parachute=pointer(hinge),state=state,targetState=target,onDeploy=calls())
        self.attach(owner,move,parachute)
        return use_event(parachute,"DeployParachute")

    def draw_artwork_layer(self, layer, parent, ppu, material, layer_name, pivot=(0., 0.)):
        x, y = layer.art.bounds.center
        sprite_owner, _ = self.game_object(layer_name, parent=parent, position=xyz(x - pivot[0], y - pivot[1]))
        self.draw_sprite(sprite_owner, layer.art.image, layer_name, ppu, material, sort=layer.order)

    def add_solar(self, owner, transform, variables, art, material, prefix, sort_offset=0,
                  click_polygons=None, recovery_motion=(), control=None):
        sprite_names = (f"{prefix}_wing_{index}" for index in range(1, len(art.tracks) + 1))
        def track_click(sprite_owner, track, frames):
            polygon = alpha_polygon(track.art, allow_empty=True)
            if not polygon:
                return []
            hinge_x, hinge_y = track.hinge
            outline = [(x - hinge_x, y - hinge_y) for x, y in reversed(polygon)]
            parent = self.records[sprite_owner]["m_Component"][0]["component"]["m_PathID"]
            click_owner, click_transform = self.game_object("Moving wing click surface", parent=parent)
            active = [abs(frame.scale_x * frame.scale_y) > 1e-8 for frame in frames]
            self.update(click_owner, m_IsActive=int(active[0]))
            shape = self.collision_polygon(click_owner, variables, outline, depth=10., physical=False)
            self.attach(click_owner, shape)
            click_polygons.append(shape)
            if all(state == active[0] for state in active):
                return []
            motion = [replace(frame, visible=state) for frame, state in zip(frames, active)]
            return [self.element(7, click_transform, motion, "visible", stepped=True)]

        motion = self.add_tracks_motion(art.tracks, transform, art.ppu, material, sprite_names, sort_offset,
                                        track_click if click_polygons is not None else None)
        motion.extend(recovery_motion)
        variable_prefix = control.variable_prefix if control else "solar"
        animator=self.mono("MoveModule",owner,time=reference(0.,variables,variable_prefix + "_position"),
                           targetTime=reference(0.,variables,variable_prefix + "_target"),animationTime=art.duration,
                           unscaledTime=0,animationElements=motion)
        name = control.label if control else "太阳翼"
        toggle=self.mono("ToggleModule",owner,label=label(f"展开 / 收起{name}"),state=pointer(animator))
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

    def add_recovery_contacts(self, parent, contact):
        from recovery_contact import add_recovery_contact

        motion = []
        for x, y, width, height, angle in contact.boxes:
            _, frame = self.game_object("Recovery contact frame", parent=parent,
                                        position=xyz(x, y), rotation=angle)
            child = add_recovery_contact(self, frame, contact.role,
                                         (-width / 2, -height / 2, width / 2, height / 2),
                                         active=contact.deploy_at is None)
            if contact.deploy_at is not None:
                keys = [(0., 0.), (contact.deploy_at, 1.)]
                if contact.deploy_at < 1.:
                    keys.append((1., 1.))
                motion.append(self.move_element(7, child, keys, stepped=True))
        return motion

    def add_assembly(self, assembly, category, material, export_id):
        art=assembly.art
        prefix = root_name(export_id, assembly.id)
        owner, transform=self.game_object(prefix)
        art_owner, art_transform = owner, transform
        if assembly.frame_angle:
            # Keep authored artwork, motion and direction-bearing components in their original basis.
            art_owner, art_transform = self.game_object("Authored Axes",parent=transform,rotation=assembly.frame_angle)
        systems=assembly.systems
        recovery_motion = ()
        if assembly.recovery_contact:
            recovery_motion = self.add_recovery_contacts(art_transform, assembly.recovery_contact)
        saved=[]
        solar_hits = []
        if assembly.motion_controls:
            for control in assembly.motion_controls:
                saved.extend(saved_double(control.variable_prefix + suffix, 0.) for suffix in ("_position", "_target"))
        elif art.tracks:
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
        self.attach(owner, variables, orient)
        fairing_action = fairing_mount = None
        part_mass = value(assembly.mass, variables)
        if "fairing" in systems:
            from fairing_module import add_fairing_split
            fairing_action, fairing_mount, part_mass = add_fairing_split(
                self, owner, transform, variables, assembly, prefix, material)
        else:
            hulls = [self.add_collision_piece(owner, variables, assembly, piece) for piece in assembly.hulls]
            self.add_attachments(owner, variables, assembly)
        if "rcs" in systems and "rcs" not in assembly.activation:
            for vertices in hulls:
                overlay_click=self.collision_polygon(owner,variables,vertices,depth=12.,physical=False)
                self.attach(owner,overlay_click)
        if art.body:
            body_owner,_=self.game_object("Assembly artwork",parent=art_transform,position=xyz(*art.body.bounds.center))
            self.draw_sprite(body_owner,art.body.image,prefix+"_body",art.ppu,material,sort=assembly.body_order)
        if assembly.fairing_artwork and not fairing_action:
            self.add_fairing_artwork(assembly.fairing_artwork, art_transform, art.ppu, material, prefix,
                                     assembly.fairing_exterior_sort)
        if assembly.foreground_artwork:
            foreground = ArtworkLayer(None, assembly.foreground_artwork, assembly.foreground_order)
            self.draw_artwork_layer(foreground, art_transform, art.ppu, material, prefix+"_foreground")
        moving_layers = {}
        for index, layer in enumerate(assembly.layers, 1):
            layer_name = f"{prefix}_art_{index}"
            if layer.point_index is None:
                self.draw_artwork_layer(layer, art_transform, art.ppu, material, layer_name)
            else:
                moving_layers.setdefault(layer.point_index, []).append((layer_name, layer))
        actions = {"fairing": [fairing_action]} if fairing_action else {}
        if "docking" in systems:
            actions["docking"] = [self.add_docking(owner, transform, variables, systems["docking"],
                                                   explicit_attachments=bool(assembly.attachment_edges))]
        if "parachute" in systems:
            actions["parachute"] = [self.add_chute(owner, art_transform, variables, systems["parachute"], material, prefix)]
        if art.tracks:
            highest_layer = max((layer.order for layer in assembly.layers), default=-1)
            sort_offset = highest_layer + len(art.tracks) + 1 if highest_layer >= 0 else 0
            if assembly.fairing_artwork or assembly.foreground_artwork:
                # A cover can sit above the body without masking exposed animated hardware.
                track_layers = sum(1 + len(track.side_faces) for track in art.tracks)
                front_order = assembly.foreground_order if assembly.foreground_artwork else assembly.fairing_exterior_sort
                sort_offset = track_layers + 1 + max(highest_layer, front_order)
            if assembly.motion_controls:
                remaining_layers = sum(1 + len(track.side_faces) for track in art.tracks)
                for control in assembly.motion_controls:
                    tracks = tuple(art.tracks[index] for index in control.track_indices)
                    remaining_layers -= sum(1 + len(track.side_faces) for track in tracks)
                    contact = assembly.recovery_contact
                    hook_motion = recovery_motion if contact and contact.motion_control_id == control.id else ()
                    actions[control.action] = [self.add_solar(owner, art_transform, variables,
                        replace(art, tracks=tracks, duration=control.duration), material, prefix + "_" + control.id,
                        sort_offset - remaining_layers, recovery_motion=hook_motion, control=control)]
            else:
                solar = assembly.activation.get("solar")
                enabled = {"click_polygons": solar_hits} if solar and solar.whole_part else {}
                actions["solar"] = [self.add_solar(owner, art_transform, variables, art, material, prefix, sort_offset,
                                                    recovery_motion=recovery_motion, **enabled)]
        if "separator" in systems:
            _, detach = self.add_detachment_surface(art_owner, variables, *systems["separator"], show=True,
                                                    edge=assembly.separator_edge,
                                                    activated_by_les=assembly.separator_activated_by_les)
            actions["separator"] = [use_event(detach, "Detach")]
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
            engine = systems["engine"]
            engine_actions = add_engine(self, art_owner, art_transform, variables, engine,
                                        artwork_layers=moving_layers, ppu=art.ppu, material=material)
            if engine.get("groups"):
                actions.update((engine_group_action(group_id), events) for group_id, events in engine_actions.items())
            else:
                actions["engine"] = engine_actions
        tower_jettison = None
        if "escapeTower" in systems:
            from escape_module import add_escape
            abort, ignite, part_mass = add_escape(
                self, art_owner, art_transform, variables, systems["escapeTower"], assembly.mass)
            actions["escapeTower"] = [abort, ignite]
            if systems["escapeTower"]["poweredJettison"]:
                tower_jettison = ignite
        if "rcs" in systems:
            from rcs_module import add_rcs
            actions["rcs"] = add_rcs(self, art_owner, art_transform, variables, {**systems["rcs"], "material": material})
        on_click = self.part_click(owner, variables, actions, assembly, solar_hits, fairing_mount,
                                   tower_jettison=tower_jettison)
        functionality=[]
        docking_label = "对接" if "attachment" in systems.get("docking", {}) else "前端对接"
        for key,text in (("docking",docking_label),("parachute","点击舱体部署降落伞"),
                         ("engine","主发动机"),("escapeTower","点击逃生区带载人舱点火逃生" if tower_jettison else "点击塔身点火逃逸"),
                         ("rcs","姿态控制"),("control","飞船操控"),("fuel","液体燃料"),
                         ("separator","点击抛塔区点火抛离逃逸塔" if tower_jettison else "点击分离"),("fairing","点击抛离整流罩"),
                         ("heatShield","防热底板")):
            if key in systems:
                functionality.append(text)
        if assembly.motion_controls:
            functionality.extend(f"点击{control.label}独立展开或收起" for control in assembly.motion_controls)
        elif art.tracks:
            functionality.append("点击展开或收起")
        center = rotate(envelope([vertex for piece in assembly.hulls for vertex in piece.polygon]).center,
                        assembly.frame_angle)
        part=self.mono("Part",owner,centerOfMass=point(*center,variables),
                       density=.65,description=label(" / ".join(functionality) or "蓝图装配零件"),
                       displayName=label(art.name),mass=part_mass,onPartUsed=on_click,
                       orientation=pointer(orient),temperature=float("-inf"),variablesModule=pointer(variables),
                       variants=[{"tags":[],"variants":[{"changes":[],"cost":0.,
                                  "tags":[{"priority":0,"tag":pointer(category)}]}]}])
        self.attach(owner,part)
        self.assets.append((prefix.lower()+".prefab",owner))

    def part_click(self, owner, variables, actions, assembly, solar_hits=(), fairing_mount=None, *, tower_jettison=None):
        areas = assembly_activation(assembly)
        fallback = calls(*(entry for kind, events in actions.items()
                           if kind not in areas or areas[kind].whole_part for entry in events))
        custom = [(kind, area) for kind, area in areas.items() if not area.whole_part]
        if not custom and not solar_hits:
            return fallback

        zones = []
        root_transform = self.records[owner]["m_Component"][0]["component"]["m_PathID"]
        for index, (kind, area) in enumerate(custom):
            # The game's click test dispatches by the winning polygon. Earlier authored zones are in front.
            depth = 20. + len(custom) - index
            groups = [(fairing_mount if kind == "fairing" else owner, area.polygons)]
            if area.closed:
                animator = actions[kind][0]["m_Target"]["m_PathID"]
                states = (("Closed", area.closed, True, [(0., 1.), (1., 0.)]),
                          ("Open", area.opened, False, [(0., 0.), (.00001, 1.), (1., 1.)]))
                for label, outlines, active, keys in states:
                    group, transform = self.game_object(f"Solar activation {label}", parent=root_transform)
                    self.update(group, m_IsActive=int(active))
                    current = self.records[animator]["animationElements"]
                    self.update(animator, animationElements=[*current, self.move_element(7, transform, keys, stepped=True)])
                    groups.append((group, outlines))
            polygons = []
            for group, outlines in groups:
                shapes = [self.collision_polygon(group, variables,
                          [rotate(vertex, assembly.frame_angle) for vertex in outline], depth=depth, physical=False)
                          for outline in outlines]
                self.attach(group, *shapes)
                polygons.extend(pointer(shape) for shape in shapes)
            events = actions[kind]
            if kind == "separator" and tower_jettison is not None:
                # A normal click detaches this tower first, then fires the tower's own motor.
                events = [*events, tower_jettison]
            zones.append({"polygons": polygons, "onPartUsed": calls(*events)})
        if solar_hits:
            zones.append({"polygons": [pointer(shape) for shape in solar_hits], "onPartUsed": calls(*actions["solar"])})
        # The explicit click regions govern mouse clicks. Staging retains ordinary actions.
        staging = calls(*(event for kind, events in actions.items()
                          if kind not in ("docking", "escapeTower") and not kind.startswith("motion:")
                          for event in events))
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
                self.update(identifier, m_SortingOrder=self.records[identifier]["m_SortingOrder"] + ASSEMBLY_SORT_OFFSET)
        return self.android_payload("qt_assembly_parts_"+export_id)


def verify(payload, assemblies, export_id):
    bundle=UnityPy.load(payload)
    objects={obj.path_id:obj for obj in bundle.objects}
    if len(bundle.container) != len(assemblies)+2:
        raise ValueError("Unexpected number of exported prefab assets.")
    artwork_densities = {root_name(export_id, assembly.id): assembly.art.ppu for assembly in assemblies}
    schemas={}
    by_root={}
    for obj in objects.values():
        if obj.type.name == "Sprite":
            sprite_name = obj.peek_name()
            if sprite_name.startswith("AssemblyPart_"):
                part_key, _, role = sprite_name[len("AssemblyPart_"):].partition("_")
                density = artwork_densities.get("AssemblyPart_" + part_key)
                if role == "canopy":
                    density = 64.
                elif re.fullmatch(r"(?:[a-z][a-z0-9_]{0,31}_)?wing_\d+_side_\d+", role):
                    # Extruded faces use a single texel transformed to the face dimensions.
                    density = 1.
                if density is not None and not math.isclose(
                    obj.read_typetree()["m_PixelsToUnits"], density, rel_tol=1e-7
                ):
                    raise ValueError(f"{sprite_name}: native artwork has the wrong pixels per meter.")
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
    if set(roots) != artwork_densities.keys():
        raise ValueError("Native Part roots are incomplete.")
    for assembly in assemblies:
        prefix = root_name(export_id, assembly.id)
        owner = roots[prefix]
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
        if assembly.mount_only:
            required.remove("PolygonCollider")
        required.update({"docking":"DockingPortModule","parachute":"ParachuteModule","engine":"EngineModule",
                         "rcs":"RcsModule","control":"ControlModule","fuel":"ResourceModule",
                         "separator":"DetachModule","heatShield":"HeatModule",
                         "escapeTower":"LES_Module","fairing":"SplitModule"}[kind] for kind in assembly.systems)
        if "escapeTower" in assembly.systems:
            required.add("BoosterModule")
        if assembly.art.tracks:
            required.update(("MoveModule","ToggleModule"))
        if any(not area.whole_part for area in assembly_activation(assembly).values()) or animated_click_count(assembly):
            required.add("ActivationZoneModule")
        if assembly.snaps:
            required.add("MagnetModule")
        gimbal = assembly.systems.get("engine", {}).get("gimbal")
        nozzle_transforms = []
        if gimbal:
            required.remove("EngineModule")
            nozzle_transforms = verify_gimbals(objects, by_root, art_owner, gimbal)
        if assembly.layers:
            verify_artwork_layers(objects, art_owner, nozzle_transforms, assembly.layers, prefix)
        split_mount = None
        if "fairing" in assembly.systems:
            split_mount = verify_split_fairing(objects, by_root, owner, assembly, prefix)
            # The separate, active half holders contribute all physical polygons.
            required.difference_update(("PolygonCollider", "MagnetModule"))
        elif assembly.fairing_artwork:
            verify_fairing_artwork(objects, by_root, art_owner, assembly.fairing_artwork, prefix,
                                   assembly.fairing_exterior_sort)
        if assembly.foreground_artwork:
            verify_static_artwork(objects, art_owner, prefix+"_foreground", assembly.foreground_artwork, assembly.foreground_order)
        if assembly.recovery_contact:
            from recovery_contact import verify_recovery_contacts
            verify_recovery_contacts(objects, transform_of(objects, art_owner), assembly.recovery_contact,
                                     modules.get("MoveModule", []))
        if assembly.body_sort is not None and assembly.art.body:
            verify_static_artwork(objects, art_owner, "Assembly artwork", assembly.art.body, assembly.body_order)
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
        if not split_mount:
            if assembly.snaps or assembly.attachment_edges:
                verify_attachments(objects, modules, assembly)
            if assembly.collision_pieces or assembly.skip_build_collider or assembly.mount_only:
                verify_collision_pieces(objects, modules, assembly)
        if "ParachuteModule" in modules:
            chute=modules["ParachuteModule"][0]
            if not chute["parachute"]["m_PathID"] or len(chute["drag"]["m_Curve"])!=4:
                raise ValueError("Parachute has no drag or canopy group.")
            hinge = objects[chute["parachute"]["m_PathID"]].read_typetree()
            count = assembly.systems["parachute"]["count"]
            expected_children = count if count > 1 else 0
            if len(hinge["m_Children"]) != expected_children:
                raise ValueError("Parachute has the wrong number of canopy mounts.")
        if assembly.art.tracks and not assembly.motion_controls and not any(len(move["animationElements"])>=4*len(assembly.art.tracks)
                                          for move in modules["MoveModule"]):
            raise ValueError("Solar sequence lost native animation elements.")
        if "ActivationZoneModule" in modules:
            activation = modules["ActivationZoneModule"][0]
            verify_activation_areas(objects, owner, activation, assembly, fairing_mount=split_mount)
            if assembly.motion_controls:
                verify_motion_controls(objects, activation, assembly)
            if "escapeTower" in assembly.systems:
                verify_escape_actions(objects, art_owner, activation, assembly)
            if engine_groups := assembly.systems.get("engine", {}).get("groups"):
                verify_engine_groups(objects, modules, nozzles=nozzle_transforms, groups=engine_groups,
                                     activation=activation, areas=assembly_activation(assembly))
    return len(roots)


def verify_escape_actions(objects, owner, activation, assembly):
    def events(record):
        return record["m_PersistentCalls"]["m_Calls"]

    def signature(event):
        identifier = event["m_Target"]["m_PathID"]
        target = objects[identifier].read_typetree()
        script = objects[target["m_Script"]["m_PathID"]].read_typetree()["m_ClassName"]
        return script, event["m_MethodName"], event["m_Mode"], target["m_GameObject"]["m_PathID"]

    zones = dict(zip((kind for kind, area in assembly_activation(assembly).items() if not area.whole_part),
                     activation["activationZones"]))
    red = events(zones["escapeTower"]["onPartUsed"])
    green = events(zones["separator"]["onPartUsed"])
    expected_red = [("LES_Module", "Activate", 0, owner), ("BoosterModule", "Fire_Instantly", 1, owner)]
    if list(map(signature, red)) != expected_red:
        raise ValueError("The abort zone must release the capsule and fire the tower's booster.")
    expected_green = [("DetachModule", "Detach", 0, owner)]
    powered = assembly.systems["escapeTower"]["poweredJettison"]
    if powered:
        expected_green.append(expected_red[1])
    if list(map(signature, green)) != expected_green or (powered and green[-1] != red[-1]):
        raise ValueError("The jettison zone must detach the tower and use only its own booster when powered.")
    stage = events(activation["onPartUsed_Staging"])
    fallback = events(activation["onPartUsed_Default"])
    if green[0] not in stage or any(call in (*red, green[0]) for call in fallback) or any(call in red for call in stage):
        raise ValueError("A tower click action unexpectedly changed default or staging behavior.")


def verify_motion_controls(objects, activation, assembly):
    def calls_from(container):
        return container["m_PersistentCalls"]["m_Calls"]

    custom = [kind for kind, area in assembly_activation(assembly).items() if not area.whole_part]
    zones = dict(zip(custom, activation["activationZones"]))
    stage_targets = {call["m_Target"]["m_PathID"] for call in calls_from(activation["onPartUsed_Staging"])}
    targets = set()
    for control in assembly.motion_controls:
        call, = calls_from(zones[control.action]["onPartUsed"])
        target = call["m_Target"]["m_PathID"]
        move = objects[target].read_typetree()
        prefix = control.variable_prefix
        if (call["m_MethodName"] != "Toggle" or target in targets or target in stage_targets or
                move["time"]["variableName"] != prefix + "_position" or
                move["targetTime"]["variableName"] != prefix + "_target" or
                not math.isclose(move["animationTime"], control.duration, abs_tol=1e-6) or
                len(move["animationElements"]) < 4 * len(control.track_indices)):
            raise ValueError("Independent motion controls lost a track, state, or isolated click action.")
        targets.add(target)


def verify_activation_areas(objects, owner, module, assembly, *, fairing_mount=None):
    def native(ref):
        return objects[ref["m_PathID"]].read_typetree()

    def transform_id(component):
        return transform_of(objects, component).path_id

    def ensure_polygon(identifier, expected_owner=None, points=None):
        polygon = native(identifier)
        script = native(polygon["m_Script"])["m_ClassName"]
        if (script != "CustomPolygon" or not polygon["clickArea"] or any(polygon[key] for key in
                ("attachmentSurfaces", "dragSurfaces", "colliderArea", "attachByOverlap", "physicsCollider"))):
            raise ValueError("An activation area unexpectedly changes physics or connectivity.")
        actual_owner = polygon["m_GameObject"]["m_PathID"]
        if expected_owner is not None and expected_owner != actual_owner:
            raise ValueError("An activation polygon has the wrong native owner.")
        if points is not None:
            vertices = polygon["polygonVertices"]
            local = [rotate(vertex, assembly.frame_angle) for vertex in points]
            if (len(local) != len(vertices) or any(not math.isclose(actual[key], expected, abs_tol=1e-6, rel_tol=1e-6)
                    for vertex, actual in zip(local, vertices) for key, expected in zip(("x", "y"), vertex))):
                raise ValueError("An authored activation area moved during export.")
        return actual_owner

    custom = [area for area in assembly_activation(assembly).values() if not area.whole_part]
    moving = animated_click_count(assembly)
    zones = module["activationZones"]
    if len(zones) != len(custom) + bool(moving):
        raise ValueError("Native activation zones are incomplete.")
    for area, zone in zip(custom, zones):
        if len(zone["polygons"]) != len(area.polygons) + len(area.closed) + len(area.opened):
            raise ValueError("Native activation polygons are incomplete.")
        for ref, outline in zip(zone["polygons"], area.polygons):
            ensure_polygon(ref, fairing_mount or owner, outline)
        if not area.closed:
            continue
        event_call, = zone["onPartUsed"]["m_PersistentCalls"]["m_Calls"]
        if event_call["m_MethodName"] != "Toggle":
            raise ValueError("A solar state activation does not toggle its motion.")
        elements = native(event_call["m_Target"])["animationElements"]
        endpoint = len(area.closed)
        for label, refs, outlines, initial, keys in (
            ("Closed", zone["polygons"][:endpoint], area.closed, True, [(0., 1.), (1., 0.)]),
            ("Open", zone["polygons"][endpoint:], area.opened, False, [(0., 0.), (.00001, 1.), (1., 1.)]),
        ):
            group = ensure_polygon(refs[0])
            game_object = objects[group].read_typetree()
            transform = transform_id(group)
            native_transform = objects[transform].read_typetree()
            if (game_object["m_Name"] != f"Solar activation {label}" or game_object["m_IsActive"] != initial
                    or native_transform["m_Father"]["m_PathID"] != transform_id(owner)):
                raise ValueError("A solar state click group has the wrong parent or initial visibility.")
            curves = [element["X"]["m_Curve"] for element in elements
                      if element["type"] == 7 and element["transform"]["m_PathID"] == transform]
            if (len(curves) != 1 or len(curves[0]) != len(keys) or any(
                    not math.isclose(entry["time"], time, abs_tol=1e-8) or entry["value"] != value
                    for entry, (time, value) in zip(curves[0], keys))):
                raise ValueError("A solar state click group does not follow animation position.")
            for ref, points in zip(refs, outlines):
                ensure_polygon(ref, group, points)
    if moving:
        zone = zones[-1]
        refs = zone["polygons"]
        event_call, = zone["onPartUsed"]["m_PersistentCalls"]["m_Calls"]
        if len(refs) != moving or event_call["m_MethodName"] != "Toggle":
            raise ValueError("Moving solar artwork has incomplete click coverage.")
        elements = native(event_call["m_Target"])["animationElements"]
        moving_parents = {element["transform"]["m_PathID"] for element in elements if element["type"] == 2}
        for ref in refs:
            group = ensure_polygon(ref)
            transform = objects[transform_id(group)].read_typetree()
            parent_id = transform["m_Father"]["m_PathID"]
            parent = objects[parent_id].read_typetree()
            sprite_owner = parent["m_GameObject"]["m_PathID"]
            if (not any(component.type.name == "SpriteRenderer" for component in object_components(objects, sprite_owner))
                    or (parent_id not in moving_parents and parent["m_Father"]["m_PathID"] not in moving_parents)):
                raise ValueError("A moving solar click area does not follow its rendered wing transform.")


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
        collider = (modules["CustomPolygon"][0] if assembly.mount_only else
                    objects[modules["PolygonCollider"][0]["polygon"]["m_PathID"]].read_typetree())
        if collider["attachmentSurfaces"] or collider["attachByOverlap"]:
            raise ValueError("The hull still creates joints outside the authored rails.")
        if assembly.build_outline and not assembly.collision_pieces:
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


def verify_collision_pieces(objects, modules, assembly):
    def vertices_match(polygon, expected):
        vertices = polygon["polygonVertices"]
        return len(vertices) == len(expected) and all(
            math.isclose(vertex[axis], value, rel_tol=1e-6, abs_tol=1e-7)
            for vertex, target in zip(vertices, expected) for axis, value in zip(("x", "y"), target))

    colliders = modules.get("PolygonCollider", [])
    explicit = bool(assembly.attachment_edges)
    if assembly.mount_only:
        if colliders:
            raise ValueError("A standalone cable mount has an ordinary flight collision shape.")
        polygons = [shape for shape in modules["CustomPolygon"] if shape["dragSurfaces"]]
    else:
        polygons = [objects[collider["polygon"]["m_PathID"]].read_typetree() for collider in colliders]
    if len(polygons) != len(assembly.hulls):
        raise ValueError("An authored collision piece lost its flight collider.")
    for polygon, piece in zip(polygons, assembly.hulls):
        vertices = [rotate(vertex, assembly.frame_angle) for vertex in piece.polygon]
        if (not vertices_match(polygon, vertices) or polygon["physicsCollider"] or not polygon["clickArea"]
                or not polygon["dragSurfaces"]
                or bool(polygon["colliderArea"]) != (piece.build_outline is None and not assembly.skip_build_collider)
                or bool(polygon["attachmentSurfaces"]) == explicit or bool(polygon["attachByOverlap"]) == explicit):
            raise ValueError("A native collision piece changed its geometry or contact settings.")
    masks = [polygon for polygon in modules["CustomPolygon"] if polygon["colliderArea"] and not polygon["dragSurfaces"]]
    expected = [piece.build_outline for piece in assembly.hulls if piece.build_outline]
    if len(masks) != len(expected) or not all(
            vertices_match(mask, vertices) and not any(mask[k] for k in ("attachmentSurfaces", "attachByOverlap",
                                                                       "clickArea", "physicsCollider"))
            for mask, vertices in zip(masks, expected)):
        raise ValueError("A collision piece lost its trimmed build-only outline.")


def object_components(objects, game_object):
    return [objects[item["component"]["m_PathID"]]
            for item in objects[game_object].read_typetree()["m_Component"]]


def transform_of(objects, game_object):
    return next(item for item in object_components(objects, game_object) if item.type.name == "Transform")


def verify_static_artwork(objects, parent, label, art, order):
    for ref in transform_of(objects, parent).read_typetree()["m_Children"]:
        transform = objects[ref["m_PathID"]].read_typetree()
        owner = transform["m_GameObject"]["m_PathID"]
        fields = objects[owner].read_typetree()
        if fields["m_Name"] != label:
            continue
        sprites = [obj.read_typetree() for obj in object_components(objects, owner) if obj.type.name == "SpriteRenderer"]
        if not fields["m_IsActive"] or len(sprites) != 1 or sprites[0]["m_SortingOrder"] != order + ASSEMBLY_SORT_OFFSET:
            raise ValueError(f"{label}: missing native artwork or incorrect sorting order.")
        pos = transform["m_LocalPosition"]
        if not all(math.isclose(pos[axis], expected, rel_tol=1e-7, abs_tol=3e-5)
                   for axis, expected in zip(("x", "y"), art.bounds.center)):
            raise ValueError(f"{label}: native artwork position differs from authored bounds.")
        sprite = objects[sprites[0]["m_Sprite"]["m_PathID"]].read_typetree()
        if (sprite["m_Rect"]["width"], sprite["m_Rect"]["height"]) != art.image.size:
            raise ValueError(f"{label}: native artwork has the wrong raster dimensions.")
        return
    raise ValueError(f"{label}: native artwork child missing.")


def verify_split_fairing(objects, by_root, owner, assembly, prefix):
    from fairing_module import MASS, MOUNT_NAME, fairing_halves

    def identifier(item):
        return item["m_PathID"]

    def native(item):
        return objects[identifier(item)].read_typetree()

    root = by_root[owner]
    split, = root["SplitModule"]
    if native(split["prefab"]) != split or not split["fairing"] or not split["detachEdges"]["localValue"]:
        raise ValueError("A split fairing lost its original stock SplitModule references.")
    change_mass, = split["onDeploy"]["m_PersistentCalls"]["m_Calls"]
    element, = native(change_mass["m_Target"])["animationElements"]
    if (change_mass["m_MethodName"] != "SetTime" or change_mass["m_Mode"] != 4
            or change_mass["m_Arguments"]["m_FloatArgument"] != 1 or element["type"] != 12
            or element["floatVariable"]["variableName"] != MASS or root["Part"][0]["mass"]["input"] != MASS):
        raise ValueError("A split fairing lost its mass transfer action.")
    click, = root["ActivationZoneModule"]
    zone, = click["activationZones"]
    for route in (zone["onPartUsed"], click["onPartUsed_Staging"]):
        call, = route["m_PersistentCalls"]["m_Calls"]
        if call["m_MethodName"] != "Split" or call["m_Mode"] != 0 or native(call["m_Target"]) != split:
            raise ValueError("A fairing click or stage lost its native split action.")
    mount = None
    for index, (fragment, (label, artwork, hulls)) in enumerate(zip(split["fragments"], fairing_halves(assembly), strict=True)):
        enabled, = fragment["toEnable"]
        halves = [native(item)["m_Name"] for item in fragment["toDisable"]]
        if native(enabled)["m_Name"] != label or MOUNT_NAME not in halves or label in halves or len(halves) != 2:
            raise ValueError("A fairing fragment has the wrong enabled artwork or mount state.")
        halved_owner = identifier(enabled)
        if not native(enabled)["m_IsActive"] or fragment["attachmentSurfaces"]:
            raise ValueError("The intact hull is hidden or a jettisoned fragment keeps its mounting rails.")
        impulse = float(fragment["separationForce"]["x"]["input"])
        expected = (-1 if index == 0 else 1) * assembly.systems["fairing"]["force"]
        if not math.isclose(impulse, expected) or float(fragment["separationForce"]["y"]["input"]):
            raise ValueError("A fairing fragment lost its authored lateral separation impulse.")
        clipped = replace(assembly, polygon=hulls[0].polygon, build_outline=hulls[0].build_outline,
                          collision_pieces=tuple(hulls[1:]))
        verify_collision_pieces(objects, by_root[halved_owner], clipped)
        verify_fairing_artwork(objects, by_root, halved_owner, artwork, f"{prefix}_half_{index}",
                              assembly.fairing_exterior_sort)
        mount_link = next(item for item in fragment["toDisable"] if native(item)["m_Name"] == MOUNT_NAME)
        mount = identifier(mount_link)
    if mount is None:
        raise ValueError("A split fairing has no intact mounting holder.")
    half_colliders = [item for link in split["fragments"]
                      for item in by_root[identifier(link["toEnable"][0])]["PolygonCollider"]]
    mount_modules = {**by_root[mount], "PolygonCollider": half_colliders}
    verify_attachments(objects, mount_modules, replace(assembly, build_outline=None))
    return mount


def verify_fairing_artwork(objects, modules, art_owner, artwork, prefix, exterior_order=FAIRING_EXTERIOR_ORDER):
    holder = transform_of(objects, art_owner).read_typetree()
    nodes = {}
    for ref in holder["m_Children"]:
        transform = objects[ref["m_PathID"]].read_typetree()
        obj = transform["m_GameObject"]["m_PathID"]
        fields = objects[obj].read_typetree()
        nodes[fields["m_Name"]] = (obj, fields["m_IsActive"], transform)
    for kind, art, layer, order in (("interior", artwork.interior, 0, FAIRING_INTERIOR_ORDER),
                                   ("exterior", artwork.exterior, 1, exterior_order)):
        node = nodes.get(f"{prefix}_fairing_{kind}")
        if node is None:
            raise ValueError("Missing native fairing artwork child.")
        obj, active, transform = node
        components = object_components(objects, obj)
        native = modules.get(obj, {}).get("InteriorModule", [])
        sprites = [component.read_typetree() for component in components if component.type.name == "SpriteRenderer"]
        if not active or len(components) != 3 or len(native) != 1 or native[0]["layerType"] != layer or len(sprites) != 1:
            raise ValueError("A fairing artwork child cannot respond to native interior view.")
        if sprites[0]["m_SortingOrder"] != order + ASSEMBLY_SORT_OFFSET:
            raise ValueError("A fairing artwork child has the wrong native sorting order.")
        pos = transform["m_LocalPosition"]
        if not all(math.isclose(pos[axis], expected, rel_tol=1e-7, abs_tol=3e-5)
                   for axis, expected in zip(("x", "y"), art.bounds.center)):
            raise ValueError("A fairing artwork child lost its authored position.")
        sprite = objects[sprites[0]["m_Sprite"]["m_PathID"]].read_typetree()
        if (sprite["m_Rect"]["width"], sprite["m_Rect"]["height"]) != art.image.size:
            raise ValueError("A fairing artwork child has the wrong native raster dimensions.")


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


def verify_engine_groups(objects, root_modules, *, nozzles, groups, activation, areas):
    from engine_module import engine_group_variables

    def engines_on(transform):
        owner = transform.read_typetree()["m_GameObject"]["m_PathID"]
        for obj in object_components(objects, owner):
            if obj.type.name == "MonoBehaviour":
                fields = obj.read_typetree()
                if objects[fields["m_Script"]["m_PathID"]].read_typetree()["m_ClassName"] == "EngineModule":
                    return obj.path_id, fields
        raise ValueError("A grouped engine nozzle is missing its native motor.")

    def events(record):
        return record["m_PersistentCalls"]["m_Calls"]

    stations = [engines_on(nozzle) for nozzle in nozzles]
    zones = dict(zip((kind for kind, area in areas.items() if not area.whole_part),
                     activation["activationZones"]))
    bool_saves = root_modules["VariablesModule"][0]["boolVariables"]["saves"]
    double_saves = root_modules["VariablesModule"][0]["doubleVariables"]["saves"]
    stage_targets = {call["m_Target"]["m_PathID"] for call in events(activation["onPartUsed_Staging"])}
    fallback_targets = {call["m_Target"]["m_PathID"] for call in events(activation["onPartUsed_Default"])}
    for group in groups:
        state_name, throttle_name = engine_group_variables(group["id"])
        if (not any(item["name"] == state_name and item["save"] for item in bool_saves)
                or not any(item["name"] == throttle_name for item in double_saves)):
            raise ValueError("An engine group lost its independent saved state or throttle variable.")
        controls = [stations[index] for index in group["pointIndices"]]
        native_ids = {native_id for native_id, _ in controls}
        thrust = group["thrust"] / len(controls)
        for _, motor in controls:
            if (motor["engineOn"]["variableName"] != state_name or
                    motor["throttle_Out"]["variableName"] != throttle_name or
                    not math.isclose(float(motor["thrust"]["input"]), thrust, rel_tol=1e-7)):
                raise ValueError("A grouped engine nozzle has incorrect state, throttle or thrust.")
        calls = events(zones[engine_group_action(group["id"])]["onPartUsed"])
        if (len(calls) != 1 or calls[0]["m_MethodName"] != "ToggleEngine" or
                calls[0]["m_Target"]["m_PathID"] not in native_ids):
            raise ValueError("An engine click area targets the wrong nozzle group.")
        if stage_targets & native_ids != {calls[0]["m_Target"]["m_PathID"]} or fallback_targets & native_ids:
            raise ValueError("An engine group has an incorrect staging or fallback event.")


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
        if (transform["m_Father"]["m_PathID"] != parent.path_id
                or renderer["m_SortingOrder"] != layer.order + ASSEMBLY_SORT_OFFSET):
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


