#!/usr/bin/env python3 -I
"""Does a GPU/driver meet libapplegfx-vulkan's requirements?  Input: a device capability profile (JSON) or a lagfx log (g7-vkdev / g7-probe / g7-gpu-* lines).
Output: a verdict plus the per-feature consequences, from the rules in src/vulkan/instance.c (read-only, stdlib, no device).

  python3 -I tools/caps-verdict.py profile.json              # profile -> verdict (text)
  python3 -I tools/caps-verdict.py --from-log g7_lagfx_N.txt # lagfx log -> profile (printed as JSON with --dump-profile) -> verdict
  python3 -I tools/caps-verdict.py --json ...                # machine-readable verdict
  python3 -I tools/caps-verdict.py --from-log g7_lagfx_N.txt [--cboot g7_cboot_N.txt] [--export-info export-info.txt] --identity
                                                             # ONE line: Android model + SoC + Vulkan name/device id + chip + driver + attribution (tablet recorded or NOT)

Verdicts:
  NATIVE            dynamicRendering present (core 1.3, or VK_KHR_dynamic_rendering with the feature): lagfx_vk_init succeeds.
  LEGACY_ONLY       dynamicRendering absent: init is REFUSED unless LAGFX_VK_LEGACY_RENDERPASS_GPU=1; with it the VkRenderPass path (render_pass.c) is used
                    (limited shapes: no framebuffer fetch, no resolve, 1x samples) - device-verified once on a Galaxy Tab S8 (docs/g7-adreno7xx-compat.md).
  UNSUPPORTED       no Vulkan device / no graphics queue / profile too incomplete to decide (reason says which).
Every report ends with `fallback[area]: path` lines (and a "fallbacks" list in --json): the code path lagfx takes on that profile (render backend, framebuffer fetch, MSAA resolve, Int64, subgroup, ...).
The ONLY hard requirement is dynamicRendering (instance.c vk_init); everything below it is capability-gated (reported as consequences, never as failure).

Profile JSON keys (all optional except api or an extension list): name, device_id, api ("1.1.128"), driver_id, driver, graphics_queue (bool, default true),
device_extensions [..], features {dynamicRendering, shaderInt64, shaderInt16, shaderInt8, shaderFloat16, bufferDeviceAddress, synchronization2, timelineSemaphore,
dynamicRenderingLocalRead, rasterizationOrderColorAttachmentAccess, shaderDemoteToHelperInvocation, subgroupSizeControl, computeFullSubgroups}: 0/1,
subgroup {size, min, max}, formats {b8g8r8a8_storage: 0/1}.  A feature missing from "features" is judged from api/extensions where that is exact (dynamicRendering,
local read) and otherwise reported as UNKNOWN - never guessed.  Optional identity keys: android_device (the Android model line, e.g. "samsung SM-X906B, SDK 33, ..., soc QTI SM8450"),
attribution ("RECORDED" / "NOT_RECORDED"; absent = NOT_RECORDED).  A profile file NAME such as s8-* is a convention of the person who made it, not a recorded fact.
"""
import json
import re
import sys


# Chip ids as the Vulkan deviceID reports them (Mesa freedreno_devices.py + the uploaded logs).  A label for grouping, NOT a statement about the tablet:
# 0x07030002 is commented "Adreno730v3 or Adreno725v1" in Mesa, so the marketing name does not follow from the id alone.
CHIP_IDS = {
    "0x7030001": "FD730 (Adreno 730 id; Qualcomm stock driver and Turnip report the same id)",
    "0x7030002": "FD725 (Mesa comment: 'Adreno730v3 or Adreno725v1'; Turnip prints 'Adreno (TM) 725')",
    "0x44050a31": "Adreno 840 id (Qualcomm stock and Turnip A8xx report the same id)",
}
NOT_RECORDED = "NOT_RECORDED"


def chip_label(device_id):
    return CHIP_IDS.get((device_id or "").lower(), "unknown chip id" if device_id else "n/a")


def android_device_from_export_info(text):
    """the `device=` line of an export-info.txt, or None"""
    m = re.search(r"^device=(.+)$", text or "", re.M)
    return m.group(1).strip() if m else None


def android_device_from_cboot(text):
    """the `device=` option of the VM log's `g7-run-config:` line (written by Henge builds that record the model), or None"""
    m = re.search(r"^g7-run-config: [^\n]*?; device=([^;\n]+)", text or "", re.M)
    return m.group(1).strip() if m else None


