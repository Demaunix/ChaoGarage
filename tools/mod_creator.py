#!/usr/bin/env python3
"""Small, offline ChaoGarage authoring tool. Builds packages, never installs them.

Supports schema-1 empty plans, whole-file replacements, XPAC add/replace.
Not an asset editor, native-code SDK, game test, or general plan validator.
"""
import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
import shutil
import stat
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CHUNK = 1024 * 1024
MAX = 0xFFFFFFFF


def fail(message):
    raise ValueError(message)


def relative(value):
    """Conservative Windows-safe project and game path subset."""
    if not isinstance(value, str) or not value or len(value) >= 2000:
        fail("Invalid relative path")
    parts = value.replace("\\", "/").split("/")
    for part in parts:
        if (not part or part in (".", "..") or part.endswith((".", " "))
                or any(ord(c) < 32 or c in ':*?"<>|' for c in part)
                or PureWindowsPath(part).is_reserved()):
            fail(f"Unsafe path: {value}")
    return "/".join(parts)


def assert_real(path):
    info = path.lstat()
    if path.is_symlink() or getattr(info, "st_file_attributes", 0) & 0x400:
        fail(f"Links and junctions are not supported: {path}")


def child(root, path):
    path = relative(path)
    target = root
    for part in path.split("/"):
        target = target / part
        assert_real(target)
    if not target.is_file():
        fail(f"Not a file: {target}")
    return target


def logical_path(value):
    path = relative(value)
    if path.split("/")[0].lower() not in ("resource", "scripts") or "/" not in path:
        fail("File and XPAC paths must be below Resource/ or Scripts/")
    return path


def sha_bytes(data):
    return hashlib.sha256(data).hexdigest()


def hash_range(file, offset, length, digest=None):
    digest = hashlib.sha256() if digest is None else digest
    file.seek(offset)
    while length:
        data = file.read(min(CHUNK, length))
        if not data:
            fail("Unexpected end of file")
        digest.update(data)
        length -= len(data)
    return digest


def sha_file(path):
    with path.open("rb") as file:
        return hash_range(file, 0, path.stat().st_size).hexdigest()


def read_json(path):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                fail(f"Duplicate JSON key: {key}")
            result[key] = value
        return result
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=pairs)


