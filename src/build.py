#!/usr/bin/env python3
"""Assemble the 3D clip: C software-3D renderer -> labels/subtitles -> ffmpeg.

Usage:
  build.py preview   render preview frames into preview/
  build.py final     render 4 segments in parallel, concat, mux audio
"""
import os, subprocess, sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W, H, FPS, DUR = 720, 1280, 24, 46.0
SEG = 40.0 / 12.0
TECH = ["Instancing", "PBR Materials", "Ray Tracing", "Subdivision Surface",
        "Feather Groom", "Inverse Kinematics", "Rayleigh Scattering",
        "Emission", "Volumetric Light", "Motion Blur",
        "Quaternion Rotation", "ACES Tone Mapping"]
AR = "/usr/share/fonts/truetype/noto/NotoNaskhArabic-Bold.ttf"
EN = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
SUBS = [(0.0, "مرات ما تكون عالق لأنك ما تعرف الصح..."),
        (4.2, "تكون عالق لأن الخيارين يبينون صح مية بالمية."),
        (8.6, "واحد يجرّك لمستقبلك، والثاني يشدّك لرضا الناس،"),
        (13.0, "للعادات، ولصورة قديمة انزرعت بيك من الطفولة."),
        (17.2, "فتسأل: شلون أرضي الكل؟ بينما السؤال الحقيقي:"),
        (21.4, "هذا القرار شنو يفيدني، وشنو يضرني؟"),
        (25.2, "مو أنانية... وضوح."),
        (27.6, "لأن حياتك إذا عشتها حتى تعجب غيرك، راح تظل واقف بين بابين."),
        (32.6, "الحرية ما تجي من اختيار يرضي الجميع،"),
        (35.6, "تجي من اختيار صادق وياك، وتتحمل نتيجته مية بالمية.")]

def clamp(x, a=0, b=1): return max(a, min(b, x))
def ease(t): t = clamp(t); return t * t * (3 - 2 * t)

_VIG = None
def vignette():
    global _VIG
    if _VIG is None:
        v = Image.new("L", (W, H), 0)
        ImageDraw.Draw(v).ellipse([-220, -160, W + 220, H + 160], fill=255)
        v = v.filter(ImageFilter.GaussianBlur(120))
        _VIG = v.point(lambda p: int(120 + p * 0.53))
    return _VIG

def overlay(raw, t):
    im = Image.frombytes("RGB", (W, H), raw).convert("RGBA")
    d = ImageDraw.Draw(im, "RGBA")
    stage = min(11, int(t / SEG)) if t < 40 else 11
    sp = clamp((t - stage * SEG) / SEG) if t < 40 else 1
    if t < 40:  # technique label, lower-third above subtitles
        label = f"{stage + 1:02d}  {TECH[stage]}"
        f = ImageFont.truetype(EN, 30)
        tw = d.textlength(label, font=f)
        fade = int(255 * clamp(min(sp / 0.12, (1 - sp) / 0.12 + 0.25)))
        d.rounded_rectangle([36, 1052, 36 + tw + 36, 1106], radius=14,
                            fill=(8, 14, 24, int(185 * fade / 255)))
        d.rectangle([36, 1052, 44, 1106], fill=(255, 196, 92, fade))
        d.text((58, 1063), label, font=f, fill=(255, 244, 220, fade))
    nt = t - 1.5  # narration starts at 1.5s
    cur = None
    for i, (st, txt) in enumerate(SUBS):
        en = SUBS[i + 1][0] if i + 1 < len(SUBS) else 37.7
        if st <= nt < en:
            cur = txt
    if cur:
        size = 37
        while size > 20:
            f = ImageFont.truetype(AR, size)
            tw = d.textlength(cur, font=f, language="ar")
            if tw <= 640:
                break
            size -= 2
        d.rounded_rectangle([360 - tw / 2 - 18, 1124, 360 + tw / 2 + 18, 1188],
                            radius=16, fill=(5, 10, 18, 205))
        d.text((360, 1156), cur, font=f, fill=(255, 250, 238, 255),
               anchor="mm", direction="rtl", language="ar")
    if t >= 40:  # end card
        a = ease((t - 40) / 1.2)
        d.rectangle([0, 0, W, H], fill=(6, 12, 24, int(92 * a)))
        f1 = ImageFont.truetype(AR, 58)
        f2 = ImageFont.truetype(EN, 34)
        d.text((360, 545), "ابحث، اكتشف، ابتكر، اخترع", font=f1,
               fill=(255, 226, 160, int(255 * a)), anchor="mm",
               direction="rtl", language="ar")
        d.line([190, 610, 530, 610], fill=(255, 196, 92, int(255 * a)), width=3)
        d.text((360, 665), "Feeling Stuck — بين بابين", font=f2,
               fill=(240, 246, 255, int(255 * a)), anchor="mm",
               direction="rtl", language="ar")
    black = Image.new("RGBA", (W, H), (0, 0, 0, 255))
    return Image.composite(im, black, vignette()).convert("RGB")

