#!/usr/bin/env python3
"""Rewrites app/lang/en.txt from the texts the app marks with tr("...") or
NEEDS_TRANS("...") in app/*.cpp and app/*.h.

English maps every text to itself; a translation copies the file and changes only
the right-hand sides. \\xNN escapes in the code are written as the UTF-8 characters
they spell, since JUCE reads language files as plain UTF-8. The app test
LanguageTests.cpp fails while the file and the code disagree."""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATTERN = re.compile(r'\b(?:tr|NEEDS_TRANS)\("((?:[^"\\]|\\.)*)"\)')


def decode(text):
    """Turns runs of \\xNN (UTF-8 bytes) into characters; other escapes stay."""
    return re.sub(r'(?:\\x[0-9a-fA-F]{2})+',
                  lambda m: bytes.fromhex(m.group(0).replace('\\x', '')).decode('utf-8'), text)


def texts():
    found = set()
    for f in sorted((ROOT / "app").glob("*.[ch]*")):
        found.update(decode(t) for t in PATTERN.findall(f.read_text(encoding="utf-8")))
    return sorted(found)


def main():
    lines = ["language: English", "countries: gb us", ""]
    lines += [f'"{t}" = "{t}"' for t in texts()]
    (ROOT / "app" / "lang" / "en.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
