#!/usr/bin/env python3
"""Offline, loopback-only ChaoGarage mod creation wizard (Python 3.10+)."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import shutil
import struct
import tempfile
import threading
import webbrowser

import mod_creator as creator

UI = Path(__file__).resolve().parent / "wizard_ui"
RUNTIME_DIR = creator.ROOT / "examples" / "asset-only-runtime"
NOOP_SHA256 = creator.ASSET_RUNTIME_SHA256
MAX_REQUEST = 1024 * 1024
MUTATION_LOCK = threading.Lock()


def path_arg(value, directory=False):
    if not isinstance(value, str) or not value.strip() or len(value) > 8192:
        raise ValueError("Choose a local path")
    path = Path(value).expanduser()
    if not path.is_absolute():
        raise ValueError("Choose an absolute local path")
    # Reject link/junction components; never walk them in authoring operations.
    for component in reversed((path, *path.parents)):
        creator.assert_real(component)
    if directory and not path.is_dir():
        raise ValueError("Choose an existing folder")
    if not directory and not path.is_file():
        raise ValueError("Choose an existing file")
    return path.resolve()


def clean_game(value):
    game = path_arg(value, True)
    if not any((game / sub).is_dir() for sub in ("Resource", "Scripts")):
        raise ValueError("Choose the game's main folder (containing Resource or Scripts)")
    return game


def target_path(game, value):
    stock = path_arg(value)
    if game not in stock.parents:
        raise ValueError("Original file must be inside the selected game folder")
    relative = creator.logical_path(stock.relative_to(game).as_posix())
    creator.child(game, relative)
    return stock, relative


def outside_game(game, path):
    if path == game or game in path.parents:
        raise ValueError("Choose a workspace outside the game folder")


def browse_folder(value, mode):
    if mode not in ("file", "folder"):
        raise ValueError("Invalid picker mode")
    folder = path_arg(value or str(Path.home()), True)
    entries = []
    for item in folder.iterdir():
        if item.name.startswith("."):
            continue
        try:
            creator.assert_real(item)
            if item.is_dir():
                entries.append({"name": item.name, "path": str(item), "directory": True})
            elif mode == "file" and item.is_file():
                entries.append({"name": item.name, "path": str(item), "directory": False})
        except (OSError, ValueError):
            continue
        if len(entries) >= 5000:
            break
    entries.sort(key=lambda e: (not e["directory"], e["name"].casefold()))
    return {"folder": str(folder), "parent": str(folder.parent) if folder.parent != folder else "",
            "entries": entries, "limited": len(entries) == 5000}


def list_members(data):
    game = clean_game(data["game"])
    stock, relative = target_path(game, data["stock"])
    if stock.suffix.lower() != ".xpac":
        raise ValueError("Pick an XPAC archive")
    query = data.get("query", "").strip().upper()
    if len(query) > 8 or any(c not in "0123456789ABCDEF" for c in query):
        raise ValueError("Search with up to eight hexadecimal digits")
    with stock.open("rb") as file:
        members, _ = creator.xpac_members(file)
    matches = [(f"{key:08X}", size) for key, (_, size) in sorted(members.items())
               if f"{key:08X}".startswith(query)]
    return {"relative": relative, "total": len(matches), "entries": matches[:200]}


def extract(data):
    game = clean_game(data["game"])
    stock, _ = target_path(game, data["stock"])
    workspace = path_arg(data["workspace"], True)
    outside_game(game, workspace)
    key = creator.key_number(data["key"])
    if stock.suffix.lower() != ".xpac":
        raise ValueError("Pick an XPAC archive")
    # Exact local location, no overwrite, no automatic inclusion in a mod.
    output = workspace / f"{stock.stem}-{key:08X}.bin"
    creator.relative(output.name)
    creator.extract_member(stock, key, output)
    return {"output": str(output)}


def build_workspace(data):
    creator.identity(data["id"], data["name"], data["version"])
    game = clean_game(data["game"])
    workspace = path_arg(data["workspace"], True)
    outside_game(game, workspace)
    out_name = creator.relative(f"{data['id']}-{data['version']}")
    if "/" in out_name:
        raise ValueError("Invalid output name")
    final = workspace / out_name
    if final.exists() or final.is_symlink():
        raise ValueError("That version's output already exists. Choose a different version or workspace.")
    changes = data["changes"]
    if not isinstance(changes, list) or len(changes) > 1000:
        raise ValueError("Choose at most 1000 changes per build")
    custom = data.get("runtime", "")
    if custom:
        runtime = path_arg(custom)
        outside_game(game, runtime)
        if runtime.suffix.lower() != ".dll":
            raise ValueError("Choose a 32-bit runtime DLL")
    else:
        runtime = creator.child(RUNTIME_DIR, "example-runtime.dll")
        if creator.sha_file(runtime) != NOOP_SHA256:
            raise ValueError("Bundled asset-only runtime hash mismatch; use a verified checkout")
    creator.validate_runtime(runtime)
    # Build entirely in a staging folder on the same volume. Expose project and
    # package together only on success. All selected source/stock files stay read-only.
    with tempfile.TemporaryDirectory(prefix=".chaogarage-wizard-", dir=workspace) as temp:
        stage = Path(temp) / "result"
        stage.mkdir()
        project = stage / "project"
        creator.create_project(project, data["id"], data["name"], data["version"])
        (project / "runtime").mkdir()
        dll = project / "runtime" / "starter_runtime.dll"
        shutil.copyfile(runtime, dll)
        # Pin the bundled bytes after copying too, not merely the source.
        is_noop = creator.sha_file(dll) == NOOP_SHA256
        if not custom and not is_noop:
            raise ValueError("Bundled runtime changed while copying")
        if is_noop:
            shutil.copyfile(RUNTIME_DIR / "LICENSE", project / "ASSET-RUNTIME-LICENSE.txt")
            # Avoid falsely suggesting the bundled binary was produced from
            # the diagnostic C++ starter source.
            source_dir = project / "asset-only-source"
            source_dir.mkdir()
            for file in ("runtime.c", "exports.def", "build-runtime.cmd", "PROVENANCE.md", "LICENSE"):
                shutil.copyfile(RUNTIME_DIR / file, source_dir / file)
        config = project / "project.json"
        for index, change in enumerate(changes):
            if not isinstance(change, dict) or change.get("type") not in ("file", "replace", "add"):
                raise ValueError("Unknown change type")
            kind = change["type"]
            stock, relative = target_path(game, change["stock"])
            edited = path_arg(change["edited"])
            outside_game(game, edited)
            if edited == stock:
                raise ValueError("Select the edited asset outside the game folder")
            asset = f"assets/asset-{index + 1:04d}.bin"
            shutil.copyfile(edited, project / asset)
            if kind == "file":
                creator.edit_project(config, relative, asset)
            else:
                creator.edit_project(config, relative, asset, change["key"], kind)
        package = stage / "mod" / data["id"]
        package.parent.mkdir()
        creator.build(config, package, game)
        if final.exists() or final.is_symlink():
            raise ValueError("Output already exists")
        stage.rename(final)
    return {"project": str(final / "project"),
            "package": str(final / "mod" / data["id"]),
            "runtime": "Bundled asset-only runtime" if is_noop else "Your selected runtime",
            "changes": len(changes)}


class WizardHandler(BaseHTTPRequestHandler):
    def log_message(self, format, *args):
        # Paths and errors are shown in the local UI, not logged to the console.
        pass

    def send_data(self, status, content, content_type):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(content)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy",
                         "default-src 'none'; script-src 'self'; style-src 'self'; "
                         "connect-src 'self'; img-src 'self' data:; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")
        self.end_headers()
        self.wfile.write(content)

    def json_response(self, status, value):
        self.send_data(status, json.dumps(value, ensure_ascii=False).encode("utf-8"), "application/json; charset=utf-8")

    def allowed_host(self):
        return self.headers.get("Host") == f"127.0.0.1:{self.server.server_port}"

    def do_GET(self):
        if not self.allowed_host():
            self.json_response(403, {"error": "Invalid local host"})
            return
        files = {"/": ("index.html", "text/html"), "/wizard.js": ("wizard.js", "text/javascript"),
                 "/wizard.css": ("wizard.css", "text/css")}
        if self.path not in files:
            self.json_response(404, {"error": "Not found"})
            return
        name, mime = files[self.path]
        content = (UI / name).read_bytes()
        if self.path == "/":
            content = content.replace(b"__SESSION_TOKEN__", self.server.token.encode("ascii"))
        self.send_data(200, content, mime + "; charset=utf-8")

    def do_POST(self):
        origin = self.headers.get("Origin")
        if (not self.allowed_host() or origin != f"http://127.0.0.1:{self.server.server_port}"
                or not secrets.compare_digest(self.headers.get("X-ChaoGarage-Token", ""), self.server.token)):
            self.json_response(403, {"error": "Invalid local session; reopen the wizard"})
            return
        if self.headers.get_content_type() != "application/json":
            self.json_response(415, {"error": "Expected JSON"})
            return
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= MAX_REQUEST:
                raise ValueError("Request too large or empty")
            data = json.loads(self.rfile.read(size))
            if not isinstance(data, dict):
                raise ValueError("Expected a JSON object")
            if self.path == "/api/browse":
                result = browse_folder(data.get("folder"), data["mode"])
            elif self.path == "/api/members":
                result = list_members(data)
            elif self.path == "/api/extract":
                with MUTATION_LOCK:
                    result = extract(data)
            elif self.path == "/api/build":
                with MUTATION_LOCK:
                    result = build_workspace(data)
            else:
                self.json_response(404, {"error": "Not found"})
                return
            self.json_response(200, result)
        except (ValueError, OSError, KeyError, TypeError, struct.error, OverflowError) as exc:
            self.json_response(400, {"error": str(exc) or "Invalid input"})


def server(port=0):
    instance = ThreadingHTTPServer(("127.0.0.1", port), WizardHandler)
    instance.token = secrets.token_urlsafe(32)
    return instance


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=0, help="Local port (default: pick a free one)")
    parser.add_argument("--no-browser", action="store_true", help="Print URL without opening a browser")
    args = parser.parse_args()
    with server(args.port) as http:
        url = f"http://127.0.0.1:{http.server_port}/"
        print("ChaoGarage Mod Creator: " + url, flush=True)
        print("Local only. Press Ctrl+C to stop the wizard.", flush=True)
        if not args.no_browser:
            webbrowser.open(url)
        try:
            http.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
