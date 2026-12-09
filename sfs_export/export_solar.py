"""Export SFS editor artwork and native part modules to an Android .pack."""

import argparse
import base64
import binascii
from dataclasses import dataclass, replace
from hashlib import sha256
import io
import json
import math
from pathlib import Path
import struct
import sys
import tempfile

from PIL import Image, ImageColor
import UnityPy

from sfs_bundle import SpritePack, calls, event, label, links, point, pointer, reference, saved_double, value, xy, xyz

FORMAT = "sfs-solar-animation-v1"
ASSEMBLY_FORMAT = "sfs-assembly-parts-v1"
TEMPLATE = Path(__file__).resolve().with_name("template.pack")
PNG_PREFIX = "data:image/png;base64,"
MAX_SPRITES = 32767  # Unity stores SpriteRenderer sorting orders as signed 16-bit integers.
FLOAT_MAX = 3.402823466e38


class InvalidProject(ValueError):
    pass


@dataclass(frozen=True)
class Bounds:
    min_x: float
    min_y: float
    max_x: float
    max_y: float

    @property
    def width(self):
        return self.max_x - self.min_x

    @property
    def height(self):
        return self.max_y - self.min_y

    @property
    def center(self):
        return (self.min_x + self.width / 2, self.min_y + self.height / 2)

    def pivot(self, x, y):
        return ((x - self.min_x) / self.width, (y - self.min_y) / self.height)


@dataclass(frozen=True)
class Artwork:
    image: Image.Image
    bounds: Bounds


@dataclass(frozen=True)
class Frame:
    t: float
    x: float
    y: float
    rotation: float
    scale_x: float
    visible: bool
    matrix: tuple[float, float, float, float] | None = None
    scale_y: float = 1.0
    artwork_rotation: float = 0.0
    lift: tuple[float, float] = (0., 0.)

    def offset(self, x, y):
        if self.matrix is not None:
            a, b, c, d = self.matrix
            return a * x + c * y, b * x + d * y
        angle = math.radians(self.rotation % 360)
        cosine, sine = math.cos(angle), math.sin(angle)
        return cosine * x * self.scale_x - sine * y, sine * x * self.scale_x + cosine * y


@dataclass(frozen=True)
class SideFace:
    start: tuple[float, float]
    end: tuple[float, float]
    color: tuple[int, int, int]


@dataclass(frozen=True)
class Track:
    name: str
    art: Artwork
    hinge: tuple[float, float]
    frames: tuple[Frame, ...]
    side_faces: tuple[SideFace, ...] = ()


@dataclass(frozen=True)
class Project:
    name: str
    duration: float
    ppu: float
    body: Artwork | None
    tracks: tuple[Track, ...]


def record(value, path):
    if not isinstance(value, dict):
        raise InvalidProject(f"{path} must be an object.")
    return value


def number(value, path, *, positive=False):
    try:
        result = float(value) if type(value) in (int, float) else math.nan
    except OverflowError:
        result = math.nan
    if not math.isfinite(result) or abs(result) > FLOAT_MAX or (positive and result <= 0):
        kind = "a positive number" if positive else "a finite number"
        raise InvalidProject(f"{path} must be {kind} supported by Unity.")
    return result


def name(value, path):
    if not isinstance(value, str) or not value.strip() or "\0" in value:
        raise InvalidProject(f"{path} must be nonempty text.")
    try:
        value.encode("utf-8")
    except UnicodeError as error:
        raise InvalidProject(f"{path} contains invalid Unicode.") from error
    return value.strip()


def artwork(data, path, ppu):
    data = record(data, path)
    rect = record(data.get("bounds"), f"{path}.bounds")
    bounds = Bounds(*(number(rect.get(key), f"{path}.bounds.{key}") for key in ("minX", "minY", "maxX", "maxY")))
    if bounds.width <= 0 or bounds.height <= 0:
        raise InvalidProject(f"{path}.bounds must cover a positive area.")
    url = data.get("image")
    if not isinstance(url, str) or not url.startswith(PNG_PREFIX):
        raise InvalidProject(f"{path}.image must be a PNG data URL.")
    try:
        raw = base64.b64decode(url[len(PNG_PREFIX):], validate=True)
        with Image.open(io.BytesIO(raw), formats=("PNG",)) as source:
            if getattr(source, "n_frames", 1) != 1:
                raise InvalidProject(f"{path}.image must contain one PNG frame.")
            image = source.convert("RGBA")
    except (binascii.Error, OSError, Image.DecompressionBombError) as error:
        raise InvalidProject(f"{path}.image could not be decoded as a PNG.") from error

    # The editor bakes pixel-aligned bounds. Catch mismatched external callers,
    # and accommodate a final raster pixel caused by multiplying float bounds.
    if abs(image.width - bounds.width * ppu) > 1.01 or abs(image.height - bounds.height * ppu) > 1.01:
        raise InvalidProject(f"{path}.bounds do not match its PNG at pixelsPerMeter.")
    return Artwork(image, bounds)


