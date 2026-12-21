#!/usr/bin/env python3
"""Rebuild the OFL-licensed desktop fallback from Noto Sans SC with fonttools 4.69.1."""
import argparse
import hashlib
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

CLIENT = Path(__file__).resolve().parents[1] / "clients/desktop/fastota"
SOURCE_SHA256 = "a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da"
FAMILY = "FastOTA Interface"


def build(source):
    if hashlib.sha256(source.read_bytes()).hexdigest() != SOURCE_SHA256:
        raise ValueError("Use the pinned Noto Sans SC upstream file in the desktop font notes")
    # Include all user-visible punctuation and ideographs from the client.
    glyphs = set(range(32, 127))
    for path in CLIENT.glob("*.py"):
        glyphs.update(ord(c) for c in path.read_text(encoding="utf-8") if ord(c) > 127)
    font = TTFont(source, recalcTimestamp=False)
    missing = glyphs.difference(font.getBestCmap())
    if missing:
        raise ValueError(f"Missing characters: {sorted(missing)}")
    options = subset.Options()
    options.name_IDs = [0, 1, 2, 3, 4, 5, 6, 8, 9, 11, 13, 14, 16, 17]
    options.name_languages = ["*"]
    subsetter = subset.Subsetter(options=options)
    subsetter.populate(unicodes=glyphs)
    subsetter.subset(font)
    folder = CLIENT / "fonts"
    folder.mkdir(exist_ok=True)
    for weight, style in ((400, "Regular"), (700, "Bold")):
        face = instantiateVariableFont(font, {"wght": weight}, inplace=False)
        psname = f"FastOTAInterface-{style}"
        names = face["name"]
        names.names = [n for n in names.names if n.nameID not in (1, 2, 3, 4, 6, 16, 17, 25)]
        for key, value in {1: FAMILY, 2: style, 3: f"1.000;FastOTA;{psname}",
                           4: f"{FAMILY} {style}", 6: psname, 16: FAMILY, 17: style}.items():
            names.setName(value, key, 3, 1, 0x409)
        face["head"].macStyle = (face["head"].macStyle & ~1) | int(weight == 700)
        os2 = face["OS/2"]
        os2.fsSelection = (os2.fsSelection & ~0x60) | (0x20 if weight == 700 else 0x40)
        os2.usWeightClass = weight
        output = folder / f"{psname}.ttf"
        face.save(output)
        check = TTFont(output)
        if check["name"].getDebugName(1) != FAMILY or glyphs.difference(check.getBestCmap()):
            raise ValueError(f"Failed to verify {output}")
        print(output.name, len(glyphs), "characters", output.stat().st_size, "bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    build(parser.parse_args().source)
