# Sherman HD films: every film of Rainbow Six and Eagle Watch at twice its size, as MP4s that
# Sherman plays in place of the originals (same name, .mp4, in mods\data\video or mods\mpack\video).
# Each frame: the AI upscaler of the texture packs (4x; an ONNX model, named by the environment variable SHERMAN_UPSCALER), then reduced to
# 2x (INTER_AREA), not sharpened: the look of the 2x-AI-NoSharpening texture packs.
# Frames already done are kept (the work can be stopped and started again).
#   python3 films.py <work dir> <film>...
import os, sys, subprocess, hashlib, json, numpy as np, cv2, onnxruntime as ort

so = ort.SessionOptions(); so.intra_op_num_threads = 2; so.inter_op_num_threads = 1
sess = ort.InferenceSession(os.environ['SHERMAN_UPSCALER'], so, providers=['CPUExecutionProvider'])

def up2(bgr):
    h, w, _ = bgr.shape
    rgb = bgr[:, :, ::-1].astype(np.float32) / 255
    P = 8
    padded = np.pad(rgb, ((P, P), (P, P), (0, 0)), mode='reflect')
    out = np.zeros((h * 4, w * 4, 3), np.float32)
    T = 256
    for y0 in range(0, h, T):
        for x0 in range(0, w, T):
            y1, x1 = min(h, y0 + T), min(w, x0 + T)
            tile = padded[y0:y1 + 2 * P, x0:x1 + 2 * P]
            y = sess.run(None, {'input': np.ascontiguousarray(tile.transpose(2, 0, 1)[None])})[0][0].transpose(1, 2, 0)
            out[y0 * 4:y1 * 4, x0 * 4:x1 * 4] = y[4 * P:4 * P + (y1 - y0) * 4, 4 * P:4 * P + (x1 - x0) * 4]
    out = cv2.resize(np.clip(out, 0, 1), (w * 2, h * 2), interpolation=cv2.INTER_AREA)
    return (np.clip(out, 0, 1)[:, :, ::-1] * 255 + 0.5).astype(np.uint8)

work = sys.argv[1]
for film in sys.argv[2:]:
    name = os.path.basename(film)
    d = os.path.join(work, name)
    src, dst = os.path.join(d, 'src'), os.path.join(d, 'up')
    os.makedirs(src, exist_ok=True); os.makedirs(dst, exist_ok=True)
    if not os.path.exists(os.path.join(d, 'frames.done')):
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', film, '-fps_mode', 'passthrough', os.path.join(src, '%05d.png')], check=True)
        open(os.path.join(d, 'frames.done'), 'w').write('')
    frames = sorted(os.listdir(src))
    cache = {}
    done = 0
    for f in frames:
        o = os.path.join(dst, f)
        if os.path.exists(o): done += 1; continue
        img = cv2.imread(os.path.join(src, f))
        k = hashlib.md5(img.tobytes()).hexdigest()
        if k in cache:                                # (a frame the same as one done: the same result)
            cv2.imwrite(o + '.tmp.png', cache[k]); os.replace(o + '.tmp.png', o)
        else:
            u = up2(img)
            cv2.imwrite(o + '.tmp.png', u); os.replace(o + '.tmp.png', o)
            if len(cache) < 64: cache[k] = u
        done += 1
        if done % 50 == 0: print(name, done, '/', len(frames), flush=True)
    print(name, 'frames done', len(frames), flush=True)
