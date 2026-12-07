# Offline dump of Kenshi data records (FCS format). Read only.
# Usage: python -I fcs_dump.py <mode> <arg> <file> [<file> ...]
#   name <substring>   records whose name contains the substring (case-insens.)
#   sid <stringID>     the record with that stringID
#   type <n>           names of every record of that type
import struct, sys, io


class R(object):
    def __init__(self, data):
        self.d = data
        self.p = 0

    def i(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def fl(self):
        v = struct.unpack_from("<f", self.d, self.p)[0]
        self.p += 4
        return v

    def b(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def s(self):
        n = self.i()
        if n < 0 or n > 1 << 20:
            raise ValueError("bad string length %d at %d" % (n, self.p))
        v = self.d[self.p:self.p + n]
        self.p += n
        return v.decode("utf-8", "replace")


def read(path, out):
    r = R(io.open(path, "rb").read())
    ftype = r.i()
    if ftype == 17:
        hlen = r.i()
        r.p += hlen
    elif ftype == 16:
        r.i()
        r.s(); r.s(); r.s(); r.s()
    else:
        raise ValueError("unknown file type %d" % ftype)
    r.i()
    count = r.i()
    for _ in range(count):
        rec = {"bools": {}, "floats": {}, "ints": {}, "strings": {}, "files": {}, "refs": {}}
        r.i()
        rec["type"] = r.i()
        r.i()
        rec["name"] = r.s()
        rec["sid"] = r.s()
        r.i()
        for _ in range(r.i()):
            k = r.s(); rec["bools"][k] = r.b()
        for _ in range(r.i()):
            k = r.s(); rec["floats"][k] = r.fl()
        for _ in range(r.i()):
            k = r.s(); rec["ints"][k] = r.i()
        for _ in range(r.i()):
            r.s(); r.p += 12
        for _ in range(r.i()):
            r.s(); r.p += 16
        for _ in range(r.i()):
            k = r.s(); rec["strings"][k] = r.s()
        for _ in range(r.i()):
            k = r.s(); rec["files"][k] = r.s()
        for _ in range(r.i()):
            cat = r.s()
            lst = []
            for _ in range(r.i()):
                target = r.s()
                a = r.i(); b = r.i(); c = r.i()
                lst.append((target, a, b, c))
            rec["refs"][cat] = lst
        for _ in range(r.i()):
            r.s(); r.s(); r.p += 28
            for _ in range(r.i()):
                r.s()
        # later files override/extend earlier ones
        old = out.get(rec["sid"])
        if old is None:
            out[rec["sid"]] = rec
        else:
            for part in ("bools", "floats", "ints", "strings", "files", "refs"):
                old[part].update(rec[part])
            if rec["name"]:
                old["name"] = rec["name"]


def show(rec, recs):
    print("=== %s  [%s] type %d" % (rec["name"], rec["sid"], rec["type"]))
    for part in ("bools", "ints", "floats", "strings"):
        for k in sorted(rec[part]):
            v = rec[part][k]
            if part == "strings" and len(v) > 80:
                v = v[:80] + "..."
            print("   %-8s %-32s = %s" % (part[:-1], k, v))
    for cat in sorted(rec["refs"]):
        for (t, a, b, c) in rec["refs"][cat]:
            nm = recs[t]["name"] if t in recs else "?"
            print("   ref     %-24s -> %s [%s] (%d,%d,%d)" % (cat, nm, t, a, b, c))


if __name__ == "__main__":
    mode, arg = sys.argv[1], sys.argv[2]
    recs = {}
    for path in sys.argv[3:]:
        read(path, recs)
    if mode == "name":
        for sid in sorted(recs):
            if arg.lower() in recs[sid]["name"].lower():
                show(recs[sid], recs)
    elif mode == "sid":
        if arg in recs:
            show(recs[arg], recs)
    elif mode == "type":
        t = int(arg)
        for sid in sorted(recs, key=lambda k: recs[k]["name"]):
            if recs[sid]["type"] == t:
                print("%-40s [%s]" % (recs[sid]["name"], sid))
    elif mode == "namelist":
        # names only, of a type given after a colon: "<substring>:<type>"
        sub, t = arg.split(":")
        for sid in sorted(recs, key=lambda k: recs[k]["name"]):
            if recs[sid]["type"] == int(t) and sub.lower() in recs[sid]["name"].lower():
                print("%-40s [%s]" % (recs[sid]["name"], sid))