def read_frames(data, path):
    if not isinstance(data, list) or len(data) < 2:
        raise InvalidProject(f"{path} requires at least a folded and a deployed keyframe.")
    frames = []
    last_float_time = -1.0
    for index, item in enumerate(data):
        prefix = f"{path}[{index}]"
        item = record(item, prefix)
        t = number(item.get("t"), f"{prefix}.t")
        if not 0.0 <= t <= 1.0:
            raise InvalidProject(f"{prefix}.t must be between 0 and 1.")
        float_time = struct.unpack("<f", struct.pack("<f", t))[0]
        if float_time <= last_float_time:
            raise InvalidProject(f"{prefix}.t must be strictly increasing at Unity precision.")
        last_float_time = float_time
        visible = item.get("visible")
        if type(visible) is not bool:
            raise InvalidProject(f"{prefix}.visible must be true or false.")
        fields = [number(item.get(key), f"{prefix}.{key}") for key in ("x", "y", "rotation", "scaleX")]
        matrix = None
        if "matrix" in item:
            transform = record(item["matrix"], f"{prefix}.matrix")
            matrix = tuple(number(transform.get(key), f"{prefix}.matrix.{key}") for key in ("a", "b", "c", "d"))
        lift = record(item.get("lift", {}), f"{prefix}.lift")
        lift = tuple(number(lift.get(axis, 0.), f"{prefix}.lift.{axis}") for axis in ("x", "y"))
        frames.append(Frame(t, *fields, visible, matrix, lift=lift))
    if frames[0].t != 0.0 or frames[-1].t != 1.0:
        raise InvalidProject(f"{path} must start at 0 and end at 1.")
    return tuple(frames)


def read_side_faces(data, path):
    if not isinstance(data, list) or len(data) > 32:
        raise InvalidProject(f"{path} must contain at most 32 side faces.")
    faces = []
    for index, item in enumerate(data):
        prefix = f"{path}[{index}]"
        item = record(item, prefix)
        try:
            color = ImageColor.getcolor(name(item.get("color"), f"{prefix}.color"), "RGB")
        except ValueError as error:
            raise InvalidProject(f"{prefix}.color must be a valid color.") from error
        x0, y0, x1, y1 = [number(item.get(axis), f"{prefix}.{axis}") for axis in ("x0", "y0", "x1", "y1")]
        faces.append(SideFace((x0, y0), (x1, y1), color))
    return tuple(faces)


def side_face_track(track, face, index):
    frames = []
    for frame in track.frames:
        start = frame.offset(*face.start)
        end = frame.offset(*face.end)
        matrix = (end[0] - start[0], end[1] - start[1], *frame.lift)
        frames.append(Frame(frame.t, frame.x + start[0], frame.y + start[1], 0., 1., frame.visible, matrix))
    art = Artwork(Image.new("RGBA", (1, 1), (*face.color, 255)), Bounds(0., 0., 1., 1.))
    return Track(f"{track.name} side {index}", art, (0., 0.), tuple(frames))


def decompose_motion(frames):
    # Unity transform hierarchy supplies rotation–scale–rotation for an affine sprite.
    channels = []
    for frame in frames:
        a, b = frame.offset(1, 0)
        c, d = frame.offset(0, 1)
        channels.append(((a + d, b - c), (a - d, b + c)))

    def phases(index):
        vectors = [pair[index] for pair in channels]
        angles = [math.degrees(math.atan2(y, x)) if math.hypot(x, y) > 1e-7 else None for x, y in vectors]
        previous = next((angle for angle in angles if angle is not None), 0.0)
        result = []
        for angle in angles:
            if angle is not None:
                previous += (angle - previous + 180) % 360 - 180
            result.append(previous)
        return result

    outer, inner = phases(0), phases(1)
    result = []
    for frame, pair, p, q in zip(frames, channels, outer, inner):
        major = math.hypot(*pair[0])
        minor = math.hypot(*pair[1])
        result.append(replace(frame, rotation=(p + q) / 2, scale_x=(major + minor) / 2,
                              scale_y=(major - minor) / 2, artwork_rotation=(p - q) / 2))
    return tuple(result)


