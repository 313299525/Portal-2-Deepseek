// ============================================================================
// P2dsVtf.cpp: .vtf -> RGBA8888 解码(第七十四轮)
// ----------------------------------------------------------------------------
// VTF 头(7.2+): 0 signature / 4 version[2] / 12 headerSize / 16 width / 18 height
// 20 flags / 24 frames / 26 firstFrame / 52 imageFormat / 56 mipCount /
// 62 depth / 68 numResources(7.3+) / 72 起是资源表(每项 8 字节: 3 字节 tag +
// 1 字节 flags + 4 字节 offset).
//
// 最大 mip 在哪: VTFLib 写文件时 mip 链是**从小到大**排的, 所以最后那一级
// (最大) 就在文件末尾 -> mip0 偏移 = 文件大小 - mip0 字节数. 7.3+ 文件若带资源
// 表, 优先用 tag '0' 那一项的 offset(更保险).
// ============================================================================
#include "pch.h"

#include "P2dsVtf.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

inline unsigned int Rd32(const unsigned char* p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) |
           ((unsigned int)p[3] << 24);
}
inline int Rd16(const unsigned char* p) {
    return (int)p[0] | ((int)p[1] << 8);
}

// 一级 mip 的字节数; 不认识的格式返回 -1.
int MipBytes(int w, int h, unsigned int fmt) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    const int bw = (w + 3) / 4;
    const int bh = (h + 3) / 4;
    switch (fmt) {
        case 13: case 20: return bw * bh * 8;      // DXT1 / DXT1 one-bit alpha
        case 14: case 15: return bw * bh * 16;     // DXT3 / DXT5
        case 0: case 1: case 11: case 12: case 16: return w * h * 4;
        case 2: case 3: case 9: case 10: return w * h * 3;
        case 4: case 6: case 17: case 18: return w * h * 2;
        case 5: case 8: return w * h;
        default: return -1;
    }
}

void Expand565(int c, unsigned char& r, unsigned char& g, unsigned char& b) {
    const int r5 = (c >> 11) & 0x1F;
    const int g6 = (c >> 5) & 0x3F;
    const int b5 = c & 0x1F;
    r = (unsigned char)((r5 << 3) | (r5 >> 2));
    g = (unsigned char)((g6 << 2) | (g6 >> 4));
    b = (unsigned char)((b5 << 3) | (b5 >> 2));
}

