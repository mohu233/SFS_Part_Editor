"""Build a stock Android SFS test pack with vertically coupled recovery cable sections."""

from argparse import ArgumentParser
from base64 import b64encode
from hashlib import sha256
import json
import math
from pathlib import Path
import sys

from PIL import Image, ImageDraw

TITLE = "长征10 五段柔性拦阻索试验"
PACK_NAME = "CZ10-Flexible-Cable-Test.pack"
SEGMENT_COUNT = 5
SPAN = 26 / SEGMENT_COUNT
OVERHANG = .22
STROKE = 1.4
SHOE_OFFSET = 1.45
SHOE_HALF_HEIGHT = .11
SEAM_ADJUSTMENT = .33
SEAM_CLEARANCE = .22
PORT_FORCE = 140.
PORT_RADIUS = .81
CENTERS = tuple((index - (SEGMENT_COUNT - 1) / 2) * SPAN for index in range(SEGMENT_COUNT))
CAMERA_COLOR = "#e5ab50"


def rect(left, bottom, right, top):
    return [(left, bottom), (left, top), (right, top), (right, bottom)]


def artwork(Bounds, Artwork, extent, paint):
    left, bottom, right, top = extent
    ppu = 40
    canvas = Image.new("RGBA", (round((right - left) * ppu), round((top - bottom) * ppu)))

    def pixel(x, y):
        return (x - left) * ppu, (top - y) * ppu

    paint(ImageDraw.Draw(canvas), pixel)
    return Artwork(canvas, Bounds(left, bottom, right, top))


def parts():
    from export_assembly import Assembly, RecoveryContact
    from export_solar import Artwork, Bounds, Project

    def frame_art(draw, pixel):
        draw.rectangle((pixel(-13.7, -6.4), pixel(13.7, -7)), fill="#2f5777")
        for x in CENTERS:
            draw.line([pixel(x, -6.45), pixel(x, -.08)], width=13, fill="#48677c")
            for side in (-1, 1):
                rail_x = x + side * .36
                draw.line([pixel(rail_x, 1.76), pixel(rail_x, -3.10)], width=4, fill="#88aabd")

    def cable_art(draw, pixel):
        end = SPAN / 2 + OVERHANG
        draw.rectangle((pixel(-end, .05), pixel(end, -.12)), fill=CAMERA_COLOR)
        draw.rectangle((pixel(-.31, .21), pixel(.31, -.44)), fill="#ae7330")
        draw.line([pixel(-end, .019), pixel(end, .019)], width=1, fill="#ffce79")

    def drop_art(draw, pixel, armed):
        draw.rounded_rectangle((pixel(-.68, 1.9), pixel(.68, -.4)), radius=9,
                               fill="#c6e0ec" if armed else "#7b9aaa", outline="#34556b", width=3)
        if armed:
            draw.line([pixel(-1.02, -.06), pixel(1.02, -.06)], width=6, fill="#77e5b1")

    def assembly(identifier, title, extent, draw, polygon, mass, *, native=None, systems=None):
        art = artwork(Bounds, Artwork, extent, draw)
        return Assembly(identifier, Project(title, 1, 40, art, ()), mass, polygon, systems or {}, {}, (),
                        recovery_contact=native, body_sort=80)

    yield assembly("guide", "柔性索固定架", (-14, -7.2, 14, 1.85), frame_art, rect(-13.7, -7, 13.7, -6.4), 110)
    pad_width = SPAN / 2 + 2 * OVERHANG
    for index in range(SEGMENT_COUNT):
        pads = tuple((side * SPAN / 4, -.23, pad_width, .48, 0) for side in (-1, 1))
        cable = RecoveryContact("pad", pads, None, True)
        yield assembly(f"carriage-{index}", f"柔性索段 {index + 1}",
                       (-2.9, -.55, 2.9, .35), cable_art, rect(-.25, -.25, .25, .25), 7, native=cable)
    yield assembly("hook-test", "挂索试验载具", (-1.2, -.56, 1.2, 2), lambda d, p: drop_art(d, p, True),
                   rect(-.62, -.4, .62, 1.85), 9, systems={"control": 8})
    yield assembly("pass-test", "穿索对照载具", (-1.2, -.56, 1.2, 2), lambda d, p: drop_art(d, p, False),
                   rect(-.62, -.4, .62, 1.85), 9, systems={"control": 8})


