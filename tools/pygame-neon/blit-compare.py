# Runs a fixed set of pygame blits and saves every result, to compare two builds:
#   python3 blit-compare.py stock.bin    (stock pygame)
#   python3 blit-compare.py neon.bin     (NEON surface module first on PYTHONPATH)
#   cmp stock.bin neon.bin
import os, sys, random, hashlib, time
os.environ["SDL_VIDEODRIVER"] = "dummy"; os.environ["SDL_AUDIODRIVER"] = "dummy"
import pygame
pygame.display.init()
pygame.display.set_mode((64, 64))
out = sys.argv[1]
rnd = random.Random(1234)

def rand_surf(w, h, alpha):
    s = pygame.Surface((w, h), pygame.SRCALPHA if alpha else 0, 32)
    if not alpha:
        s = s.convert()
    data = bytes(rnd.getrandbits(8) for _ in range(w * h * 4))
    img = pygame.image.frombuffer(data, (w, h), "RGBA")
    if alpha:
        s = img.copy().convert_alpha()
    else:
        s.blit(img.copy(), (0, 0))
    return s

results = []
flags = [0, pygame.BLEND_RGB_ADD, pygame.BLEND_RGB_SUB, pygame.BLEND_RGB_MULT, pygame.BLEND_RGB_MIN, pygame.BLEND_RGB_MAX,
         pygame.BLEND_RGBA_ADD, pygame.BLEND_RGBA_SUB, pygame.BLEND_RGBA_MULT, pygame.BLEND_RGBA_MIN, pygame.BLEND_RGBA_MAX,
         pygame.BLEND_PREMULTIPLIED]
sizes = [(1, 1), (3, 5), (7, 3), (16, 9), (33, 17), (64, 40), (101, 37)]
t0 = time.time()
for (w, h) in sizes:
    for sa in (False, True):
        for da in (False, True):
            for fl in flags:
                for surf_alpha in (None, 128):
                    src = rand_surf(w, h, sa)
                    dst = rand_surf(w + 7, h + 5, da)
                    if surf_alpha is not None:
                        src.set_alpha(surf_alpha)
                    dst.blit(src, (3, 2), special_flags=fl)
                    results.append(pygame.image.tobytes(dst, "RGBA"))
            # colorkey, subsurface sources, fills with blending
            src = rand_surf(w, h, sa)
            src.set_colorkey(src.get_at((0, 0)))
            dst = rand_surf(w + 3, h + 3, da)
            dst.blit(src, (1, 1))
            results.append(pygame.image.tobytes(dst, "RGBA"))
            big = rand_surf(w + 10, h + 10, sa)
            sub = big.subsurface((5, 5, w, h))
            dst = rand_surf(w + 4, h + 4, da)
            dst.blit(sub, (2, 2))
            results.append(pygame.image.tobytes(dst, "RGBA"))
            for fl in flags[:11]:
                dst = rand_surf(w + 2, h + 2, da)
                dst.fill((rnd.randrange(256), rnd.randrange(256), rnd.randrange(256), rnd.randrange(256)),
                         (1, 1, w, h), special_flags=fl)
                results.append(pygame.image.tobytes(dst, "RGBA"))
with open(out, "wb") as f:
    for r in results:
        f.write(len(r).to_bytes(4, "little") + r)
print("%d results in %.1fs, %s, surface module %s" % (len(results), time.time() - t0,
      hashlib.sha256(b"".join(results)).hexdigest()[:16], os.path.basename(os.path.dirname(pygame.surface.__file__))))