def read_project(data):
    data = record(data, "Project")
    if data.get("format") != FORMAT:
        raise InvalidProject(f"Expected format {FORMAT}.")
    title = name(data.get("name"), "name")
    duration = number(data.get("duration"), "duration", positive=True)
    ppu = number(data.get("pixelsPerMeter"), "pixelsPerMeter", positive=True)
    body = artwork(data["body"], "body", ppu) if data.get("body") is not None else None
    source_tracks = data.get("tracks")
    if not isinstance(source_tracks, list) or not 1 <= len(source_tracks) <= MAX_SPRITES:
        raise InvalidProject("Export requires at least one animated track and permits up to 32767.")
    tracks = []
    for index, item in enumerate(source_tracks):
        prefix = f"tracks[{index}]"
        item = record(item, prefix)
        track_name = name(item.get("name"), f"{prefix}.name")
        art = artwork(item, prefix, ppu)
        hinge = record(item.get("hinge"), f"{prefix}.hinge")
        x, y = (number(hinge.get(key), f"{prefix}.hinge.{key}") for key in ("x", "y"))
        bounds = art.bounds
        tolerance = 1e-7 / ppu
        if not (bounds.min_x - tolerance <= x <= bounds.max_x + tolerance
                and bounds.min_y - tolerance <= y <= bounds.max_y + tolerance):
            raise InvalidProject(f"{prefix}.hinge must lie inside its PNG bounds.")
        x = min(bounds.max_x, max(bounds.min_x, x))
        y = min(bounds.max_y, max(bounds.min_y, y))
        tracks.append(Track(track_name, art, (x, y), read_frames(item.get("frames"), f"{prefix}.frames"),
                            read_side_faces(item.get("sideFaces", []), f"{prefix}.sideFaces")))
    return Project(title, duration, ppu, body, tuple(tracks))


def animation_curve(keys, *, stepped=False):
    if stepped:
        # Unity's constant-tangent representation holds each value until the next key.
        slopes = [math.inf] * max(len(keys) - 1, 0)
    else:
        slopes = [(b[1] - a[1]) / (b[0] - a[0]) for a, b in zip(keys, keys[1:])]
        if any(abs(slope) > FLOAT_MAX for slope in slopes):
            raise InvalidProject("An animation slope exceeds Unity's numeric range.")
    return {
        "m_Curve": [
            {"time": t, "value": position, "inSlope": slopes[index - 1] if index else 0.,
             "outSlope": slopes[index] if index < len(slopes) else 0.,
             "inWeight": 0., "outWeight": 0., "weightedMode": 0}
            for index, (t, position) in enumerate(keys)
        ],
        "m_PreInfinity": 2, "m_PostInfinity": 2, "m_RotationOrder": 4,
    }