def write_json(path, obj):
    path.write_bytes((json.dumps(obj, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))


def fields(obj, required, optional=()):
    if not isinstance(obj, dict) or not set(required) <= obj.keys() or obj.keys() - set(required) - set(optional):
        fail(f"Expected fields {', '.join(required)} (optional: {', '.join(optional)})")


def align(n):
    result = (n + 2047) & ~2047
    if result > MAX:
        fail("XPAC exceeds 32-bit offsets")
    return result


def xpac_members(file):
    """Read the uncompressed XPAC subset accepted by virtual_xpac.h."""
    size = file.seek(0, 2)
    file.seek(0)
    if not 24 <= size <= MAX:
        fail("Invalid XPAC size")
    a, b, table_end, count, c, d = struct.unpack("<6I", file.read(24))
    if a or b or c or d or not 0 < count < 1000000 or not 24 + 20 * count <= table_end <= size:
        fail("Invalid XPAC header")
    members = {}
    ranges = []
    for _ in range(count):
        key, offset, size2, stored, flags = struct.unpack("<5I", file.read(20))
        if key in members or offset < table_end or offset + stored > size or size2 != stored or flags:
            fail("Unsupported or duplicate XPAC record")
        members[key] = (offset, stored)
        if stored:
            ranges.append((offset, offset + stored))
    ranges.sort()
    if any(a[1] > b[0] for a, b in zip(ranges, ranges[1:])):
        fail("Overlapping XPAC records")
    return members, size


def key_number(value):
    if not isinstance(value, str) or not re.fullmatch("[0-9a-fA-F]{8}", value):
        fail("XPAC key must be exactly eight hexadecimal digits in a JSON string")
    return int(value, 16)


def composed(archive, members, replacement_paths):
    """Hash the same sorted rows, stored bytes and zero padding as virtual_xpac."""
    sizes = {key: length for key, (_, length) in members.items()}
    sizes.update({key: path.stat().st_size for key, path in replacement_paths.items()})
    header_size = align(24 + len(sizes) * 20)
    cursor = header_size
    metadata = bytearray(struct.pack("<6I", 0, 0, header_size, len(sizes), 0, 0))
    for key, length in sorted(sizes.items()):
        if length > MAX:
            fail("XPAC member is too large")
        metadata.extend(struct.pack("<5I", key, cursor, length, length, 0))
        cursor = align(cursor + length)
    metadata.extend(bytes(header_size - len(metadata)))
    digest = hashlib.sha256(metadata)
    for key, length in sorted(sizes.items()):
        if key in replacement_paths:
            with replacement_paths[key].open("rb") as payload:
                hash_range(payload, 0, length, digest)
        else:
            hash_range(archive, members[key][0], length, digest)
        digest.update(bytes(align(length) - length))
    return digest.hexdigest(), cursor, len(sizes)


def validate_runtime(path):
    """Basic machine/header gate only; AllStarsModCheck verifies export tables."""
    with path.open("rb") as file:
        dos = file.read(64)
        if len(dos) != 64 or dos[:2] != b"MZ":
            fail("Runtime must be a PE DLL")
        file.seek(struct.unpack_from("<I", dos, 60)[0])
        pe = file.read(26)
        if (len(pe) != 26 or pe[:4] != b"PE\0\0"
                or struct.unpack_from("<H", pe, 4)[0] != 0x14c
                or not struct.unpack_from("<H", pe, 22)[0] & 0x2000
                or struct.unpack_from("<H", pe, 24)[0] != 0x10b):
            fail("Runtime must be a 32-bit (x86) PE DLL")


def identity(mod_id, name, version):
    if not isinstance(mod_id, str) or not re.fullmatch("[a-z0-9]+(?:-[a-z0-9]+)*", mod_id) or len(mod_id) > 80:
        fail("Use a unique lowercase mod ID, e.g. my-racer")
    # Keep the generated INI ASCII and unambiguous for the Windows profile API.
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 ._()&+-]{0,79}", name):
        fail("Use a short ASCII display name (letters, numbers, spaces and simple punctuation)")
    if not isinstance(version, str) or not re.fullmatch(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", version):
        fail("Use a three-part release version, e.g. 1.0.0")


def create_project(folder, mod_id, name, version):
    identity(mod_id, name, version)
    folder.mkdir(parents=False, exist_ok=False)
    for filename in ("runtime.cpp", "exports.def", "build-runtime.cmd"):
        shutil.copyfile(ROOT / "examples" / "starter-runtime" / filename, folder / filename)
    for filename in ("mod_api.h", "bootstrap_api.h", "loader_info.h"):
        shutil.copyfile(ROOT / "src" / "common" / filename, folder / filename)
    shutil.copyfile(ROOT / "examples" / "mod-runtime-check" / "chaogarage_require.h", folder / "chaogarage_require.h")
    shutil.copyfile(ROOT / "LICENSE", folder / "LICENSE")
    (folder / "assets").mkdir()
    write_json(folder / "project.json", {"id": mod_id, "name": name, "version": version,
                                        "runtime": "runtime/starter_runtime.dll", "files": [], "archives": []})


def build(project_file, output, game=None):
    root = project_file.parent.resolve()
    project = read_json(child(root, project_file.name))
    fields(project, ("id", "name", "version", "runtime", "files", "archives"))
    identity(project["id"], project["name"], project["version"])
    if not isinstance(project["files"], list) or not isinstance(project["archives"], list):
        fail("files and archives must be JSON arrays")
    if (project["files"] or project["archives"]) and game is None:
        fail("Use --game with a clean game folder for asset changes")
    game = game.resolve() if game else None
    output = output.absolute()
    assert_real(output.parent)
    output = output.parent.resolve() / output.name
    relative(output.name)
    if game and (output == game or game in output.parents):
        fail("Build outside the game folder; install manually after checking")
    if output.exists() or output.is_symlink():
        fail(f"Output already exists: {output}")
    runtime = child(root, project["runtime"])
    validate_runtime(runtime)
    groups, paths, caps = [], set(), {"host-abi-1", "mod-ini-schema-1", "plan-schema-1", "startup-requirements-check"}
    with tempfile.TemporaryDirectory(prefix=".chaogarage-build-", dir=output.parent) as temp:
        stage = Path(temp) / "package"
        stage.mkdir()
        (stage / "runtime").mkdir()
        runtime_out = stage / "runtime" / "mod.dll"
        shutil.copyfile(runtime, runtime_out)
        # Preserve attribution for the bundled MIT starter; this is not a license for user assets.
        shutil.copyfile(ROOT / "LICENSE", stage / "STARTER-LICENSE.txt")
        payload_dir = stage / "payloads"
        payload_dir.mkdir()

        def logical(spec):
            path = logical_path(spec["path"])
            if path.casefold() in paths:
                fail(f"Duplicate logical path: {path}")
            paths.add(path.casefold())
            return path, child(game, path)

        def payload(source, filename):
            src = child(root, source)
            rel = "payloads/" + filename
            out = stage / rel
            shutil.copyfile(src, out)
            return {"payload": rel, "payload_sha256": sha_file(out)}, out

        for spec in project["files"]:
            fields(spec, ("path", "source"))
            path, base = logical(spec)
            info, _ = payload(spec["source"], f"file-{len(groups)}.bin")
            groups.append({"path": path, "format": "file", "base_sha256": sha_file(base), **info})
            caps.add("plan-format-file")

        for spec in project["archives"]:
            fields(spec, ("path", "members"))
            path, base = logical(spec)
            if not path.lower().endswith(".xpac") or not isinstance(spec["members"], list) or not spec["members"]:
                fail("An archive needs a .xpac path and at least one member")
            with base.open("rb") as archive:
                stock, size = xpac_members(archive)
                operations, replacements = [], {}
                for item in spec["members"]:
                    fields(item, ("key", "kind", "source"))
                    key = key_number(item["key"])
                    kind = item["kind"]
                    if key in replacements or kind not in ("replace", "add") or (key in stock) != (kind == "replace"):
                        fail(f"Duplicate key or incorrect add/replace operation: {key:08X}")
                    info, out = payload(item["source"], f"archive-{len(groups)}-{key:08X}.bin")
                    op = {"key": f"{key:08X}", "kind": kind, **info, "stored_size": out.stat().st_size}
                    if kind == "replace":
                        op["base_stored_sha256"] = hash_range(archive, *stock[key]).hexdigest()
                    replacements[key] = out
                    operations.append(op)
                digest, size_out, count = composed(archive, stock, replacements)
                groups.append({"path": path, "format": "xpac",
                               "base_sha256": hash_range(archive, 0, size).hexdigest(), "operations": operations,
                               "expected_composed_sha256": digest, "expected_composed_size": size_out,
                               "expected_member_count": count})
            caps.add("plan-format-xpac")
        write_json(stage / "plan.json", {"schema": 1, "archive_groups": groups})
        write_json(stage / "allstars-mod.json", {"manifest_schema": "allstars-mod/1",
                   "must_understand": ["loader-requirements/1"], "id": project["id"], "name": project["name"],
                   "version": project["version"], "loader": {"host_abi": 1, "capabilities": sorted(caps)}})
        manifest = ("[mod]\n"
                    f"schema=1\nid={project['id']}\nname={project['name']}\nversion={project['version']}\n"
                    f"plan=plan.json\nplan_sha256={sha_file(stage / 'plan.json')}\n"
                    f"runtime=runtime/mod.dll\nruntime_sha256={sha_file(runtime_out)}\n")
        (stage / "mod.ini").write_bytes(manifest.encode("ascii"))
        if output.exists() or output.is_symlink():
            fail(f"Output already exists: {output}")
        stage.rename(output)



def edit_project(project_file, game_path, source, member=None, kind=None):
    """Add one replacement to an editable project; never touch its inputs."""
    root = project_file.parent.resolve()
    project_file = child(root, project_file.name)
    project = read_json(project_file)
    fields(project, ("id", "name", "version", "runtime", "files", "archives"))
    game_path, source = logical_path(game_path), relative(source)
    child(root, source)
    if any(group["path"].casefold() == game_path.casefold() for group in project["files"]):
        fail("This logical path already has a whole-file replacement")
    archives = [group for group in project["archives"] if group["path"].casefold() == game_path.casefold()]
    if member is None:
        if archives:
            fail("This logical path already has an archive plan")
        project["files"].append({"path": game_path, "source": source})
    else:
        key = f"{key_number(member):08X}"
        if not game_path.lower().endswith(".xpac") or kind not in ("add", "replace"):
            fail("Expected a .xpac path and add or replace")
        if not archives:
            archives = [{"path": game_path, "members": []}]
            project["archives"].append(archives[0])
        if len(archives) != 1 or any(key_number(item["key"]) == int(key, 16) for item in archives[0]["members"]):
            fail("This member already has an operation; edit project.json to change it")
        archives[0]["members"].append({"key": key, "kind": kind, "source": source})
    # Build new JSON first; replace only this explicitly selected project file.
    with tempfile.TemporaryDirectory(prefix=".chaogarage-edit-", dir=root) as temp:
        new = Path(temp) / "project.json"
        write_json(new, project)
        new.replace(project_file)


def extract_member(archive_path, key, output):
    """Extract locally for editing; refuses to overwrite any existing file."""
    with archive_path.open("rb") as archive:
        members, _ = xpac_members(archive)
        if key not in members:
            fail(f"Member not found: {key:08X}")
        offset, length = members[key]
        archive.seek(offset)
        with output.open("xb") as dest:
            while length:
                data = archive.read(min(CHUNK, length))
                if not data:
                    fail("Unexpected end of file")
                dest.write(data)
                length -= len(data)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    new = sub.add_parser("new", help="Create an editable starter project")
    new.add_argument("folder", type=Path)
    new.add_argument("--id", required=True)
    new.add_argument("--name", required=True)
    new.add_argument("--version", default="1.0.0")
    make = sub.add_parser("build", help="Generate one installable mod folder (not installed)")
    make.add_argument("project", type=Path)
    make.add_argument("--out", type=Path, required=True)
    make.add_argument("--game", type=Path)
    ls = sub.add_parser("members", help="List keys and sizes from a supported XPAC")
    ls.add_argument("archive", type=Path)
    extract = sub.add_parser("extract", help="Extract a stored XPAC member for local editing")
    extract.add_argument("archive", type=Path)
    extract.add_argument("key")
    extract.add_argument("output", type=Path)
    for command in ("add-file", "add-member"):
        edit = sub.add_parser(command, help="Register a project asset without editing JSON")
        edit.add_argument("project", type=Path)
        edit.add_argument("path", help="Game-relative logical file path")
        edit.add_argument("source", help="Project-relative path to edited asset")
        if command == "add-member":
            edit.add_argument("key")
            edit.add_argument("--kind", choices=("replace", "add"), default="replace")
    args = parser.parse_args(argv)
    try:
        if args.command == "new":
            create_project(args.folder, args.id, args.name, args.version)
            print(f"Starter created: {args.folder}. Build the x86 runtime and edit project.json.")
        elif args.command == "build":
            build(args.project, args.out, args.game)
            print(f"Package created: {args.out}. Run AllStarsModCheck and test in-game before publishing.")
        elif args.command == "extract":
            extract_member(args.archive, key_number(args.key), args.output)
        elif args.command in ("add-file", "add-member"):
            edit_project(args.project, args.path, args.source, getattr(args, "key", None), getattr(args, "kind", None))
            print(f"Updated: {args.project}")
        else:
            with args.archive.open("rb") as archive:
                members, _ = xpac_members(archive)
                for key, (_, length) in sorted(members.items()):
                    print(f"{key:08X} {length}")
        return 0
    except (OSError, ValueError, struct.error, OverflowError) as exc:
        print(f"mod_creator: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
