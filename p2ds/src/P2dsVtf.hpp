// ============================================================================
// P2dsVtf: 把 Valve 的 .vtf 图片文件解码成 RGBA8888(第七十四轮)
// ----------------------------------------------------------------------------
// 为什么要有它: 第七十三轮走 ISurface::DrawSetTextureFile 让引擎自己装载贴图,
// 实机结果是画出一个白方块(引擎没把 mip 绑到这个纹理 id 上). 这一轮改成自己
// 把 vtf 解出来, 再用已经实机验证可用的 ISurface::DrawSetTextureRGBA 上传
// (右下角那个圆形按钮的图标走的就是这条路).
//
// 只解最大 mip(最清晰那一级), 只读文件, 不碰引擎, 失败只返回 false + 一行原因.
// 支持的格式: DXT1/DXT3/DXT5, RGBA/ABGR/ARGB/BGRA/BGRX 8888, RGB/BGR 888,
// RGB565/BGR565, I8, A8, IA88.
// ============================================================================
#pragma once

#include <cstddef>

namespace p2dsvtf {

// 把 vtfPath 的最大 mip 解成 RGBA8888(top-down 行序), 内存由 malloc 分配,
// 调用方负责 free(*outRgba). 成功返回 true; 失败返回 false 并写 err(一行英文).
bool LoadMip0Rgba(const char* vtfPath, unsigned char** outRgba, int* outW, int* outH,
                  char* err, size_t errCap);

// 同一件事, 但图不是文件而是内存里的一整份 vtf(第两百一十一轮: 内嵌贴图从 DLL 资源读出来).
// 磁盘找得到时仍旧走上面那个文件版; 这里只给"干净安装"兜底.
bool LoadMip0RgbaFromMemory(const unsigned char* vtfData, size_t vtfSize,
                            unsigned char** outRgba, int* outW, int* outH,
                            char* err, size_t errCap);

// 只读头部(诊断用): 尺寸 / 格式 / mip 数 / 版本. 成功返回 true.
bool ReadInfo(const char* vtfPath, int* w, int* h, int* format, int* mips,
              int* verMajor, int* verMinor, int* mip0Bytes, char* err, size_t errCap);

// 格式编号 -> 人话("DXT1" / "BGRA8888" / "unknown(42)").
const char* FormatName(int fmt);

} // namespace p2dsvtf
