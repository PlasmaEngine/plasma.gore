// Draws the textures of the blood marks into Assets/Decals/Gore: node Tools/GenerateBloodMarks.mjs
//
// Every mark is a set of blobs, streaks and drops that flow into each other. Per mark:
//   <Name>_D.png    grey tint in RGB, coverage in alpha; the decal's colour gives the colour of the blood
//   <Name>_N.png    normals of the raised liquid, green points down the image
//   <Name>_ORM.png  occlusion, roughness, metallic
//
// Up in the image is the decal object's local +Z. Splat2 and Splat4 have a direction: they fly up. The other marks come from
// photographs, see MakeGoreTextures.py.

import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import { fileURLToPath } from 'node:url';

const SIZE = 512;
const OVERSAMPLING = 2;
const RES = SIZE * OVERSAMPLING;

const clamp = (v, lo = 0, hi = 1) => Math.min(hi, Math.max(lo, v));
const lerp = (a, b, t) => a + (b - a) * t;
const smoothstep = (a, b, v) => { const t = clamp((v - a) / (b - a)); return t * t * (3 - 2 * t); };

function createRandom(seed)
{
  let state = seed >>> 0;
  const next = () =>
  {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };

  return {
    range: (lo, hi) => lerp(lo, hi, next()),
    // Many small values and a few large ones.
    skewed: (lo, hi, power) => lerp(lo, hi, Math.pow(next(), power)),
    chance: (probability) => next() < probability,
  };
}

function hash(x, y, seed)
{
  let n = Math.imul(x, 374761393) ^ Math.imul(y, 668265263) ^ Math.imul(seed, 1274126177);
  n = Math.imul(n ^ (n >>> 13), 1274126177);
  return ((n ^ (n >>> 16)) >>> 0) / 4294967296;
}

// Gradient noise, about -1..1.
function noise(x, y, seed)
{
  const x0 = Math.floor(x), y0 = Math.floor(y), fx = x - x0, fy = y - y0;
  const corner = (i, j) =>
  {
    const angle = hash(x0 + i, y0 + j, seed) * Math.PI * 2;
    return Math.cos(angle) * (fx - i) + Math.sin(angle) * (fy - j);
  };

  const u = fx * fx * fx * (fx * (fx * 6 - 15) + 10), v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
  return lerp(lerp(corner(0, 0), corner(1, 0), u), lerp(corner(0, 1), corner(1, 1), u), v) * 1.5;
}

const fractal = (x, y, seed, octaves) =>
{
  let sum = 0, weight = 1, total = 0;
  for (let i = 0; i < octaves; ++i, x *= 2.03, y *= 2.03, weight *= 0.5, total += weight * 2)
    sum += noise(x, y, seed + i * 17) * weight;
  return sum / total * 1.6;
};

// A signed distance field over -1..1 in both axes, y up. Negative inside the liquid.
class Mark
{
  constructor(seed)
  {
    this.seed = seed;
    this.random = createRandom(seed);
    this.field = new Float32Array(RES * RES).fill(1);
  }

  // Merges a shape into the field. blend is the width of the neck between shapes that touch.
  stamp(cx, cy, reach, blend, distance)
  {
    const margin = reach + blend + 0.02;
    const toPixel = (v) => (v * 0.5 + 0.5) * RES;
    const x0 = Math.max(0, Math.floor(toPixel(cx - margin))), x1 = Math.min(RES - 1, Math.ceil(toPixel(cx + margin)));
    const y0 = Math.max(0, Math.floor(toPixel(-cy - margin))), y1 = Math.min(RES - 1, Math.ceil(toPixel(-cy + margin)));

    for (let py = y0; py <= y1; ++py)
    {
      const y = 1 - (py + 0.5) / RES * 2;
      for (let px = x0; px <= x1; ++px)
      {
        const x = (px + 0.5) / RES * 2 - 1;
        const d = distance(x, y), index = py * RES + px, old = this.field[index];
        const h = Math.max(blend - Math.abs(d - old), 0) / Math.max(blend, 1e-6);
        this.field[index] = Math.min(d, old) - h * h * blend * 0.25;
      }
    }
  }

