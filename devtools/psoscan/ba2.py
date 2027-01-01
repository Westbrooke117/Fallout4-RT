"""Fallout 4 archives (BA2, version 1/7/8): the general kind ("GNRL"). Texture archives ("DX10") are recognised and
left alone: the scan needs meshes and materials only.

    for name, read in ba2.files(path, (".nif", ".bgsm", ".bgem")):   # names lower case, backslashes
        data = read()
"""
import os
import struct
import zlib


def files(path, extensions=None):
    """Yields (name, read) for every file of a general archive whose name ends with one of `extensions`."""
    f = open(path, "rb")
    head = f.read(24)
    if len(head) < 24 or head[:4] != b"BTDX":
        f.close()
        return
    version, kind, count, names_at = struct.unpack_from("<I4sIQ", head, 4)
    if kind != b"GNRL":
        f.close()
        return
    if version in (2, 3):   # a later header has eight more bytes (and version 3 four more for the compression kind)
        f.read(8 if version == 2 else 12)
    table = f.read(36 * count)
    f.seek(names_at)
    blob = f.read()
    names = []
    at = 0
    for _ in range(count):
        if at + 2 > len(blob):
            break
        n = struct.unpack_from("<H", blob, at)[0]
        names.append(blob[at + 2:at + 2 + n].decode("latin-1").lower().replace("/", "\\"))
        at += 2 + n

    def reader(offset, packed, size):
        def read():
            f.seek(offset)
            if packed:
                return zlib.decompress(f.read(packed))
            return f.read(size)
        return read

    for i, name in enumerate(names):
        if extensions and not name.endswith(extensions):
            continue
        _hash, _ext, _dir, _flags, offset, packed, size, _align = struct.unpack_from("<I4sIIQIII", table, 36 * i)
        yield name, reader(offset, packed, size)


def archives(data_dir):
    """The general archives of a Data folder, in name order."""
    out = []
    for name in sorted(os.listdir(data_dir)):
        if name.lower().endswith(".ba2"):
            path = os.path.join(data_dir, name)
            with open(path, "rb") as f:
                head = f.read(12)
            if head[:4] == b"BTDX" and head[8:12] == b"GNRL":
                out.append(path)
    return out


def loose(data_dir, extensions):
    """Loose files under a Data folder: (name relative to it, read)."""
    for sub in sorted(os.listdir(data_dir), key=lambda n: ({"meshes": 0, "materials": 1, "terrain": 2}.get(n.lower(), 3), n)):   # (in any case: on Linux it matters)
        root = os.path.join(data_dir, sub)
        if sub.lower() not in ("meshes", "materials", "terrain") or not os.path.isdir(root):
            continue
        for folder, _dirs, names in os.walk(root):
            for n in names:
                if n.lower().endswith(extensions):
                    full = os.path.join(folder, n)
                    yield os.path.relpath(full, data_dir).lower().replace("/", "\\"), (lambda p=full: open(p, "rb").read())