// DXT1/DXT3/DXT5 -> RGBA8888(top-down). src 必须至少有 MipBytes(w,h,fmt) 字节.
void DecodeDxt(const unsigned char* src, int w, int h, unsigned int fmt, unsigned char* dst) {
    const int bw = (w + 3) / 4;
    const int bh = (h + 3) / 4;
    const bool oneBitAlpha = (fmt == 13 || fmt == 20);
    int pos = 0;
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            unsigned char alpha[16];
            memset(alpha, 255, sizeof(alpha));
            if (fmt == 14) {
                // DXT3: 8 字节 alpha, 每像素 4 bit
                for (int i = 0; i < 16; ++i) {
                    const int v = (src[pos + (i >> 1)] >> ((i & 1) * 4)) & 0x0F;
                    alpha[i] = (unsigned char)(v * 17);
                }
                pos += 8;
            } else if (fmt == 15) {
                // DXT5: 8 字节 alpha, 两端点 + 每像素 3 bit 索引
                const int a0 = src[pos];
                const int a1 = src[pos + 1];
                unsigned char atab[8];
                atab[0] = (unsigned char)a0;
                atab[1] = (unsigned char)a1;
                if (a0 > a1) {
                    for (int i = 1; i <= 6; ++i) {
                        atab[i + 1] = (unsigned char)(((7 - i) * a0 + i * a1) / 7);
                    }
                } else {
                    for (int i = 1; i <= 4; ++i) {
                        atab[i + 1] = (unsigned char)(((5 - i) * a0 + i * a1) / 5);
                    }
                    atab[6] = 0;
                    atab[7] = 255;
                }
                unsigned long long bits = 0;
                for (int i = 0; i < 6; ++i) {
                    bits |= (unsigned long long)src[pos + 2 + i] << (8 * i);
                }
                for (int i = 0; i < 16; ++i) {
                    alpha[i] = atab[(int)((bits >> (3 * i)) & 7ULL)];
                }
                pos += 8;
            }
            const int c0 = (int)(unsigned int)(src[pos] | (src[pos + 1] << 8));
            const int c1 = (int)(unsigned int)(src[pos + 2] | (src[pos + 3] << 8));
            const unsigned int idx = Rd32(src + pos + 4);
            pos += 8;

            unsigned char pal[4][3];
            unsigned char palA[4] = {255, 255, 255, 255};
            Expand565(c0, pal[0][0], pal[0][1], pal[0][2]);
            Expand565(c1, pal[1][0], pal[1][1], pal[1][2]);

            // 先把两个端点展开成 0..255 的三元组, 再算中间色(避免在 565 空间里混)
            int e0[3] = {pal[0][0], pal[0][1], pal[0][2]};
            int e1[3] = {pal[1][0], pal[1][1], pal[1][2]};
            if (oneBitAlpha && c0 <= c1) {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (unsigned char)((e0[k] + e1[k] + 1) / 2);
                    pal[3][k] = 0;
                }
                palA[3] = 0;                      // DXT1 三色模式: 索引 3 = 全透明
            } else {
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = (unsigned char)((2 * e0[k] + e1[k] + 1) / 3);
                    pal[3][k] = (unsigned char)((e0[k] + 2 * e1[k] + 1) / 3);
                }
            }

            for (int py = 0; py < 4; ++py) {
                const int y = by * 4 + py;
                if (y >= h) break;
                for (int px = 0; px < 4; ++px) {
                    const int x = bx * 4 + px;
                    if (x >= w) break;
                    const int k = py * 4 + px;
                    const int j = (int)((idx >> (2 * k)) & 3U);
                    unsigned char* d = dst + (size_t)y * (size_t)w * 4 + (size_t)x * 4;
                    d[0] = pal[j][0];
                    d[1] = pal[j][1];
                    d[2] = pal[j][2];
                    d[3] = (palA[j] == 0) ? 0 : alpha[k];
                }
            }
        }
    }
}

// 非压缩格式 -> RGBA8888(top-down).
bool DecodeRaw(const unsigned char* src, int w, int h, unsigned int fmt, unsigned char* dst) {
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; ++i) {
        unsigned char* d = dst + i * 4;
        const unsigned char* s = src + i * 4;   // 按需重新定位
        switch (fmt) {
            case 0:   // RGBA8888
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                break;
            case 1:   // ABGR8888
                d[0] = s[3]; d[1] = s[2]; d[2] = s[1]; d[3] = s[0];
                break;
            case 11:  // ARGB8888
                d[0] = s[1]; d[1] = s[2]; d[2] = s[3]; d[3] = s[0];
                break;
            case 12:  // BGRA8888
                d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = s[3];
                break;
            case 16:  // BGRX8888
                d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255;
                break;
            case 2:   // RGB888
                s = src + i * 3;
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255;
                break;
            case 3:   // BGR888
                s = src + i * 3;
                d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; d[3] = 255;
                break;
            case 4:   // RGB565
            case 17: { // BGR565
                s = src + i * 2;
                int c = (int)(unsigned int)(s[0] | (s[1] << 8));
                if (fmt == 17) {
                    // BGR565: 低位是 R
                    const int b5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, r5 = c & 0x1F;
                    c = (r5 << 11) | (g6 << 5) | b5;
                }
                Expand565(c, d[0], d[1], d[2]);
                d[3] = 255;
                break;
            }
            case 5: { // I8
                s = src + i;
                d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = 255;
                break;
            }
            case 8: { // A8(只有 alpha)
                s = src + i;
                d[0] = 255; d[1] = 255; d[2] = 255; d[3] = s[0];
                break;
            }
            case 6: { // IA88
                s = src + i * 2;
                d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = s[1];
                break;
            }
            default:
                return false;
        }
    }
    return true;
}