  // A drop, drawn out by stretch along angle.
  drop(x, y, radius, angle = 0, stretch = 1, blend = radius * 0.5)
  {
    const c = Math.cos(angle), s = Math.sin(angle), wobble = this.random.range(0, 100);
    this.stamp(x, y, radius * stretch * 1.3, blend, (px, py) =>
    {
      const dx = px - x, dy = py - y;
      const along = (dx * c + dy * s) / stretch, across = -dx * s + dy * c;
      const length = Math.hypot(along, across);
      const edge = radius * (1 + 0.16 * noise(along / radius * 0.9 + wobble, across / radius * 0.9, this.seed));
      return length - edge;
    });
  }

  // A pool with an uneven edge.
  blob(x, y, radius, roughness, frequency, blend)
  {
    const wobble = this.random.range(0, 100);
    this.stamp(x, y, radius * (1 + roughness * 1.4), blend, (px, py) =>
    {
      const dx = px - x, dy = py - y;
      return Math.hypot(dx, dy) - radius * (1 + roughness * fractal(dx * frequency + wobble, dy * frequency - wobble, this.seed, 3));
    });
  }

  // A run of liquid that gets thinner, wavers, breaks up near its end and leaves a bead there.
  streak(x, y, angle, length, width, options = {})
  {
    const { bend = 0.12, taper = 1, bead = 1, breakUp = 0.35 } = options;
    const steps = Math.max(6, Math.round(length / Math.max(width * 0.12, 0.0016)));
    const phase = this.random.range(0, 100);
    let direction = angle, px = x, py = y;

    for (let i = 0; i <= steps; ++i)
    {
      const t = i / steps;
      const radius = width * lerp(1, 0.16, Math.pow(t, 0.55 * taper)) * (1 + 0.3 * noise(t * length * 14 + phase, 0.5, this.seed));
      const broken = t > 1 - breakUp && noise(t * length * 26 + phase, 7.5, this.seed) < -0.12;
      if (!broken)
      {
        const cx = px, cy = py, r = radius;
        this.stamp(cx, cy, r, r * 0.9, (qx, qy) => Math.hypot(qx - cx, qy - cy) - r);
      }

      direction = angle + bend * noise(t * 2.2 + phase, 3.5, this.seed) * 2;
      px += Math.cos(direction) * length / steps;
      py += Math.sin(direction) * length / steps;
    }

    if (bead > 0)
      this.drop(px, py, width * this.random.range(0.35, 0.6) * bead, direction, this.random.range(1.2, 2.2));
  }

  // Drops around x, y that get smaller and longer with the distance.
  satellites(x, y, count, nearest, farthest, angle, spread, size)
  {
    for (let i = 0; i < count; ++i)
    {
      const direction = angle + this.random.range(-spread, spread) * this.random.range(0.4, 1);
      const t = this.random.skewed(0, 1, 1.4);
      const distance = lerp(nearest, farthest, t);
      const radius = this.random.skewed(0.12, 1, 3.5) * size * lerp(1, 0.55, t);
      const cx = x + Math.cos(direction) * distance, cy = y + Math.sin(direction) * distance;
      if (Math.max(Math.abs(cx), Math.abs(cy)) < 0.94)
        this.drop(cx, cy, radius, direction + this.random.range(-0.2, 0.2), this.random.range(1, 1.2 + t * 1.6), radius * 0.4);
    }
  }
}

function splatRound(mark)
{
  const { random } = mark;
  mark.blob(0, 0, 0.27, 0.5, 5, 0.05);
  mark.blob(0.12, -0.1, 0.17, 0.5, 6, 0.08);
  mark.blob(-0.13, 0.09, 0.15, 0.5, 6, 0.08);

  for (let i = 0; i < 34; ++i)
  {
    const angle = i / 34 * Math.PI * 2 + random.range(-0.12, 0.12);
    const start = random.range(0.16, 0.28);
    mark.streak(Math.cos(angle) * start, Math.sin(angle) * start, angle, random.skewed(0.08, 0.56, 2.2), random.range(0.014, 0.036), { bend: 0.1 });
  }

  mark.satellites(0, 0, 210, 0.33, 0.93, 0, Math.PI, 0.036);
}

