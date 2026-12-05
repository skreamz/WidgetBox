#!/usr/bin/env python3
"""One-off converter: turns the `//` comments that document a declaration in WidgetBox's public
headers into Doxygen `///` comments (and trailing `// x` on a member or enumerator into `///< x`).

Usage: python3 -I tools/docs/convert_comments.py [--check] FILE...

--check prints the files that would change and exits 1 if there are any; it never writes.
Files under a /detail/ directory are skipped. A file whose braces do not balance (for example
across #if branches) is reported and left alone (exit 2).

Rule (spec section 6.1): a run of `//` lines directly above a declaration at namespace, class or
enum scope, with no blank line between, becomes `///`. Not converted: runs after `#pragma once`
(file banners), single-line section dividers ending "(name.hpp).", runs above `namespace`,
access specifiers, `#` lines, `}`, `friend` or `static_assert`, and anything inside a function
body. Its output is reviewed by hand.
"""
import re
import sys

KEYWORD = re.compile(r"\b(class|struct|union|enum|namespace)\b")
ACCESS = re.compile(r"^(public|private|protected)\s*:(?!:)")
NOT_DECL = re.compile(
    r"^(namespace\b|#|\}|\{|friend\b|static_assert\b|using\s+namespace\b|/\*|(public|private|protected)\s*:(?!:))")
DIVIDER = re.compile(r"^\s*// .*\(\w+\.hpp\b[^)]*\)\.\s*$")
FORWARD = re.compile(r"^\s*(class|struct|union|enum(\s+(class|struct))?)\b[^{]*;\s*$")


class ConvertError(Exception):
    pass