bool ReadAll(const char* path, unsigned char** outBuf, long* outSize) {
    *outBuf = nullptr;
    *outSize = 0;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    const long sz = ftell(f);
    if (sz < 80) { fclose(f); return false; }
    rewind(f);
    unsigned char* buf = (unsigned char*)malloc((size_t)sz);
    if (!buf) { fclose(f); return false; }
    const size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return false; }
    *outBuf = buf;
    *outSize = sz;
    return true;
}

// 解析头部; 失败返回 false 并写 err.
bool ParseHeader(const unsigned char* buf, long size, int* w, int* h, unsigned int* fmt,
                 int* mips, int* major, int* minor, unsigned int* headerSize,
                 unsigned int* numResources, char* err, size_t errCap) {
    if (size < 80) { snprintf(err, errCap, "file too small (%ld bytes)", size); return false; }
    if (!(buf[0] == 'V' && buf[1] == 'T' && buf[2] == 'F' && buf[3] == 0)) {
        snprintf(err, errCap, "not a VTF file (bad signature)");
        return false;
    }
    *major = (int)Rd32(buf + 4);
    *minor = (int)Rd32(buf + 8);
    *headerSize = Rd32(buf + 12);
    *w = Rd16(buf + 16);
    *h = Rd16(buf + 18);
    *fmt = Rd32(buf + 52);
    *mips = (int)buf[56];
    *numResources = 0;
    if ((*major == 7 && *minor >= 3) || *major > 7) {
        if (*headerSize >= 80) *numResources = Rd32(buf + 68);
    }
    if (*w <= 0 || *h <= 0) { snprintf(err, errCap, "bad size %dx%d", *w, *h); return false; }
    if (*w > 8192 || *h > 8192) { snprintf(err, errCap, "size too big %dx%d", *w, *h); return false; }
    if (*headerSize > (unsigned int)size) {
        snprintf(err, errCap, "headerSize %u > file size %ld", *headerSize, size);
        return false;
    }
    return true;
}

} // namespace

// 第两百一十一轮: 文件版与内存版共用的解码部分. 不拥有 buf, 也不释放它.
static bool DecodeBuffer(const unsigned char* buf, long size, unsigned char** outRgba,
                         int* outW, int* outH, char* err, size_t errCap) {
    if (err && errCap) err[0] = 0;
    if (outRgba) *outRgba = nullptr;
    if (!outRgba || !outW || !outH) return false;

    int w = 0, h = 0, mips = 0, major = 0, minor = 0;
    unsigned int fmt = 0, headerSize = 0, numRes = 0;
    if (!ParseHeader(buf, size, &w, &h, &fmt, &mips, &major, &minor, &headerSize, &numRes,
                     err, errCap)) {
        return false;
    }

    const int mip0 = MipBytes(w, h, fmt);
    if (mip0 <= 0) {
        if (err && errCap) snprintf(err, errCap, "unsupported format %u (%s)", fmt, p2dsvtf::FormatName((int)fmt));
        return false;
    }

    long off = -1;
    // 1) 7.3+ 资源表: tag = '0' 且 flags = 0 的那一项就是最大 mip
    if (numRes > 0 && headerSize + 8u <= (unsigned int)size) {
        const unsigned int maxRes = 32;
        unsigned int n = numRes;
        if (n > maxRes) n = maxRes;
        for (unsigned int i = 0; i < n; ++i) {
            const long e = (long)headerSize + (long)i * 8;
            if (e + 8 > size) break;
            const unsigned char* p = buf + e;
            if (p[0] == (unsigned char)'0' && p[1] == 0 && p[2] == 0 && p[3] == 0) {
                const long cand = (long)Rd32(p + 4);
                if (cand >= (long)headerSize && cand + mip0 <= size) off = cand;
                break;
            }
        }
    }
    // 2) 兜底: 最大 mip 在文件末尾(VTFLib 就是这么写的)
    if (off < 0) {
        off = size - mip0;
        if (off < (long)headerSize) {
            if (err && errCap) snprintf(err, errCap, "mip0 offset out of range (size=%ld mip0=%d)", size, mip0);
            return false;
        }
    }

    unsigned char* rgba = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    if (!rgba) {
        if (err && errCap) snprintf(err, errCap, "out of memory (%dx%d)", w, h);
        return false;
    }

    bool ok = false;
    if (fmt == 13 || fmt == 14 || fmt == 15 || fmt == 20) {
        DecodeDxt(buf + off, w, h, fmt, rgba);
        ok = true;
    } else {
        ok = DecodeRaw(buf + off, w, h, fmt, rgba);
    }

    if (!ok) {
        if (err && errCap) snprintf(err, errCap, "unsupported format %u (%s)", fmt, p2dsvtf::FormatName((int)fmt));
        free(rgba);
        return false;
    }

    *outRgba = rgba;
    *outW = w;
    *outH = h;
    return true;
}

