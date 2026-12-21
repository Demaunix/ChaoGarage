"""Small read-only PE32 runtime gate. No native code is loaded or executed."""
import struct

REQUIRED_EXPORTS = (b"SsasrModInitialize", b"SsasrModRollback")


def validate_runtime(path):
    """Require i386 DLL and both direct, file-backed executable exports.

    This is a structural gate, not a general PE validator, signature check,
    calling-convention check or guarantee that Windows can load a runtime.
    """
    with path.open("rb") as file:
        length = file.seek(0, 2)

        def read(offset, size):
            if offset < 0 or size < 0 or offset + size > length:
                raise ValueError("Runtime has a truncated or invalid PE structure")
            file.seek(offset)
            data = file.read(size)
            if len(data) != size:
                raise ValueError("Runtime changed while reading")
            return data

        dos = read(0, 64)
        if dos[:2] != b"MZ":
            raise ValueError("Runtime must be a PE DLL")
        header = struct.unpack_from("<I", dos, 60)[0]
        coff = read(header, 24)
        machine, count, _, _, _, optsize, flags = struct.unpack_from("<HHIIIHH", coff, 4)
        if (coff[:4] != b"PE\0\0" or machine != 0x14c or not flags & 0x2000
                or not 1 <= count <= 96 or optsize < 104):
            raise ValueError("Runtime must be a 32-bit (x86) PE DLL")
        opt = read(header + 24, optsize)
        if struct.unpack_from("<H", opt, 0)[0] != 0x10b or struct.unpack_from("<I", opt, 92)[0] < 1:
            raise ValueError("Runtime must be a PE32 DLL with an export directory")
        export_rva, export_size = struct.unpack_from("<II", opt, 96)
        if not export_rva or export_size < 40 or export_rva + export_size > 0x100000000:
            raise ValueError("Runtime has no valid export directory")
        sections = []
        for i in range(count):
            row = read(header + 24 + optsize + i * 40, 40)
            virtual_size, rva, raw_size, offset = struct.unpack_from("<4I", row, 8)
            characteristics = struct.unpack_from("<I", row, 36)[0]
            if raw_size and (offset + raw_size > length or rva + raw_size > 0x100000000):
                raise ValueError("Runtime has an invalid PE section")
            sections.append((rva, raw_size, offset, characteristics))

        def locate(rva, size):
            found = [(offset + rva - start, start + raw - rva, flags)
                     for start, raw, offset, flags in sections
                     if start <= rva and rva + size <= start + raw]
            if len(found) != 1:
                raise ValueError("Runtime export references invalid PE data")
            return found[0]

        def rread(rva, size):
            return read(locate(rva, size)[0], size)

        directory = rread(export_rva, 40)
        functions, names, addresses, pointers, ordinals = struct.unpack_from("<5I", directory, 20)
        if not 1 <= names <= 100000 or not 1 <= functions <= 100000:
            raise ValueError("Runtime has invalid export counts")
        name_table = rread(pointers, names * 4)
        ordinal_table = rread(ordinals, names * 2)
        address_table = rread(addresses, functions * 4)
        found = set()
        for i in range(names):
            name_rva = struct.unpack_from("<I", name_table, i * 4)[0]
            offset, available, _ = locate(name_rva, 1)
            name = read(offset, min(available, 1024)).split(b"\0", 1)
            if len(name) != 2:
                raise ValueError("Runtime contains an invalid export name")
            name = name[0]
            if name not in REQUIRED_EXPORTS:
                continue
            if name in found:
                raise ValueError("Runtime contains duplicate required exports")
            ordinal = struct.unpack_from("<H", ordinal_table, i * 2)[0]
            if ordinal >= functions:
                raise ValueError("Runtime has an invalid export ordinal")
            target = struct.unpack_from("<I", address_table, ordinal * 4)[0]
            if not target or export_rva <= target < export_rva + export_size or not locate(target, 1)[2] & 0x20000000:
                raise ValueError("Required runtime exports must refer to direct executable code (not forwarded exports)")
            found.add(name)
        missing = [name.decode("ascii") for name in REQUIRED_EXPORTS if name not in found]
        if missing:
            raise ValueError("Runtime is missing required exported function(s): " + ", ".join(missing))
