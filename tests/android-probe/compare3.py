#!/usr/bin/env python3
"""Three-source (or N-source) comparison of the sampling / border-colour cases: Apple fixture vs lavapipe vs an Android (or other) probe run.

Run with:  python3 -I tests/android-probe/compare3.py --apple tests/fixtures/metal-ref/a17pro-ipados27.3 --src lavapipe=OUT_LVP/base --src device=OUT_DEV/base [--tol 2e-3] [--markdown FILE]

--apple DIR  directory that contains stage3/ (manifest.json + stage3/t3sample/*.bin), the reference column.
--src L=DIR  a probe output variant directory (contains stage3/t3sample/*.bin and cases.tsv written by sampling_probe). Repeat; the order is the column order.
Output: one row per (format, filter, address) outside case with the first outside point (-1.5, 1.5) texels of every source, the max abs difference of every source vs Apple over the 15 points, the
partition of the sources into groups that agree, plus the inside cases and a summary. Report only: the exit status is 0 when all inputs could be read (differences are results), 2 for unreadable/missing
input, 3 with --strict when any source differs from Apple. Apple values are ONE device (A17 Pro, iPadOS 27.3) and class observed-hardware; this script never turns them into a requirement.
"""
import argparse, json, os, struct, sys

FORMATS = ["a8unorm", "r8unorm", "rg8unorm", "r16float", "rgba8unorm"]
FILTERS = ["nearest", "linear"]
ADDR = ["clampToZero", "borderTransparentBlack", "borderOpaqueBlack", "borderOpaqueWhite"]
NAMES_OUT = lambda f, fl, a: "sample-%s-%s-addr%d-outside" % (f, fl, a)
NAMES_IN = lambda f, fl: "sample-%s-%s-inside" % (f, fl)


def load_bin(root, cid, npts):
    p = os.path.join(root, "stage3", "t3sample", cid + ".bin")
    try:
        b = open(p, "rb").read()
    except OSError:
        return None
    if len(b) != npts * 16:
        return None
    return [struct.unpack_from("<4f", b, i * 16) for i in range(npts)]


def maxdiff(a, b):
    m = 0.0
    for pa, pb in zip(a, b):
        for x, y in zip(pa, pb):
            if x != x or y != y:          # NaN on either side
                if not (x != x and y != y):
                    return float("inf")
                continue
            m = max(m, abs(x - y))
    return m


def read_meta(d):
    meta = {}
    p = os.path.join(d, "cases.tsv")
    if not os.path.isfile(p):
        return meta
    with open(p, encoding="utf-8") as f:
        hdr = f.readline().rstrip("\n").split("\t")
        for ln in f:
            c = ln.rstrip("\n").split("\t")
            if len(c) == len(hdr):
                r = dict(zip(hdr, c))
                meta[r["case_id"]] = r
    return meta


def fmt4(v):
    return " ".join("%g" % round(x, 3) for x in v)


