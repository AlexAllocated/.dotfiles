import json
import re
import shutil
import subprocess
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]

class MasonArtifactTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("lua"), "Lua is required for recipe selection checks")
    def test_recipe_selection_preserves_old_pins_and_accepts_reviewed_updates(self):
        script = r"""
local root = arg[1]
local pins = { jdtls = "v1.61.0", omnisharp = "v1.39.15" }
package.loaded["config.bootstrap"] = { read_mason_lock = function() return pins end }
vim = { env = {} }
local function selected() return dofile(root .. "/nvim/lua/config/mason_fixes.lua") end
assert(#selected() == 0, "Older pins must retain their upstream recipe")
pins.jdtls = "v1.64.0"
assert(#selected() == 1 and selected()[1] == "config.mason_fixes.jdtls")
pins.omnisharp = "v2.0.0"
assert(#selected() == 2)
vim.env.DOTFILES_NVIM_MASON_UPDATE = "1"
pins = {}
assert(#selected() == 2, "Preparation must use both repaired recipes")
"""
        subprocess.run(["lua", "-", str(ROOT)], input=script, text=True, check=True)

    def spec(self, name):
        text = (ROOT / "nvim/lua/config/mason_fixes" / (name + ".lua")).read_text()
        return json.loads(re.search(r"\[=\[(.*)\]=\]", text, re.S)[1])

    def test_java_recipe_uses_the_published_versioned_milestone(self):
        spec = self.spec("jdtls")
        self.assertTrue(spec["source"]["id"].endswith("@v1.64.0"))
        for item in spec["source"]["download"]:
            self.assertIn("/milestones/", item["files"]["jdtls.tar.gz"])
            self.assertIn("202612071418", item["files"]["jdtls.tar.gz"])

    def test_csharp_recipe_preserves_all_targets_with_current_asset_names(self):
        spec = self.spec("omnisharp")
        self.assertEqual(len(spec["source"]["asset"]), 6)
        self.assertEqual(spec["bin"]["OmniSharp"], "dotnet:libexec/OmniSharp.dll")
        for item in spec["source"]["asset"]:
            self.assertNotIn("net6.0", item["file"])

if __name__ == "__main__":
    unittest.main()
