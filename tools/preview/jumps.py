#!/usr/bin/env python3
# One-frame jumps in a recording that runs smoothly otherwise (jumps.sh):
#   jumps.py VIDEO [STEPS] [--sheet OUT.png]
# The picture is cut into tiles. How much changes in each from one frame to the next is about what changed there or in
# the tiles beside it a frame or two before and after: an edge that moves through comes from one and goes on into
# another. A jump is a change several times as big as all of those. STEPS (frames.py step's)
# says when something was opened or closed: that may come all at once. --sheet: each jump, before, after and the
# difference x8. Exits 1 if there are any.
#   jumps.py VIDEO --flicker
# For what runs in real time: frames much of whose change the next one undoes. Text on the move does that too, a little.
import subprocess
import sys

import numpy as np

TILE = 40
FACTOR = 3.0  # as many times the change of the frames around it
CLIP = 40     # no pixel counts for more than this (or an edge that covers a bright star would do)
UNDONE = 0.12 # of the picture, and it's a flicker
FLOOR = 1.6   # and at least this much more than that, averaged over the tile (0..255)


def frames(path):
    size = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "stream=width,height",
                           "-of", "csv=p=0", path], capture_output=True, text=True, check=True).stdout
    w, h = map(int, size.strip().strip(",").split(",")[:2])
    data = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                          capture_output=True, check=True).stdout
    return np.frombuffer(data, np.uint8).reshape(-1, h, w, 3).astype(np.int16)


def tiles(change):
    h, w = (n // TILE * TILE for n in change.shape)
    return change[:h, :w].reshape(h // TILE, TILE, w // TILE, TILE).mean((1, 3))


def beside(change):
    """each tile's change, or that of the biggest of the tiles around it"""
    padded = np.pad(change, 1)
    h, w = change.shape
    return np.maximum.reduce([padded[y:y + h, x:x + w] for y in range(3) for x in range(3)])


def flicker(video):
    found = 0
    for i in range(1, len(video) - 1):
        a, b, c = video[i - 1:i + 2]
        undone = np.minimum(np.abs(b - a).max(2), np.abs(c - b).max(2)) - np.abs(c - a).max(2) > 8
        if (share := undone.mean()) > UNDONE:
            found += 1
            print(f"  {i / 60:.3f} s: {share:.0%} of the picture changes and changes back")
    print(f"  {len(video)} frames, {found} flicker(s)")
    sys.exit(bool(found))


def main():
    args = sys.argv[1:]
    if "--flicker" in args:
        args.remove("--flicker")
        flicker(frames(args[0]))
    sheet = args.pop(args.index("--sheet") + 1) if "--sheet" in args else None
    args = [a for a in args if a != "--sheet"]
    video = frames(args[0])
    steps = [float(line.split()[0]) for line in open(args[1])] if len(args) > 1 else []
    excused = {round(at * 60) + i for at in steps for i in (0, 1)}
    change = np.stack([tiles(np.minimum(np.abs(b - a).mean(2), CLIP)) for a, b in zip(video, video[1:])])  # [i]: from frame i to i + 1
    found = []
    for i in range(2, len(change) - 2):
        if excused & {i, i + 1}:
            continue
        around = beside(np.maximum.reduce([change[i - 2], change[i - 1], change[i + 1], change[i + 2]]))
        over = (change[i] > FACTOR * around) & (change[i] > around + FLOOR)
        if over.any():
            y, x = np.unravel_index(np.argmax(np.where(over, change[i] - around, 0)), over.shape)
            found.append(i)
            print(f"  {(i + 1) / 60:.3f} s: {over.sum()} tile(s), most at {x * TILE},{y * TILE}: {change[i][y, x]:.1f} "
                  f"where the frames around it change by {around[y, x]:.1f}")
    print(f"  {len(video)} frames, {len(found)} jump(s)")
    if sheet and found:
        from PIL import Image
        rows = [np.hstack([video[i], video[i + 1], np.clip(np.abs(video[i + 1] - video[i]) * 8, 0, 255)]) for i in found[:8]]
        Image.fromarray(np.vstack(rows).astype(np.uint8)).save(sheet)
    sys.exit(bool(found))


if __name__ == "__main__":
    main()
