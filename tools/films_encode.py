# Sherman HD films, second part: the upscaled frames of a film (films_upscale.py) and the original's
# sound into an MP4 Sherman plays in its place: H.264 (CRF 16, yuv420p) at the original's exact
# frame rate, the sound as AAC, the index at the front (+faststart).
#   python3 encode.py <work dir> <out dir> <film>...
import os, subprocess, sys

work, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
for film in sys.argv[3:]:
    name = os.path.basename(film)
    d = os.path.join(work, name)
    src, up = os.path.join(d, 'src'), os.path.join(d, 'up')
    n_src, n_up = len(os.listdir(src)), len([f for f in os.listdir(up) if not f.endswith('.tmp.png')])
    if n_up != n_src:
        print(name, 'not finished:', n_up, 'of', n_src, 'frames'); continue
    rate = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=r_frame_rate',
                           '-of', 'default=nw=1:nk=1', film], capture_output=True, text=True, check=True).stdout.strip()
    mp4 = os.path.join(out, os.path.splitext(name)[0] + '.mp4')
    cmd = ['ffmpeg', '-v', 'error', '-y', '-framerate', rate, '-i', os.path.join(up, '%05d.png'), '-i', film,
           '-map', '0:v:0', '-map', '1:a:0?', '-c:v', 'libx264', '-crf', '16', '-preset', 'veryfast',
           '-pix_fmt', 'yuv420p', '-r', rate, '-c:a', 'aac', '-b:a', '192k', '-movflags', '+faststart', mp4]
    subprocess.run(cmd, check=True)
    print(name, '->', mp4, rate, n_src, 'frames', flush=True)
