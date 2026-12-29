"""Read the actual PE resource directory without loading or running the program."""
from pathlib import Path
import struct
import sys

PRODUCT = "Project Oʻahu"
ROLES = {
    "ProjetOahu.exe": "Installation and verified startup",
    "tdur_launcher.exe": "Launcher and settings",
    "tdur_player.exe": "Game copy and session manager",
    "tdur_observe_launch.exe": "Game session startup and monitoring",
    "tdur_dump_helper.exe": "Local crash diagnostics",
    "tdur_prepare_video_config.exe": "Video settings for the game copy",
    "dinput8.dll": "Input and graphics compatibility layer",
    "tdur_drive_world.exe": "Native 64-bit driving client",
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def resource(data):
    def read(fmt, offset):
        return struct.unpack_from("<" + fmt, data, offset)

    pe, = read("I", 60)
    require(data[:2] == b"MZ" and data[pe:pe+4] == b"PE\0\0", "not a PE")
    count, = read("H", pe+6)
    size, = read("H", pe+20)
    opt = pe+24
    magic, = read("H", opt)
    require(magic in (267, 523) and 1 <= count <= 96, "invalid header")
    dirs = opt + (112 if magic == 523 else 96)
    require(dirs+24 <= opt+size and read("I", dirs-4)[0] >= 3, "missing directory")
    base, length = read("II", dirs+16)
    require(base and length >= 16, "missing resources")

    def raw(rva, n):
        for i in range(count):
            start, extent, pointer = read("III", opt+size+40*i+12)
            if start <= rva and rva+n <= start+extent:
                pos = pointer+rva-start
                require(pos+n <= len(data), "truncated section")
                return pos
        raise ValueError("unmapped resource")

    root = raw(base, length)

    def at(offset, n):
        require(offset+n <= length, "outside directory")
        return root+offset

    offset = 0
    for level, key in enumerate((16, 1, 0x409)):
        named, ids = read("HH", at(offset, 16)+12)
        first = at(offset+16, (named+ids)*8)
        found = []
        for i in range(named+ids):
            rid, child = read("II", first+8*i)
            if rid == key:
                found.append(child)
        require(len(found) == 1 and (level == 0 or named+ids == 1),
                "missing or ambiguous version entry")
        require(bool(found[0] >> 31) == (level != 2), "bad resource tree")
        offset = found[0] & 0x7fffffff
    rva, n = read("II", at(offset, 16))
    require(52 <= n <= 65535, "invalid size")
    pos = raw(rva, n)
    return data[pos:pos+n]


def block(data, pos, end, depth=0):
    require(depth <= 3 and pos+6 <= end, "bad node")
    size, count, kind = struct.unpack_from("<HHH", data, pos)
    stop = pos+size
    require(6 <= size and stop <= end and kind in (0, 1), "invalid node length")
    start = pos+6
    cursor = start
    while cursor+2 <= stop and data[cursor:cursor+2] != b"\0\0":
        cursor += 2
    require(cursor+2 <= stop, "unterminated name")
    key = data[start:cursor].decode("utf-16le")
    cursor = (cursor+5) & ~3
    tail = cursor+count*(2 if kind else 1)
    require(tail <= stop, "invalid value length")
    value = data[cursor:tail]
    cursor = (tail+3) & ~3
    children = {}
    while cursor < stop:
        name, node, cursor = block(data, cursor, stop, depth+1)
        require(name not in children, "duplicate key")
        children[name] = node
    return key, (kind, value, children), (stop+3) & ~3


def verify(data, name, version):
    try:
        blob = resource(data)
        key, (kind, fixed, tree), _ = block(blob, 0, len(blob))
        require(key == "VS_VERSION_INFO" and kind == 0 and len(fixed) == 52,
                "invalid fixed information")
        numbers = struct.unpack("<13I", fixed)
        parts = [int(x) for x in version.split(".")]
        require(len(parts) == 3 and all(0 <= n <= 65535 for n in parts),
                "invalid package version")
        words = (parts[0] << 16 | parts[1], parts[2] << 16)
        require(numbers[:2] == (0xfeef04bd, 0x10000) and numbers[2:6] == words*2,
                "numeric version differs from " + version)
        require(numbers[9] == (2 if name.endswith(".dll") else 1), "wrong type")
        require(tree["VarFileInfo"][2]["Translation"] ==
                (0, struct.pack("<HH", 0x409, 1200), {}), "wrong translation")
        tables = tree["StringFileInfo"][2]
        require(set(tables) == {"040904B0"}, "invalid string table")
        strings = tables["040904B0"][2]
        expected = {"CompanyName": PRODUCT, "ProductName": PRODUCT,
                    "FileDescription": PRODUCT + " unofficial mod - " + ROLES[name],
                    "FileVersion": version, "ProductVersion": version,
                    "InternalName": name, "OriginalFilename": name}
        require(set(strings) == set(expected), "missing or unexpected fields")
        for field, text in expected.items():
            t, value, children = strings[field]
            require(t == 1 and not children and value.endswith(b"\0\0") and
                    value.decode("utf-16le").rstrip("\0") == text, field + " differs")
    except (ValueError, KeyError, struct.error) as error:
        raise ValueError(f"{name}: VERSIONINFO: {error}") from error


if __name__ == "__main__":
    release, program, filename = sys.argv[1:]
    require(Path(program).name == filename, "wrong target")
    verify(Path(program).read_bytes(), filename, release)
    print(filename, release, "OK")
