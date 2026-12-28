#!/usr/bin/env python3
"""Writes src/core/unicode_tables.hpp and .cpp from the Unicode Character Database.

    python3 -I tools/unicode/make_tables.py <data folder> [<output folder>]

The output folder is src/core unless given. The output depends on the data alone, so running this
again on the same files changes nothing. The build never runs it: the tables are committed.

The data folder holds these files of Unicode 17.0.0, all in one folder. They come from
https://www.unicode.org/Public/17.0.0/ucd/ (the subfolder there is in brackets):

    BidiBrackets.txt
    DerivedBidiClass.txt           [extracted]
    DerivedCoreProperties.txt
    DerivedEastAsianWidth.txt      [extracted]
    DerivedGeneralCategory.txt     [extracted]
    DerivedLineBreak.txt           [extracted]
    GraphemeBreakProperty.txt      [auxiliary]
    IndicPositionalCategory.txt
    IndicSyllabicCategory.txt
    emoji-data.txt                 [emoji]

For another version of Unicode: change VERSION, read what changed in UAX #9, #14 and #29 (the rules
are code, in src/core/bidi.cpp, line_break.cpp and graphemes.cpp), and give tests/CMakeLists.txt the
hashes of that version's test files. The data's licence is third_party/unicode/LICENSE.txt.
"""
import pathlib
import re
import sys

VERSION = "17.0.0"
SIZE = 0x110000

BIDI_CLASSES = ["L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON",
                "LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"]
FIRST_BRACKET = 32

# AI, SG and XX become AL, CJ becomes NS, and the marks of SA become CM (rule LB1).
LINE_CLASSES = ["AL", "AK", "AP", "AS", "B2", "BA", "BB", "BK", "CB", "CL", "CM", "CP", "CR", "EB",
                "EM", "EX", "GL", "H2", "H3", "HH", "HL", "HY", "ID", "IN", "IS", "JL", "JT", "JV",
                "LF", "NL", "NS", "NU", "OP", "PO", "PR", "QU", "RI", "SA", "SP", "SY", "VF", "VI",
                "WJ", "ZW", "ZWJ"]
LINE_FLAGS = [
    ("kEastAsian", "East_Asian_Width is Fullwidth, Wide or Halfwidth"),
    ("kInitialQuote", "class QU and General_Category Pi"),
    ("kFinalQuote", "class QU and General_Category Pf"),
    ("kDottedCircle", "U+25CC"),
    ("kFutureEmoji", "Extended_Pictographic and unassigned"),
    ("kNeverStarts", "class SA: a sign that belongs to the letter before it"),
    ("kNeverEnds", "class SA: a sign that belongs to the letter after it"),
]
FLAG = {name: 1 << i for i, (name, _) in enumerate(LINE_FLAGS)}

GRAPHEME_CLASSES = ["Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend",
                    "SpacingMark", "L", "V", "T", "LV", "LVT", "Extended_Pictographic"]
CONJUNCT_CLASSES = ["None", "Consonant", "Extend", "Linker"]

# After a syllable of South-East Asian text (class SA), never alone at the start of a line.
FOLLOWING_SYLLABICS = {"Vowel_Dependent", "Vowel", "Tone_Mark", "Tone_Letter", "Consonant_Final",
                       "Consonant_Medial", "Consonant_Subjoined"}
# The abbreviation signs of Thai and Lao, which no property tells from letters.
ABBREVIATION_SIGNS = {0x0E2F, 0x0EAF}


def read(folder, name):
    """The data lines of a file, as (first, last, fields)."""
    text = (folder / name).read_text(encoding="utf-8")
    head = text[:2000]
    if name == "emoji-data.txt":
        ok = f"\n# Version: {VERSION.removesuffix('.0')}\n" in head
    else:
        ok = head.startswith(f"# {name.removesuffix('.txt')}-{VERSION}.txt")
    if not ok:
        sys.exit(f"{name}: not the file of Unicode {VERSION}")
    rows = []
    for line in text.splitlines():
        line = line.split("#")[0].strip()
        if not line:
            continue
        fields = [f.strip() for f in line.split(";")]
        first, _, last = fields[0].partition("..")
        rows.append((int(first, 16), int(last or first, 16), fields[1:]))
    if not rows:
        sys.exit(f"{name}: no data")
    return text, rows


