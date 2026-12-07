#!/usr/bin/env python3
"""Build a cross-library call graph from logs/edges-all.tsv and report SCCs.

Edges come from Ghidra (scripts/CallEdges.java): one EDGE line per (caller,
callee) pair, with a LIB header per program.  Classification rule:

  callee name starts with "FUN_"  or is defined by the calling library
      -> internal edge (same library)
  otherwise -> external edge, resolved through the export tables; a name
      exported by several libraries produces one edge per exporter
      (over-approximation, which is what we want when hunting cycles)
"""
import subprocess, sys
from collections import defaultdict

LIBS = {
    "libIMGegl.so": "$BLOBS/gpu/libIMGegl.so",
    "libGLESv2_mtk.so": "$BLOBS/gpu/egl/libGLESv2_mtk.so",
    "libpvrANDROID_WSEGL.so": "$BLOBS/gpu/libpvrANDROID_WSEGL.so",
    "libEGL_mtk.so": "$BLOBS/gpu/egl/libEGL_mtk.so",
    "libsrv_um.so": "$BLOBS/gpu/libsrv_um.so",
    "libEGL.so": "blobs/libegl_aosp/libEGL.so",
    "libsurfaceflinger.so": "blobs/aosp/libsurfaceflinger.so",
    "libhwui.so": "blobs/aosp/libhwui.so",
}


def symbols(path, flag):
    out = subprocess.run(["readelf", "-sW", flag, path], capture_output=True, text=True).stdout
    defined, exported = set(), set()
    for line in out.splitlines():
        f = line.split()
        if len(f) >= 8 and f[3] == "FUNC" and f[6] != "UND":
            nm = f[7].split("@")[0]
            defined.add(nm)
            if flag == "--dyn-syms" and f[4] in ("GLOBAL", "WEAK"):
                exported.add(nm)
    return defined, exported


def main(edgefile):
    defined, exported = {}, defaultdict(set)
    for lib, path in LIBS.items():
        d, e = symbols(path, "--dyn-syms")
        d2, _ = symbols(path, "--syms")
        defined[lib] = d | d2
        for nm in e:
            exported[nm].add(lib)

    g = defaultdict(set)
    nodes, cross, unresolved = set(), 0, defaultdict(int)
    cur = None
    for line in open(edgefile):
        f = line.rstrip("\n").split("\t")
        if f[0] == "LIB":
            cur = f[1]
            continue
        if f[0] != "EDGE" or cur not in defined:
            continue
        caller, callee = f[1], f[2].split("@")[0]
        nodes.add((cur, caller))
        if callee.startswith("FUN_") or callee in defined[cur]:
            if callee != caller:
                g[(cur, caller)].add((cur, callee))
            nodes.add((cur, callee))
        else:
            tg = exported.get(callee)
            if tg:
                for t in tg:
                    if t == cur and callee == caller:
                        continue
                    g[(cur, caller)].add((t, callee))
                    nodes.add((t, callee))
                    cross += 1
            else:
                unresolved[callee] += 1

    print("libs=%d nodes=%d edges=%d cross-edges=%d unresolved-names=%d"
          % (len(defined), len(nodes), sum(map(len, g.values())), cross, len(unresolved)))

    idx, low, on, st = {}, {}, set(), []
    sccs, counter = [], [0]
    sys.setrecursionlimit(1000000)

    def sc(v):
        idx[v] = low[v] = counter[0]
        counter[0] += 1
        st.append(v)
        on.add(v)
        for w in g.get(v, ()):
            if w not in idx:
                sc(w)
                low[v] = min(low[v], low[w])
            elif w in on:
                low[v] = min(low[v], idx[w])
        if low[v] == idx[v]:
            comp = []
            while True:
                w = st.pop()
                on.discard(w)
                comp.append(w)
                if w == v:
                    break
            sccs.append(comp)

    for v in list(nodes):
        if v not in idx:
            sc(v)

    big = [s for s in sccs if len(s) > 1]
    print("SCC>1: %d" % len(big))
    for s in big:
        libs = {l for l, _ in s}
        print("---- %s size=%d %s" % ("CROSS-LIB" if len(libs) > 1 else "intra", len(s), sorted(libs)))
        for l, n in sorted(s)[:15]:
            print("     %-24s %s" % (l, n))
        if len(s) > 15:
            print("     ... +%d" % (len(s) - 15))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "logs/edges-all.tsv")
