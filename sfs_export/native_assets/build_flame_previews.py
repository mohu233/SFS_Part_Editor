"""Render deterministic editor thumbnails from stock flame alpha, colors and mesh geometry.

The game uses a live environmental shader. This produces a still preview in the
nozzle's straight pose, centered along the top edge of a transparent image.
"""

import argparse
from math import exp, sqrt
from pathlib import Path
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter
from UnityPy.helpers.MeshHelper import MeshHandler


EXPORTER = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(EXPORTER))
from engine_assets import PLUME_STYLES, VACUUM_STYLE, engine_donor

SIZE = (96, 256)


def interpolate(a, b, amount):
    return tuple(left * (1 - amount) + right * amount for left, right in zip(a, b))


def palette(material):
    colors = dict(material["m_SavedProperties"]["m_Colors"])
    return {name: tuple(colors[name][channel] for channel in "rgb")
            for name in ("_CoreColor", "_FlameColor", "_OuterColor", "_TailColor")}


def mesh_for(objects, renderer):
    node = objects[renderer["m_GameObject"]["m_PathID"]].read_typetree()
    members = (objects[item["component"]["m_PathID"]] for item in node["m_Component"])
    mesh_filter = next(member for member in members if member.type.name == "MeshFilter")
    mesh = objects[mesh_filter.read_typetree()["m_Mesh"]["m_PathID"]]
    helper = MeshHandler(mesh.parse_as_object(), mesh.version)
    helper.process()
    return helper


def diamond_mask(objects, records, size, scale):
    result = Image.new("L", size)
    drawing = ImageDraw.Draw(result)
    for record in records:
        if not record["machDiamondsMesh"]:
            continue
        renderer = objects[record["meshRenderer"]["m_PathID"]].read_typetree()
        model = mesh_for(objects, renderer)
        vertices = [((.5 + x * scale) * size[0], -y * size[1]) for x, y, _ in model.m_Vertices]
        for submesh in model.get_triangles():
            for triangle in submesh:
                drawing.polygon([vertices[i] for i in triangle], fill=255)
    return result.filter(ImageFilter.GaussianBlur(1.8))


def preview(style):
    objects, _, _, effect, _ = engine_donor(style)
    fields = lambda path: objects[path].read_typetree()
    driver = fields(effect)
    flame = fields(driver["flameMeshes"][0]["m_PathID"])
    records = flame["meshRenderers"]
    renderer = fields(records[0]["meshRenderer"]["m_PathID"])
    material = fields(renderer["m_Materials"][0]["m_PathID"])
    properties = material["m_SavedProperties"]
    tex_env = dict(properties["m_TexEnvs"])
    def texture(name):
        return objects[tex_env[name]["m_Texture"]["m_PathID"]].parse_as_object().image

    settings = dict(properties["m_Floats"])
    colors = palette(material)
    alpha = texture("_FlameMask").getchannel("A").resize(SIZE, Image.Resampling.BICUBIC)
    noise = texture("_NoiseTex").convert("L").resize(SIZE, Image.Resampling.BILINEAR)
    diamonds = diamond_mask(objects, records, SIZE, settings["diamondsScale"])
    diamonds = ImageChops.multiply(diamonds, alpha)
    width, height = SIZE
    result = Image.new("RGBA", SIZE)
    pixels = result.load()
    for y in range(height):
        stage = y / (height - 1)
        for x in range(width):
            mask = alpha.getpixel((x, y)) / 255
            if not mask:
                continue
            radial = abs(2 * (x + .5) / width - 1)
            inner = interpolate(colors["_OuterColor"], colors["_FlameColor"], 1 - radial)
            tone = interpolate(inner, colors["_TailColor"], stage * stage * .65)
            core_size = settings["_CoreWidth"] * .48
            core_falloff = exp(-(radial / core_size) ** 2)
            heat = .86 * core_falloff * exp(-stage * (2.6 + (1 - settings["_CoreLength"])))
            diamonds_value = diamonds.getpixel((x, y)) / 255 * (1 - stage) * .57
            rgb = interpolate(tone, colors["_CoreColor"], min(1., heat + diamonds_value))
            turbulence = settings["_Turbulence"] * .25
            density = mask * (.85 + turbulence * (noise.getpixel((x, y)) / 255 - .5)) * (1 - .24 * stage)
            pixels[x, y] = (*[round(max(0.,min(1.,value)) * 255) for value in rgb], round(density * 255))
    return vacuum_preview(result) if style == VACUUM_STYLE else result


def vacuum_preview(flame):
    """Shape the static editor preview like the game plume in thin atmosphere."""
    width, height = flame.size
    result = Image.new("RGBA", (width, height))
    for y in range(height):
        progress = y / (height - 1)
        envelope = 0.28 + 0.78 * sqrt(progress)
        row_width = min(width, round(width * envelope))
        row = flame.crop((0, y, width, y + 1)).resize((row_width, 1), Image.Resampling.BICUBIC)
        result.paste(row, ((width - row_width) // 2, y))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, default=EXPORTER.parent / "editor/assets/engine-flames")
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    for style in PLUME_STYLES:
        preview(style).save(args.out_dir / (style + ".png"), optimize=True)


if __name__ == "__main__":
    main()
