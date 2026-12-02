import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_layers as layers


class LayerGuardTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        (self.root / "engine/src/sage").mkdir(parents=True)

    def source(self, path, text=""):
        file = self.root / "engine/src" / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8")

    def scan(self):
        return layers.scan(self.root)

    def test_three_module_cycle_and_both_directions_are_tracked(self):
        self.source("sage/render/A.h", '#include "sage/scene/B.h"')
        self.source("sage/scene/B.h", '#include "sage/ui/C.h"')
        self.source("sage/ui/C.h", '#include "sage/render/A.h"')
        unknown, debt, scc = self.scan()
        self.assertEqual(unknown, [])
        self.assertEqual(scc, [("render", "scene", "ui")])
        self.assertEqual(len(debt), 3)
        self.source("sage/scene/B.h", '#include "sage/ui/C.h"\n#include "sage/render/A.h"')
        self.assertEqual(len(self.scan()[1]), 4)

    def test_same_count_replacement_is_new_debt(self):
        self.source("sage/core/A.cpp", '#include "sage/scene/Old.h"')
        self.source("sage/scene/Old.h")
        self.source("sage/scene/New.h")
        baseline = self.scan()[1]
        self.source("sage/core/A.cpp", '#include "sage/scene/New.h"')
        current = self.scan()[1]
        self.assertEqual(sum(current.values()), sum(baseline.values()))
        added, removed = layers.compare(current, baseline)
        self.assertEqual(len(added), 1)
        self.assertEqual(len(removed), 1)

    def test_cross_layer_scc_relative_and_angle_includes(self):
        self.source("sage/core/A.h", '#include <sage/render/B.h>')
        self.source("sage/render/B.h", '#include "../core/A.h"')
        _, debt, scc = self.scan()
        self.assertEqual(scc, [("core", "render")])
        self.assertEqual(len(debt), 3)  # two cyclic includes plus upward

    def test_forwarding_header_cannot_hide_dependency(self):
        self.source("sage/core/A.cpp", '#include "Old.h"')
        self.source("sage/core/Old.h", '// SAGE_FORWARD_HEADER\n#include "sage/scene/New.h"')
        self.source("sage/scene/New.h")
        self.assertEqual(list(self.scan()[1]),
                         ["upward: engine/src/sage/core/A.cpp -> engine/src/sage/scene/New.h"])

    def test_implementation_headers_and_unknown_modules(self):
        self.source("sage/assets/A.h", '#include "rhi/Backend.h"')
        self.source("rhi/Backend.h")
        self.source("sage/unclassified/X.h")
        unknown, debt, _ = self.scan()
        self.assertEqual(unknown, ["unclassified"])
        self.assertTrue(any(key.startswith("implementation:") for key in debt))

    def test_duplicate_includes_and_comments(self):
        self.source("sage/core/A.h", '#include "sage/scene/B.h"\n#include "sage/scene/B.h"'
                    '\n/* #include "sage/ui/C.h" */\n// #include "sage/ui/C.h"')
        self.source("sage/scene/B.h")
        self.source("sage/ui/C.h")
        self.assertEqual(list(self.scan()[1].values()), [2])

    def test_forward_marker_cannot_suppress_real_code(self):
        self.source("sage/core/Hidden.h", '// SAGE_FORWARD_HEADER\n#include "sage/scene/B.h"\nvoid hidden();')
        self.source("sage/scene/B.h")
        with self.assertRaisesRegex(ValueError, "must contain only"):
            self.scan()

    def test_forward_cycle_is_diagnostic(self):
        self.source("sage/core/A.cpp", '#include "A.h"')
        self.source("sage/core/A.h", '// SAGE_FORWARD_HEADER\n#include "B.h"')
        self.source("sage/core/B.h", '// SAGE_FORWARD_HEADER\n#include "A.h"')
        with self.assertRaisesRegex(ValueError, "forwarding header cycle"):
            self.scan()

    def test_update_refuses_new_debt_and_prunes_removed(self):
        baseline = self.root / "baseline.json"
        initial = {"version": 2, "includes": {"old": 1}}
        baseline.write_text(json.dumps(initial), encoding="utf-8")
        with patch.object(layers, "BASELINE", baseline), contextlib.redirect_stdout(io.StringIO()):
            with patch.object(layers, "scan", return_value=([], {"new": 1}, [])):
                self.assertEqual(layers.main(["--update"]), 1)
                self.assertEqual(json.loads(baseline.read_text()), initial)
            with patch.object(layers, "scan", return_value=([], {}, [])):
                self.assertEqual(layers.main([]), 1)
                self.assertEqual(layers.main(["--update"]), 0)
                self.assertEqual(json.loads(baseline.read_text())["includes"], {})


if __name__ == "__main__":
    unittest.main()
