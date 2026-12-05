"""Tests for convert_comments.py. Run: python3 -I tools/docs/test_convert_comments.py"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import convert_comments as cc  # noqa: E402


def conv(text):
    return cc.convert(text)


class ConvertTests(unittest.TestCase):
    def same(self, text):
        self.assertEqual(conv(text), text)

    def test_block_above_class(self):
        self.assertEqual(conv("// A thing.\n// More.\nclass A {};\n"),
                         "/// A thing.\n/// More.\nclass A {};\n")

    def test_blank_line_breaks_attachment(self):
        self.same("// Note.\n\nclass A {};\n")

    def test_section_divider_unchanged(self):
        self.same("// Drag and drop (drag_drop.hpp).\n\nclass A;\n")
        self.same("// Drag and drop (drag_drop.hpp).\nenum class DropAction : int;\n")
        self.same("// Accessibility (accessibility.hpp: include it to describe a widget).\nclass B;\n")
        # A multi-line run that merely mentions a header is documentation.
        self.assertEqual(conv("// A dialog (file_system.hpp).\n// More.\nclass D {};\n"),
                         "/// A dialog (file_system.hpp).\n/// More.\nclass D {};\n")

    def test_member_and_indent(self):
        self.assertEqual(conv("class A {\n    // Sets x.\n    void setX(int);\n};\n"),
                         "class A {\n    /// Sets x.\n    void setX(int);\n};\n")

    def test_trailing_enumerator(self):
        self.assertEqual(conv("enum class C {\n    Red,  // warm\n    Blue  // cold\n};\n"),
                         "enum class C {\n    Red,  ///< warm\n    Blue  ///< cold\n};\n")
        self.assertEqual(conv("struct S {\n    int a = 0;  // the a\n};\n"),
                         "struct S {\n    int a = 0;  ///< the a\n};\n")

    def test_trailing_not_converted_in_body_or_params(self):
        self.same("inline void f() {\n    int a = 0;  // local\n}\n")
        self.same("void g(int a,  // first\n       int b);\n")
        self.same("struct S {  // opener\n};\n")

    def test_banner_after_pragma_unchanged(self):
        self.same("#pragma once\n\n// Banner for the header.\n// More banner.\nclass A {};\n")
        self.same("#pragma once\n// Banner.\nclass A {};\n")

    def test_inside_function_body_unchanged(self):
        self.same("class A {\n    int f() {\n        // step\n        int x = 1;\n        return x;\n    }\n};\n")
        self.same("inline int f() {\n    // step\n    int x = 1;\n    return x;\n}\n")
        self.same("struct A {\n    std::function<void()> cb = [] {\n        // inside\n        run();\n    };\n};\n")

    def test_after_body_converts_again(self):
        self.assertEqual(conv("struct A {\n    int f() { return 1; }\n    // Next.\n    int g();\n};\n"),
                         "struct A {\n    int f() { return 1; }\n    /// Next.\n    int g();\n};\n")

    def test_access_specifier_and_template(self):
        self.assertEqual(conv("// A template.\ntemplate <class T>\nclass A {};\n"),
                         "/// A template.\ntemplate <class T>\nclass A {};\n")
        self.same("class A {\n    // Internals.\n  public:\n    int x;\n};\n")
        self.same("class A {\n    // Internals.\nprivate:\n    int x;\n};\n")
        self.same("class A {\n    // Internals.\nprotected:\n    int x;\n};\n")

    def test_template_body_is_a_body(self):
        self.same("template <class T>\nvoid f(T t) {\n    // inside\n    use(t);\n}\n")

    def test_not_converted_above_non_declarations(self):
        self.same("// Group.\nnamespace wb {\n}\n")
        self.same("// Inc.\n#include <vector>\n")
        self.same("// Cond.\n#if X\nclass A {};\n#endif\n")
        self.same("namespace wb {\nclass A {};\n// The end.\n}  // namespace wb\n")
        self.same("class A {\n    int x;\n    // The end.\n};\n")

    def test_declaration_kinds_convert(self):
        for decl in ("using X = int;", "concept C = true;", "inline constexpr int k = 1;",
                     "constexpr int k = 1;", "struct S {};", "enum class E { A };",
                     "[[nodiscard]] int f();", "int g(int);"):
            self.assertEqual(conv("// Doc.\n" + decl + "\n"), "/// Doc.\n" + decl + "\n", decl)

    def test_namespace_scope_converts(self):
        self.assertEqual(conv("namespace wb {\n// Doc.\nclass A {};\n}\n"),
                         "namespace wb {\n/// Doc.\nclass A {};\n}\n")

    def test_group_label_above_enumerator_list_unchanged(self):
        self.same("enum class R {\n    A, B,\n    // The second group.\n    C, D, E\n};\n")

    def test_enumerator_run_converts(self):
        self.assertEqual(conv("enum class E {\n    // Warm.\n    Red,\n};\n"),
                         "enum class E {\n    /// Warm.\n    Red,\n};\n")

    def test_already_triple_unchanged(self):
        self.same("/// Doc.\nclass A {};\n")
        self.same("struct S {\n    int a;  ///< x\n};\n")

    def test_idempotent(self):
        src = ("#pragma once\n\n// Banner.\n\nnamespace wb {\n// A.\ntemplate <class T>\nclass A {\n"
               "    // m\n    void m() { /* c */ }\n  public:\n    int x = 0;  // x\n};\n"
               "enum class E {\n    Red,  // r\n};\n}\n")
        once = conv(src)
        self.assertNotEqual(once, src)
        self.assertEqual(conv(once), once)

    def test_strings_and_braces_in_literals(self):
        self.assertEqual(conv('struct A {\n    char c = \'{\';\n    const char* s = "// }";\n'
                              '    // Doc.\n    int y;\n};\n'),
                         'struct A {\n    char c = \'{\';\n    const char* s = "// }";\n'
                         '    /// Doc.\n    int y;\n};\n')

    def test_block_comments_ignored_for_braces(self):
        self.assertEqual(conv("struct A {\n    /* { */\n    // Doc.\n    int y;\n};\n"),
                         "struct A {\n    /* { */\n    /// Doc.\n    int y;\n};\n")

    def test_unbalanced_file_left_alone(self):
        text = "// Doc.\nclass A {\n    int f() {\n// Doc.\nint x;\n"
        with self.assertRaises(cc.ConvertError):
            conv(text)

    def test_continuation_of_converted_trailing(self):
        self.assertEqual(conv("enum class E {\n    Red,  // warm\n          // and bright\n    Blue,\n};\n"),
                         "enum class E {\n    Red,  ///< warm\n          /// and bright\n    Blue,\n};\n")


class CliTests(unittest.TestCase):
    def run_cli(self, args):
        import contextlib, io
        with contextlib.redirect_stdout(io.StringIO()):
            return cc.main(args)

    def test_check_and_write_and_detail(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "a.hpp")
            with open(p, "w") as f:
                f.write("// Doc.\nclass A {};\n")
            os.mkdir(os.path.join(d, "detail"))
            q = os.path.join(d, "detail", "b.hpp")
            with open(q, "w") as f:
                f.write("// Doc.\nclass B {};\n")
            self.assertEqual(self.run_cli(["--check", p, q]), 1)
            with open(p) as f:
                self.assertEqual(f.read(), "// Doc.\nclass A {};\n")
            self.assertEqual(self.run_cli([p, q]), 0)
            with open(p) as f:
                self.assertEqual(f.read(), "/// Doc.\nclass A {};\n")
            with open(q) as f:
                self.assertEqual(f.read(), "// Doc.\nclass B {};\n")
            self.assertEqual(self.run_cli(["--check", p, q]), 0)


if __name__ == "__main__":
    unittest.main()
