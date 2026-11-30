import importlib.util, json, os, subprocess, sys, tempfile, unittest
R = os.path.join(os.path.dirname(__file__), "..", "..")
spec = importlib.util.spec_from_file_location("cv", os.path.join(R, "tools", "caps-verdict.py")); cv = importlib.util.module_from_spec(spec); spec.loader.exec_module(cv)
def prof(n): return json.load(open(os.path.join(R, "tools", "caps-profiles", n + ".json")))

class T(unittest.TestCase):
    def test_s8_stock_needs_legacy(self):
        r = cv.evaluate(prof("s8-adreno730-stock"))
        self.assertEqual(r["verdict"], "LEGACY_ONLY"); self.assertEqual(r["required_env"], "LAGFX_VK_LEGACY_RENDERPASS_GPU=1")
        t = " ".join(r["consequences"]); self.assertIn("shaderInt64 absent", t); self.assertIn("32-lane", t); self.assertIn("dynamicRenderingLocalRead", t)
    def test_fallbacks_per_profile(self):
        fb = lambda n: {f["area"]: f["path"] for f in cv.evaluate(prof(n))["fallbacks"]}
        a = fb("s8-adreno730-stock")
        self.assertIn("LEGACY VkRenderPass", a["render backend"]); self.assertIn("input attachments", a["framebuffer fetch"]); self.assertIn("subpass pResolveAttachments", a["MSAA colour resolve"])
        self.assertIn("NARROWING", a["Int64"]); self.assertIn("EMULATED", a["subgroup 32 lanes"]); self.assertIn("EDS1", a["dynamic depth/stencil/cull state"])
        self.assertTrue(any(k in a["MSAA depth/stencil resolve"] for k in ("VK_KHR_depth_stencil_resolve", "NOT AVAILABLE", "UNKNOWN")))
        for n in ("s8-adreno730-turnip", "adreno7030002-turnip-a8"):
            b = fb(n); self.assertIn("DYNAMIC vkCmdBeginRendering", b["render backend"], n); self.assertIn("MSAA colour resolve", b)
        code, out = self.run_cli(os.path.join(R, "tools", "caps-profiles", "s8-adreno730-stock.json")); self.assertIn("fallback[render backend]: LEGACY VkRenderPass", out)
    def test_turnip_native(self):
        for n in ("s8-adreno730-turnip", "adreno7030002-turnip-a8", "a840-stock"):
            self.assertEqual(cv.evaluate(prof(n))["verdict"], "NATIVE", n)
    def test_725_vs_730_chip_id_is_carried(self):
        self.assertEqual(prof("adreno7030002-turnip-a8")["device_id"], "0x7030002"); self.assertEqual(prof("s8-adreno730-stock")["device_id"], "0x7030001")
    def test_extension_only_dynamic_rendering(self):
        r = cv.evaluate(dict(api="1.1.128", device_extensions=["VK_KHR_dynamic_rendering"]))
        self.assertEqual(r["verdict"], "NATIVE"); self.assertIn("confirm with g7-probe", r["dynamicRendering"])
    def test_feature_bit_wins_over_version(self):
        r = cv.evaluate(dict(api="1.3.0", features=dict(dynamicRendering=0)))
        self.assertEqual(r["verdict"], "LEGACY_ONLY"); self.assertTrue(any("version without enabling" in n for n in r["notes"]))
    def test_undecidable_and_no_queue(self):
        self.assertEqual(cv.evaluate({})["verdict"], "UNSUPPORTED")
        self.assertEqual(cv.evaluate(dict(api="1.4.0", graphics_queue=False))["verdict"], "UNSUPPORTED")
        self.assertEqual(cv.evaluate(dict(device_extensions=["VK_KHR_swapchain"]))["verdict"], "UNSUPPORTED")
    def test_unknown_not_guessed(self):
        r = cv.evaluate(dict(api="1.4.0")); self.assertTrue(any("shaderInt64: UNKNOWN" in c for c in r["consequences"]))
    def test_from_log_roundtrip(self):
        log = ("LAGFX [WARN] g7-vkdev: id name='X 725' type=integrated vendor=0x5143 device=0x7030002 api=1.1.128 driverVersion=0x1 driverName='D' driverInfo='i' driverID=0 conformance=1\n"
               "LAGFX [WARN] g7-vkdev: exts n=1 part=1/1 VK_KHR_swapchain/70\nLAGFX [INFO] g7-probe: api=1.1.128 v12{f16=0 i8=0 sb8=0 bda=0} v11{sb16=1} v13{dynr=0 sync2=0} ext{dynr=0 bda=0 sync2=0}\n")
        p = cv.profile_from_log(log); self.assertEqual(p["device_id"], "0x7030002"); self.assertEqual(p["features"]["dynamicRendering"], 0)
        self.assertEqual(cv.evaluate(p)["verdict"], "LEGACY_ONLY"); self.assertIsNone(cv.profile_from_log("nothing"))
    # --- identity record (task #21): Android model + SoC + Vulkan name/device id + chip + driver in one line; the tablet is never guessed
    LOG730 = ("LAGFX [WARN] g7-vkdev: id name='Adreno (TM) 730' type=integrated vendor=0x5143 device=0x7030001 api=1.1.128 driverVersion=0x80267062 driverName='Qualcomm Technologies Inc. Adreno Vulkan Driver' driverInfo='Driver Build: 0c393b63cf' driverID=8 conformance=1.2.7.2\n"
              "LAGFX [WARN] g7-vkdev: exts n=1 part=1/1 VK_KHR_swapchain/70\nLAGFX [INFO] g7-probe: api=1.1.128 v12{f16=0 i8=0 sb8=0 bda=0} v11{sb16=1} v13{dynr=0 sync2=0} ext{dynr=0 bda=0 sync2=0}\n")
    def run_cli(self, *args):
        r = subprocess.run([sys.executable, "-I", os.path.join(R, "tools", "caps-verdict.py"), *args], capture_output=True, text=True); return r.returncode, r.stdout
    def test_profiles_never_claim_a_tablet(self):
        for n in ("s8-adreno730-stock", "s8-adreno730-turnip", "adreno7030002-turnip-a8", "a840-stock"):
            p = prof(n); self.assertEqual(p["attribution"], "NOT_RECORDED", n); self.assertNotIn("android_device", p, n)
            i = cv.evaluate(p)["identity"]; self.assertEqual((i["attribution"], i["android"], i["soc"]), ("NOT_RECORDED",) * 3, n)
            self.assertIn("attribution=NOT_RECORDED", cv.identity_line(p))
    def test_chip_labels(self):
        self.assertIn("FD730", cv.chip_label("0x7030001")); self.assertIn("Adreno730v3 or Adreno725v1", cv.chip_label("0x7030002"))
        self.assertEqual(cv.chip_label("0x7030002"), cv.chip_label("0X7030002")); self.assertEqual(cv.chip_label("0x1234"), "unknown chip id"); self.assertEqual(cv.chip_label(None), "n/a")
    def test_device_line_parsers(self):
        self.assertEqual(cv.android_device_from_export_info("a=1\ndevice=samsung SM-X906B, SDK 33, device gts8, soc QTI SM8450\nz=2\n"), "samsung SM-X906B, SDK 33, device gts8, soc QTI SM8450")
        self.assertIsNone(cv.android_device_from_export_info("no device here")); self.assertIsNone(cv.android_device_from_export_info(None))
        self.assertEqual(cv.android_device_from_cboot("g7-run-config: clone=c; vk_driver=system; rom_bytes=5; device=Lenovo TB321FU, SDK 35, soc QTI SM8650\n"), "Lenovo TB321FU, SDK 35, soc QTI SM8650")
        self.assertIsNone(cv.android_device_from_cboot("g7-run-config: clone=c; vk_driver=system\n"))
        self.assertEqual(cv.soc_from_device("samsung X, SDK 33, device d, soc QTI SM8450"), "QTI SM8450"); self.assertIsNone(cv.soc_from_device("samsung SM-S948N, SDK 37")); self.assertIsNone(cv.soc_from_device("x, soc n/a"))
    def test_identity_line_recorded_vs_not(self):
        p = cv.profile_from_log(self.LOG730)
        self.assertEqual((p["vendor_id"], p["driver_id"]), ("0x5143", 8)); self.assertEqual(p["driver_info"], "Driver Build: 0c393b63cf")
        l = cv.identity_line(p, "LEGACY_ONLY")
        for want in ('android="NOT_RECORDED"', 'soc="NOT_RECORDED"', 'vk_name="Adreno (TM) 730"', "device_id=0x7030001", "FD730", "api=1.1.128", "attribution=NOT_RECORDED", "verdict=LEGACY_ONLY"): self.assertIn(want, l)
        self.assertEqual(l.count("\n"), 0)
        p["android_device"] = "Lenovo TB321FU, SDK 35, soc QTI SM8650"
        l = cv.identity_line(p); self.assertIn('android="Lenovo TB321FU, SDK 35, soc QTI SM8650"', l); self.assertIn('soc="QTI SM8650"', l); self.assertIn("attribution=RECORDED", l)
    def test_cli_identity_from_log_cboot_export_info(self):
        with tempfile.TemporaryDirectory() as d:
            lg = os.path.join(d, "g7_lagfx_2.txt"); cb = os.path.join(d, "g7_cboot_1.txt"); ei = os.path.join(d, "export-info.txt")
            open(lg, "w").write(self.LOG730)
            rc, out = self.run_cli("--from-log", "--identity", lg); self.assertEqual(rc, 0); self.assertIn("attribution=NOT_RECORDED", out)
            open(cb, "w").write("g7-run-config: clone=c; vk_driver=system; device=samsung SM-X906B, SDK 33, device gts8, soc QTI SM8450\n")
            rc, out = self.run_cli("--from-log", "--identity", lg, "--cboot", cb); self.assertIn('android="samsung SM-X906B, SDK 33, device gts8, soc QTI SM8450"', out); self.assertIn('soc="QTI SM8450"', out); self.assertIn("attribution=RECORDED", out)
            open(ei, "w").write("device=Lenovo TB321FU, SDK 35, soc QTI SM8650\n")   # export-info is read last and wins
            rc, out = self.run_cli("--from-log", "--identity", lg, "--cboot", cb, "--export-info", ei); self.assertIn("Lenovo TB321FU", out); self.assertNotIn("SM-X906B", out)
            rc, out = self.run_cli("--from-log", lg); self.assertIn("g7-identity:", out)   # the normal text report carries the identity line too
            rc, out = self.run_cli("--from-log", "--json", lg); self.assertEqual(json.loads(out)["identity"]["device_id"], "0x7030001")
if __name__ == "__main__": unittest.main()
