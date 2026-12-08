"""Generates the example application icons (macOS .icns and Windows .ico).

Run manually when the artwork changes; the generated files are committed.
"""
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent
BACKGROUND = (11, 18, 32, 255)
ACCENT = (76, 194, 255, 255)


def render(size: int) -> Image.Image:
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    scale = size / 128.0
    radius = int(24 * scale)
    draw.rounded_rectangle([0, 0, size - 1, size - 1], radius=radius, fill=BACKGROUND)
    points = [(64, 22), (100, 46), (100, 82), (64, 106), (28, 82), (28, 46)]
    scaled = [(x * scale, y * scale) for x, y in points]
    width = max(1, int(8 * scale))
    draw.line(scaled + [scaled[0]], fill=ACCENT, width=width, joint="curve")
    draw.line(
        [(64 * scale, 44 * scale), (64 * scale, 84 * scale)],
        fill=ACCENT,
        width=width,
    )
    draw.line(
        [(44 * scale, 64 * scale), (84 * scale, 64 * scale)],
        fill=ACCENT,
        width=width,
    )
    return image


def write_icns(path: Path) -> None:
    entries = [
        (b"icp4", 16),
        (b"icp5", 32),
        (b"icp6", 64),
        (b"ic07", 128),
        (b"ic08", 256),
        (b"ic09", 512),
        (b"ic10", 1024),
    ]
    chunks = []
    for kind, size in entries:
        image = render(size)
        from io import BytesIO

        buffer = BytesIO()
        image.save(buffer, format="PNG")
        payload = buffer.getvalue()
        chunks.append(kind + (len(payload) + 8).to_bytes(4, "big") + payload)
    body = b"".join(chunks)
    path.write_bytes(b"icns" + (len(body) + 8).to_bytes(4, "big") + body)


def write_ico(path: Path) -> None:
    render(256).save(path, format="ICO", sizes=[(16, 16), (32, 32), (48, 48), (256, 256)])


if __name__ == "__main__":
    write_icns(ROOT / "hello.icns")
    write_ico(ROOT / "hello.ico")
    render(512).save(ROOT / "hello.png")
    print("wrote hello.icns, hello.ico, hello.png")