namespace p2dsvtf {

const char* FormatName(int fmt) {
    switch (fmt) {
        case 0:  return "RGBA8888";
        case 1:  return "ABGR8888";
        case 2:  return "RGB888";
        case 3:  return "BGR888";
        case 4:  return "RGB565";
        case 5:  return "I8";
        case 6:  return "IA88";
        case 8:  return "A8";
        case 11: return "ARGB8888";
        case 12: return "BGRA8888";
        case 13: return "DXT1";
        case 14: return "DXT3";
        case 15: return "DXT5";
        case 16: return "BGRX8888";
        case 17: return "BGR565";
        case 20: return "DXT1_ONEBITALPHA";
        default: break;
    }
    static char s_buf[32];
    snprintf(s_buf, sizeof(s_buf), "unknown(%d)", fmt);
    return s_buf;
}

bool ReadInfo(const char* vtfPath, int* w, int* h, int* format, int* mips,
              int* verMajor, int* verMinor, int* mip0Bytes, char* err, size_t errCap) {
    if (err && errCap) err[0] = 0;
    unsigned char* buf = nullptr;
    long size = 0;
    if (!ReadAll(vtfPath, &buf, &size)) {
        if (err && errCap) snprintf(err, errCap, "cannot read \"%s\"", vtfPath);
        return false;
    }
    unsigned int fmt = 0, headerSize = 0, numRes = 0;
    const bool ok = ParseHeader(buf, size, w, h, &fmt, mips, verMajor, verMinor, &headerSize,
                                &numRes, err, errCap);
    free(buf);
    if (!ok) return false;
    if (format) *format = (int)fmt;
    if (mip0Bytes) *mip0Bytes = MipBytes(*w, *h, fmt);
    return true;
}

bool LoadMip0Rgba(const char* vtfPath, unsigned char** outRgba, int* outW, int* outH,
                  char* err, size_t errCap) {
    if (err && errCap) err[0] = 0;
    if (outRgba) *outRgba = nullptr;
    if (!outRgba || !outW || !outH) return false;

    unsigned char* buf = nullptr;
    long size = 0;
    if (!ReadAll(vtfPath, &buf, &size)) {
        if (err && errCap) snprintf(err, errCap, "cannot read \"%s\"", vtfPath);
        return false;
    }

    const bool ok = DecodeBuffer(buf, size, outRgba, outW, outH, err, errCap);
    free(buf);
    return ok;
}

// 内存版: 整份 vtf 已经在手里(内嵌资源), 不需要文件路径.
bool LoadMip0RgbaFromMemory(const unsigned char* vtfData, size_t vtfSize,
                            unsigned char** outRgba, int* outW, int* outH,
                            char* err, size_t errCap) {
    if (!vtfData || vtfSize == 0) {
        if (err && errCap) snprintf(err, errCap, "empty vtf data");
        if (outRgba) *outRgba = nullptr;
        return false;
    }
    return DecodeBuffer(vtfData, (long)vtfSize, outRgba, outW, outH, err, errCap);
}

} // namespace p2dsvtf
