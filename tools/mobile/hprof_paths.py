#!/usr/bin/env python3
"""Shortest reference chains from GC roots to the instances of a class in an HPROF heap dump.

    hprof_paths.py <heap.hprof> [--class <name>] [--max <n>]

Reads a standard J2SE HPROF dump ("JAVA PROFILE 1.0.x": a HotSpot dump, or an Android dump after
the SDK's platform-tools/hprof-conv) and also an Android dump as ART writes it (its extra root and
record tags are understood). Standard library only.

For every instance of <name> (default org.widgetbox.app.WidgetBoxActivity) or of a subclass, it
prints the shortest chain of strong references from a GC root, one line per step: the object's
class and the field (or array index, or static field) that leads to the next. The root line says
what kind of root it is (JNI global, Java frame, sticky class, static field of a class, ...);
"binder" marks a JNI global root that is an android.os.Binder (a binder stub the system holds) and
every Binder object on the chain. References through java.lang.ref.Reference.referent (weak, soft,
phantom, finalizer references) are not followed: they do not keep an object alive.

Per instance it also prints:
  - every root entry that holds the instance itself (a Java frame and a JNI global can both);
  - for a Java frame (or JNI local) root: the thread (its name, from the thread object root of the
    same thread serial) and the frame number, and the frame's method and line when the dump has
    stack frames (HotSpot writes them; ART writes none, so a converted Android dump names the
    thread and the frame's depth only);
  - for a JNI global root: the global reference's id as the dump gives it (nothing more is there);
  - for an android.app.Activity: whether it is destroyed (mDestroyed) or finishing (mFinished).

Exit status: 0 when the dump was read (whatever it found), 2 for a file it cannot read.
"""

import argparse
import collections
import mmap
import struct
import sys

# Basic types: size in bytes (2, object, is the id size).
TYPE_OBJECT = 2
TYPE_SIZES = {4: 1, 5: 2, 6: 4, 7: 8, 8: 1, 9: 2, 10: 4, 11: 8}

ROOT_KINDS = {
    0xFF: "unknown root",
    0x01: "JNI global",
    0x02: "JNI local",
    0x03: "Java frame",
    0x04: "native stack",
    0x05: "sticky class",
    0x06: "thread block",
    0x07: "monitor used",
    0x08: "thread object",
    # ART's own (an unconverted Android dump).
    0x89: "interned string",
    0x8A: "finalizing",
    0x8B: "debugger",
    0x8C: "reference cleanup",
    0x8D: "VM internal",
    0x8E: "JNI monitor",
}
# Extra fields after the object id, per root tag, in bytes beyond the id (ids counted separately).
ROOT_EXTRA = {0xFF: (0, 0), 0x01: (1, 0), 0x02: (0, 8), 0x03: (0, 8), 0x04: (0, 4), 0x05: (0, 0),
              0x06: (0, 4), 0x07: (0, 0), 0x08: (0, 8), 0x89: (0, 0), 0x8A: (0, 0), 0x8B: (0, 0),
              0x8C: (0, 0), 0x8D: (0, 0), 0x8E: (0, 8), 0x90: (0, 0)}


class HprofError(Exception):
    pass