def scan(line, in_block):
    """Return (code, comment_index or None, in_block). Strings become "", comments vanish."""
    out = []
    i, n = 0, len(line)
    comment = None
    while i < n:
        if in_block:
            j = line.find("*/", i)
            if j < 0:
                i = n
                break
            i = j + 2
            in_block = False
            out.append(" ")
            continue
        c = line[i]
        nxt = line[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            comment = i
            break
        if c == "/" and nxt == "*":
            in_block = True
            i += 2
            continue
        if c == '"' or (c == "'" and not (i > 0 and (line[i - 1].isalnum() or line[i - 1] == "_"))):
            q = c
            i += 1
            while i < n and line[i] != q:
                i += 2 if line[i] == "\\" else 1
            i += 1
            out.append(q + q)
            continue
        out.append(c)
        i += 1
    return "".join(out), comment, in_block


def strip_templates(stmt):
    """Remove `template <...>` parameter lists so their `class T` is not read as a class."""
    out = []
    i = 0
    while i < len(stmt):
        m = re.compile(r"\btemplate\s*<").match(stmt, i)
        if m:
            depth = 1
            i = m.end()
            while i < len(stmt) and depth:
                if stmt[i] == "<":
                    depth += 1
                elif stmt[i] == ">" and stmt[i - 1] != "-":
                    depth -= 1
                i += 1
            continue
        out.append(stmt[i])
        i += 1
    return "".join(out)


def classify_brace(stmt):
    stmt = strip_templates(stmt)
    if re.match(r'^\s*extern\s*""\s*$', stmt):
        return "scope"
    m = KEYWORD.search(stmt)
    if m and "(" not in stmt[: m.start()] and "=" not in stmt[: m.start()]:
        return "enum" if m.group(1) == "enum" else "scope"
    return "body"


def convert(text):
    lines = text.split("\n")
    n = len(lines)
    kind = [""] * n          # blank, pp, comment, code, other
    start_ok = [False] * n   # declaration scope and no open parenthesis at the line's start
    start_top = [""] * n
    end_ok = [False] * n     # same scope at line's end as at its start, no open parenthesis
    codes = [""] * n
    cidx = [None] * n

    stack = []
    paren = 0
    stmt = ""
    in_block = False
    in_pp = False
    for k, line in enumerate(lines):
        stripped = line.strip()
        top = stack[-1] if stack else "root"
        start_top[k] = top
        start_ok[k] = top in ("root", "scope", "enum") and paren == 0
        if in_pp or (not in_block and stripped.startswith("#")):
            kind[k] = "pp"
            in_pp = stripped.endswith("\\")
            end_ok[k] = False
            continue
        was_block = in_block
        code, comment, in_block = scan(line, in_block)
        codes[k], cidx[k] = code, comment
        cs = code.strip()
        if not stripped:
            kind[k] = "blank"
        elif not cs and comment is not None and not was_block:
            kind[k] = "comment"
        elif not cs:
            kind[k] = "other"
        else:
            kind[k] = "code"
        depth_before = len(stack)
        c = ACCESS.match(cs)
        if c:
            code = code[code.index(":", code.index(c.group(1))) + 1:]
            stmt = ""
        for ch in code:
            if ch == "(":
                paren += 1
            elif ch == ")":
                paren = max(0, paren - 1)
            elif ch == "{":
                stack.append(classify_brace(stmt) if (not stack or stack[-1] != "body") else "body")
                stmt = ""
                continue
            elif ch == "}":
                if not stack:
                    raise ConvertError("unbalanced '}' at line %d" % (k + 1))
                stack.pop()
                stmt = ""
                continue
            elif ch == ";" and paren == 0:
                stmt = ""
                continue
            stmt += ch
        stmt += " "
        end_ok[k] = (len(stack) == depth_before and paren == 0 and start_ok[k])
    if stack:
        raise ConvertError("unbalanced '{' (%d open at end of file)" % len(stack))

    out = list(lines)
    converted_col = None  # column of a `///<` just written on the previous line

    def is_plain_comment(k):
        return kind[k] == "comment" and not lines[k].strip().startswith(("///", "//!"))

    k = 0
    while k < n:
        # Trailing comment on a member or enumerator.
        if kind[k] == "code" and cidx[k] is not None and end_ok[k]:
            cs = codes[k].strip()
            tail = lines[k][cidx[k] + 2:]
            ok = (cs.endswith((";", ",")) or start_top[k] == "enum") and not cs.endswith(("{", "}"))
            if ok and not tail.startswith(("/", "<", "!")):
                out[k] = lines[k][: cidx[k]] + "///<" + tail
                converted_col = cidx[k]
                k += 1
                # Aligned continuation lines belong to the same trailing comment.
                while k < n and is_plain_comment(k) and cidx[k] == converted_col:
                    out[k] = lines[k][:converted_col] + "/" + lines[k][converted_col:]
                    k += 1
                continue
        if not is_plain_comment(k):
            k += 1
            continue
        e = k
        while e < n and is_plain_comment(e):
            e += 1
        run = (k, e)  # lines k..e-1
        k = e
        if e >= n or kind[e] != "code":
            continue
        if not start_ok[e]:
            continue
        if run[0] > 0 and lines[run[0] - 1].strip().startswith(("///", "//!")):
            continue
        p = run[0] - 1
        while p >= 0 and kind[p] == "blank":
            p -= 1
        if p >= 0 and lines[p].strip() == "#pragma once":
            continue
        nxt = codes[e].strip()
        if NOT_DECL.match(nxt):
            continue
        if start_top[e] == "enum" and re.search(r",\s*\S", nxt):
            continue  # a group label above several enumerators on one line
        if e - run[0] == 1 and DIVIDER.match(lines[run[0]]) and FORWARD.match(nxt):
            continue
        for j in range(run[0], run[1]):
            i = lines[j].index("//")
            out[j] = lines[j][:i] + "/" + lines[j][i:]
    return "\n".join(out)


def main(argv):
    check = False
    files = []
    for a in argv:
        if a == "--check":
            check = True
        else:
            files.append(a)
    if not files:
        print(__doc__, file=sys.stderr)
        return 2
    changed = 0
    failed = 0
    for path in files:
        if "/detail/" in path.replace("\\", "/"):
            continue
        with open(path, "rb") as f:
            old = f.read().decode("utf-8")
        try:
            new = convert(old)
        except ConvertError as err:
            print("%s: not converted: %s" % (path, err), file=sys.stderr)
            failed += 1
            continue
        if new != old:
            changed += 1
            if check:
                print(path)
            else:
                with open(path, "wb") as f:
                    f.write(new.encode("utf-8"))
    if failed:
        return 2
    return 1 if (check and changed) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
