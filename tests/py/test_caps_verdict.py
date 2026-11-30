import importlib.util, json, os, unittest
R = os.path.join(os.path.dirname(__file__), "..", "..")
spec = importlib.util.spec_from_file_location("cv", os.path.join(R, "tools", "caps-verdict.py")); cv = importlib.util.module_from_spec(spec); spec.loader.exec_module(cv)
def prof(n): return json.load(open(os.path.join(R, "tools", "caps-profiles", n + ".json")))

class T(unittest.TestCase):
    def test_s8_stock_needs_legacy(self):
        r = cv.evaluate(prof("s8-adreno730-stock"))
        self.assertEqual(r["verdict"], "LEGACY_ONLY"); self.assertEqual(r["required_env"], "LAGFX_VK_LEGACY_RENDERPASS_GPU=1")
        t = " ".join(r["consequences"]); self.assertIn("shaderInt64 absent", t); self.assertIn("32-lane", t); self.assertIn("dynamicRenderingLocalRead", t)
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
if __name__ == "__main__": unittest.main()
