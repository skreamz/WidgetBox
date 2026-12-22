#!/usr/bin/env python3
"""Test of tools/mobile/hprof_paths.py (ctest widgetbox_hprof_paths).

    test_hprof_paths.py <analyzer> <fixture dir> <work dir> <javac> <java>

1. A HotSpot heap: LeakFixture.java dumps its own heap. Its Activity held through a static list
   is reported with the chain from the class's static field; the one held only by a WeakReference
   is not reachable; the one in a local variable is reachable from a root that is no static.
2. An ART-style heap written here (id size 4, ART's extra tags: HEAP_DUMP_INFO, an interned-string
   root, a primitive array without data): a destroyed WidgetBoxActivity held by a binder stub
   (a Binder subclass) through a JNI global root, as a clipboard listener would hold it, is
   reported as "JNI global, binder" with each field on the way; the current activity through a
   static field; one only behind a WeakReference held by a JNI global is not reachable.
"""

import os
import struct
import subprocess
import sys

FAILURES = []


def check(cond, what, output):
    if not cond:
        FAILURES.append("%s\n--- analyzer output ---\n%s" % (what, output))


def run_analyzer(analyzer, hprof, cls):
    r = subprocess.run([sys.executable, "-I", analyzer, hprof, "--class", cls],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        FAILURES.append("analyzer exit %d on %s:\n%s%s" % (r.returncode, hprof, r.stdout, r.stderr))
    return r.stdout


def blocks(output):
    """The analyzer's per-instance blocks, keyed by their first line."""
    out, cur = [], []
    for line in output.splitlines():
        if not line.strip():
            if cur:
                out.append("\n".join(cur))
            cur = []
        else:
            cur.append(line)
    if cur:
        out.append("\n".join(cur))
    return out[1:]  # the first is the summary


def hotspot_case(analyzer, fixture_dir, work, javac, java):
    classes = os.path.join(work, "classes")
    os.makedirs(classes, exist_ok=True)
    subprocess.run([javac, "-d", classes, os.path.join(fixture_dir, "LeakFixture.java")],
                   check=True, timeout=120)
    hprof = os.path.join(work, "hotspot.hprof")
    if os.path.exists(hprof):
        os.remove(hprof)
    subprocess.run([java, "-Xmx64m", "-cp", classes, "LeakFixture", hprof], check=True, timeout=120,
                   stdout=subprocess.DEVNULL)
    out = run_analyzer(analyzer, hprof, "LeakFixture$Activity")
    check("3 instance(s) of LeakFixture$Activity" in out, "HotSpot: three instances found", out)
    bl = blocks(out)
    static = [b for b in bl if "STATIC_LIST (static)" in b]
    check(len(static) == 1, "HotSpot: one instance reached through STATIC_LIST", out)
    if static:
        b = static[0]
        check("root (class (static fields)): class LeakFixture" in b, "HotSpot: the root is LeakFixture's statics", out)
        check(".held-->" in b and "LeakFixture$Holder" in b, "HotSpot: the chain names Holder.held", out)
        check(".elementData-->" in b, "HotSpot: the chain names ArrayList.elementData", out)
    unreachable = [b for b in bl if "not reachable" in b]
    check(len(unreachable) == 1, "HotSpot: the weakly held instance is not reachable", out)
    others = [b for b in bl if "reachable," in b and "STATIC_LIST" not in b]
    check(len(others) == 1, "HotSpot: the local variable's instance is reachable from another root", out)


class Writer:
    """A minimal ART-style HPROF with 4-byte ids."""

    def __init__(self):
        self.out = bytearray(b"JAVA PROFILE 1.0.3\0" + struct.pack(">IQ", 4, 0))
        self.next_id = 0x1000
        self.strings = {}
        self.heap = bytearray()

    def new_id(self):
        self.next_id += 0x10
        return self.next_id

    def record(self, tag, body):
        self.out += struct.pack(">BII", tag, 0, len(body)) + body

    def string(self, s):
        if s not in self.strings:
            sid = self.new_id()
            self.strings[s] = sid
            self.record(0x01, struct.pack(">I", sid) + s.encode())
        return self.strings[s]

    def klass(self, name, super_id, fields, statics=()):
        """fields: [(name, type)]; statics: [(name, object id)]. Returns the class id."""
        cid = self.new_id()
        self.record(0x02, struct.pack(">IIII", 0, cid, 0, self.string(name.replace(".", "/"))))
        body = struct.pack(">IIIIIIIII", cid, 0, super_id, 0, 0, 0, 0, 0, 4 * len(fields))
        body += struct.pack(">H", 0)
        body += struct.pack(">H", len(statics))
        for sname, value in statics:
            body += struct.pack(">IBI", self.string(sname), 2, value)
        body += struct.pack(">H", len(fields))
        for fname, t in fields:
            body += struct.pack(">IB", self.string(fname), t)
        self.heap += b"\x20" + body
        return cid

    def instance(self, oid, cid, values):
        data = b"".join(struct.pack(">I", v) for v in values)
        self.heap += b"\x21" + struct.pack(">IIII", oid, 0, cid, len(data)) + data

    def finish(self):
        self.record(0x1C, bytes(self.heap))
        self.record(0x2C, b"")
        return bytes(self.out)


def art_case(analyzer, work):
    w = Writer()
    obj = w.klass("java.lang.Object", 0, [])
    binder = w.klass("android.os.Binder", obj, [])
    stub_cls = w.klass("android.content.ClipboardManager$1", binder, [("this$0", 2)])
    manager_cls = w.klass("android.content.ClipboardManager", obj, [("mContext", 2)])
    act_cls = w.klass("org.widgetbox.app.WidgetBoxActivity", obj, [])
    ref_cls = w.klass("java.lang.ref.Reference", obj, [("referent", 2)])
    weak_cls = w.klass("java.lang.ref.WeakReference", ref_cls, [])
    old, current, weakly, stub, manager, weakref = (w.new_id() for _ in range(6))
    w.klass("android.app.ActivityThread", obj, [], statics=[("sCurrentActivity", current)])
    # ART's extra records, which the analyzer must step over.
    w.heap += b"\xFE" + struct.pack(">II", 3, w.string("app"))
    w.heap += b"\x89" + struct.pack(">I", w.new_id())
    w.heap += b"\xC3" + struct.pack(">IIIB", w.new_id(), 0, 100, 8)
    w.heap += b"\x01" + struct.pack(">II", stub, 0x7777)   # JNI global: the binder stub
    w.heap += b"\x01" + struct.pack(">II", weakref, 0x7778)  # JNI global: a weak reference
    w.instance(stub, stub_cls, [manager])
    w.instance(manager, manager_cls, [old])
    w.instance(old, act_cls, [])
    w.instance(current, act_cls, [])
    w.instance(weakly, act_cls, [])
    w.instance(weakref, weak_cls, [weakly])
    hprof = os.path.join(work, "art.hprof")
    with open(hprof, "wb") as f:
        f.write(w.finish())
    out = run_analyzer(analyzer, hprof, "org.widgetbox.app.WidgetBoxActivity")
    check("3 instance(s) of org.widgetbox.app.WidgetBoxActivity" in out, "ART: three activities found", out)
    bl = blocks(out)
    held = [b for b in bl if "JNI global, binder" in b]
    check(len(held) == 1, "ART: one activity held by a binder JNI global", out)
    if held:
        b = held[0]
        check("android.content.ClipboardManager$1@%x [binder]  --.this$0-->" % stub in b,
              "ART: the stub, marked binder, and its field this$0", out)
        check("android.content.ClipboardManager@%x  --.mContext-->" % manager in b,
              "ART: the manager's field mContext", out)
        check("org.widgetbox.app.WidgetBoxActivity@%x: reachable, 2 step(s)" % old in b,
              "ART: the destroyed activity at the end, two steps", out)
    check(any("sCurrentActivity (static)" in b and ("@%x" % current) in b for b in bl),
          "ART: the current activity through ActivityThread's static field", out)
    check(any(("@%x: not reachable" % weakly) in b for b in bl),
          "ART: the activity behind a WeakReference only is not reachable", out)


def main():
    analyzer, fixture_dir, work, javac, java = sys.argv[1:6]
    os.makedirs(work, exist_ok=True)
    hotspot_case(analyzer, fixture_dir, work, javac, java)
    art_case(analyzer, work)
    bad = os.path.join(work, "bad.hprof")
    with open(bad, "wb") as f:
        f.write(b"not a heap")
    r = subprocess.run([sys.executable, "-I", analyzer, bad], capture_output=True, text=True, timeout=60)
    check(r.returncode == 2, "a file that is no HPROF exits with 2", r.stdout + r.stderr)
    if FAILURES:
        print("\n\n".join(FAILURES))
        return 1
    print("hprof_paths test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
