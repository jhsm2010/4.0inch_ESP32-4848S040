# 将设备 /shot 输出的 24 位 BMP 转为 PNG（纯标准库），便于远程核对屏幕显示
import struct, sys, zlib

def bmp2png(src, dst):
    d = open(src, 'rb').read()
    assert d[:2] == b'BM', 'not bmp'
    off = struct.unpack_from('<I', d, 10)[0]
    w, h = struct.unpack_from('<ii', d, 18)
    bpp = struct.unpack_from('<H', d, 28)[0]
    assert bpp == 24, bpp
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(h):           # BMP 自底向上
        base = off + (h - 1 - y) * stride
        row = bytearray()
        row.append(0)            # PNG filter none
        for x in range(w):
            b, g, r = d[base + x * 3: base + x * 3 + 3]
            row += bytes((r, g, b))
        rows.append(bytes(row))
    raw = b''.join(rows)

    def chunk(tag, data):
        c = struct.pack('>I', len(data)) + tag + data
        return c + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)

    png = b'\x89PNG\r\n\x1a\n'
    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 6))
    png += chunk(b'IEND', b'')
    open(dst, 'wb').write(png)
    print('ok', dst, w, h)

if __name__ == '__main__':
    bmp2png(sys.argv[1], sys.argv[2])