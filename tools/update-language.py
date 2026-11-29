#!/usr/bin/env python3
"""Rewrites app/lang/en.txt from the texts the app marks with tr("...") or
NEEDS_TRANS("...") in app/*.cpp and app/*.h, and the msg("...") texts of core/
and io/ (src and include, see core/include/bigtop/Text.h), and keeps app/lang/de.txt in step.

English maps every text to itself; a translation copies the file and changes only
the right-hand sides. \\xNN escapes in the code are written as the UTF-8 characters
they spell, since JUCE reads language files as plain UTF-8. The app test
LanguageTests.cpp fails while the file and the code disagree."""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
PATTERN = re.compile(r'\b(?:tr|NEEDS_TRANS)\("((?:[^"\\]|\\.)*)"\)')
MSG = re.compile(r'\bmsg\("((?:[^"\\]|\\.)*)"')


def decode(text):
    """Turns runs of \\xNN (UTF-8 bytes) into characters; other escapes stay."""
    return re.sub(r'(?:\\x[0-9a-fA-F]{2})+',
                  lambda m: bytes.fromhex(m.group(0).replace('\\x', '')).decode('utf-8'), text)


def texts():
    found = set()
    for f in sorted((ROOT / "app").glob("*.[ch]*")):
        found.update(decode(t) for t in PATTERN.findall(f.read_text(encoding="utf-8")))
    for d in ("core/src", "core/include", "io/src", "io/include"):
        for f in sorted((ROOT / d).rglob("*.[ch]*")):
            found.update(decode(t) for t in MSG.findall(f.read_text(encoding="utf-8")))
    return sorted(found)


ENTRY = re.compile(r'^"((?:[^"\\]|\\.)*)" = "((?:[^"\\]|\\.)*)"$')


def sync_translation(name, header, keys):
    """Keeps a translation in step with the English texts: known entries stay, a new text is
    added as an '# untranslated' comment (the app test fails until someone translates it),
    and entries for texts the code no longer has are dropped."""
    path = ROOT / "app" / "lang" / name
    known = {}
    if path.exists():
        for line in path.read_text(encoding="utf-8").splitlines():
            m = ENTRY.match(line)
            if m:
                known[m.group(1)] = m.group(2)
    lines = list(header) + [""]
    for t in keys:
        lines.append(f'"{t}" = "{known[t]}"' if t in known else f'# untranslated: "{t}" = "{t}"')
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main():
    keys = texts()
    lines = ["language: English", "countries: gb us", ""]
    lines += [f'"{t}" = "{t}"' for t in keys]
    (ROOT / "app" / "lang" / "en.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    sync_translation("de.txt", ["language: Deutsch", "countries: de at ch"], keys)


if __name__ == "__main__":
    main()
