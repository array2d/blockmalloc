from functools import cache
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


ink, muted, blue = "#17324A", "#49647A", "#1959A7"
live, available, untouched = "#007668", "#A8431A", "#5F7587"
font_directory = Path("/System/Library/Fonts/Supplemental")

release = [
    ("Block 3 is live", "Block 1 is the only free block. Four blocks have been issued.", 1, False, 3),
    ("Check header 3", "Take the pool lock. Header 3 at byte 6 confirms the block is live.", 1, False, 3),
    ("Link block 3 to block 1", "Clear the used bit and store the old list head in header 3.", 1, True, 3),
    ("Publish the new head", "Set the head to 3, decrement the live count and unlock. The list is now 3 → 1.", 3, True, 2),
]

allocation = [
    ("Two blocks are free", "The free list starts at block 3. Its header points to block 1.", 3, True, 2),
    ("Read the first link", "Take the pool lock. Read the next free index from header 3 at byte 6.", 3, True, 2),
    ("Move the head to block 1", "Block 3 leaves the list. Block 1 is still available for the next request.", 1, True, 2),
    ("Return index 3", "Mark block 3 live, clear its link, increment the live count and unlock.", 1, False, 3),
]


@cache
def font(size, bold):
    if font_directory.exists():
        return ImageFont.truetype(str(font_directory / ("Arial Bold.ttf" if bold else "Arial.ttf")), size)
    return ImageFont.truetype("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf", size)


def frame(call, steps, index, progress):
    title, explanation, head, linked, count = steps[index]
    locked = index in (1, 2)
    image = Image.new("RGB", (1024, 526), "#F4F8FC")
    draw = ImageDraw.Draw(image)

    def label(x, y, text, size=20, color=ink, bold=False, anchor="lm"):
        face = font(size, bold)
        left, _, right, _ = draw.textbbox((x, y), text, font=face, anchor=anchor)
        assert 0 <= left and right <= image.width, text
        draw.text((x, y), text, font=face, fill=color, anchor=anchor)

    def link(start, end, top, bend, bottom, color):
        draw.line([(start, top), (start, bend), (end, bend), (end, bottom)], color, 4)
        direction = 1 if bottom > bend else -1
        draw.polygon([(end, bottom), (end - 8, bottom - 12 * direction),
                      (end + 8, bottom - 12 * direction)], color)
        point = round(start + progress * (end - start))
        draw.ellipse((point - 6, bend - 6, point + 6, bend + 6), "#FFAD40", color, 2)

    draw.rectangle((0, 0, 1024, 86), ink)
    label(28, 24, call, 19, "#B9DDFF", True)
    label(28, 58, title, 30, "white", True)
    label(995, 44, f"{index + 1}  /  {len(steps)}", 23, "white", True, "rm")
    draw.rectangle((0, 84, 1024 * (index + progress) / len(steps), 89), "#FFAD40")

    fields = [("free_next_id", str(head)), ("malloc_blocks", "4"), ("used_blocks", str(count)),
              ("Pool lock", "Held" if locked else "Idle")]
    for column, (field, value) in enumerate(fields):
        x = 24 + 246 * column
        draw.rounded_rectangle((x, 108, x + 237, 162), 9, "#DFEDFC")
        label(x + 14, 135, field, 19, muted)
        label(x + 222, 135, value, 21, available if value == "Held" else blue, True, "rm")

    label(24, 236, "Headers", 22, ink, True)
    label(24, 265, "2 bytes each", 18, muted)
    label(24, 358, "Payloads", 22, ink, True)
    label(24, 386, "Byte offsets", 18, muted)
    labels = ["Live", "Free · end", "Live", "Free → 1" if linked else "Live", "Untouched"]
    for block, state in enumerate(labels):
        x = 255 + 164 * block
        color = live if state == "Live" else untouched if block == 4 else available
        draw.rounded_rectangle((x - 78, 212, x + 78, 288), 9, color)
        label(x, 234, f"Block {block}", 17, "white", False, "mm")
        label(x, 264, state, 22, "white", True, "mm")
        start = 128 + 64 * block
        draw.rounded_rectangle((x - 78, 344, x + 78, 401), 8, "#FFE9CF")
        label(x, 373, f"{start}–{start + 63}", 21, "#79310F", True, "mm")

    if locked:
        draw.rounded_rectangle((665, 207, 829, 293), 12, outline=blue, width=3)
    link(246, 255 + 164 * head, 162, 185, 211, blue)
    if linked:
        link(747, 419, 289, 316, 289, available)

    draw.rectangle((0, 423, 1024, 526), ink)
    label(26, 454, explanation, 21, "white", True)
    label(26, 493, "First 5 of 62 blocks shown. The 64 payload bytes at offsets 320–383 stay unchanged.",
          19, "#C4DDF5")
    return image.quantize(128)


def generate(filename, call, steps):
    frames = [frame(call, steps, index, tick / 12)
              for index in range(len(steps)) for tick in range(1, 13)]
    frames[0].save(Path(__file__).with_name(filename), save_all=True, append_images=frames[1:],
                   duration=([80] * 11 + [2850]) * len(steps), loop=0, optimize=True)


if __name__ == "__main__":
    generate("free.gif", "blocks_free(&metadata, pool, 3)", release)
    generate("malloc.gif", "blocks_alloc(&metadata, pool)", allocation)
