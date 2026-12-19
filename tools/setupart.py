# The setup's artwork (res/Sherman_Guy.png) at the size the setup draws it, as premultiplied
# BGRA rows (top first) after a u32 width and height: res/sherman_guy.bgra (setup.rc, RCDATA 2).
import sys, struct, numpy as np
from PIL import Image
H = int(sys.argv[3]) if len(sys.argv) > 3 else 300
im = Image.open(sys.argv[1]).convert('RGBA')
W = round(im.width * H / im.height)
a = np.asarray(im).astype(np.float32) / 255
a[:, :, :3] *= a[:, :, 3:4]                      # premultiplied before resampling (no dark fringes)
ch = [np.asarray(Image.fromarray(a[:, :, i]).resize((W, H), Image.LANCZOS)) for i in range(4)]
p = np.clip(np.dstack(ch), 0, 1)
p[:, :, :3] = np.minimum(p[:, :, :3], p[:, :, 3:4])
b = (p * 255 + 0.5).astype(np.uint8)[:, :, [2, 1, 0, 3]]
open(sys.argv[2], 'wb').write(struct.pack('<2I', W, H) + b.tobytes())
print(W, H)
