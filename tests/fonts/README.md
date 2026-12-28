# Colour fonts for the tests

Test-only, not installed. All of them are under the Apache License 2.0 (`LICENSE`); the two `emoji-` fonts
hold nothing from another font.

| File | Colour data | From |
| --- | --- | --- |
| `noto_handwriting-glyf_colr_1.ttf` | COLR version 1 | [googlefonts/color-fonts](https://github.com/googlefonts/color-fonts), unchanged |
| `noto_handwriting-sbix.ttf` | sbix | the same, unchanged |
| `hand-colr0.ttf` | COLR version 0 | `make_fonts.py`, from the first |
| `hand-cbdt.ttf` | CBDT and CBLC | `make_fonts.py`, from the second |
| `emoji-sbix.ttf` | sbix | `make_fonts.py`, made from nothing |
| `emoji-plain.ttf` | none | `make_fonts.py`, made from nothing |

Each but `emoji-sbix.ttf` has the writing hand, U+270D. `hand-colr0.ttf` also has a letter A without colour, and
`hand-cbdt.ttf` two glyphs made by the script. `emoji-sbix.ttf` has a few emoji, digits and one of each
kind of sequence, every glyph a square of its own colour; `emoji-plain.ttf` has some of the same characters as
plain boxes, and the letters A and B. `python3 make_fonts.py` writes the made fonts again (it needs fontTools).
