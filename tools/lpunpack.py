# Copies one logical partition out of an Android "super" partition (the
# liblp metadata format of Android 10 and later), for the CI job that takes
# the C library out of an Android system image.
#
#   python3 tools/lpunpack.py SUPER NAME OUT
import struct
import sys

SECTOR = 512
GEOMETRY_OFFSET = 4096  # LP_PARTITION_RESERVED_BYTES
GEOMETRY_SIZE = 4096  # the geometry and its backup come first
GEOMETRY_MAGIC = 0x616C4467
HEADER_MAGIC = 0x414C5030
TARGET_LINEAR = 0


def main():
    path, wanted, out = sys.argv[1], sys.argv[2], sys.argv[3]
    with open(path, "rb") as source:
        source.seek(GEOMETRY_OFFSET)
        (magic,) = struct.unpack("<I", source.read(4))
        if magic != GEOMETRY_MAGIC:
            sys.exit("not a super partition: geometry magic %#x" % magic)

        # The primary metadata of slot 0 follows the two copies of the geometry.
        start = GEOMETRY_OFFSET + 2 * GEOMETRY_SIZE
        source.seek(start)
        header = source.read(256)
        magic, _, _, header_size = struct.unpack_from("<IHHI", header, 0)
        if magic != HEADER_MAGIC:
            sys.exit("bad metadata header magic %#x" % magic)
        (tables_size,) = struct.unpack_from("<I", header, 44)
        partitions = struct.unpack_from("<III", header, 80)
        extents = struct.unpack_from("<III", header, 92)

        source.seek(start + header_size)
        tables = source.read(tables_size)
        offset, count, size = extents
        extent_list = [struct.unpack_from("<QIQI", tables, offset + i * size) for i in range(count)]

        offset, count, size = partitions
        names = []
        for i in range(count):
            name, _, first, number, _ = struct.unpack_from("<36sIIII", tables, offset + i * size)
            name = name.rstrip(b"\0").decode()
            names.append(name)
            if name != wanted:
                continue
            with open(out, "wb") as target:
                for sectors, kind, data, _ in extent_list[first:first + number]:
                    left = sectors * SECTOR
                    if kind == TARGET_LINEAR:
                        source.seek(data * SECTOR)
                    while left:
                        if kind == TARGET_LINEAR:
                            chunk = source.read(min(left, 1 << 20))
                        else:
                            chunk = bytes(min(left, 1 << 20))
                        target.write(chunk)
                        left -= len(chunk)
            return
        sys.exit("no partition %r, only: %s" % (wanted, ", ".join(names)))


main()
