from io import BytesIO
from pathlib import Path
from struct import pack
import argparse

from PIL import Image, ImageDraw, ImageFont

SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
NAVY = "#0B2134"
CYAN = "#85E4F5"
PALE = "#E5FAFF"


def curve(start, control1, control2, end):
    points = []
    for step in range(1, 13):
        t = step / 12
        u = 1 - t
        weights = (u**3, 3 * u**2 * t, 3 * u * t**2, t**3)
        points.append(tuple(
            sum(weight * point[axis] for weight, point in zip(weights, (start, control1, control2, end)))
            for axis in (0, 1)
        ))
    return points


def arc(points, control1, control2, end):
    return points + curve(points[-1], control1, control2, end)


def rocket_paths():
    body = [(0.50, 0.175)]
    body = arc(body, (0.548, 0.212), (0.660, 0.336), (0.660, 0.452))
    body += [(0.660, 0.575), (0.751, 0.686), (0.751, 0.748), (0.601, 0.707),
             (0.573, 0.672), (0.427, 0.672), (0.399, 0.707), (0.249, 0.748),
             (0.249, 0.686), (0.340, 0.575), (0.340, 0.452)]
    body = arc(body, (0.340, 0.336), (0.452, 0.212), (0.50, 0.175))
    flame = [(0.424, 0.718), (0.576, 0.718), (0.548, 0.795), (0.50, 0.862), (0.452, 0.795)]
    return body, flame


def rocket(drawing, units, size, center=(0.5, 0.5), factor=1, ink=CYAN, window=NAVY, flame="#48BEE8"):
    cx, cy = center

    def transform(points):
        return [((cx + (x - 0.5) * factor) * units, (cy + (y - 0.5) * factor) * units)
                for x, y in points]

    body, exhaust = rocket_paths()
    drawing.polygon(transform(body), fill=ink)
    drawing.polygon(transform(exhaust), fill=flame)
    hole = 0.069 if size >= 24 else 0.082
    drawing.ellipse(transform(((0.5 - hole, 0.409 - hole), (0.5 + hole, 0.409 + hole))), fill=window)
    if size >= 48:
        drawing.line(transform(((0.391, 0.513), (0.391, 0.563))), fill=window,
                     width=max(1, round(0.017 * factor * units)))


def fill_gradient(image, mask, top, bottom):
    rgb = Image.new("RGB", (1, image.height))
    for y in range(image.height):
        t = y / (image.height - 1)
        rgb.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)))
    image.paste(rgb.resize(image.size), (0, 0), mask)


def editor_icon(image, size):
    n = image.width
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle((0.035*n, 0.035*n, 0.965*n, 0.965*n), radius=0.21*n, fill=NAVY)
    mask = Image.new("L", image.size)
    ImageDraw.Draw(mask).rounded_rectangle((0.077*n, 0.077*n, 0.923*n, 0.923*n), radius=0.17*n, fill=255)
    fill_gradient(image, mask, (44, 92, 122), (18, 42, 65))
    draw.rounded_rectangle((0.077*n, 0.077*n, 0.923*n, 0.923*n), radius=0.17*n, outline="#50849C",
                           width=max(1, round(0.018*n)))

    if size >= 20:
        for x, y, dx, dy in ((0.173, 0.238, 1, 1), (0.827, 0.238, -1, 1),
                             (0.173, 0.761, 1, -1), (0.827, 0.761, -1, -1)):
            points = [(n*x, n*(y + dy*0.102)), (n*x, n*y), (n*(x + dx*0.084), n*y)]
            draw.line(points, fill="#72AFCA", width=max(1, round(0.024*n)), joint="curve")
    rocket(draw, n, size, factor=0.99)


def document_icon(image, size):
    n = image.width
    draw = ImageDraw.Draw(image)

    sheet = [(0.242, 0.060), (0.608, 0.060), (0.872, 0.328), (0.872, 0.856)]
    sheet = arc(sheet, (0.872, 0.913), (0.833, 0.945), (0.783, 0.945))
    sheet += [(0.242, 0.945)]
    sheet = arc(sheet, (0.179, 0.945), (0.144, 0.912), (0.144, 0.853))
    sheet += [(0.144, 0.161)]
    sheet = arc(sheet, (0.144, 0.096), (0.179, 0.060), (0.242, 0.060))
    points = [(x*n, y*n) for x, y in sheet]
    draw.polygon(points, fill=NAVY)

    paper = [(0.240, 0.112), (0.589, 0.112), (0.816, 0.342), (0.816, 0.854)]
    paper = arc(paper, (0.816, 0.881), (0.803, 0.891), (0.780, 0.891))
    paper += [(0.242, 0.891)]
    paper = arc(paper, (0.214, 0.891), (0.200, 0.884), (0.200, 0.851))
    paper += [(0.200, 0.158)]
    paper = arc(paper, (0.200, 0.123), (0.219, 0.112), (0.240, 0.112))
    mask = Image.new("L", image.size)
    ImageDraw.Draw(mask).polygon([(x*n, y*n) for x, y in paper], fill=255)
    fill_gradient(image, mask, (231, 249, 252), (151, 209, 230))
    fold = [(0.589, 0.112), (0.589, 0.291)]
    fold = arc(fold, (0.589, 0.327), (0.608, 0.349), (0.647, 0.349))
    fold += [(0.816, 0.349), (0.816, 0.342)]
    draw.polygon([(x*n, y*n) for x, y in fold], fill="#52A7C9")

    rocket(draw, n, size, center=(0.502, 0.575), factor=0.765,
           ink="#183E63", window=PALE, flame="#287BA5")


