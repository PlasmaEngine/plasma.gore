"""Makes the textures of the flesh materials and the photographed blood decals from their CC0 originals.

    python Tools/MakeGoreTextures.py <folder with the originals> [<name> ...]

Assets/Textures/Gore/<Name>.png     red and green: slope of the surface along x and y, 0.5 is flat. Blue: height.
Assets/Decals/Gore/<Name>_D.png     grey tint in RGB, coverage in alpha
Assets/Decals/Gore/<Name>_N.png     normals of the raised liquid, green points down the image
Assets/Decals/Gore/<Name>_ORM.png   occlusion, roughness, metallic

Any seamless height map can become a flesh texture this way: the material only takes the structure from it, the colours
come from its own parameters. The originals and their licences are listed in Assets/Textures/Gore/CREDITS.txt.
"""
import os
import sys

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None

ASSETS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'Assets')
FLESH_SIZE = 1024
DECAL_SIZE = 512

ACG = 'ambientCG/{0}/{0}_2K-JPG_{1}.jpg'
T3D = '3dtextures/{0}/{1}'

# name: (original, height taken as (low, high) percentiles, inverted, blur in pixels of the result)
FLESH = {
    'MuscleAcross': (ACG.format('Lava005', 'Color'), (0.5, 99.7), False, 0.6),
    'MuscleAlong': (T3D.format('organic-abstract-006', 'Abstract_Organic_006_height.png'), (0.2, 99.8), False, 0.0),
    'Fat': (T3D.format('abstract-organic-003', 'Abstract_Organic_003_height.png'), (0.2, 99.8), False, 0.8),
    'Marrow': (ACG.format('Foam003', 'Displacement'), (1.0, 85.0), False, 1.0),
    'Bone': (ACG.format('Sponge003', 'Displacement'), (0.3, 99.5), False, 0.8),
    'Burnt': (ACG.format('Lava003', 'Color'), (0.5, 99.8), False, 0.6),
    'CreatureFlesh': (T3D.format('brain-matter-001', 'Brain_Matter_001_DISP.png'), (0.2, 99.8), False, 0.8),
    'RobotParts': (ACG.format('Chip005', 'Displacement'), (0.5, 99.5), False, 0.5),
}

# name: (original, degrees counterclockwise, blur of the tint in pixels)
DECALS = {
    'BloodPool': ('TextureNinja/BloodDrop02.png', 0, 6.0),
    'BloodSmear': ('TextureNinja/BloodFabric01.png', 68, 0.8),
    'BloodDrops1': ('TextureNinja/BloodDrop34.png', 0, 0.8),
    'BloodDrops2': ('TextureNinja/BloodDrop33.png', 0, 0.8),
    'BloodFlung1': ('TextureNinja/BloodSpatter01.png', 180, 0.8),
    'BloodFlung2': ('TextureNinja/BloodSpatter02.png', 0, 0.8),
}


