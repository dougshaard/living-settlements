# Reads Kenshi data files (FCS format) and lists the items named in the
# "construction" list of BUILDING records and in the "cost" list of RESEARCH
# records. Read only. Usage: python -I fcs_items.py <file> [<file> ...]
import struct, sys, io

BUILDING, ITEM, RESEARCH = 0, 4, 21   # filled from Enums.h by the caller


class R(object):
    def __init__(self, data):
        self.d = data
        self.p = 0

    def i(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def f(self, n=1):
        self.p += 4 * n

    def b(self):
        self.p += 1

    def s(self):
        n = self.i()
        if n < 0 or n > 1 << 20:
            raise ValueError("bad string length %d at %d" % (n, self.p))
        v = self.d[self.p:self.p + n]
        self.p += n
        return v.decode("utf-8", "replace")


def read(path, names, build, cost):
    r = R(io.open(path, "rb").read())
    ftype = r.i()
    if ftype == 17:
        hlen = r.i()
        r.p += hlen
    elif ftype == 16:
        r.i()            # version
        r.s(); r.s(); r.s(); r.s()
    else:
        raise ValueError("unknown file type %d" % ftype)
    r.i()                # last id
    count = r.i()
    for _ in range(count):
        r.i()            # instance count
        typ = r.i()
        r.i()            # id
        name = r.s()
        sid = r.s()
        r.i()            # save data
        for _ in range(r.i()):
            r.s(); r.b()
        for _ in range(r.i()):
            r.s(); r.f()
        for _ in range(r.i()):
            r.s(); r.i()
        for _ in range(r.i()):
            r.s(); r.f(3)
        for _ in range(r.i()):
            r.s(); r.f(4)
        for _ in range(r.i()):
            r.s(); r.s()
        for _ in range(r.i()):
            r.s(); r.s()
        for _ in range(r.i()):
            cat = r.s()
            for _ in range(r.i()):
                target = r.s()
                r.i(); r.i(); r.i()
                if typ == BUILDING and cat == "construction":
                    build[target] = build.get(target, 0) + 1
                elif typ == RESEARCH and cat == "cost":
                    cost[target] = cost.get(target, 0) + 1
        for _ in range(r.i()):
            r.s(); r.s(); r.f(3); r.f(4)
            for _ in range(r.i()):
                r.s()
        if name:
            names[sid] = (name, typ)
    return count


if __name__ == "__main__":
    BUILDING, ITEM, RESEARCH = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
    names, build, cost = {}, {}, {}
    for path in sys.argv[4:]:
        try:
            n = read(path, names, build, cost)
            print("%s: %d records" % (path.replace("\\", "/").split("/")[-1], n))
        except Exception as e:
            print("%s: FAILED %s" % (path, e))
    for title, d in (("CONSTRUCTION", build), ("RESEARCH COST", cost)):
        print("== %s: %d item(s)" % (title, len(d)))
        for sid in sorted(d, key=lambda k: names.get(k, (k, 0))[0]):
            nm, typ = names.get(sid, ("?", -1))
            print("  %-34s used by %4d   [%s, type %d]" % (nm, d[sid], sid, typ))
