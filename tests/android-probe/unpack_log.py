#!/usr/bin/env python3
"""Rebuild a sampling_probe output directory from a stdout log made with `sampling_probe -t` (for launchers that only capture stdout, e.g. a packaged-binary runner).
Run with:  python3 -I tests/android-probe/unpack_log.py LOGFILE OUTDIR
Reads the lines `sbp-bin:`, `sbp-case:`, `sbp-info:`; any other line (launcher headers, the human table) is ignored. Creates OUTDIR/<variant>/stage3/t3sample/<id>.bin, OUTDIR/<variant>/cases.tsv,
OUTDIR/driver-info.json. Exit 0 when at least one .bin was written and every hex line had a valid length, else 2."""
import os, sys

def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    log, out = argv[1], argv[2]
    nbin = nbad = 0
    cases = {}
    info = []
    with open(log, encoding="utf-8", errors="replace") as f:
        for ln in f:
            ln = ln.rstrip("\r\n")
            if ln.startswith("sbp-bin: "):
                parts = ln[len("sbp-bin: "):].split(" ")
                if len(parts) != 3:
                    nbad += 1
                    continue
                var, cid, hx = parts
                try:
                    data = bytes.fromhex(hx)
                except ValueError:
                    nbad += 1
                    continue
                npts = 5 if cid.endswith("-inside") else 15
                if len(data) != npts * 16 or "/" in var or "/" in cid or ".." in cid:
                    nbad += 1
                    continue
                d = os.path.join(out, var, "stage3", "t3sample")
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, cid + ".bin"), "wb") as fo:
                    fo.write(data)
                nbin += 1
            elif ln.startswith("sbp-case: "):
                row = ln[len("sbp-case: "):]
                var = row.split("\t", 1)[0]
                cases.setdefault(var, []).append(row)
            elif ln.startswith("sbp-info: "):
                info.append(ln[len("sbp-info: "):])
    # the header row has the first field "variant"; each variant's table gets it
    hdr = cases.get("variant", [None])[0]
    for var, rows in cases.items():
        if var == "variant":
            continue
        os.makedirs(os.path.join(out, var), exist_ok=True)
        with open(os.path.join(out, var, "cases.tsv"), "w", encoding="utf-8") as fo:
            if hdr:
                fo.write(hdr + "\n")
            fo.write("\n".join(rows) + "\n")
    if info:
        os.makedirs(out, exist_ok=True)
        with open(os.path.join(out, "driver-info.json"), "w", encoding="utf-8") as fo:
            fo.write("\n".join(info) + "\n")
    print("unpack_log: %d .bin files, %d bad lines, variants: %s" % (nbin, nbad, ", ".join(sorted(v for v in cases if v != "variant")) or "-"))
    return 0 if nbin and not nbad else 2

if __name__ == "__main__":
    sys.exit(main(sys.argv))