def groups(vals, tol):
    """partition labels (list of (label, points)) into agreement groups (greedy, first member is the representative)"""
    gs = []
    for lab, pts in vals:
        if pts is None:
            gs.append(([lab + "(missing)"], None))
            continue
        for g in gs:
            if g[1] is not None and maxdiff(g[1], pts) <= tol:
                g[0].append(lab)
                break
        else:
            gs.append(([lab], pts))
    return " | ".join("=".join(g[0]) for g in gs), len(gs)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--apple", required=True)
    ap.add_argument("--src", action="append", default=[], metavar="LABEL=DIR")
    ap.add_argument("--tol", type=float, default=2e-3, help="per-point absolute tolerance (the Apple manifest uses 2e-3 for outside/linear cases)")
    ap.add_argument("--strict", action="store_true", help="exit 3 when any source differs from Apple")
    ap.add_argument("--markdown", help="also write the report to this file")
    a = ap.parse_args()
    if not a.src:
        print("error: at least one --src LABEL=DIR is needed", file=sys.stderr)
        return 2
    srcs = []
    for s in a.src:
        if "=" not in s:
            print("error: --src needs LABEL=DIR, got %r" % s, file=sys.stderr)
            return 2
        lab, d = s.split("=", 1)
        if not os.path.isdir(os.path.join(d, "stage3", "t3sample")):
            print("error: %s has no stage3/t3sample (skipped variant? see %s/SKIPPED.txt)" % (d, d), file=sys.stderr)
            return 2
        srcs.append((lab, d, read_meta(d)))
    try:
        man = json.load(open(os.path.join(a.apple, "stage3", "manifest.json"), encoding="utf-8"))
        cls = {c["id"]: c.get("class", "?") for c in (man.get("cases") if isinstance(man, dict) and "cases" in man else [])}
    except (OSError, ValueError):
        cls = {}
    out = []
    P = out.append
    labels = ["Apple"] + [s[0] for s in srcs]
    P("first outside point (-1.5, 1.5) texels, RGBA; D = max|x - Apple| over the 15 outside points; partition = which sources agree within %g" % a.tol)
    P("%-11s %-7s %-23s %-20s %s %-34s %s" % ("format", "filter", "address", "class", " ".join("%-16s" % l for l in labels), "D vs Apple (" + ", ".join(s[0] for s in srcs) + ")", "partition"))
    n_cases = 0
    n_diff = {s[0]: 0 for s in srcs}
    n_missing = {s[0]: 0 for s in srcs}
    pts_diff = {s[0]: 0 for s in srcs}
    parts = {}
    a8rows = []
    for f in FORMATS:
        for fl in FILTERS:
            for ad in range(4):
                cid = NAMES_OUT(f, fl, ad)
                ap_pts = load_bin(a.apple, cid, 15)
                if ap_pts is None:
                    print("error: Apple fixture %s missing or wrong size" % cid, file=sys.stderr)
                    return 2
                n_cases += 1
                vals = [("Apple", ap_pts)]
                ds = []
                for lab, d, meta in srcs:
                    pts = load_bin(d, cid, 15)
                    vals.append((lab, pts))
                    if pts is None:
                        n_missing[lab] += 1
                        ds.append("missing")
                        continue
                    md = maxdiff(ap_pts, pts)
                    ds.append("%.3g" % md)
                    if md > a.tol:
                        n_diff[lab] += 1
                        pts_diff[lab] += sum(1 for x, y in zip(ap_pts, pts) if maxdiff([x], [y]) > a.tol)
                part, ng = groups(vals, a.tol)
                parts[part] = parts.get(part, 0) + 1
                first = ["%-16s" % (fmt4(p[0]) if p else "-") for _, p in vals]
                row = "%-11s %-7s %-23s %-20s %s %-34s %s" % (f, fl, ADDR[ad], cls.get(cid, "?"), " ".join(first), ", ".join(ds), part)
                P(row)
                if f == "a8unorm":
                    a8rows.append(cid)
    P("")
    P("inside points (5 per case, class documented), max|x - Apple|:")
    for f in FORMATS:
        for fl in FILTERS:
            cid = NAMES_IN(f, fl)
            ap_pts = load_bin(a.apple, cid, 5)
            ds = []
            for lab, d, meta in srcs:
                pts = load_bin(d, cid, 5)
                ds.append("%s=%s" % (lab, "missing" if pts is None else "%.3g" % maxdiff(ap_pts, pts)))
            P("  %-11s %-7s %s" % (f, fl, "  ".join(ds)))
    P("")
    P("per-case configuration recorded by the probe (cases.tsv); A8 cases are listed separately because they go through a swizzled view:")
    for lab, d, meta in srcs:
        if not meta:
            P("  %s: no cases.tsv in %s" % (lab, d))
            continue
        sw = sorted({(m["format"], m["view_swizzle"], m["vk_format"]) for m in meta.values()})
        ext = sorted({(m["ext_swizzle_enabled"], m["ext_custom_enabled"], m["component_mapping_struct"], m["sampler_src"]) for m in meta.values()})
        bk = sorted({m["border_kind"] for m in meta.values()})
        P("  %s: variant=%s" % (lab, next(iter(meta.values()))["variant"]))
        P("      formats/views: " + "; ".join("%s=%s view[%s]" % x for x in sw))
        P("      ext_swizzle_enabled/ext_custom_enabled/mapping_struct/sampler_src: " + "; ".join("/".join(x) for x in ext))
        P("      border kinds: " + ", ".join(bk))
        bad = [c for c, m in meta.items() if not m["status"].startswith("ok")]
        if bad:
            P("      NOT OK cases (%d): %s" % (len(bad), ", ".join("%s(%s)" % (c, meta[c]["status"]) for c in bad[:6])))
    P("")
    P("summary: %d outside cases x %d points" % (n_cases, 15))
    for lab, d, meta in srcs:
        P("  %-12s differs from Apple in %d / %d cases (%d / %d points), missing %d" % (lab, n_diff[lab], n_cases, pts_diff[lab], n_cases * 15, n_missing[lab]))
    for k in sorted(parts, key=lambda k: -parts[k]):
        P("  partition [%s]: %d cases" % (k, parts[k]))
    P("note: Apple = ONE device (A17 Pro, iPadOS 27.3), class observed-hardware, report-only; lavapipe = one software driver; a device difference is a finding to be explained, not by itself a bug in either.")
    text = "\n".join(out)
    print(text)
    if a.markdown:
        with open(a.markdown, "w", encoding="utf-8") as fo:
            fo.write("```\n" + text + "\n```\n")
    if a.strict and any(n_diff[l] or n_missing[l] for l in n_diff):
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
