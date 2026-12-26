# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the icon of the window, the same box as gui-web\\public\\icon.svg, as an .ico file. Needs nothing but Python."""
import struct
import zlib

BOX = [(12, 5), (18, 8.3), (18, 15.7), (12, 19), (6, 15.7), (6, 8.3), (12, 5)]
LINES = [*zip(BOX, BOX[1:]), ((6.3, 8.5), (12, 11.7)), ((12, 11.7), (17.7, 8.5)), ((12, 11.7), (12, 19))]
SLATE, GREEN = (30, 41, 59), (34, 197, 94)


def _distance(x, y, line):
    (x1, y1), (x2, y2) = line
    dx, dy = x2 - x1, y2 - y1
    t = max(0, min(1, ((x - x1) * dx + (y - y1) * dy) / (dx * dx + dy * dy)))
    return ((x - x1 - t * dx) ** 2 + (y - y1 - t * dy) ** 2) ** 0.5


def _png(size):
    scale = size / 24
    cover = lambda outside: max(0, min(1, 0.5 - outside * scale))        # outside: distance to the edge, negative inside
    rows = b''
    for row in range(size):
        rows += b'\0'
        for column in range(size):
            x, y = (column + 0.5) / scale, (row + 0.5) / scale
            corner = max(abs(x - 12) - 7, 0), max(abs(y - 12) - 7, 0)
            shape = cover((corner[0] ** 2 + corner[1] ** 2) ** 0.5 - 5)
            line = cover(min(_distance(x, y, part) for part in LINES) - 0.9)
            rows += bytes(round(s + (g - s) * line) for s, g in zip(SLATE, GREEN)) + bytes([round(255 * shape)])
    chunk = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9))
            + chunk(b'IEND', b''))


def make(file, sizes=(16, 24, 32, 48, 64)):
    images = [_png(size) for size in sizes]
    place, entries = 6 + 16 * len(sizes), b''
    for size, image in zip(sizes, images):
        entries += struct.pack('<BBBBHHII', size, size, 0, 0, 1, 32, len(image), place)
        place += len(image)
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_bytes(struct.pack('<HHH', 0, 1, len(sizes)) + entries + b''.join(images))
    return file