def soc_from_device(dev):
    m = re.search(r"\bsoc ([^,;]+)", dev or "")
    return m.group(1).strip() if m and m.group(1).strip() not in ("n/a",) else None


def identity(p):
    """-> dict with the identity fields of a profile; attribution is RECORDED only when an Android device line is present"""
    dev = p.get("android_device")
    return dict(android=dev or NOT_RECORDED, soc=soc_from_device(dev) or NOT_RECORDED, vk_name=p.get("name"), vendor=p.get("vendor_id"),
                device_id=p.get("device_id"), chip=chip_label(p.get("device_id")), api=p.get("api"), driver=p.get("driver"), driver_info=p.get("driver_info"),
                attribution="RECORDED" if dev else NOT_RECORDED)


def identity_line(p, verdict=None):
    i = identity(p)
    q = lambda v: "n/a" if v in (None, "") else str(v).replace('"', "'")
    return ('g7-identity: android="%s" soc="%s" vk_name="%s" vendor=%s device_id=%s chip="%s" api=%s driver="%s" driver_info="%s" attribution=%s%s'
            % (q(i["android"]), q(i["soc"]), q(i["vk_name"]), q(i["vendor"]), q(i["device_id"]), q(i["chip"]), q(i["api"]), q(i["driver"]), q(i["driver_info"]), i["attribution"],
               "" if verdict is None else " verdict=" + verdict))


def ver(s):
    m = re.match(r"(\d+)\.(\d+)(?:\.(\d+))?", s or "")
    return (int(m.group(1)), int(m.group(2)), int(m.group(3) or 0)) if m else None


def tri(p, key):
    v = p.get("features", {}).get(key)
    return None if v is None else bool(v)


def evaluate(p):
    api = ver(p.get("api")); ext = set(p.get("device_extensions") or [])
    res = dict(name=p.get("name"), device_id=p.get("device_id"), api=p.get("api"), consequences=[], notes=[], identity=identity(p))
    if not p.get("graphics_queue", True):
        res.update(verdict="UNSUPPORTED", reason="no graphics queue (instance.c: init refuses)"); return res
    if api is None and not ext:
        res.update(verdict="UNSUPPORTED", reason="profile has neither api nor extension list: cannot decide"); return res
    # --- the one hard requirement
    dyn = tri(p, "dynamicRendering")
    if dyn is None:   # exact inference: core in 1.3, else the extension (the feature bit then comes with it only if the driver enables it: say so)
        if api and api >= (1, 3, 0): dyn, how = True, "api >= 1.3 (core)"
        elif "VK_KHR_dynamic_rendering" in ext: dyn, how = True, "VK_KHR_dynamic_rendering listed (feature bit not in the profile: confirm with g7-probe)"
        elif api is not None: dyn, how = False, "api < 1.3 and no VK_KHR_dynamic_rendering"
        else: dyn, how = None, "unknown"
    else: how = "profile feature bit"
    if dyn is None:
        res.update(verdict="UNSUPPORTED", reason="dynamicRendering cannot be decided (no feature bit, no api)"); return res
    res["dynamicRendering"] = "%s (%s)" % ("present" if dyn else "ABSENT", how)
    if dyn:
        res["verdict"] = "NATIVE"
    else:
        res["verdict"] = "LEGACY_ONLY"
        res["required_env"] = "LAGFX_VK_LEGACY_RENDERPASS_GPU=1"
        res["notes"].append("without that env lagfx_vk_init refuses and the host falls back to its built-in gfx device")
    c = res["consequences"]
    # --- capability-gated consequences (instance.c / docs/g7-adreno7xx-compat.md section 1-2)
    if api and api < (1, 2, 0): c.append("api < 1.2: legacy feature chain (instance.c legacy_feat), depth/stencil resolve only via VK_KHR_depth_stencil_resolve + create_renderpass2, BDA only via VK_KHR_buffer_device_address")
    if api and api < (1, 3, 0): c.append("api < 1.3: static depth/stencil/cull state unless VK_EXT_extended_dynamic_state (%s)" % ("listed" if "VK_EXT_extended_dynamic_state" in ext else "NOT listed"))
    for key, text in (("shaderInt64", "shaderInt64 absent: Int64 narrowing fallback (t_narrow64); atomic64 gated off; shaders that cannot narrow are refused"),
                      ("shaderInt8", "shaderInt8 absent: shaders needing int8 are refused"), ("shaderFloat16", "shaderFloat16 absent: half-float shaders are refused"),
                      ("bufferDeviceAddress", "bufferDeviceAddress absent: M2 argument-buffer flattening unavailable"),
                      ("shaderDemoteToHelperInvocation", "demote absent: discard translated without demote semantics")):
        v = tri(p, key)
        if v is False: c.append(text)
        elif v is None: c.append("%s: UNKNOWN (not in the profile)" % key)
    lr = tri(p, "dynamicRenderingLocalRead")
    if lr is None: lr = ("VK_KHR_dynamic_rendering_local_read" in ext) or (api is not None and api >= (1, 4, 0)) or None
    if lr is False or lr is None and api is not None and api < (1, 4, 0): c.append("no dynamicRenderingLocalRead: framebuffer-fetch pipelines use the legacy input-attachment path (needs the render-pass path) or are refused / split per primitive (fbf_split_plan)")
    ro = tri(p, "rasterizationOrderColorAttachmentAccess")
    if ro is False or (ro is None and not ({"VK_EXT_rasterization_order_attachment_access", "VK_ARM_rasterization_order_attachment_access"} & ext)): c.append("no rasterization-order attachment access: raster-order-group shaders use the serialising fallback")
    sg = p.get("subgroup") or {}
    if sg:
        if sg.get("min") is not None and sg.get("max") is not None and not (sg["min"] <= 32 <= sg["max"]): c.append("32-lane subgroup cannot be pinned (min=%s max=%s): lane-mapped tile kernels are emulated or skipped" % (sg["min"], sg["max"]))
        elif not tri(p, "subgroupSizeControl"): c.append("subgroupSizeControl absent: 32 lanes cannot be pinned")
    if (p.get("formats") or {}).get("b8g8r8a8_storage") == 0: c.append("B8G8R8A8 storage image unsupported: R8G8B8A8 view of the same memory is used")
    res["_lr"] = bool(lr) if lr is not None else False
    res["fallbacks"] = [dict(area=a, path=b, detail=d) for a, b, d in fallbacks(p, res)]
    del res["_lr"]
    if api and api >= (1, 3, 0) and not dyn: res["notes"].append("api >= 1.3 but the dynamicRendering feature bit is 0: the driver exposes the version without enabling the feature")
    return res