def fill(values, first, last, value):
    values[first:last + 1] = [value] * (last + 1 - first)


# The files name the defaults of unassigned code points in full, and everything else in short.
SHORT_NAMES = {"Left_To_Right": "L", "Right_To_Left": "R", "Arabic_Letter": "AL", "European_Terminator": "ET",
               "Unknown": "XX", "Prefix_Numeric": "PR", "Ideographic": "ID", "Neutral": "N", "Wide": "W",
               "Unassigned": "Cn"}


def property_of(folder, name):
    """One value per code point."""
    text, rows = read(folder, name)
    values = [None] * SIZE
    # Each @missing line refines those before it.
    for first, last, value in re.findall(r"^# @missing: (\w+)\.\.(\w+); (\w+)$", text, re.M):
        fill(values, int(first, 16), int(last, 16), SHORT_NAMES.get(value, value))
    for first, last, fields in rows:
        fill(values, first, last, fields[0])
    if None in values:
        sys.exit(f"{name}: no default")
    return values


def bidi_table(folder):
    values = [BIDI_CLASSES.index(c) for c in property_of(folder, "DerivedBidiClass.txt")]
    # A bracket is its pair's number: FIRST_BRACKET + 2 * pair, plus 1 for the closing one.
    # U+2329 and U+232A are canonically equivalent to U+3008 and U+3009, so they are one pair.
    same = {0x2329: 0x3008, 0x232A: 0x3009}
    pairs = {}
    brackets = {first: (int(fields[0], 16), fields[1])
                for first, _, fields in read(folder, "BidiBrackets.txt")[1]}
    for cp, (other, kind) in sorted(brackets.items()):
        opening = cp if kind == "o" else other
        opening = same.get(opening, opening)
        pair = pairs.setdefault(opening, len(pairs))
        if BIDI_CLASSES[values[cp]] != "ON":
            sys.exit(f"bracket U+{cp:04X} is not ON")
        values[cp] = FIRST_BRACKET + 2 * pair + (kind == "c")
    if max(values) > 255:
        sys.exit("too many bracket pairs for a byte")
    return values


def line_table(folder):
    classes = property_of(folder, "DerivedLineBreak.txt")
    category = property_of(folder, "DerivedGeneralCategory.txt")
    width = property_of(folder, "DerivedEastAsianWidth.txt")
    syllabic = property_of(folder, "IndicSyllabicCategory.txt")
    position = property_of(folder, "IndicPositionalCategory.txt")
    pictographic = emoji_property(folder, "Extended_Pictographic")
    entries, values = {}, []
    for cp in range(SIZE):
        cls, flags = classes[cp], 0
        if cls == "SA":
            if category[cp] in ("Mn", "Mc"):
                cls = "CM"
                if syllabic[cp] == "Invisible_Stacker":
                    flags |= FLAG["kNeverEnds"]
            elif position[cp] == "Visual_Order_Left":
                flags |= FLAG["kNeverEnds"]
            elif syllabic[cp] in FOLLOWING_SYLLABICS or category[cp] == "Lm" or cp in ABBREVIATION_SIGNS:
                flags |= FLAG["kNeverStarts"]
        cls = {"AI": "AL", "SG": "AL", "XX": "AL", "CJ": "NS"}.get(cls, cls)
        if cls == "QU" and category[cp] == "Pi":
            flags |= FLAG["kInitialQuote"]
        if cls == "QU" and category[cp] == "Pf":
            flags |= FLAG["kFinalQuote"]
        if width[cp] in ("F", "W", "H"):
            flags |= FLAG["kEastAsian"]
        if cp == 0x25CC:
            flags |= FLAG["kDottedCircle"]
        if category[cp] == "Cn" and pictographic[cp]:
            flags |= FLAG["kFutureEmoji"]
        values.append(entries.setdefault((LINE_CLASSES.index(cls), flags), len(entries)))
    if len(entries) > 256:
        sys.exit("too many kinds of line-breaking characters for a byte")
    return values, list(entries)


