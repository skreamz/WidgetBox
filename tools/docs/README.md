`convert_comments.py` turns the `//` comments that document a declaration in the public headers into Doxygen `///` comments (`python3 -I tools/docs/convert_comments.py [--check] FILE...`; tests: `python3 -I tools/docs/test_convert_comments.py`).
It was run once, in the API reference stage, and its output was reviewed by hand; it is kept so the conversion can be read.