function splatDirected(mark)
{
  const { random } = mark;
  const up = Math.PI / 2;
  mark.blob(0, -0.52, 0.21, 0.55, 6, 0.05);
  mark.blob(0.07, -0.36, 0.17, 0.6, 6, 0.1);
  mark.blob(-0.08, -0.2, 0.11, 0.6, 7, 0.1);

  for (let i = 0; i < 30; ++i)
  {
    const angle = up + random.range(-0.62, 0.62) * random.range(0.35, 1);
    const start = random.range(0, 0.3);
    mark.streak(random.range(-0.12, 0.12) + Math.cos(angle) * start, -0.42 + Math.sin(angle) * start, angle, random.skewed(0.12, 0.92, 1.5), random.range(0.012, 0.034), { bend: 0.07, breakUp: 0.5 });
  }

  for (let i = 0; i < 9; ++i)
    mark.streak(random.range(-0.1, 0.1), -0.56, -up + random.range(-1.3, 1.3), random.range(0.12, 0.28), random.range(0.012, 0.024));

  mark.satellites(0, -0.4, 260, 0.25, 1.32, up, 0.75, 0.036);
  mark.satellites(0, -0.5, 40, 0.24, 0.42, -up, 1.6, 0.022);
}

function splatScattered(mark)
{
  const { random } = mark;
  const centres = [];
  for (let i = 0; i < 13; ++i)
  {
    const angle = random.range(0, Math.PI * 2), distance = random.range(0, 0.55);
    const radius = random.skewed(0.05, 0.17, 1.8) * lerp(1.1, 0.6, distance / 0.55);
    const x = Math.cos(angle) * distance, y = Math.sin(angle) * distance;
    centres.push([x, y, radius]);
    mark.blob(x, y, radius, 0.45, 9, 0.05);
  }

  for (const [x, y, radius] of centres)
  {
    const outward = Math.atan2(y, x);
    const count = Math.round(radius * 60);
    for (let i = 0; i < count; ++i)
    {
      const angle = outward + random.range(-1.5, 1.5);
      mark.streak(x + Math.cos(angle) * radius * 0.8, y + Math.sin(angle) * radius * 0.8, angle, random.skewed(0.04, 0.3, 2), random.range(0.1, 0.2) * radius, { bend: 0.15 });
    }

    mark.satellites(x, y, 16, radius * 1.2, radius * 1.2 + 0.3, outward, 1.8, 0.022);
  }

  mark.satellites(0, 0, 170, 0.1, 0.93, 0, Math.PI, 0.03);
}

function splatThrown(mark)
{
  const { random } = mark;
  const up = Math.PI / 2;

  // Two swings of the same wound: long thin lines of drops that lean apart.
  for (let i = 0; i < 26; ++i)
  {
    const lean = (i % 2 === 0 ? 0.16 : -0.1) + random.range(-0.13, 0.13);
    const x = random.range(-0.1, 0.1) - lean * 0.6, y = random.range(-0.88, -0.25);
    mark.streak(x, y, up - lean, random.range(0.3, 0.95) * Math.min(1, (0.86 - y) / 1.1), random.range(0.009, 0.026), { bend: 0.05, breakUp: 0.75, taper: 0.8 });
  }

  for (let i = 0; i < 6; ++i)
    mark.blob(random.range(-0.13, 0.13), random.range(-0.62, 0.2), random.range(0.04, 0.095), 0.6, 10, 0.07);

  for (let i = 0; i < 150; ++i)
  {
    const y = random.range(-0.9, 0.93), lean = random.chance(0.5) ? 0.16 : -0.1;
    const x = lean * (y + 0.6) + random.range(-1, 1) * random.range(0.03, 0.34);
    const radius = random.skewed(0.004, 0.032, 3);
    mark.drop(x, y, radius, up - lean, random.range(1.2, 3), radius * 0.4);
  }
}