class SolarPack(SpritePack):
    def __init__(self, template):
        super().__init__(template)
        self.element_defaults = next(
            fields["animationElements"][0] for obj in self.serial.objects.values()
            if obj.type.name == "MonoBehaviour"
            and self.scripts[(fields := obj.read_typetree())["m_Script"]["m_PathID"]]["m_ClassName"] == "MoveModule"
            and fields["animationElements"]
        )
        for reference_link in links(self.element_defaults):
            reference_link.update(pointer())

    def element(self, element_type, transform, frames, x_field, y_field=None, *, stepped=False):
        x_keys = [(frame.t, getattr(frame, x_field)) for frame in frames]
        y_keys = [(frame.t, getattr(frame, y_field)) for frame in frames] if y_field else []
        if element_type == 1 and y_field is None:
            y_keys = [(0., 1.), (1., 1.)]
        return {**self.element_defaults, "type": element_type, "offset": 0.,
                "transform": pointer(transform), "X": animation_curve(x_keys, stepped=stepped),
                "Y": animation_curve(y_keys), "boolVariable": reference(0),
                "floatVariable": reference(0.)}

    def add_track_motion(self, track, parent, ppu, material, sprite_name, sort_order, on_sprite=None):
        affine = any(frame.matrix is not None for frame in track.frames)
        frames = decompose_motion(track.frames) if affine else track.frames
        initial = frames[0]
        owner, transform = self.game_object(track.name, parent=parent, position=xyz(initial.x, initial.y),
                                            rotation=math.radians(initial.rotation % 360))
        self.update(owner, m_IsActive=initial.visible)
        self.update(transform, m_LocalScale=xyz(initial.scale_x, initial.scale_y, 0))
        # SFS MoveData.Type numeric values are serialized in Unity assets.
        motion = [
            self.element(2, transform, frames, "x", "y"),
            self.element(0, transform, frames, "rotation"),
            self.element(1, transform, frames, "scale_x", "scale_y" if affine else None),
            self.element(7, transform, frames, "visible", stepped=True),
        ]
        if affine:
            owner, artwork = self.game_object(sprite_name + "_basis", parent=transform,
                                              rotation=math.radians(initial.artwork_rotation % 360))
            motion.append(self.element(0, artwork, frames, "artwork_rotation"))
        self.draw_sprite(owner, track.art.image, sprite_name, ppu,
                         material, track.art.bounds.pivot(*track.hinge), sort=sort_order)
        if on_sprite is not None:
            motion.extend(on_sprite(owner, track, frames))
        return motion

    def add_tracks_motion(self, tracks, parent, ppu, material, sprite_names, sort_offset=0, on_sprite=None):
        count = sum(1 + len(track.side_faces) for track in tracks)
        if count > MAX_SPRITES:
            raise InvalidProject("There are too many artwork layers with extruded side faces.")
        order = sort_offset - count
        motion = []
        for track, sprite_name in zip(tracks, sprite_names):
            for face_index, face in enumerate(track.side_faces, start=1):
                side = side_face_track(track, face, face_index)
                motion.extend(self.add_track_motion(side, parent, 1., material,
                                                    f"{sprite_name}_side_{face_index:02}", order, on_sprite))
                order += 1
            motion.extend(self.add_track_motion(track, parent, ppu, material, sprite_name, order, on_sprite))
            order += 1
        return motion

    def add_collision(self, owner, variables, project):
        if project.body:
            bounds = project.body.bounds
            # Fit the selection/attachment to the drawing, omitting transparent PNG padding.
            alpha_bounds = project.body.image.getchannel("A").getbbox()
            if alpha_bounds:
                left, upper, right, lower = alpha_bounds
                width, height = project.body.image.size
                bounds = Bounds(bounds.min_x + bounds.width * left / width,
                                bounds.max_y - bounds.height * lower / height,
                                bounds.min_x + bounds.width * right / width,
                                bounds.max_y - bounds.height * upper / height)
        else:
            # A compact mounting point stays clickable when the wings are fully folded.
            folded = project.tracks[0].frames[0]
            bounds = Bounds(folded.x - .08, folded.y - .08, folded.x + .08, folded.y + .08)
        left, right = bounds.min_x, bounds.max_x
        bottom, top = bounds.min_y, bounds.max_y
        polygon = self.mono("CustomPolygon", owner, attachmentSurfaces=1, dragSurfaces=1, attachByOverlap=1,
                            colliderArea=1, clickArea=1, physicsCollider=0, baseDepth=1.,
                            composedBaseDepth=value(0, variables), isComposedDepth=0,
                            polygonVertices=[xy(left, bottom), xy(left, top), xy(right, top), xy(right, bottom)])
        collider = self.mono("PolygonCollider", owner, impactTolerance=1, polygon=pointer(polygon),
                             ownEngineNozzle=pointer())
        self.attach(owner, polygon, collider)
        return bounds.center

    def build(self, project, export_id):
        metadata = self.mono("PackData", m_Name=f"SolarAnimationData_{export_id}", DisplayName=project.name,
                             Version="1.0.0", Author="", Description="Deployable solar assembly exported by SFS Editor.",
                             ShowIcon=0, Icon=pointer())
        category = self.mono("PickCategory", m_Name=f"SolarAnimationCategory_{export_id}",
                             displayName=label(project.name))
        self.assets.extend((("packdata.asset", metadata), ("category.asset", category)))
        material = self.material()
        part_name = f"SolarAnimation_{export_id}"
        owner, transform = self.game_object(part_name)
        variables = self.mono("VariablesModule", owner, boolVariables={"saves": []}, stringVariables={"saves": []},
                              doubleVariables={"saves": [saved_double("solar_position", 0.),
                                                         saved_double("solar_target", 0.)]})
        orientation = self.mono("OrientationModule", owner, orientation={"value": xyz(1, 1, 0)})
        center = self.add_collision(owner, variables, project)
        if project.body:
            sprite_owner, _ = self.game_object("Static body", parent=transform, position=xyz(*project.body.bounds.center))
            self.draw_sprite(sprite_owner, project.body.image, "solar_body", project.ppu, material)
        sprite_names = (f"solar_track_{index:04}" for index in range(1, len(project.tracks) + 1))
        motion = self.add_tracks_motion(project.tracks, transform, project.ppu, material, sprite_names)
        animator = self.mono("MoveModule", owner, time=reference(0., variables, "solar_position"),
                             targetTime=reference(0., variables, "solar_target"), animationTime=project.duration,
                             unscaledTime=0, animationElements=motion)
        toggle = self.mono("ToggleModule", owner, label=label("展开 / 收起太阳翼"), state=pointer(animator))
        part = self.mono("Part", owner, centerOfMass=point(*center, variables), density=.65,
                         description=label("点击零件展开或收起。"), displayName=label(project.name),
                         mass=value(.3, variables), onPartUsed=calls(event(animator, "Toggle")),
                         orientation=pointer(orientation), temperature=float("-inf"), variablesModule=pointer(variables),
                         variants=[{"tags": [], "variants": [{"changes": [], "cost": 0.,
                                    "tags": [{"priority": 0, "tag": pointer(category)}]}]}])
        self.attach(owner, part, variables, orientation, animator, toggle)
        self.assets.append((f"{part_name.lower()}.prefab", owner))
        payload = self.android_payload(f"solar_animation_{export_id}")
        verify_bundle(payload, project.tracks, project.body is not None)
        return payload


