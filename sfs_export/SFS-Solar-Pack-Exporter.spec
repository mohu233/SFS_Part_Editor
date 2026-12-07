# -*- mode: python ; coding: utf-8 -*-
"""Reproducible one-file pack helper. Run PyInstaller with this spec on Windows."""

from importlib.metadata import PackageNotFoundError, distribution
import os
from pathlib import Path
import sys

from PyInstaller.utils.hooks import collect_data_files


source = Path(SPECPATH)
dependencies = os.environ.get("SFS_SOLAR_PYTHON_DEPS")
if dependencies:
    sys.path.insert(0, dependencies)

data_files = [(str(source / "template.pack"), ".")]
data_files.extend((str(source / "native_assets" / name), "native_assets")
                  for name in ("frontier-p2.bundle", "valiant.bundle", "rcs-plume.png"))
data_files.extend(collect_data_files("UnityPy"))
data_files.extend(collect_data_files("archspec", includes=["json/cpu/*.json"]))
fmod_dir = "fmod_toolkit/libfmod/Windows/x64"
fmod_dll = distribution("fmod-toolkit").locate_file(fmod_dir + "/fmod.dll")
for package in ("UnityPy", "Pillow", "lz4", "brotli", "texture2ddecoder", "etcpak",
                "astc-encoder-py", "fmod-toolkit", "pyfmodex", "fsspec", "attrs",
                "tpk-ar", "typing-extensions", "archspec"):
    try:
        installed = distribution(package)
    except PackageNotFoundError:
        continue
    for dist_file in installed.files or ():
        if ".dist-info" in dist_file.as_posix() and "license" in dist_file.name.casefold():
            data_files.append((str(installed.locate_file(dist_file)), f"licenses/{package}"))

analysis = Analysis(
    [str(source / "export_solar.py")],
    pathex=[dependencies] if dependencies else [],
    binaries=[(str(fmod_dll), fmod_dir)],
    datas=data_files,
    excludes=["IPython", "cv2", "llvmlite", "matplotlib", "numba", "pandas", "pyarrow", "pygame",
              "PyQt5", "PyQt6", "PySide6", "pytest", "scipy", "tkinter", "torch", "torchvision"],
)
application = PYZ(analysis.pure)
executable = EXE(
    application, analysis.scripts, analysis.binaries, analysis.datas, [],
    name="SFS-Solar-Pack-Exporter",
    console=True,
    upx=False,
)

