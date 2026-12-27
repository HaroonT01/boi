"""Prints a program's imports and exports, or copies one with another game build's header values.

    pe.py show FILE
    pe.py stamp FILE OUT TIMESTAMP [SIZE_OF_IMAGE]
"""
import struct, sys


def parse(b):
    o = struct.unpack_from('<I', b, 60)[0]
    n, = struct.unpack_from('<H', b, o + 6)
    opt = struct.unpack_from('<H', b, o + 20)[0]
    sections = [struct.unpack_from('<IIII', b, o + 24 + opt + 40 * i + 8) for i in range(n)]
    offset = lambda rva: next(rva - va + raw for vs, va, rs, raw in sections if va <= rva < va + max(vs, rs))
    text = lambda rva: b[offset(rva):b.index(b'\0', offset(rva))].decode()
    return o, offset, text


def show(path):
    b = open(path, 'rb').read()
    o, offset, text = parse(b)
    exports, imports = struct.unpack_from('<I', b, o + 24 + 96)[0], struct.unpack_from('<I', b, o + 24 + 104)[0]
    if exports:
        p = offset(exports)
        base, _, names, _, name_table, ordinals = struct.unpack_from('<IIIIII', b, p + 16)
        for i in range(names):
            ordinal, = struct.unpack_from('<H', b, offset(ordinals) + 2 * i)
            print('export', base + ordinal, text(struct.unpack_from('<I', b, offset(name_table) + 4 * i)[0]))
    p = offset(imports)
    while struct.unpack_from('<I', b, p + 12)[0]:
        table, _, _, name, _ = struct.unpack_from('<IIIII', b, p)
        entries, t = [], offset(table)
        while value := struct.unpack_from('<I', b, t)[0]:
            entries.append(f'#{value & 0xffff}' if value >> 31 else text(value + 2))
            t += 4
        print('import', text(name), entries if len(entries) < 8 else len(entries))
        p += 20


def stamp(path, out, timestamp, size=None):
    b = bytearray(open(path, 'rb').read())
    o = struct.unpack_from('<I', b, 60)[0]
    struct.pack_into('<I', b, o + 8, int(timestamp, 0))
    if size:
        struct.pack_into('<I', b, o + 24 + 56, int(size, 0))
    open(out, 'wb').write(b)


{'show': show, 'stamp': stamp}[sys.argv[1]](*sys.argv[2:])
