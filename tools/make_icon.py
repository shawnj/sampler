#!/usr/bin/env python3
"""Render assets/icon/icon.svg into the 1024px PNG used by the build and a
macOS .icns. Requires: pip install cairosvg icnsutil"""
import io, pathlib, cairosvg, icnsutil

ICON_DIR = pathlib.Path(__file__).resolve().parent.parent / "assets" / "icon"
svg = (ICON_DIR / "icon.svg").read_bytes()

def png(size):
    return cairosvg.svg2png(bytestring=svg, output_width=size, output_height=size)

(ICON_DIR / "icon-1024.png").write_bytes(png(1024))

# icns type -> pixel size (1x and @2x entries)
entries = {"icp4": 16, "ic11": 32, "icp5": 32, "ic12": 64, "ic07": 128,
           "ic13": 256, "ic08": 256, "ic14": 512, "ic09": 512, "ic10": 1024}
icns = icnsutil.IcnsFile()
for key, size in entries.items():
    icns.add_media(key, data=png(size))
icns.write(str(ICON_DIR / "Sampler.icns"))
print("wrote", ICON_DIR / "icon-1024.png", "and", ICON_DIR / "Sampler.icns")