class Heap:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.buf = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        nul = self.buf.find(b"\0", 0, 64)
        if nul < 0 or not self.buf[:nul].startswith(b"JAVA PROFILE"):
            raise HprofError("not an HPROF file")
        self.version = self.buf[:nul].decode("ascii", "replace")
        self.id_size = struct.unpack_from(">I", self.buf, nul + 1)[0]
        if self.id_size not in (4, 8):
            raise HprofError("unsupported id size %d" % self.id_size)
        self.id_fmt = ">I" if self.id_size == 4 else ">Q"
        self.strings = {}
        self.class_names = {}      # class object id -> name
        self.classes = {}          # class object id -> (super id, [(name, type)] instance fields)
        self.statics = {}          # class object id -> [(name, value id)]
        self.instances = {}        # object id -> (class id, offset, length)
        self.obj_arrays = {}       # object id -> (array class id, offset, count)
        self.roots = []            # (object id, kind)
        self.root_info = collections.defaultdict(list)  # object id -> [(tag, kind, info dict)]
        self.prim_arrays = {}      # object id -> (type, offset, count)
        self.class_serials = {}    # class serial -> class object id
        self.frames = {}           # stack frame id -> (method, signature, source, class serial, line)
        self.traces = {}           # thread serial -> [frame ids], innermost first
        self.thread_objects = {}   # thread serial -> thread object id
        self._layouts = {}
        self._parse(nul + 1 + 4 + 8)

    def _id(self, off):
        return struct.unpack_from(self.id_fmt, self.buf, off)[0]

    def _parse(self, off):
        buf, n = self.buf, len(self.buf)
        while off + 9 <= n:
            tag = buf[off]
            length = struct.unpack_from(">I", buf, off + 5)[0]
            body = off + 9
            end = body + length
            if end > n:
                raise HprofError("record at %d runs past the end of the file" % off)
            if tag == 0x01:  # STRING
                self.strings[self._id(body)] = bytes(buf[body + self.id_size:end]).decode("utf-8", "replace")
            elif tag == 0x02:  # LOAD_CLASS
                (serial,) = struct.unpack_from(">I", buf, body)
                class_id = self._id(body + 4)
                name_id = self._id(body + 4 + self.id_size + 4)
                self.class_names[class_id] = name_id  # resolved after the strings
                self.class_serials[serial] = class_id
            elif tag == 0x04:  # STACK_FRAME
                ids = self.id_size
                fid, method, sig, source = (self._id(body + i * ids) for i in range(4))
                cserial, line = struct.unpack_from(">Ii", buf, body + 4 * ids)
                self.frames[fid] = (method, sig, source, cserial, line)
            elif tag == 0x05:  # STACK_TRACE
                _, thread, count = struct.unpack_from(">III", buf, body)
                if thread:
                    self.traces[thread] = [self._id(body + 12 + i * self.id_size) for i in range(count)]
            elif tag in (0x0C, 0x1C):  # HEAP_DUMP, HEAP_DUMP_SEGMENT
                self._parse_heap(body, end)
            off = end
        self.class_names = {cid: self.strings.get(sid, "class@%x" % cid).replace("/", ".")
                            for cid, sid in self.class_names.items()}

    def _value_size(self, t):
        return self.id_size if t == TYPE_OBJECT else TYPE_SIZES[t]

    def _parse_heap(self, off, end):
        buf, ids = self.buf, self.id_size
        while off < end:
            tag = buf[off]
            off += 1
            if tag in ROOT_EXTRA:
                obj = self._id(off)
                extra_ids, extra_bytes = ROOT_EXTRA[tag]
                if tag != 0x90:  # UNREACHABLE is not a root
                    self.roots.append((obj, ROOT_KINDS[tag]))
                    info = {}
                    if tag == 0x01:
                        info["global ref"] = self._id(off + ids)
                    elif tag in (0x02, 0x03):
                        info["thread"], info["frame"] = struct.unpack_from(">Ii", buf, off + ids)
                    elif tag == 0x08:
                        info["thread"], info["trace"] = struct.unpack_from(">II", buf, off + ids)
                        self.thread_objects[info["thread"]] = obj
                    elif tag in (0x04, 0x06):
                        (info["thread"],) = struct.unpack_from(">I", buf, off + ids)
                    self.root_info[obj].append((tag, ROOT_KINDS[tag], info))
                off += ids * (1 + extra_ids) + extra_bytes
            elif tag == 0x20:  # CLASS_DUMP
                cid = self._id(off)
                sup = self._id(off + ids + 4)
                off += ids + 4 + ids * 6 + 4
                (cp,) = struct.unpack_from(">H", buf, off)
                off += 2
                for _ in range(cp):
                    t = buf[off + 2]
                    off += 3 + self._value_size(t)
                (ns,) = struct.unpack_from(">H", buf, off)
                off += 2
                statics = []
                for _ in range(ns):
                    name = self._id(off)
                    t = buf[off + ids]
                    off += ids + 1
                    if t == TYPE_OBJECT:
                        statics.append((name, self._id(off)))
                    off += self._value_size(t)
                (nf,) = struct.unpack_from(">H", buf, off)
                off += 2
                fields = []
                for _ in range(nf):
                    fields.append((self._id(off), buf[off + ids]))
                    off += ids + 1
                self.classes[cid] = (sup, fields)
                self.statics[cid] = statics
            elif tag == 0x21:  # INSTANCE_DUMP
                obj = self._id(off)
                cid = self._id(off + ids + 4)
                (length,) = struct.unpack_from(">I", buf, off + ids + 4 + ids)
                data = off + ids + 4 + ids + 4
                self.instances[obj] = (cid, data, length)
                off = data + length
            elif tag == 0x22:  # OBJ_ARRAY_DUMP
                obj = self._id(off)
                (count,) = struct.unpack_from(">I", buf, off + ids + 4)
                acid = self._id(off + ids + 8)
                data = off + ids + 8 + ids
                self.obj_arrays[obj] = (acid, data, count)
                off = data + count * ids
            elif tag == 0x23:  # PRIM_ARRAY_DUMP
                obj = self._id(off)
                (count,) = struct.unpack_from(">I", buf, off + ids + 4)
                t = buf[off + ids + 8]
                self.prim_arrays[obj] = (t, off + ids + 9, count)
                off += ids + 9 + count * TYPE_SIZES[t]
            elif tag == 0xC3:  # ART: PRIMITIVE_ARRAY_NODATA
                off += ids + 9
            elif tag == 0xFE:  # ART: HEAP_DUMP_INFO
                off += 4 + ids
            else:
                raise HprofError("unknown heap dump sub-record 0x%02x at %d" % (tag, off - 1))

    def name(self, cid):
        return self.class_names.get(cid, "class@%x" % cid)

    def superclasses(self, cid):
        while cid and cid in self.classes:
            yield cid
            cid = self.classes[cid][0]

    def is_a(self, cid, name):
        return any(self.name(c) == name for c in self.superclasses(cid))

    def _layout(self, cid):
        """[(offset, field name, is reference)] of an instance of the class, all superclasses
        included, with the referent of java.lang.ref.Reference marked weak."""
        layout = self._layouts.get(cid)
        if layout is not None:
            return layout
        layout = []
        pos = 0
        for c in self.superclasses(cid):
            weak_class = self.name(c) == "java.lang.ref.Reference"
            for name_id, t in self.classes[c][1]:
                fname = self.strings.get(name_id, "?")
                if t == TYPE_OBJECT and not (weak_class and fname == "referent"):
                    layout.append((pos, fname))
                pos += self._value_size(t)
        self._layouts[cid] = layout
        return layout

    def field(self, obj, name):
        """The value of the instance field `name` (the most derived class's first), or None."""
        inst = self.instances.get(obj)
        if inst is None:
            return None
        cid, data, length = inst
        pos = 0
        for c in self.superclasses(cid):
            for name_id, t in self.classes[c][1]:
                size = self._value_size(t)
                if self.strings.get(name_id) == name and pos + size <= length:
                    if t == TYPE_OBJECT:
                        return self._id(data + pos)
                    fmt = {4: ">?", 5: ">H", 6: ">f", 7: ">d", 8: ">b", 9: ">h", 10: ">i", 11: ">q"}[t]
                    return struct.unpack_from(fmt, self.buf, data + pos)[0]
                pos += size
        return None

    def string(self, obj):
        """The text of a java.lang.String instance, or None."""
        if not obj or obj not in self.instances:
            return None
        arr = self.prim_arrays.get(self.field(obj, "value") or 0)
        if arr is None:
            return None
        t, data, count = arr
        raw = bytes(self.buf[data:data + count * TYPE_SIZES[t]])
        return raw.decode("utf-16-be", "replace") if t == 5 else raw.decode("latin-1")

    def thread_name(self, serial):
        obj = self.thread_objects.get(serial)
        name = self.string(self.field(obj, "name")) if obj else None
        return name if name is not None else "thread #%d" % serial

    def root_details(self, tag, info):
        """A description of one root entry's extra data."""
        if tag == 0x01:
            return "global ref id 0x%x" % info["global ref"]
        if tag in (0x02, 0x03):
            text = "thread '%s', frame %d" % (self.thread_name(info["thread"]), info["frame"])
            trace = self.traces.get(info["thread"])
            if trace and 0 <= info["frame"] < len(trace) and trace[info["frame"]] in self.frames:
                method, sig, source, cserial, line = self.frames[trace[info["frame"]]]
                cls = self.name(self.class_serials.get(cserial, 0))
                text += ": %s.%s%s (%s:%d)" % (cls, self.strings.get(method, "?"), self.strings.get(sig, ""),
                                              self.strings.get(source, "?"), line)
            elif not self.frames:
                text += " (the dump has no stack frames: no method)"
            return text
        if tag in (0x04, 0x06, 0x08):
            return "thread '%s'" % self.thread_name(info["thread"])
        return ""

    def activity_state(self, obj):
        """'destroyed', 'finishing', ... of an android.app.Activity instance; None otherwise."""
        if obj not in self.instances or not self.is_a(self.instances[obj][0], "android.app.Activity"):
            return None
        destroyed, finished = self.field(obj, "mDestroyed"), self.field(obj, "mFinished")
        return "mDestroyed=%s mFinished=%s" % (destroyed, finished)

    def refs(self, obj):
        """(label, target id) for each strong reference out of the object."""
        inst = self.instances.get(obj)
        if inst is not None:
            cid, data, length = inst
            for pos, fname in self._layout(cid):
                if pos + self.id_size <= length:
                    target = self._id(data + pos)
                    if target:
                        yield "." + fname, target
            return
        arr = self.obj_arrays.get(obj)
        if arr is not None:
            _, data, count = arr
            for i in range(count):
                target = self._id(data + i * self.id_size)
                if target:
                    yield "[%d]" % i, target
            return
        if obj in self.statics:
            for name_id, target in self.statics[obj]:
                if target:
                    yield "." + self.strings.get(name_id, "?") + " (static)", target

    def describe(self, obj):
        if obj in self.instances:
            cid = self.instances[obj][0]
            binder = " [binder]" if self.is_a(cid, "android.os.Binder") else ""
            return "%s@%x%s" % (self.name(cid), obj, binder)
        if obj in self.obj_arrays:
            return "%s@%x" % (self.name(self.obj_arrays[obj][0]), obj)
        if obj in self.classes:
            return "class %s" % self.name(obj)
        return "object@%x" % obj

    def root_kind(self, obj, kind):
        if kind == "JNI global" and obj in self.instances and self.is_a(self.instances[obj][0], "android.os.Binder"):
            return "JNI global, binder"
        return kind