def render(draw, size):
    image = Image.new("RGBA", (size * 4, size * 4))
    draw(image, size)
    image = image.resize((size, size), Image.Resampling.LANCZOS)
    # Remove nearly invisible ringing beyond the resampled outline.
    image.putalpha(image.getchannel("A").point(lambda coverage: 0 if coverage < 3 else coverage))
    return image


def bitmap_image(image):
    width, height = image.size
    flipped = image.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    pixels = flipped.tobytes("raw", "BGRA")
    mask_stride = (width + 31) // 32 * 4
    mask = bytearray(mask_stride * height)
    alpha = flipped.getchannel("A")
    for y in range(height):
        for x in range(width):
            if alpha.getpixel((x, y)) == 0:
                mask[y * mask_stride + x // 8] |= 0x80 >> (x % 8)
    header = pack("<IiiHHIIiiII", 40, width, height * 2, 1, 32, 0, len(pixels), 0, 0, 0, 0)
    return header + pixels + mask


def icon_file(frames):
    header = pack("<HHH", 0, 1, len(frames))
    offset = len(header) + 16 * len(frames)
    images = []
    for size, image in frames.items():
        if size <= 48:
            encoded = bitmap_image(image)
        else:
            png = BytesIO()
            image.save(png, format="PNG", optimize=True)
            encoded = png.getvalue()
        dim = size % 256
        header += pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(encoded), offset)
        images.append(encoded)
        offset += len(encoded)
    return header + b"".join(images)


def preview_sheet(sets, target):
    samples = ((16, 4), (24, 3), (32, 3), (48, 2), (64, 2), (128, 1), (256, 1))
    cell = 154
    large_cell = 300
    width = 120 + cell * (len(samples) - 1) + large_cell
    panel_height = 345
    result = Image.new("RGB", (width, 2 * panel_height), "white")
    label = ImageFont.load_default(size=15)
    draw = ImageDraw.Draw(result)
    for row, (title, background, foreground) in enumerate(
        (("Light", "#F2F5F8", "#142B40"), ("Dark", "#151E2C", "#DBEFF9"))
    ):
        y = row * panel_height
        draw.rectangle((0, y, result.width, y + panel_height), fill=background)
        draw.text((16, y + 17), title, font=label, fill=foreground)
        for item, name in enumerate(sets):
            draw.text((16, y + 56 + item * 127), name, font=label, fill=foreground)
        for col, (size, enlargement) in enumerate(samples):
            cx = 120 + col * cell + (large_cell if size == 256 else cell) // 2
            draw.text((cx - 15, y + 17), str(size), font=label, fill=foreground)
            for item, frames in enumerate(sets.values()):
                image = frames[size].resize((size * enlargement,) * 2, Image.Resampling.NEAREST)
                if size == 256:
                    image = image.resize((128, 128), Image.Resampling.LANCZOS)
                result.paste(image, (cx - image.width // 2, y + 44 + item * 136), image)
    result.save(target)


def main():
    parser = argparse.ArgumentParser(description="Generate both Windows icons used by SFS Part Editor.")
    parser.add_argument("--preview", type=Path, help="write a rendered comparison on light and dark backgrounds")
    options = parser.parse_args()
    directory = Path(__file__).resolve().parent
    sets = {
        "editor": {size: render(editor_icon, size) for size in SIZES},
        "project": {size: render(document_icon, size) for size in SIZES},
    }
    for name, frames in sets.items():
        path = directory / (name + ".ico")
        path.write_bytes(icon_file(frames))
    if options.preview:
        decoded = {}
        for name in sets:
            with Image.open(directory / (name + ".ico")) as icon:
                decoded[name] = {size: icon.ico.getimage((size, size)).convert("RGBA") for size in SIZES}
        preview_sheet(decoded, options.preview)


if __name__ == "__main__":
    main()