def emoji_property(folder, name):
    values = [False] * SIZE
    for first, last, fields in read(folder, "emoji-data.txt")[1]:
        if fields[0] == name:
            fill(values, first, last, True)
    return values


def character_table(folder):
    grapheme = property_of(folder, "GraphemeBreakProperty.txt")
    conjunct = ["None"] * SIZE
    for first, last, fields in read(folder, "DerivedCoreProperties.txt")[1]:
        if fields[0] == "InCB":
            fill(conjunct, first, last, fields[1])
    pictographic = emoji_property(folder, "Extended_Pictographic")
    emoji = emoji_property(folder, "Emoji")
    presentation = emoji_property(folder, "Emoji_Presentation")
    values = []
    for cp in range(SIZE):
        cls = grapheme[cp]
        if pictographic[cp]:
            if cls != "Other":
                sys.exit(f"U+{cp:04X} is pictographic and {cls}")
            cls = "Extended_Pictographic"
        kind = 2 if presentation[cp] else 1 if emoji[cp] else 0
        values.append(GRAPHEME_CLASSES.index(cls) | CONJUNCT_CLASSES.index(conjunct[cp]) << 4 | kind << 6)
    return values


def stages(values):
    """The smallest (low, middle, top, groups, blocks): blocks of 1 << low bytes, and groups of
    1 << middle block numbers. The top index gives a code point's group."""
    values, best = bytes(values), None
    for low in range(3, 8):
        blocks, numbers = {}, []
        for start in range(0, SIZE, 1 << low):
            numbers.append(blocks.setdefault(values[start:start + (1 << low)], len(blocks)))
        for middle in range(3, 9):
            groups, top = {}, []
            for start in range(0, len(numbers), 1 << middle):
                top.append(groups.setdefault(tuple(numbers[start:start + (1 << middle)]), len(groups)))
            size = len(top) + 2 * (len(groups) << middle) + (len(blocks) << low)
            if len(groups) <= 256 and len(blocks) <= 65536 and (best is None or size < best[0]):
                best = (size, low, middle, top, [n for g in groups for n in g], list(b"".join(blocks)))
    return best


def array(name, numbers, kind="std::uint8_t"):
    lines, line = [], "   "
    for number in numbers:
        item = f" {number},"
        if len(line) + len(item) > 110:
            lines.append(line)
            line = "   "
        line += item
    lines.append(line)
    return f"extern const {kind} {name}[{len(numbers)}] = {{\n" + "\n".join(lines) + "\n};\n"


