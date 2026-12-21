"""Portable author-tool tests; no game files, native DLLs are not executed."""
import configparser
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys
import tempfile
import unittest

MODULE = Path(__file__).resolve().parents[2] / "tools" / "mod_creator.py"
sys.path.insert(0, str(MODULE.parent))
spec = importlib.util.spec_from_file_location("mod_creator", MODULE)
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


def canonical(members):
    """Independent, materialized XPAC fixture for cross-checking the streamed digest."""
    result = bytearray(2048)
    struct.pack_into("<6I", result, 0, 0, 0, 2048, len(members), 0, 0)
    for i, (key, content) in enumerate(sorted(members.items())):
        struct.pack_into("<5I", result, 24 + 20 * i, key, len(result), len(content), len(content), 0)
        result.extend(content)
        result.extend(b"\0" * (-len(result) % 2048))
    return bytes(result)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture_runtime():
    # First-party no-op example; inspected as bytes, never executed.
    return (MODULE.parents[1] / "examples" / "asset-only-runtime" / "example-runtime.dll").read_bytes()


class CreatorTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.project = self.root / "project"
        m.create_project(self.project, "sample-mod", "Sample Mod", "1.0.0")
        (self.project / "runtime").mkdir()
        self.runtime = self.project / "runtime" / "starter_runtime.dll"
        self.runtime.write_bytes(fixture_runtime())
        self.config = self.project / "project.json"
        self.game = self.root / "game"
        self.resource = self.game / "Resource"
        self.resource.mkdir(parents=True)
        self.archive = self.resource / "test.xpac"
        self.stock = {0x22: b"original", 0x10: b"old", 0x30: b""}
        self.archive.write_bytes(canonical(self.stock))
        self.out = self.root / "Sample Mod"

    def asset(self, filename, data):
        p = self.project / "assets" / filename
        p.write_bytes(data)
        return "assets/" + filename

    def manifest(self):
        ini = configparser.ConfigParser()
        ini.read(self.out / "mod.ini")
        return ini["mod"]

    def test_empty_package_pins_exact_bytes(self):
        m.build(self.config, self.out)
        ini = self.manifest()
        self.assertEqual(ini["schema"], "1")
        self.assertEqual(ini["id"], "sample-mod")
        self.assertEqual(ini["plan_sha256"], digest((self.out / ini["plan"]).read_bytes()))
        self.assertEqual(ini["runtime_sha256"], digest(self.runtime.read_bytes()))
        self.assertEqual(m.read_json(self.out / "plan.json")["archive_groups"], [])
        self.assertEqual(m.read_json(self.out / "allstars-mod.json")["id"], ini["id"])
        self.assertTrue((self.project / "mod_api.h").exists())
        self.assertFalse((self.out / "runtime.cpp").exists())
        self.assertTrue((self.out / "STARTER-LICENSE.txt").is_file())

    def test_whole_file(self):
        stock = self.resource / "hello.dat"
        stock.write_bytes(b"stock")
        m.edit_project(self.config, "Resource/hello.dat", self.asset("edited.dat", b"edit"))
        m.build(self.config, self.out, self.game)
        group = m.read_json(self.out / "plan.json")["archive_groups"][0]
        self.assertEqual(group["format"], "file")
        self.assertEqual(group["base_sha256"], digest(b"stock"))
        self.assertEqual(group["payload_sha256"], digest(b"edit"))
        self.assertEqual((self.out / group["payload"]).read_bytes(), b"edit")
        self.assertEqual(stock.read_bytes(), b"stock")

    def test_archive_replace_add_and_zero_member(self):
        m.edit_project(self.config, "Resource/test.xpac", self.asset("replacement.dat", b"A"*3001), "00000010", "replace")
        m.edit_project(self.config, "Resource/test.xpac", self.asset("new.dat", b"new"), "00000001", "add")
        m.build(self.config, self.out, self.game)
        group = m.read_json(self.out / "plan.json")["archive_groups"][0]
        expected = canonical({**self.stock, 0x10: b"A"*3001, 1: b"new"})
        self.assertEqual(group["expected_composed_sha256"], digest(expected))
        self.assertEqual(group["expected_composed_size"], len(expected))
        self.assertEqual(group["expected_member_count"], 4)
        self.assertEqual(group["base_sha256"], digest(canonical(self.stock)))
        self.assertEqual(group["operations"][0]["base_stored_sha256"], digest(b"old"))
        self.assertNotIn("base_stored_sha256", group["operations"][1])
        self.assertEqual(self.archive.read_bytes(), canonical(self.stock))

    def test_extract_refuses_overwrite(self):
        target = self.root / "member.dat"
        m.extract_member(self.archive, 0x22, target)
        self.assertEqual(target.read_bytes(), b"original")
        with self.assertRaises(FileExistsError):
            m.extract_member(self.archive, 0x10, target)
        self.assertEqual(target.read_bytes(), b"original")

    def test_missing_replace_fails_cleanly(self):
        m.edit_project(self.config, "Resource/test.xpac", self.asset("new.dat", b"x"), "00000099", "replace")
        with self.assertRaises(ValueError):
            m.build(self.config, self.out, self.game)
        self.assertFalse(self.out.exists())

    def test_bad_archive_rejected(self):
        self.archive.write_bytes(b"not xpac")
        m.edit_project(self.config, "Resource/test.xpac", self.asset("edit", b"x"), "00000010", "replace")
        with self.assertRaises(ValueError):
            m.build(self.config, self.out, self.game)
        self.assertFalse(self.out.exists())

    def test_invalid_runtime_rejected(self):
        self.runtime.write_bytes(b"not DLL")
        with self.assertRaises(ValueError):
            m.build(self.config, self.out)
        self.assertFalse(self.out.exists())

    def test_wrong_machine_rejected(self):
        data = bytearray(fixture_runtime())
        pe = struct.unpack_from("<I", data, 60)[0]
        struct.pack_into("<H", data, pe + 4, 0x8664)
        self.runtime.write_bytes(data)
        with self.assertRaises(ValueError):
            m.build(self.config, self.out)

    def test_missing_runtime_export_rejected(self):
        self.runtime.write_bytes(fixture_runtime().replace(b"SsasrModRollback", b"MissingRollbackX"))
        with self.assertRaisesRegex(ValueError, "missing required exported"):
            m.build(self.config, self.out)

    def test_truncated_export_table_rejected(self):
        self.runtime.write_bytes(fixture_runtime()[:-700])
        with self.assertRaises(ValueError):
            m.build(self.config, self.out)

    def test_traversal_and_reserved_paths(self):
        for path in ("../bad", "Resource/../bad", "C:/a", "Resource/CON.txt", "Resource/file."):
            with self.subTest(path=path), self.assertRaises(ValueError):
                m.logical_path(path)

    def test_duplicate_member_and_file_overlap(self):
        source = self.asset("edit", b"x")
        m.edit_project(self.config, "Resource/test.xpac", source, "00000010", "replace")
        with self.assertRaises(ValueError):
            m.edit_project(self.config, "resource/test.xpac", source, "00000010", "replace")
        with self.assertRaises(ValueError):
            m.edit_project(self.config, "Resource/test.xpac", source)

    def test_existing_output_and_game_output_rejected(self):
        self.out.mkdir()
        sentinel = self.out / "untouched"
        sentinel.write_bytes(b"keep")
        with self.assertRaises(ValueError):
            m.build(self.config, self.out)
        self.assertEqual(sentinel.read_bytes(), b"keep")
        with self.assertRaises(ValueError):
            m.build(self.config, self.game / "new-mod", self.game)

    def test_symlink_input_refused(self):
        path = self.project / "assets" / "link"
        try:
            path.symlink_to(self.archive)
        except OSError:
            self.skipTest("symlinks unavailable")
        with self.assertRaises(ValueError):
            m.edit_project(self.config, "Resource/test.xpac", "assets/link", "00000010", "replace")


if __name__ == "__main__":
    unittest.main()
