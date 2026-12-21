"""Wizard backend and security boundary tests; no Windows DLL is executed."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import threading
import unittest
from urllib.error import HTTPError
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import mod_creator as creator
import mod_wizard as wizard


def make_archive():
    data = bytearray(2048)
    struct.pack_into("<6I", data, 0, 0, 0, 2048, 1, 0, 0)
    struct.pack_into("<5I", data, 24, 0x1234ABCD, 2048, 3, 3, 0)
    data.extend(b"old")
    data.extend(bytes(2045))
    return bytes(data)


class WizardTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.game = self.root / "game"
        resource = self.game / "Resource"
        resource.mkdir(parents=True)
        self.stock = resource / "original.dat"
        self.stock.write_bytes(b"stock")
        self.archive = resource / "sample.xpac"
        self.archive.write_bytes(make_archive())
        self.edited = self.root / "edited.dat"
        self.edited.write_bytes(b"edit")
        self.workspace = self.root / "work"
        self.workspace.mkdir()
        self.data = {"id":"test-mod","name":"Test Mod","version":"1.0.0",
                     "game":str(self.game),"workspace":str(self.workspace),"runtime":"",
                     "changes":[{"type":"file","stock":str(self.stock),"edited":str(self.edited)},
                                {"type":"replace","stock":str(self.archive),"edited":str(self.edited),"key":"1234ABCD"},
                                {"type":"add","stock":str(self.archive),"edited":str(self.edited),"key":"1234ABCE"}]}

    def test_build_no_compiler_and_project_rebuild(self):
        results = wizard.build_workspace(self.data)
        package = Path(results["package"])
        project = Path(results["project"])
        self.assertTrue((package / "mod.ini").is_file())
        self.assertEqual(creator.sha_file(package / "runtime/mod.dll"), wizard.NOOP_SHA256)
        self.assertTrue((package / "ASSET-RUNTIME-LICENSE.txt").is_file())
        self.assertTrue((project / "asset-only-source/runtime.c").is_file())
        plan = creator.read_json(package / "plan.json")
        self.assertEqual(len(plan["archive_groups"]), 2)
        self.assertEqual(len(plan["archive_groups"][1]["operations"]), 2)
        self.assertEqual(self.archive.read_bytes(), make_archive())
        self.assertEqual(self.stock.read_bytes(), b"stock")
        new = self.workspace / "rebuild"
        creator.build(project / "project.json", new, self.game)
        self.assertEqual((new / "plan.json").read_bytes(), (package / "plan.json").read_bytes())
        self.assertTrue((new / "ASSET-RUNTIME-LICENSE.txt").is_file())

    def test_no_overwrite(self):
        first = wizard.build_workspace(self.data)
        with self.assertRaisesRegex(ValueError,"already exists"):
            wizard.build_workspace(self.data)
        self.assertTrue(Path(first["package"]).is_dir())

    def test_fail_cleanly(self):
        self.data["changes"][1]["key"] = "00000001"
        with self.assertRaises(ValueError):
            wizard.build_workspace(self.data)
        self.assertEqual(list(self.workspace.iterdir()), [])

    def test_output_inside_game_rejected(self):
        self.data["workspace"] = str(self.game)
        with self.assertRaisesRegex(ValueError,"outside the game"):
            wizard.build_workspace(self.data)
        self.assertFalse((self.game / "test-mod-1.0.0").exists())

    def test_stock_outside_game_rejected(self):
        self.data["changes"][0]["stock"] = str(self.edited)
        with self.assertRaisesRegex(ValueError,"inside the selected game"):
            wizard.build_workspace(self.data)

    def test_edited_asset_inside_game_rejected(self):
        self.data["changes"][0]["edited"] = str(self.stock)
        with self.assertRaisesRegex(ValueError,"outside the game"):
            wizard.build_workspace(self.data)

    def test_list_extract_and_refuse_overwrite(self):
        query = {"game":str(self.game),"stock":str(self.archive),"query":"1234"}
        self.assertEqual(wizard.list_members(query)["entries"],[("1234ABCD",3)])
        query.update(workspace=str(self.workspace),key="1234ABCD")
        result = Path(wizard.extract(query)["output"])
        self.assertEqual(result.read_bytes(),b"old")
        with self.assertRaises(FileExistsError):
            wizard.extract(query)

    def test_custom_runtime(self):
        custom = self.root / "custom.dll"
        custom.write_bytes((wizard.RUNTIME_DIR / "example-runtime.dll").read_bytes())
        self.data["runtime"] = str(custom)
        self.assertTrue(Path(wizard.build_workspace(self.data)["package"]).is_dir())

    def test_browse_file_and_folder(self):
        response = wizard.browse_folder(str(self.root),"file")
        self.assertIn("edited.dat",{e["name"] for e in response["entries"]})
        response = wizard.browse_folder(str(self.root),"folder")
        self.assertNotIn("edited.dat",{e["name"] for e in response["entries"]})

    def test_http_rejects_foreign_origin_bad_token_and_host(self):
        http = wizard.server()
        self.addCleanup(http.server_close)
        t = threading.Thread(target=http.serve_forever,daemon=True)
        t.start()
        self.addCleanup(http.shutdown)
        url = f"http://127.0.0.1:{http.server_port}"
        with urlopen(url + "/") as response:
            self.assertIn(http.token.encode(),response.read())
        body = json.dumps({"folder":str(self.root),"mode":"folder"}).encode()
        def post(origin,token,host=None):
            headers={"Content-Type":"application/json","Origin":origin,"X-ChaoGarage-Token":token}
            if host: headers["Host"]=host
            return urlopen(Request(url+"/api/browse",data=body,headers=headers))
        for origin,token,host in [("http://example.invalid",http.token,None),(url,"wrong",None),(url,http.token,"example.invalid")]:
            with self.subTest(origin=origin,token=token,host=host):
                with self.assertRaises(HTTPError) as cm: post(origin,token,host)
                self.assertEqual(cm.exception.code,403)
                cm.exception.close()
        with post(url,http.token) as response:
            self.assertEqual(response.status,200)
            self.assertEqual(json.load(response)["folder"],str(self.root.resolve()))


if __name__ == "__main__":
    unittest.main()
