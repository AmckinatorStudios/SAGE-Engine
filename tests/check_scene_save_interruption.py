"""Terminate the real save path mid-write; verify the published generation."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(binary, scene, interrupt_at, value, expected):
    result = subprocess.run(
        [binary, str(scene), str(interrupt_at), str(value)],
        capture_output=True, timeout=30,
    )
    assert result.returncode == expected, (result.returncode, result.stdout, result.stderr)


def main():
    binary = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="sage_scene_interruption_") as tmp:
        scene = Path(tmp) / "scene.sage"
        run(binary, scene, 0, 1, 0)
        old_json = scene.read_bytes()
        generation = json.loads(old_json)["gi"]["pageGeneration"]
        pages = [Path(tmp) / generation / f"page{i}.hdr" for i in range(2)]
        old_pages = [page.read_bytes() for page in pages]
        for position in (1, 2, 3):
            run(binary, scene, position, 8, 73)
            assert scene.read_bytes() == old_json
            assert [page.read_bytes() for page in pages] == old_pages
        # Orphaned generations must not prevent a successful retry.
        run(binary, scene, 0, 8, 0)
        new_generation = json.loads(scene.read_bytes())["gi"]["pageGeneration"]
        assert new_generation != generation
        assert [page.read_bytes() for page in pages] == old_pages
        for i in range(2):
            assert (Path(tmp) / new_generation / f"page{i}.hdr").read_bytes() != old_pages[i]
    print("Scene/page interruption checks passed (both pages and JSON commit)")


if __name__ == "__main__":
    main()
