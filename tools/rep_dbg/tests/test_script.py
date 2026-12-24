import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from rep_dbg import cli


class TestScriptHeaders(unittest.TestCase):
    def _headers(self, text):
        os.makedirs("/tmp/repgame", exist_ok=True)
        tmpdir = tempfile.mkdtemp(dir="/tmp/repgame")
        self.addCleanup(shutil.rmtree, tmpdir, ignore_errors=True)
        path = os.path.join(tmpdir, "scenario.rds")
        with open(path, "w") as f:
            f.write(text)
        return cli._script_headers(path)

    def test_env_equals_form(self):
        hdr = self._headers("#! env REPGAME_2009SCAPE=unix:/tmp/repgame/scene.sock\n")
        self.assertEqual(hdr["env"], ["REPGAME_2009SCAPE=unix:/tmp/repgame/scene.sock"])

    def test_env_legacy_split_form(self):
        hdr = self._headers("#! env REPGAME_RENDER_DISTANCE 2\n")
        self.assertEqual(hdr["env"], ["REPGAME_RENDER_DISTANCE=2"])

    def test_other_headers(self):
        hdr = self._headers("#! terrain\n#! world BridgeWorld\n#! timeout 12.5\n")
        self.assertTrue(hdr["terrain"])
        self.assertEqual(hdr["world"], "BridgeWorld")
        self.assertEqual(hdr["timeout"], 12.5)


if __name__ == "__main__":
    unittest.main()