def enum(name, members):
    lines, line = [], "   "
    for member in members:
        item = f" {member},"
        if len(line) + len(item) > 100:
            lines.append(line)
            line = "   "
        line += item
    lines.append(line)
    return f"enum class {name} : std::uint8_t {{\n" + "\n".join(lines) + "\n};\n"


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    folder = pathlib.Path(sys.argv[1])
    out = pathlib.Path(sys.argv[2]) if len(sys.argv) == 3 else pathlib.Path(__file__).resolve().parents[2] / "src/core"
    line, entries = line_table(folder)
    tables = [("Bidi", bidi_table(folder)), ("Line", line), ("Character", character_table(folder))]
    notice = (f"// Generated by tools/unicode/make_tables.py from Unicode {VERSION}: do not edit.\n"
              "// Unicode data: Copyright 1991-2026 Unicode, Inc., see third_party/unicode/LICENSE.txt.\n")
    header = notice + "#pragma once\n#include <cstddef>\n#include <cstdint>\n\nnamespace wb::detail::unicode {\n\n"
    source = notice + '#include "unicode_tables.hpp"\n\nnamespace wb::detail::unicode {\n\n'
    header += "// Bidi_Class (UAX #9). A bracket has a number of its own in its place, see bidiEntry.\n"
    header += enum("BidiClass", BIDI_CLASSES)
    header += f"inline constexpr std::uint8_t kFirstBracket = {FIRST_BRACKET};\n\n"
    header += "// Line_Break (UAX #14) after rule LB1, except that SA stays apart: it counts as AL.\n"
    header += enum("LineClass", LINE_CLASSES)
    for name, meaning in LINE_FLAGS:
        header += f"inline constexpr std::uint8_t {name} = {FLAG[name]};  // {meaning}\n"
    header += "struct LineEntry { LineClass cls; std::uint8_t flags; };\n"
    header += f"extern const LineEntry kLineEntries[{len(entries)}];\n\n"
    header += "// Grapheme_Cluster_Break (UAX #29), with the pictographs as a class of their own.\n"
    header += enum("GraphemeClass", [c.replace("_", "") for c in GRAPHEME_CLASSES])
    header += "// Indic_Conjunct_Break.\n"
    header += enum("ConjunctClass", CONJUNCT_CLASSES) + "\n"
    source += f"extern const LineEntry kLineEntries[{len(entries)}] = {{\n"
    source += "".join(f"    {{LineClass::{LINE_CLASSES[c]}, {f}}},\n" for c, f in entries) + "};\n\n"
    total = 2 * len(entries)
    header += "// Three stages: the top index gives a code point's group, the group its block, that its byte.\n"
    header += "// Two would take more than twice the room.\n"
    header += ("struct Table { unsigned low, middle; const std::uint8_t* top; const std::uint16_t* groups;\n"
               "               const std::uint8_t* blocks; };\n")
    for name, values in tables:
        size, low, middle, top, groups, blocks = stages(values)
        for cp in range(SIZE):
            number = groups[(top[cp >> low + middle] << middle) + (cp >> low & (1 << middle) - 1)]
            if blocks[(number << low) + (cp & (1 << low) - 1)] != values[cp]:
                sys.exit(f"{name}: wrong table")
        total += size
        print(f"{name}: {size} bytes")
        k = f"k{name}"
        header += (f"extern const std::uint8_t {k}Top[{len(top)}];\n"
                   f"extern const std::uint16_t {k}Groups[{len(groups)}];\n"
                   f"extern const std::uint8_t {k}Blocks[{len(blocks)}];\n"
                   f"inline constexpr Table {k}Table{{{low}, {middle}, {k}Top, {k}Groups, {k}Blocks}};\n")
        source += array(f"k{name}Top", top) + "\n" + array(f"k{name}Groups", groups, "std::uint16_t") + "\n"
        source += array(f"k{name}Blocks", blocks) + "\n"
    print(f"all: {total} bytes")
    header += """
template <const Table& T>
std::uint8_t lookUp(char32_t cp) {
    if (cp > 0x10FFFF) cp = 0xFFFD;
    const std::size_t group = T.top[cp >> (T.low + T.middle)];
    const std::size_t block = T.groups[(group << T.middle) + (cp >> T.low & ((1u << T.middle) - 1))];
    return T.blocks[(block << T.low) + (cp & ((1u << T.low) - 1))];
}

// A BidiClass, or for a bracket (class ON) kFirstBracket + twice its pair's number, plus 1 when it
// closes. Canonically equivalent brackets have one number.
inline std::uint8_t bidiEntry(char32_t cp) { return lookUp<kBidiTable>(cp); }
inline BidiClass bidiClass(std::uint8_t entry) {
    return entry < kFirstBracket ? static_cast<BidiClass>(entry) : BidiClass::ON;
}

inline LineEntry lineEntry(char32_t cp) { return kLineEntries[lookUp<kLineTable>(cp)]; }

// The three properties of one character byte.
inline std::uint8_t characterEntry(char32_t cp) { return lookUp<kCharacterTable>(cp); }
inline GraphemeClass graphemeClass(std::uint8_t entry) { return static_cast<GraphemeClass>(entry & 15); }
inline ConjunctClass conjunctClass(std::uint8_t entry) { return static_cast<ConjunctClass>(entry >> 4 & 3); }
// 0: no emoji, 1: an emoji shown as text by default, 2: as a picture.
inline unsigned emojiEntry(std::uint8_t entry) { return entry >> 6; }

}  // namespace wb::detail::unicode
"""
    source += "}  // namespace wb::detail::unicode\n"
    (out / "unicode_tables.hpp").write_text(header, encoding="utf-8", newline="\n")
    (out / "unicode_tables.cpp").write_text(source, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
