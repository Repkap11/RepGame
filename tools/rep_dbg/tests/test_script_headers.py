import os
import sys
import unittest
from unittest.mock import mock_open, patch

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from rep_dbg.cli import _script_headers


class TestScriptHeaders(unittest.TestCase):
    def test_env_accepts_equals_and_spaced_forms(self):
        script = "\n".join([
            "#! world BridgeSeam",
            "#! env REPGAME_RENDER_DISTANCE 2",
            "#! env REPGAME_2009SCAPE=unix:/tmp/repgame/r4scene.sock",
            "#! timeout 30",
            "",
        ])
        with patch("builtins.open", mock_open(read_data=script)):
            hdr = _script_headers("probe.rds")
        self.assertEqual(hdr["world"], "BridgeSeam")
        self.assertEqual(hdr["timeout"], 30.0)
        self.assertEqual(hdr["env"], [
            "REPGAME_RENDER_DISTANCE=2",
            "REPGAME_2009SCAPE=unix:/tmp/repgame/r4scene.sock",
        ])


if __name__ == "__main__":
    unittest.main()
