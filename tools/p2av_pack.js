#!/usr/bin/env node
'use strict';
// p2av_pack.js — 把 ffmpeg 导出的 RGBA 帧打成插件用的 .p2av 图集.
//
// 用法:
//   node tools\p2av_pack.js <input> <output.p2av> [--cell 128] [--fps 15] [--cols 8]
//
// 输入两种都行:
//   1) 单个 .rgba 文件 = 所有帧首尾相接(推荐; ffmpeg -f rawvideo 直接就是这个)
//   2) 一个目录, 里面是 0001.rgba / 0002.rgba ...(按数值排序)
// 每帧必须正好 cell×cell×4 字节, 字节序 RGBA(ffmpeg -pix_fmt rgba), 左上原点.
//
// 输出: 32 字节头 + 图集像素(RGBA, 行优先), 尺寸 cols*cell × rows*cell,
//       cols/rows 都补到 2 的幂, 空格子全透明. 头字段(小端):
//       0  'P2AV'      4  u16 version=1   6  u16 cellW     8  u16 cellH
//       10 u16 cols    12 u16 rows        14 u16 fps       16 u16 frameCount
//       18 u16 headerBytes=32             20 u32 flags=0
//
// 本工具只做字节搬运与数字统计, 不读图、不显示图:
// 打印 alpha 覆盖率与包围盒, 用来判断透明通道有没有丢(覆盖率 ~100% 多半是黑底).

const fs = require('fs');
const path = require('path');

function die(msg) { console.error('p2av_pack: ' + msg); process.exit(1); }

const argv = process.argv.slice(2);
if (argv.length < 2) {
  console.error('usage: node tools\\p2av_pack.js <raw.rgba|frames-dir> <out.p2av> [--cell 128] [--fps 15] [--cols 8]');
  process.exit(2);
}
const input = argv[0];
const outFile = argv[1];
const opt = { cell: 128, fps: 15, cols: 8 };
for (let i = 2; i < argv.length; i += 2) {
  const k = argv[i], v = argv[i + 1];
  if (k === '--cell') opt.cell = Number(v) | 0;
  else if (k === '--fps') opt.fps = Number(v) | 0;
  else if (k === '--cols') opt.cols = Number(v) | 0;
  else die('unknown option ' + k);
}
if (opt.cell < 16 || opt.cell > 512) die('--cell must be 16..512');
if (opt.fps < 1 || opt.fps > 60) die('--fps must be 1..60');

function pow2(n) { let p = 1; while (p < n) p <<= 1; return p; }

const cell = opt.cell;
const frameBytes = cell * cell * 4;
const stat = fs.statSync(input);
let frames = [];
if (stat.isDirectory()) {
  const names = fs.readdirSync(input).filter((f) => /\.rgba$/i.test(f));
  if (!names.length) die('no .rgba files in ' + input);
  names.sort((a, b) => {
    const na = parseInt(a, 10), nb = parseInt(b, 10);
    if (Number.isFinite(na) && Number.isFinite(nb) && na !== nb) return na - nb;
    return a.localeCompare(b);
  });
  frames = names.map((n) => fs.readFileSync(path.join(input, n)));
} else {
  if (stat.size % frameBytes !== 0) {
    die('input size ' + stat.size + ' is not a multiple of ' + frameBytes +
        ' (cell=' + cell + '); 检查 ffmpeg 的 -s 与 --cell 是否一致');
  }
  const all = fs.readFileSync(input);
  for (let off = 0; off < all.length; off += frameBytes) frames.push(all.subarray(off, off + frameBytes));
}
if (!frames.length) die('no frames');
if (frames.length > 128) {
  die(frames.length + ' frames > 128 (atlas would exceed 2048px). 用更低的 --fps 重新导出, 或把动画剪短');
}
for (const f of frames) {
  if (f.length !== frameBytes) die('a frame is ' + f.length + ' bytes, expected ' + frameBytes);
}

const cols = pow2(Math.max(1, Math.min(opt.cols, 256)));
const rows = pow2(Math.max(1, Math.ceil(frames.length / cols)));
const atlasW = cols * cell;
const atlasH = rows * cell;
if (atlasW > 4096 || atlasH > 4096) die('atlas ' + atlasW + 'x' + atlasH + ' exceeds 4096; lower --cell or --cols');
const atlas = Buffer.alloc(atlasW * atlasH * 4);

let covMin = 101, covMax = -1, covSum = 0;
const union = { x0: cell, y0: cell, x1: -1, y1: -1 };
const warnings = [];