def verify_bundle(payload, tracks, has_body):
    bundle = UnityPy.load(payload)
    objects = {item.path_id: item for item in bundle.objects}
    if len(bundle.container) != 3:
        raise ValueError("Android bundle is missing its manifest, category, or part prefab.")
    modules = {}
    for item in objects.values():
        if item.type.name == "MonoBehaviour":
            fields = item.read_typetree()
            script = objects[fields["m_Script"]["m_PathID"]].read_typetree()["m_ClassName"]
            modules.setdefault(script, []).append(fields)
    for required in ("PackData", "PickCategory", "Part", "PolygonCollider", "MoveModule", "ToggleModule"):
        if len(modules.get(required, ())) != 1:
            raise ValueError(f"Android bundle does not contain exactly one {required}.")
    elements = modules["MoveModule"][0]["animationElements"]
    expected_types = []
    for track in tracks:
        expected_types.extend([2, 0, 1, 7, 0] * len(track.side_faces))
        expected_types.extend((2, 0, 1, 7))
        if any(frame.matrix is not None for frame in track.frames):
            expected_types.append(0)
    if [element["type"] for element in elements] != expected_types:
        raise ValueError("Native motion tracks are incomplete.")
    if any(objects[element["transform"]["m_PathID"]].type.name != "Transform" for element in elements):
        raise ValueError("Native motion has an invalid transform reference.")
    if sum(item.type.name == "Sprite" for item in objects.values()) != sum(1 + len(track.side_faces) for track in tracks) + has_body:
        raise ValueError("Android bundle is missing artwork.")


def export_file(input_path, output_path, template):
    if output_path.resolve() in {input_path.resolve(), template.resolve()}:
        raise InvalidProject("The .pack output must be separate from the input JSON and template.")
    source = input_path.read_bytes()
    data = record(json.loads(source.decode("utf-8-sig")), "Project")
    if data.get("format") == ASSEMBLY_FORMAT:
        from export_assembly import build_pack
        payload, track_count = build_pack(data, template)
    else:
        project = read_project(data)
        export_id = sha256(source).hexdigest()[:16]
        payload = SolarPack(template).build(project, export_id)
        track_count = len(project.tracks)
    output = {"MacBuild": None, "WindowsBuild": None, "AndroidBuild": base64.b64encode(payload).decode("ascii"),
              "IOS_Build": None, "CodeAssembly": None}
    output_path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".sfs-solar-", dir=output_path.parent) as directory:
        temporary = Path(directory) / "output.pack"
        temporary.write_text(json.dumps(output, separators=(",", ":")), encoding="utf-8")
        temporary.replace(output_path)
    return len(payload), track_count


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="UTF-8 solar-animation export JSON.")
    parser.add_argument("output", type=Path, help="Destination for the Android .pack.")
    parser.add_argument("--template", type=Path, default=TEMPLATE, help="Optional Android schema reference bundle.")
    args = parser.parse_args(argv)
    try:
        size, count = export_file(args.input, args.output, args.template)
    except (InvalidProject, OSError, UnicodeError, json.JSONDecodeError) as error:
        print(f"SFS solar export: {error}", file=sys.stderr)
        return 1
    except Exception as error:
        print(f"SFS solar pack build failed: {error}", file=sys.stderr)
        return 1
    print(f"Verified Android pack: {count} animated tracks, {size} bundle bytes")
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8", errors="backslashreplace")
    sys.exit(main())