def fallbacks(p, res):
    """-> [(area, path, detail)]: which code path lagfx takes on this profile, from the same rules as instance.c / render_pass.c / pipeline_build.c.  UNKNOWN is printed where the profile cannot decide."""
    api = ver(p.get("api")); ext = set(p.get("device_extensions") or []); out = []
    legacy = res.get("verdict") == "LEGACY_ONLY"
    if res.get("verdict") == "UNSUPPORTED": return [("init", "REFUSED", res.get("reason", ""))]
    if legacy:
        out.append(("render backend", "LEGACY VkRenderPass + VkFramebuffer (render_pass.c)", "init needs LAGFX_VK_LEGACY_RENDERPASS_GPU=1, else refused; pipelines use lagfx_vk_render_pass_compat, framebuffers are cached and forgotten with their views"))
    else:
        out.append(("render backend", "DYNAMIC vkCmdBeginRendering", "default; LAGFX_VK_FORCE_LEGACY_RENDERPASS=1 would pick the legacy backend (test seam)"))
    lr = res.get("_lr")
    if legacy:
        out.append(("framebuffer fetch", "LEGACY input attachments of the one subpass (fetch_mask, GENERAL layout)", "single-sample only, no rasterization-order guarantee: overlapping draws are split (fbf_split_plan); LAGFX_VK_LEGACY_FETCH=0 refuses them instead"))
        out.append(("MSAA colour resolve", "LEGACY subpass pResolveAttachments (implicit: average for float/normalised, sample 0 for integer)", "other requested resolve modes are refused (LAGFX_LR_RESOLVE)"))
        if api is not None and api >= (1, 2, 0): ds = "core vkCreateRenderPass2 (VkSubpassDescriptionDepthStencilResolve)"
        elif {"VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2"} <= ext: ds = "VK_KHR_depth_stencil_resolve + VK_KHR_create_renderpass2 (KHR entry points)"
        elif ext: ds = "NOT AVAILABLE: depth/stencil resolve refused (extensions not both listed)"
        else: ds = "UNKNOWN (no extension list in the profile)"
        out.append(("MSAA depth/stencil resolve", ds, "device must also list the requested modes (lagfx_vk_ds_resolve_ok)"))
    else:
        if lr: out.append(("framebuffer fetch", "DYNAMIC rendering local read", "attachments in the RENDERING_LOCAL_READ layout; multisampled fetch only where the device reports it"))
        else: out.append(("framebuffer fetch", "NONE on the dynamic backend", "fetch pipelines refused (no_local_read) or split per primitive (fbf_split_plan)"))
        out.append(("MSAA colour resolve", "DYNAMIC resolveImageView", "resolve mode as requested"))
    i64 = tri(p, "shaderInt64")
    out.append(("Int64", "native" if i64 else ("NARROWING (t_narrow64; shaders that cannot narrow are refused: 'Int64 narrowing refusal')" if i64 is False else "UNKNOWN"), "atomic64 gated off when shaderInt64 is absent"))
    for key, nm in (("shaderInt16", "Int16"), ("shaderInt8", "Int8"), ("shaderFloat16", "Float16")):
        v = tri(p, key); out.append((nm, "native" if v else ("REFUSED per pipeline (stub_missing_cap_*)" if v is False else "UNKNOWN"), "no narrowing fallback"))
    sg = p.get("subgroup") or {}
    if sg and sg.get("min") is not None and sg.get("max") is not None:
        pin = sg["min"] <= 32 <= sg["max"] and bool(tri(p, "subgroupSizeControl"))
        out.append(("subgroup 32 lanes", "pinned via VK_EXT_subgroup_size_control" if pin else "EMULATED at the native width, or tile kernel skipped (tile-simd-plan)", "size=%s min=%s max=%s" % (sg.get("size"), sg["min"], sg["max"])))
    else: out.append(("subgroup 32 lanes", "UNKNOWN (no subgroup data in the profile)", ""))
    ro = tri(p, "rasterizationOrderColorAttachmentAccess")
    if ro is None: ro = bool({"VK_EXT_rasterization_order_attachment_access", "VK_ARM_rasterization_order_attachment_access"} & ext) or None
    out.append(("raster order (fetch)", "hardware ordering (EXT/ARM)" if ro and not legacy else "SPLIT overlapping draws (no ordering guarantee)", "legacy backend never has the EXT ordering" if legacy else ""))
    if api is not None and api < (1, 3, 0): out.append(("dynamic depth/stencil/cull state", "VK_EXT_extended_dynamic_state (EDS1 table)" if "VK_EXT_extended_dynamic_state" in ext else "STATIC pipeline state", "pipelines are rebuilt per state"))
    b = (p.get("formats") or {}).get("b8g8r8a8_storage")
    out.append(("BGRA8 storage image", "native" if b == 1 else ("R8G8B8A8 view of the same memory" if b == 0 else "UNKNOWN"), ""))
    return out


