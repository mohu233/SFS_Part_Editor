"""Regenerate the small effect donors from a verified Android 1.7 APK and the SFS Toolkit.

    python build_donors.py --apk path/to/stock-base.apk --workspace path/to/航天模拟器mod
"""

import argparse
from hashlib import sha256
from pathlib import Path
import sys
from zipfile import ZipFile

DATA = Path(__file__).resolve().parent
EXPORTER = DATA.parent
sys.path.insert(0, str(EXPORTER))

from engine_assets import append_serialized, remap_links
from sfs_bundle import AndroidPack, pointer, reference

# Serialized APK object IDs for each official engine.
DONORS = {
    "frontier-p2": ("a09f7674d1b6b604bbbff32d63e4a9a7", 9, 18, 13, 39, {1: 44, 3: 49}),
    "valiant": ("780e655a49c684b89b20ead32a99a510", 2, 13, 18, 38, {3: 35}),
}
RCS_PATH = Path("upstream/Spaceflight-Simulator--ModdingToolkit/Modding Toolkit/"
                "Assets/Textures/Effects/RCS_Exhaust.png")
RCS_SHA256 = "58ec46227c07c826cd341c59f7300cdb4e5a341f206b32593c31d22c9705f96f"


def extract_donor(apk, stock, name, donor):
    file_name, root_id, transform_id, plume_id, effects_id, excluded = donor
    builder = AndroidPack(EXPORTER / "template.pack")
    title = "Frontier P2" if name == "frontier-p2" else "Valiant"
    owner, transform = builder.game_object(title + " stock effect")
    engine_tree = builder.templates["EngineModule"].serialized_type.node
    curve = next(node for kind in builder.serial.types if kind.node
                 for node in kind.node.traverse() if node.m_Type == "AnimationCurve")
    trees = stock.effect_trees(engine_tree, curve)
    script_trees = {1190: trees[70], 1494: trees[46], 674: trees[50], 1948: trees[51]}

    with ZipFile(apk) as archive:
        files = {}
        assets = {(file_name, root_id): owner, (file_name, transform_id): transform}

        def source_file(name):
            if name not in files:
                files[name] = stock.serialized(archive, name)
            return files[name]

        def read(source):
            tree = None
            if source.type.name == "MonoBehaviour":
                script = source.read_typetree(check_read=False)["m_Script"]["m_PathID"]
                tree = script_trees[script]
            return stock.read_native(source, tree), tree

        def copy_node(name, path):
            key = (name, path)
            if key in assets:
                return assets[key]
            identifier = assets[key] = builder.reserve()
            file = source_file(name)
            source = file.objects[path]
            fields, tree = read(source)
            if name == file_name:
                if path == plume_id:
                    fields["m_Father"] = pointer(transform_id)
                elif path in excluded:
                    # The donor's model-layer helper and smoke trail are not part of the engine flame.
                    exclude = excluded[path]
                    fields["m_Component"] = [
                        item for item in fields["m_Component"] if item["component"]["m_PathID"] != exclude
                    ]
            fields = remap_links(fields, lambda f, p: copy_node(file.externals[f - 1].path if f else name, p))
            append_serialized(builder, identifier, source, fields, stock.clone_tree(tree or source._get_typetree_node()))
            return identifier

        plume = copy_node(file_name, plume_id)
        donor_file = source_file(file_name)
        effects = donor_file.objects[effects_id]
        fields, tree = read(effects)
        fields.update(engineThrottle=reference(0), nozzleGlow=reference(0), nozzleGlows=[])
        fields = remap_links(fields, lambda f, p: copy_node(donor_file.externals[f - 1].path if f else file_name, p))
        driver = builder.reserve()
        append_serialized(builder, driver, effects, fields, tree)
        builder.update(transform, m_Children=[pointer(plume)])
        builder.attach(owner, driver)

    builder.assets.append((name + ".prefab", owner))
    return builder.android_payload(name.replace("-", "_") + "_stock_effect")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apk", required=True, type=Path)
    parser.add_argument("--workspace", required=True, type=Path)
    parser.add_argument("--out-dir", default=DATA, type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.workspace / "Mods-src/YF215"))
    import stock_flame as stock

    if stock.apk_hash(args.apk) != stock.APK_SHA256:
        raise ValueError("Unexpected SFS Android APK. Use the verified 1.7.00.0 build 1129.")
    rcs = (args.workspace / RCS_PATH).read_bytes()
    if sha256(rcs).hexdigest() != RCS_SHA256:
        raise ValueError("The Toolkit RCS plume differs from the verified texture.")

    args.out_dir.mkdir(parents=True, exist_ok=True)
    for name, spec in DONORS.items():
        donor = extract_donor(args.apk, stock, name, spec)
        (args.out_dir / (name + ".bundle")).write_bytes(donor)
    (args.out_dir / "rcs-plume.png").write_bytes(rcs)


if __name__ == "__main__":
    main()