def smoothstep(low, high, v):
    t = np.clip((v - low) / (high - low), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def blur(v, sigma):
    """Wraps around the borders."""
    if sigma <= 0.0:
        return v
    x, y = np.fft.fftfreq(v.shape[1]), np.fft.fftfreq(v.shape[0])
    return np.real(np.fft.ifft2(np.fft.fft2(v) * np.exp(-2.0 * (np.pi * sigma) ** 2 * (x[None, :] ** 2 + y[:, None] ** 2))))


def load_gray(path):
    image = Image.open(path)
    if image.mode.startswith('I'):
        return np.asarray(image, dtype=np.float64)
    return np.asarray(image.convert('RGB'), dtype=np.float64) @ np.array((0.3, 0.59, 0.11))


def resize(v, size):
    return np.asarray(Image.fromarray(v.astype(np.float32)).resize((size, size), Image.LANCZOS), dtype=np.float64)


def slope(height):
    """Along x and y, in heights per texture width, across the borders."""
    size = height.shape[0]
    return (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * size / 2.0, (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * size / 2.0


def save(rel, channels):
    path = os.path.join(ASSETS, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray((np.clip(np.dstack(channels), 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)).save(path, optimize=True)
    print(rel, os.path.getsize(path) // 1024, 'KB')


def make_flesh(originals, name):
    source, (low, high), inverted, sigma = FLESH[name]
    v = load_gray(os.path.join(originals, source))
    v = np.clip((v - np.percentile(v, low)) / (np.percentile(v, high) - np.percentile(v, low)), 0.0, 1.0)
    if inverted:
        v = 1.0 - v
    v = np.clip(blur(resize(v, FLESH_SIZE), sigma), 0.0, 1.0)

    # the shader counts on a mean of about one half
    v = v ** (np.log(0.5) / np.log(np.clip(v.mean(), 0.2, 0.8)))

    # the steepest places of every texture are equally steep; the shader knows how steep that is
    x, y = slope(v)
    steep = np.percentile(np.hypot(x, y), 98.5)
    save('Textures/Gore/%s.png' % name, (x / steep * 0.5 + 0.5, y / steep * 0.5 + 0.5, v))


def make_decal(originals, name):
    source, degrees, sigma = DECALS[name]
    image = Image.open(os.path.join(originals, source)).convert('RGBA').rotate(degrees, Image.BICUBIC)

    # the square around almost everything there is
    alpha = np.asarray(image.getchannel('A'), dtype=np.float64)
    left, right = np.searchsorted(np.cumsum(alpha.sum(0)) / alpha.sum(), (0.006, 0.994))
    top, bottom = np.searchsorted(np.cumsum(alpha.sum(1)) / alpha.sum(), (0.006, 0.994))
    half = max(right - left, bottom - top) * 0.56
    x, y = (left + right) / 2.0, (top + bottom) / 2.0
    image = image.crop((int(x - half), int(y - half), int(x + half), int(y + half)))

    pixels = np.asarray(image, dtype=np.float64) / 255.0
    alpha = resize(pixels[..., 3], DECAL_SIZE)
    tone = resize((pixels[..., :3] @ np.array((0.3, 0.59, 0.11))) * pixels[..., 3], DECAL_SIZE) / np.maximum(alpha, 0.05)

    # nothing may touch the border of the decal
    line = np.abs(np.linspace(-1.0, 1.0, DECAL_SIZE))
    alpha = np.clip(alpha * (1.0 - smoothstep(0.93, 0.995, np.maximum(line[None, :], line[:, None]))), 0.0, 1.0)

    # paper shines through where the liquid is thin
    inside = alpha > 0.5
    low, high = np.percentile(tone[inside], (3, 97))
    thin = np.clip((tone - low) / max(high - low, 0.05), 0.0, 1.0)
    weight = blur(alpha, sigma) + 1.0e-3
    thin = np.clip((blur(thin * alpha, sigma) + 1.0e-3) / weight, 0.0, 1.0)
    thick = (1.0 - thin) * alpha

    tint = 0.62 + 0.38 * thin
    height = blur(smoothstep(0.1, 0.9, alpha) * (0.6 + 0.4 * thick), 1.6)
    x, y = slope(height)
    x, y = x / DECAL_SIZE * 3.0, y / DECAL_SIZE * 3.0
    length = np.sqrt(x * x + y * y + 1.0)

    save('Decals/Gore/%s_D.png' % name, (tint, tint, tint, alpha))
    save('Decals/Gore/%s_N.png' % name, (0.5 - x / length * 0.5, 0.5 - y / length * 0.5, 0.5 + 0.5 / length))
    save('Decals/Gore/%s_ORM.png' % name, (np.ones_like(alpha), 0.42 - 0.27 * thick, np.zeros_like(alpha)))


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)

    names = sys.argv[2:] or [*FLESH, *DECALS]
    for name in names:
        (make_flesh if name in FLESH else make_decal)(sys.argv[1], name)


if __name__ == '__main__':
    main()