for (let i = 0; i < frames.length; ++i) {
  const buf = frames[i];
  const cx = (i % cols) * cell;
  const cy = Math.floor(i / cols) * cell;
  let solid = 0;
  let fx0 = cell, fy0 = cell, fx1 = -1, fy1 = -1;
  for (let y = 0; y < cell; ++y) {
    const srcRow = y * cell * 4;
    const dstRow = ((cy + y) * atlasW + cx) * 4;
    buf.copy(atlas, dstRow, srcRow, srcRow + cell * 4);
    for (let x = 0; x < cell; ++x) {
      if (buf[srcRow + x * 4 + 3] > 8) {
        ++solid;
        if (x < fx0) fx0 = x;
        if (x > fx1) fx1 = x;
        if (y < fy0) fy0 = y;
        if (y > fy1) fy1 = y;
      }
    }
  }
  const cov = (solid * 100) / (cell * cell);
  covMin = Math.min(covMin, cov);
  covMax = Math.max(covMax, cov);
  covSum += cov;
  if (fx1 >= fx0) {
    union.x0 = Math.min(union.x0, fx0); union.y0 = Math.min(union.y0, fy0);
    union.x1 = Math.max(union.x1, fx1); union.y1 = Math.max(union.y1, fy1);
  } else {
    warnings.push('frame ' + (i + 1) + ' is fully transparent');
  }
  if (cov > 99.0) warnings.push('frame ' + (i + 1) + ' alpha coverage ' + cov.toFixed(1) + '% — alpha may have been lost');
}

fs.mkdirSync(path.dirname(path.resolve(outFile)), { recursive: true });

const header = Buffer.alloc(32);
header.write('P2AV', 0, 'latin1');
header.writeUInt16LE(1, 4);
header.writeUInt16LE(cell, 6);
header.writeUInt16LE(cell, 8);
header.writeUInt16LE(cols, 10);
header.writeUInt16LE(rows, 12);
header.writeUInt16LE(opt.fps, 14);
header.writeUInt16LE(frames.length, 16);
header.writeUInt16LE(32, 18);
header.writeUInt32LE(0, 20);
fs.writeFileSync(outFile, Buffer.concat([header, atlas]));

// 素材授权: 大肥鱼是 CC BY-NC-SA 4.0(署名·非商业·相同方式共享), 代码才是 MIT.
// 打包时顺手在输出目录放一份署名, 谁拿到 .p2av 谁就看到出处.
const credits = [
  'dsh-pet 虚拟形象素材 · 署名与授权',
  '',
  '本目录下的 .p2av 动画由 dsh-pet 项目的动画转换而来。',
  '上游项目: https://github.com/PC2005-cloud/dsh-pet',
  '',
  '形象: 社区二创的 DeepSeek「大肥鱼」(鲸鱼娘), 不是 DeepSeek 官方形象。',
  '原型「溟月」: B 站 @上善无形',
  'DeepSeek 版(女仆鲸鱼娘)设计: B 站 @ZipZipPipe',
  '',
  '形象授权: CC BY-NC-SA 4.0 (署名 · 非商业 · 相同方式共享)。',
  '声明原文: 「大肥鱼是遵守CC BY-NC-SA 4.0协议的形象，不可以以任何形式商业化。若您非常喜爱该形象，希望其拥有实体，您可以自行定制。」',
  '',
  '代码: MIT。素材不适用 MIT, 只适用上面的 CC BY-NC-SA 4.0。',
  '基于本项目的衍生 / 改版 / 换皮作品, 在 GitHub 仓库、产品官网等公开渠道上须附上上游地址。',
].join('\r\n');
const creditsPath = path.join(path.dirname(path.resolve(outFile)), 'CREDITS.txt');
if (!fs.existsSync(creditsPath) || fs.readFileSync(creditsPath, 'utf8') !== credits) {
  fs.writeFileSync(creditsPath, credits);
}

const mb = (fs.statSync(outFile).size / 1048576).toFixed(2);
console.log('frames   : ' + frames.length + '  (' + cell + 'x' + cell + ', ' + cols + 'x' + rows +
            ' atlas ' + atlasW + 'x' + atlasH + ')');
console.log('fps      : ' + opt.fps + '  -> loop ' + (frames.length / opt.fps).toFixed(2) + ' s');
console.log('alpha cov: min ' + covMin.toFixed(1) + '% / avg ' + (covSum / frames.length).toFixed(1) +
            '% / max ' + covMax.toFixed(1) + '%');
console.log('bbox     : x ' + union.x0 + '..' + union.x1 + '  y ' + union.y0 + '..' + union.y1);
console.log('output   : ' + outFile + '  (' + mb + ' MB)');
console.log('credits  : ' + creditsPath);
for (const w of warnings.slice(0, 8)) console.log('WARNING  : ' + w);
if (warnings.length > 8) console.log('WARNING  : ... ' + (warnings.length - 8) + ' more');
