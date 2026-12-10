#!/usr/bin/env python3
"""Generate a minimal, title-free black-and-white bouncing-ball GIF for Google Slides."""

from concurrent.futures import ThreadPoolExecutor
import os
import subprocess
import tempfile

OUT_GIF = "/home/isaac/sen_322_project/ball_race.gif"
OUT_PREVIEW = "/home/isaac/sen_322_project/ball_race_preview.png"

WIDTH, HEIGHT = 1280, 560
FPS = 15
TOTAL_REQS = 10000.0
# Exact 1x real-time pace for 10,000 reqs per crossing:
# runs 36.5s so even PHP+Apache (274 req/s) travels all the way to its right wall
# while C++ Write-Behind bounces back and forth 55 times.
RUN_SEC = TOTAL_REQS / 274.0  # 36.50s

LANES = [
    {"name": "C++ · Write-Behind",    "rps": 15137.0, "sub": "15,137 req/s"},
    {"name": "C++ · Direct Postgres", "rps": 3043.0,  "sub": "3,043 req/s"},
    {"name": "FastAPI · Write-Behind","rps": 1544.0,  "sub": "1,544 req/s"},
    {"name": "PHP + Apache · Direct", "rps": 274.0,   "sub": "274 req/s"},
]

TRACK_X0 = 340.0
TRACK_X1 = 1210.0
TRACK_W = TRACK_X1 - TRACK_X0


def bounce_pos(t: float, rps: float) -> float:
    """Triangle wave in [0, 1] where each crossing (0->1 or 1->0) is 50,000 requests at 1x real time."""
    legs = (rps * t) / TOTAL_REQS
    cycle = legs % 2.0
    return cycle if cycle <= 1.0 else (2.0 - cycle)


def make_svg(t: float) -> str:
    rows = []
    start_y = 95
    step_y = 122

    for idx, lane in enumerate(LANES):
        y = start_y + idx * step_y
        frac = bounce_pos(t, lane["rps"])
        bx = TRACK_X0 + frac * TRACK_W
        ball_r = 15 if idx == 0 else 12

        rows.append(f"""
  <g>
    <text x="56" y="{y - 4}" class="lane-title">{lane["name"]}</text>
    <text x="56" y="{y + 18}" class="lane-sub">{lane["sub"]}</text>
    <line x1="{TRACK_X0}" y1="{y}" x2="{TRACK_X1}" y2="{y}" stroke="#D6D6D6" stroke-width="2"/>
    <line x1="{TRACK_X0}" y1="{y - 10}" x2="{TRACK_X0}" y2="{y + 10}" stroke="#000000" stroke-width="1.5"/>
    <line x1="{TRACK_X1}" y1="{y - 10}" x2="{TRACK_X1}" y2="{y + 10}" stroke="#000000" stroke-width="1.5"/>
    <circle cx="{bx:.1f}" cy="{y}" r="{ball_r}" fill="#000000"/>
  </g>""")

    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {WIDTH} {HEIGHT}" width="{WIDTH}" height="{HEIGHT}">
  <defs>
    <style>
      .lane-title {{ font-family: 'Libre Baskerville', Georgia, 'Times New Roman', serif; font-size: 18px; font-weight: 700; fill: #000000; }}
      .lane-sub   {{ font-family: 'Libre Baskerville', Georgia, 'Times New Roman', serif; font-size: 13px; fill: #555555; }}
    </style>
  </defs>

  <rect x="0" y="0" width="{WIDTH}" height="{HEIGHT}" fill="#FFFFFF"/>
  {"".join(rows)}
</svg>"""


def render_frame(args: tuple[int, float, str]) -> None:
    idx, t, tmpdir = args
    svg_path = os.path.join(tmpdir, f"f_{idx:04d}.svg")
    png_path = os.path.join(tmpdir, f"f_{idx:04d}.png")
    with open(svg_path, "w", encoding="utf-8") as f:
        f.write(make_svg(t))
    subprocess.run(
        ["rsvg-convert", "-w", str(WIDTH), "-h", str(HEIGHT), svg_path, "-o", png_path],
        check=True,
    )


def main() -> None:
    n_frames = int(round(RUN_SEC * FPS))
    tasks: list[tuple[int, float, str]] = []

    with tempfile.TemporaryDirectory() as tmpdir:
        for i in range(n_frames):
            t = i / FPS
            tasks.append((i, t, tmpdir))

        with ThreadPoolExecutor(max_workers=6) as ex:
            list(ex.map(render_frame, tasks))

        mid_png = os.path.join(tmpdir, f"f_{int(n_frames * 0.2):04d}.png")
        subprocess.run(["cp", mid_png, OUT_PREVIEW], check=True)

        palette = os.path.join(tmpdir, "palette.png")
        pattern = os.path.join(tmpdir, "f_%04d.png")
        subprocess.run(
            [
                "ffmpeg", "-y", "-framerate", str(FPS), "-i", pattern,
                "-vf", "palettegen=max_colors=16:stats_mode=full", palette,
            ],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True,
        )
        subprocess.run(
            [
                "ffmpeg", "-y", "-framerate", str(FPS), "-i", pattern, "-i", palette,
                "-lavfi", "paletteuse=dither=none", "-loop", "0", OUT_GIF,
            ],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True,
        )

    size_kb = os.path.getsize(OUT_GIF) / 1024.0
    print(f"Created {OUT_GIF} ({size_kb:.1f} KB, {n_frames} frames, {RUN_SEC:.2f}s)")


if __name__ == "__main__":
    main()
