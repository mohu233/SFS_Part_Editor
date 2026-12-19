"""Verify the two shipping qmake targets independently of the legacy WebView sources."""
import argparse
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]
WEB = re.compile(r'(?i)(?:\.(?:css|html?|m?js|qml)\b|webview2|webengine|editor_resources\.qrc|qrc_editor_resources\b|QJSEngine|Qt6Qml\b)')


def verify_text(path):
    text = path.read_text(encoding="utf-8", errors="replace")
    match = WEB.search(text)
    if match:
        raise ValueError(f"Browser dependency in {path}: {match[0]}")
    return text


def check_project():
    seen = set()
    todo = [ROOT / "untitled5.pro", ROOT / "native-editor.pro"]
    while todo:
        path = todo.pop()
        if path in seen:
            continue
        seen.add(path)
        text = verify_text(path)
        for name in re.findall(r'(?m)^\s*include\(([^)]+)\)', text):
            todo.append(path.parent / name)
    for required in ("native-app.pri", "native-editor.pri", "native-blueprint.pri", "modadvanced.pri"):
        if ROOT / required not in seen:
            raise ValueError(f"Missing native module {required}")


def check_assets():
    aliases = {}
    for item in ET.parse(ROOT / "editor_artwork.qrc").iterfind(".//file"):
        alias = item.attrib["alias"]
        source = (ROOT / item.text).resolve()
        if not source.is_relative_to(ROOT) or not source.is_file() or alias in aliases:
            raise ValueError(f"Missing, external or duplicate resource: {alias}")
        for name in (Path(alias), source):
            if name.suffix.lower() not in (".png", ".ico", ".json"):
                raise ValueError(f"Unexpected non-artwork resource: {name}")
        aliases[alias] = source
    catalog = json.loads(aliases["catalog.json"].read_text(encoding="utf-8"))
    textures = {unquote(image["url"]) for group in catalog.values() if isinstance(group, list)
                for item in group for image in item.get("images", [])}
    if textures != {name for name in aliases if name.startswith("game/")}:
        raise ValueError("Textures do not match catalog.json")
    for name in ("blueprint-connections", "blueprint-interstages", "blueprint-parts", "blueprint-skins"):
        json.loads(aliases[name + ".json"].read_text(encoding="utf-8"))
    for style in ("valiant", "frontier", "vacuum"):
        if f"assets/engine-flames/{style}.png" not in aliases:
            raise ValueError(f"Missing engine flame {style}")
    return len(aliases)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("makefiles", nargs="*", type=Path, help="Generated Makefile.Debug or Makefile.Release")
    args = parser.parse_args()
    check_project()
    count = check_assets()
    for path in args.makefiles:
        text = verify_text(path)
        if not all(unit in text for unit in ("nativepartmain.cpp", "nativeblueprinteditor.cpp",
                                             "nativepack.cpp", "modadvanced.cpp", "editor_artwork.qrc")):
            raise ValueError(f"Not a native application Makefile: {path}")
    print(f"Checked both native targets, {count} artwork/data resources, {len(args.makefiles)} Makefiles. "
          "No browser resources or runtime found.")


if __name__ == "__main__":
    main()
