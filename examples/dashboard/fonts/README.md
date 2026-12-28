# The dashboard's fonts

Inter, the font that comes with WidgetBox, has no Hebrew, Arabic or Japanese letters. The Languages card needs them, so the example builds these three in. They are Noto fonts, under the SIL Open Font License 1.1.

| File | From | Copyright | Licence |
| --- | --- | --- | --- |
| `NotoSansHebrew-Regular.ttf` | Noto Sans Hebrew 3.001, [NotoSansHebrew-v3.001.zip](https://github.com/notofonts/hebrew/releases/tag/NotoSansHebrew-v3.001), `unhinted/ttf`, unchanged | Copyright 2024 The Noto Project Authors (https://github.com/notofonts/hebrew) | `OFL-NotoSansHebrew.txt` |
| `NotoSansArabic-subset.ttf` | Noto Sans Arabic 2.013, [NotoSansArabic-v2.013.zip](https://github.com/notofonts/arabic/releases/tag/NotoSansArabic-v2.013), `unhinted/ttf`, a part | Copyright 2022 The Noto Project Authors (https://github.com/notofonts/arabic) | `OFL-NotoSansArabic.txt` |
| `NotoSansJP-subset.otf` | Noto Sans JP 2.004, [16_NotoSansJP.zip](https://github.com/notofonts/noto-cjk/releases/tag/Sans2.004), a part | © 2014-2021 Adobe (http://www.adobe.com/) | `OFL-NotoSansJP.txt` |

None of the three licences reserves a font name, so the parts keep theirs. Noto is a trademark of Google LLC.

- The Arabic part has every letter and mark of the font, with its joining rules. It leaves out the old presentation forms (U+FB50 to U+FEFF), which no keyboard types.
- The Japanese part has hiragana, katakana, Japanese punctuation, and the six kanji that the card shows. An app that lets people type Japanese needs the whole font.

They were made with fontTools 4.69.1:

```sh
pyftsubset NotoSansArabic-Regular.ttf --output-file=NotoSansArabic-subset.ttf \
  --unicodes=U+0020,U+00A0,U+034F,U+0600-06FF,U+0750-077F,U+0870-08FF,U+200B-200F,U+2010-2011,U+204F,U+25CC,U+2E41,U+10EFD-10EFF \
  --layout-features='*' --name-IDs='*'
pyftsubset NotoSansJP-Regular.otf --output-file=NotoSansJP-subset.otf \
  --unicodes=U+0020,U+3000-3003,U+3005-301F,U+3041-3096,U+3099-309F,U+30A0-30FF,U+FF01-FF9F,U+4ECA,U+500B,U+5171,U+65B0,U+6709,U+9031 \
  --layout-features=ccmp,locl,mark,mkmk --name-IDs='*'
```