// Turns the field into coverage, a height, and from them the three textures.
function shade(mark, { depth, veil })
{
  const pixel = 2 / RES;
  const height = new Float32Array(SIZE * SIZE), alpha = new Float32Array(SIZE * SIZE), thick = new Float32Array(SIZE * SIZE);

  for (let y = 0; y < SIZE; ++y)
  {
    for (let x = 0; x < SIZE; ++x)
    {
      let a = 0, h = 0, t = 0;
      for (let s = 0; s < OVERSAMPLING * OVERSAMPLING; ++s)
      {
        const px = x * OVERSAMPLING + (s % OVERSAMPLING), py = y * OVERSAMPLING + Math.floor(s / OVERSAMPLING);
        const inside = -mark.field[py * RES + px];
        a += clamp(inside / (pixel * 2.5) + 0.5);

        // Surface tension rounds the edge; further in the liquid is flat.
        const rise = clamp(inside / depth);
        h += Math.sqrt(1 - (1 - rise) * (1 - rise));
        t += smoothstep(0, 1, inside / (depth * 1.6));
      }

      const index = y * SIZE + x, scale = 1 / (OVERSAMPLING * OVERSAMPLING);
      const u = (x + 0.5) / SIZE * 2 - 1, v = (y + 0.5) / SIZE * 2 - 1;
      const uneven = fractal(u * 6, v * 6, mark.seed + 31, 4);
      thick[index] = clamp(t * scale * (0.85 + 0.5 * uneven));
      height[index] = h * scale * (1 + 0.16 * uneven);

      // Nothing may touch the border of the decal.
      const border = smoothstep(1, 0.95, Math.max(Math.abs(u), Math.abs(v)));
      alpha[index] = a * scale * border * lerp(veil, 1, smoothstep(0, 0.35, t * scale + 0.3 * uneven));
    }
  }

  const color = Buffer.alloc(SIZE * SIZE * 4), normal = Buffer.alloc(SIZE * SIZE * 3), orm = Buffer.alloc(SIZE * SIZE * 3);
  const at = (x, y) => height[clamp(y, 0, SIZE - 1) * SIZE + clamp(x, 0, SIZE - 1)];
  const byte = (v) => Math.round(clamp(v) * 255);

  for (let y = 0; y < SIZE; ++y)
  {
    for (let x = 0; x < SIZE; ++x)
    {
      const index = y * SIZE + x;
      const tint = lerp(1, 0.66, thick[index]);
      color.set([byte(tint), byte(tint), byte(tint), byte(alpha[index])], index * 4);

      const slope = 3;
      const nx = (at(x - 1, y) - at(x + 1, y)) * slope, ny = (at(x, y - 1) - at(x, y + 1)) * slope;
      const length = Math.hypot(nx, ny, 1);
      normal.set([byte(nx / length * 0.5 + 0.5), byte(ny / length * 0.5 + 0.5), byte(1 / length * 0.5 + 0.5)], index * 3);

      orm.set([255, byte(lerp(0.42, 0.13, thick[index])), 0], index * 3);
    }
  }

  return { color, normal, orm };
}

const crcTable = Array.from({ length: 256 }, (_, n) =>
{
  let c = n;
  for (let k = 0; k < 8; ++k)
    c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});

function crc32(data)
{
  let c = 0xffffffff;
  for (const value of data)
    c = crcTable[(c ^ value) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function writePng(file, pixels, channels)
{
  const chunk = (type, data) =>
  {
    const body = Buffer.concat([Buffer.from(type, 'latin1'), data]);
    const length = Buffer.alloc(4), crc = Buffer.alloc(4);
    length.writeUInt32BE(data.length);
    crc.writeUInt32BE(crc32(body));
    return Buffer.concat([length, body, crc]);
  };

  const header = Buffer.alloc(13);
  header.writeUInt32BE(SIZE, 0);
  header.writeUInt32BE(SIZE, 4);
  header.set([8, channels === 4 ? 6 : 2, 0, 0, 0], 8);

  const stride = SIZE * channels, rows = Buffer.alloc((stride + 1) * SIZE);
  for (let y = 0; y < SIZE; ++y)
  {
    // Each row stores the difference to the pixel on the left, which compresses better.
    rows[y * (stride + 1)] = 1;
    for (let x = 0; x < stride; ++x)
      rows[y * (stride + 1) + 1 + x] = pixels[y * stride + x] - (x >= channels ? pixels[y * stride + x - channels] : 0);
  }

  fs.writeFileSync(file, Buffer.concat([
    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
    chunk('IHDR', header),
    chunk('IDAT', zlib.deflateSync(rows, { level: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ]));
}

const marks = [
  { name: 'BloodSplat1', seed: 11, draw: splatRound, depth: 0.05, veil: 0.92 },
  { name: 'BloodSplat2', seed: 27, draw: splatDirected, depth: 0.045, veil: 0.92 },
  { name: 'BloodSplat3', seed: 35, draw: splatScattered, depth: 0.04, veil: 0.92 },
  { name: 'BloodSplat4', seed: 48, draw: splatThrown, depth: 0.03, veil: 0.92 },
];

const target = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'Assets', 'Decals', 'Gore');
fs.mkdirSync(target, { recursive: true });

for (const { name, seed, draw, ...look } of marks)
{
  const mark = new Mark(seed);
  draw(mark);

  const { color, normal, orm } = shade(mark, look);
  writePng(path.join(target, name + '_D.png'), color, 4);
  writePng(path.join(target, name + '_N.png'), normal, 3);
  writePng(path.join(target, name + '_ORM.png'), orm, 3);
  console.log(name);
}