def mechanical_builder(*, span=SPAN, centers=CENTERS, spring_force=PORT_FORCE, port_radius=PORT_RADIUS,
                       stroke=STROKE, shoe_offset=SHOE_OFFSET, rope_plane=0.):
    from export_assembly import AssemblyPack
    from recovery_contact import add_recovery_contact
    from sfs_bundle import xyz

    class MechanicalPack(AssemblyPack):
        def add_assembly(self, assembly, category, material, export_id):
            super().add_assembly(assembly, category, material, export_id)
            part = self.assets[-1][1]
            root = self.records[part]["m_Component"][0]["component"]["m_PathID"]
            if assembly.id in ("guide", "ship"):
                guide_parent = root
                if rope_plane:
                    _, guide_parent = self.game_object(
                        "Recovery cable plane", parent=root, position=xyz(0., rope_plane),
                    )
                for index, x in enumerate(centers):
                    self.guide(guide_parent, index, x)
            elif assembly.id.startswith("carriage-"):
                self.carriage(root)
            elif assembly.id == "hook-test":
                for x in (-.97, .97):
                    add_recovery_contact(self, root, "hook", (x - .14, -.26, x + .14, .04))

        def magnet(self, parent, x, y):
            owner, transform = self.game_object("Recovery spring magnet", parent=parent, position=xyz(x, y))
            # Ordinary stock attraction only, with the merge distance disabled for a guided carriage.
            settings = {"width": .05, "dockDistance": -.01, "pullDistance": port_radius, "pullForce": spring_force}
            self.add_docking(owner, transform, 0, settings)

        def guide(self, parent, index, x):
            _, base = self.game_object(f"Fixed recovery guide {index + 1}", parent=parent,
                                       position=xyz(x, 0))
            lower_face = -stroke - shoe_offset - SHOE_HALF_HEIGHT
            upper_face = shoe_offset + SHOE_HALF_HEIGHT + .08
            for left, right in ((-.40, -.23), (.23, .40)):
                add_recovery_contact(self, base, "rail", (left, lower_face - .22, right, upper_face + .18),
                                     layers=(22, 23))
            for bottom, top in ((lower_face - .16, lower_face), (upper_face, upper_face + .16)):
                add_recovery_contact(self, base, "stop", (-.23, bottom, .23, top), layers=(22, 23))
            for side in (-1, 1):
                self.magnet(base, 1.40 * side, 0.)

        def carriage(self, slider):
            # Two spaced shoes keep an off-center hook or a seam contact from wedging the carriage.
            for y in (-shoe_offset, shoe_offset):
                add_recovery_contact(self, slider, "runner", (-.18, y - SHOE_HALF_HEIGHT,
                                                              .18, y + SHOE_HALF_HEIGHT), layers=(23, 22))
            # Each side has two separate lanes: this segment pushes in one lane and receives in the other.
            finger_bottom = -.85
            seat_top = finger_bottom - SEAM_CLEARANCE
            for side in (-1, 1):
                self.magnet(slider, .75 * side, 0.)
                finger_x = side * (span / 2 + SEAM_ADJUSTMENT)
                seat_x = side * (span / 2 - SEAM_ADJUSTMENT)
                add_recovery_contact(self, slider, "seam finger",
                                     (finger_x - .17, finger_bottom, finger_x + .17, finger_bottom + .24),
                                     layers=(24, 25))
                add_recovery_contact(self, slider, "seam seat", (seat_x - .20, seat_top - .24, seat_x + .20, seat_top),
                                     layers=(25, 24))

    return MechanicalPack


def export(out):
    from export_assembly import root_name, verify
    from export_solar import TEMPLATE

    components = tuple(parts())
    export_id = sha256(TITLE.encode()).hexdigest()[:16]
    binary = mechanical_builder()(TEMPLATE).build_assemblies(TITLE, components, export_id)
    assert verify(binary, components, export_id) == len(components)
    inspect(binary)
    out.mkdir(parents=True, exist_ok=True)
    pack = {"MacBuild": None, "WindowsBuild": None, "IOS_Build": None, "CodeAssembly": None,
            "AndroidBuild": b64encode(binary).decode("ascii")}
    (out / PACK_NAME).write_text(json.dumps(pack, separators=(",", ":")), encoding="utf-8")
    manifest = {c.id: root_name(export_id, c.id) for c in components}
    print(json.dumps({"part_ids": manifest, "carriage_centers": CENTERS, "spring_force": PORT_FORCE,
                      "seam_clearance": SEAM_CLEARANCE}, ensure_ascii=False))


def inspect(binary):
    from collections import Counter
    import UnityPy

    objects = {o.path_id: o for o in UnityPy.load(binary).objects}
    box_count = Counter()
    port_count = 0
    for obj in objects.values():
        if obj.type.name == "BoxCollider2D":
            fields = obj.read_typetree()
            actor = objects[fields["m_GameObject"]["m_PathID"]].read_typetree()
            role = int(actor["m_Layer"])
            peer = 1 << (role ^ 1)
            assert role in (20, 21, 22, 23, 24, 25) and not fields["m_IsTrigger"]
            assert fields["m_IncludeLayers"]["m_Bits"] == peer
            assert fields["m_ExcludeLayers"]["m_Bits"] == ((1 << 32) - 1) ^ peer
            box_count[role] += 1
        if obj.type.name == "MonoBehaviour":
            fields = obj.read_typetree()
            source = objects[fields["m_Script"]["m_PathID"]].read_typetree()
            if source["m_ClassName"] == "DockingPortModule":
                assert fields["dockDistance"] < 0 and math.isclose(fields["pullForce"], PORT_FORCE)
                port_count += 1
    expected = {20: 2, 21: 2 * SEGMENT_COUNT, 22: 4 * SEGMENT_COUNT, 23: 2 * SEGMENT_COUNT,
                24: 2 * SEGMENT_COUNT, 25: 2 * SEGMENT_COUNT}
    assert box_count == expected and port_count == 4 * SEGMENT_COUNT, (box_count, port_count)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--exporter", type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    sys.path.insert(0, str(args.exporter.resolve()))
    export(args.output)