def profile_from_log(text):
    p = dict(device_extensions=[], features={}, subgroup={}, formats={}, graphics_queue=True)
    m = re.search(r"g7-vkdev: id name='([^']*)'.*? device=(0x[0-9a-fA-F]+) api=([0-9.]+)(?: driverVersion=\S+)?(?: driverName='([^']*)')?.*?(?:driverID=(\d+))?", text)
    if not m: return None
    p["name"], p["device_id"], p["api"], p["driver"] = m.group(1), m.group(2), m.group(3), m.group(4)
    idline = re.search(r"g7-vkdev: id [^\n]*", text).group(0)   # the whole id line: vendor / driverInfo / driverID are read from it (the lazy pattern above stops early)
    for key, rx in (("vendor_id", r" vendor=(0x[0-9a-fA-F]+)"), ("driver_info", r" driverInfo='([^']*)'")):
        mm = re.search(rx, idline)
        if mm: p[key] = mm.group(1)
    mm = re.search(r" driverID=(\d+)", idline)
    if mm: p["driver_id"] = int(mm.group(1))
    exts = set()
    for mm in re.finditer(r"g7-vkdev: exts n=\d+ part=\d+/\d+ ([^\n]*)", text):
        for t in mm.group(1).split():
            if t.startswith("VK_"): exts.add(t.split("/")[0])
    p["device_extensions"] = sorted(exts)
    pr = re.search(r"g7-probe: ([^\n]*)", text)
    if pr:
        pl = pr.group(1)
        d13 = re.search(r"v13\{dynr=(\d)", pl); de = re.search(r"ext\{dynr=(\d)", pl)
        if d13 or de: p["features"]["dynamicRendering"] = int((d13 and d13.group(1) == "1") or (de and de.group(1) == "1"))
        for key, rx in (("shaderFloat16", r"f16=(\d)"), ("shaderInt8", r"i8=(\d)"), ("bufferDeviceAddress", r"bda=(\d)")):
            mm = re.search(rx, pl)
            if mm: p["features"][key] = int(mm.group(1))
        sy = re.search(r"v13\{[^}]*sync2=(\d)", pl)
        if sy: p["features"]["synchronization2"] = int(sy.group(1))
    cp = re.search(r"g7-gpu-caps: enabled=\[([^\]]*)\] missing=\[([^\]]*)\]", text)
    if cp:
        en, mi = set(cp.group(1).split(",")), set(cp.group(2).split(","))
        for key, name in (("shaderInt64", "int64"), ("shaderInt16", "int16"), ("shaderInt8", "int8"), ("shaderFloat16", "float16"), ("shaderDemoteToHelperInvocation", "demote")):
            if name in en: p["features"][key] = 1
            elif name in mi: p["features"][key] = 0
    ft = re.search(r"g7-gpu-feat: local_read_enabled=(\d) raster_order_enabled=(\d)", text)
    if ft:
        p["features"]["dynamicRenderingLocalRead"] = int(ft.group(1)); p["features"]["rasterizationOrderColorAttachmentAccess"] = int(ft.group(2))
    sg = re.search(r"g7-gpu-feat: subgroup size=(\d+) min=(\d+) max=(\d+) via=\S+ subgroupSizeControl=(\d)", text)
    if sg:
        p["subgroup"] = dict(size=int(sg.group(1)), min=int(sg.group(2)), max=int(sg.group(3))); p["features"]["subgroupSizeControl"] = int(sg.group(4))
    return p