def render_frames(start, end):
    """Yield (frame_index, PIL image) from the C renderer."""
    proc = subprocess.Popen(
        [os.path.join(ROOT, "src", "renderer3d"), str(start), str(end), str(FPS)],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    n = W * H * 3
    for fr in range(start, end):
        raw = proc.stdout.read(n)
        if len(raw) < n:
            break
        yield fr, overlay(raw, fr / FPS)
    proc.wait()

def preview():
    times = [2.0, 5.0, 8.3, 11.6, 15.0, 18.3, 21.6, 25.0, 28.3, 31.6, 35.0, 38.3, 43.0]
    os.makedirs(os.path.join(ROOT, "preview"), exist_ok=True)
    for t in times:
        fr = int(t * FPS)
        for _, im in render_frames(fr, fr + 1):
            path = os.path.join(ROOT, "preview", f"t{t:04.1f}.png")
            im.save(path)
            print(path, flush=True)

def segment(start, end, out):
    cmd = ["ffmpeg", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24",
           "-s", f"{W}x{H}", "-r", str(FPS), "-i", "-",
           "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "18",
           "-preset", "medium", out]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
    for fr, im in render_frames(start, end):
        p.stdin.write(im.tobytes())
        if fr % 96 == 0:
            print(f"seg {start}: frame {fr}", flush=True)
    p.stdin.close(); p.wait()

def final():
    total = int(DUR * FPS)
    nseg = 4
    bounds = [(total * i // nseg, total * (i + 1) // nseg) for i in range(nseg)]
    procs = []
    for i, (s, e) in enumerate(bounds):
        out = os.path.join(ROOT, "preview", f"seg{i}.mp4")
        procs.append(subprocess.Popen(
            [sys.executable, os.path.abspath(__file__), "segment",
             str(s), str(e), out]))
    for p in procs:
        p.wait()
    lst = os.path.join(ROOT, "preview", "concat.txt")
    with open(lst, "w") as fh:
        for i in range(nseg):
            fh.write(f"file '{os.path.join(ROOT, 'preview', f'seg{i}.mp4')}'\n")
    silent = os.path.join(ROOT, "preview", "silent.mp4")
    subprocess.run(["ffmpeg", "-y", "-f", "concat", "-safe", "0", "-i", lst,
                    "-c", "copy", silent], check=True,
                   stderr=subprocess.DEVNULL)
    final_path = os.path.join(ROOT, "final", "feeling-stuck-3d.mp4")
    # narration delayed 1.5s over the music bed (our own original summary voice)
    subprocess.run([
        "ffmpeg", "-y", "-i", silent,
        "-i", os.path.join(ROOT, "audio", "narration.mp3"),
        "-i", os.path.join(ROOT, "audio", "music.wav"),
        "-filter_complex",
        "[1:a]adelay=1500|1500,volume=1.0[narr];"
        "[2:a]volume=0.55[mus];"
        "[narr][mus]amix=inputs=2:duration=longest:dropout_transition=0[a]",
        "-map", "0:v", "-map", "[a]", "-c:v", "copy",
        "-c:a", "aac", "-b:a", "160k", "-t", str(DUR),
        "-movflags", "+faststart", final_path],
        check=True, stderr=subprocess.DEVNULL)
    print(final_path)

if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "preview"
    if cmd == "preview":
        preview()
    elif cmd == "segment":
        segment(int(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
    elif cmd == "final":
        final()