def shortest_paths(heap, target_ids):
    """BFS from every root at once: {target: [(object, label to next), ...]} from its root."""
    parent = {}  # object -> (previous object or None, label from previous, root kind or None)
    queue = collections.deque()
    for obj, kind in heap.roots:
        if obj not in parent:
            parent[obj] = (None, None, kind)
            queue.append(obj)
    # Every class object holds its statics: a root of its own, as heap analysers treat them.
    for cid in heap.classes:
        if cid not in parent:
            parent[cid] = (None, None, "class (static fields)")
            queue.append(cid)
    remaining = set(target_ids)
    while queue and remaining:
        obj = queue.popleft()
        remaining.discard(obj)
        for label, target in heap.refs(obj):
            if target not in parent:
                parent[target] = (obj, label, None)
                queue.append(target)
    paths = {}
    for t in target_ids:
        if t not in parent:
            continue
        chain = []
        cur, label_to_next = t, None
        while True:
            prev, label, kind = parent[cur]
            chain.append((cur, label_to_next, kind))
            if prev is None:
                break
            cur, label_to_next = prev, label
        chain.reverse()
        paths[t] = chain
    return paths


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("hprof")
    ap.add_argument("--class", dest="cls", default="org.widgetbox.app.WidgetBoxActivity")
    ap.add_argument("--max", type=int, default=20, help="instances to print at most")
    args = ap.parse_args(argv)
    try:
        heap = Heap(args.hprof)
    except (OSError, HprofError, struct.error) as e:
        print("hprof_paths: cannot read %s: %s" % (args.hprof, e), file=sys.stderr)
        return 2
    targets = sorted(o for o, (cid, _, _) in heap.instances.items() if heap.is_a(cid, args.cls))
    print("hprof_paths: %s, id size %d, %d instances, %d object arrays, %d roots" %
          (heap.version, heap.id_size, len(heap.instances), len(heap.obj_arrays), len(heap.roots)))
    print("hprof_paths: %d instance(s) of %s" % (len(targets), args.cls))
    paths = shortest_paths(heap, targets)
    for t in targets[:args.max]:
        print("")
        chain = paths.get(t)
        if chain is None:
            state = heap.activity_state(t)
            print("%s: not reachable from any root (garbage the dump kept)%s" %
                  (heap.describe(t), (" [%s]" % state) if state else ""))
            continue
        state = heap.activity_state(t)
        print("%s: reachable, %d step(s)%s:" % (heap.describe(t), len(chain) - 1,
                                                 (" [%s]" % state) if state else ""))
        for i, (obj, label, kind) in enumerate(chain):
            text = heap.describe(obj)
            if kind is not None:
                text = "root (%s): %s" % (heap.root_kind(obj, kind), text)
            print("  %s%s%s" % ("  " * i, text, ("  --" + label + "-->") if label else ""))
        for tag, kind, info in heap.root_info.get(t, []):
            details = heap.root_details(tag, info)
            print("  held as a root: %s%s" % (kind, (", " + details) if details else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