def main(argv):
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("path"); ap.add_argument("--from-log", action="store_true"); ap.add_argument("--json", action="store_true"); ap.add_argument("--dump-profile", action="store_true")
    ap.add_argument("--identity", action="store_true", help="print only the one-line g7-identity record (Android model, SoC, Vulkan name/device id, chip, driver, attribution)")
    ap.add_argument("--export-info", help="export-info.txt of the same run: its device= line becomes android_device")
    ap.add_argument("--cboot", help="g7_cboot_N.txt of the same run: the device= option of its g7-run-config line becomes android_device (export-info wins when both exist)")
    a = ap.parse_args(argv)
    if a.from_log:
        with open(a.path, errors="replace") as f: p = profile_from_log(f.read(1 << 22))
        if p is None: print("UNSUPPORTED: no g7-vkdev id line in the log (GPU execution was OFF or Vulkan init never ran)"); return 2
        dev = None
        for path, fn in ((a.cboot, android_device_from_cboot), (a.export_info, android_device_from_export_info)):   # export-info last: it wins
            if path:
                with open(path, errors="replace") as f: dev = fn(f.read(1 << 22)) or dev
        if dev: p["android_device"] = dev
        if a.dump_profile: print(json.dumps(p, indent=1)); return 0
    else:
        with open(a.path) as f: p = json.load(f)
    r = evaluate(p)
    if a.identity: print(identity_line(p, r["verdict"])); return 0 if r["verdict"] != "UNSUPPORTED" else 2
    if a.json: print(json.dumps(r, indent=1)); return 0 if r["verdict"] != "UNSUPPORTED" else 2
    print("%s  [%s api=%s id=%s]" % (r["verdict"], r.get("name"), r.get("api"), r.get("device_id")))
    print("  " + identity_line(p))
    for k in ("reason", "dynamicRendering", "required_env"):
        if r.get(k): print("  %s: %s" % (k, r[k]))
    for n in r["notes"]: print("  note: " + n)
    for c in r["consequences"]: print("  - " + c)
    for f in r.get("fallbacks", []): print("  fallback[%s]: %s%s" % (f["area"], f["path"], " (%s)" % f["detail"] if f["detail"] else ""))
    return 0 if r["verdict"] != "UNSUPPORTED" else 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
