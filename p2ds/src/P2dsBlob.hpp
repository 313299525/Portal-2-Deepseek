#pragma once
// ============================================================================
// P2dsBlob -- 内嵌压缩文本(第两百一十三轮, 玩家 m07405 要求"必须内嵌")
//
// 生成器(gen_prompt.ps1 / gen_levels.ps1)在编译前用 Windows Compression API
// 以 MSZIP 压缩文本, 这里在运行期用同一套 API 解开:
//   CreateDecompressor / Decompress / CloseDecompressor(cabinet.dll, Windows 8+)
// 都是文档化接口, 用 GetProcAddress 取(不依赖导入库, 也不用改工程配置);
// 我们自己不写解码器 —— 只按生成器给出的 rawSize 申请缓冲区.
//
// 安全: 解压后字节数必须正好等于 rawSize, 否则当失败处理(不会把半截文本当
// 提示词发出去). 失败只在第一次打日志, 免得 116 个关卡描述刷满控制台.
// ============================================================================
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

// 一块内嵌文本: 压缩后的字节按八进制字符串块存在源码里(每块 <= 3000 B,
// 分块只为源码可读 —— 一行几 MB 的字符串字面量会让 MSVC 和 diff 都难受).
struct P2dsBlob {
    const char* name;                 // 原始文件名, 只用于诊断
    unsigned int rawSize;             // 解压后字节数
    unsigned int compSize;            // 存了多少字节(mode=1 时等于 rawSize)
    unsigned int mode;                // 0 = MSZIP, 1 = 原样存放(压缩不划算时)
    const char* const* chunks;
    const unsigned int* chunkSizes;
    int chunkCount;
};

namespace p2dsblob {

// 日志出口: 由 UI 初始化时注册 ConsoleMsg(本文件比 ConsoleMsg 的声明更早被包含)
typedef void (*LogFn)(const char* fmt, ...);

static LogFn& LogSink() {
    static LogFn fn = nullptr;
    return fn;
}

inline void SetLog(LogFn fn) { LogSink() = fn; }

static void Logf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (LogSink()) LogSink()("%s", buf);
    else OutputDebugStringA(buf);
}

// cabinet.dll 的三个函数(签名词与 compressapi.h 一致)
typedef BOOL (WINAPI* FnCreateDecompressor)(DWORD algorithm, void* allocRoutines, void** handle);
typedef BOOL (WINAPI* FnDecompress)(void* handle, const void* src, SIZE_T srcLen,
                                    void* dst, SIZE_T dstLen, SIZE_T* outLen);
typedef BOOL (WINAPI* FnCloseDecompressor)(void* handle);

struct Api {
    FnCreateDecompressor create;
    FnDecompress decompress;
    FnCloseDecompressor close;
    bool tried;
};

static const DWORD kAlgorithmMszip = 2;   // COMPRESS_ALGORITHM_MSZIP

static Api& GetApi() {
    static Api api = { nullptr, nullptr, nullptr, false };
    if (!api.tried) {
        api.tried = true;
        HMODULE mod = LoadLibraryA("cabinet.dll");   // 不 FreeLibrary: 缓存要一直用
        if (mod) {
            api.create = reinterpret_cast<FnCreateDecompressor>(GetProcAddress(mod, "CreateDecompressor"));
            api.decompress = reinterpret_cast<FnDecompress>(GetProcAddress(mod, "Decompress"));
            api.close = reinterpret_cast<FnCloseDecompressor>(GetProcAddress(mod, "CloseDecompressor"));
        }
    }
    return api;
}
// 把字符串块拼成一整块(压缩数据或原样数据)
static unsigned char* JoinChunks(const P2dsBlob& b) {
    unsigned char* out = static_cast<unsigned char*>(malloc(b.compSize ? b.compSize : 1));
    if (!out) return nullptr;
    unsigned int at = 0;
    for (int i = 0; i < b.chunkCount; ++i) {
        const unsigned int n = b.chunkSizes[i];
        for (unsigned int k = 0; k < n && at < b.compSize; ++k) {
            out[at++] = static_cast<unsigned char>(b.chunks[i][k]);
        }
    }
    if (at != b.compSize) {
        free(out);
        return nullptr;
    }
    return out;
}

// 解压一块, 返回 malloc 出来的 NUL 结尾文本(调用方 free); 失败返回 nullptr 并写 err
inline char* Decompress(const P2dsBlob& b, char* err, size_t errCap) {
    if (err && errCap) err[0] = 0;
    unsigned char* stored = JoinChunks(b);
    if (!stored) {
        snprintf(err, errCap, "%s: embedded chunks do not add up to %u bytes", b.name, b.compSize);
        return nullptr;
    }
    char* raw = static_cast<char*>(malloc(static_cast<size_t>(b.rawSize) + 1));
    if (!raw) {
        free(stored);
        snprintf(err, errCap, "%s: out of memory (%u bytes)", b.name, b.rawSize);
        return nullptr;
    }
    if (b.mode == 1) {   // 生成器判断压缩不划算, 原样存的
        memcpy(raw, stored, b.rawSize);
        raw[b.rawSize] = 0;
        free(stored);
        return raw;
    }
    Api& api = GetApi();
    if (!api.create || !api.decompress || !api.close) {
        free(stored);
        free(raw);
        snprintf(err, errCap, "%s: cabinet.dll compression API missing (needs Windows 8 or later)", b.name);
        return nullptr;
    }
    void* handle = nullptr;
    if (!api.create(kAlgorithmMszip, nullptr, &handle) || !handle) {
        free(stored);
        free(raw);
        snprintf(err, errCap, "%s: CreateDecompressor failed (err=%lu)", b.name,
                 static_cast<unsigned long>(GetLastError()));
        return nullptr;
    }
    SIZE_T outLen = 0;
    const BOOL ok = api.decompress(handle, stored, static_cast<SIZE_T>(b.compSize), raw,
                                   static_cast<SIZE_T>(b.rawSize), &outLen);
    api.close(handle);
    free(stored);
    if (!ok || outLen != static_cast<SIZE_T>(b.rawSize)) {
        // 字节数对不上就当失败: 半截文本发给模型比没发更糟
        snprintf(err, errCap, "%s: MSZIP decompress failed (%lu of %u bytes, err=%lu)",
                 b.name, static_cast<unsigned long>(outLen), b.rawSize,
                 static_cast<unsigned long>(GetLastError()));
        free(raw);
        return nullptr;
    }
    raw[b.rawSize] = 0;
    return raw;
}

// 解压一次并缓存(同一块只解一次); 失败返回 ""(绝不返回 nullptr, 调用方不用判空)
static const char* Text(const P2dsBlob& b) {
    struct Entry { const P2dsBlob* blob; char* text; };
    static Entry cache[192];   // 主版 + autoplay + 3 份 ref + 116 个关卡描述 = 121 < 192
    static int used = 0;
    static int failures = 0;
    for (int i = 0; i < used; ++i) {
        if (cache[i].blob == &b) return cache[i].text;
    }
    char err[256];
    char* text = Decompress(b, err, sizeof(err));
    if (!text) {
        if (failures++ == 0) {
            Logf("P2DS: WARNING: embedded text %s unusable: %s (later ones stay quiet)\n", b.name, err);
        }
        return "";
    }
    if (used < static_cast<int>(sizeof(cache) / sizeof(cache[0]))) {
        cache[used].blob = &b;
        cache[used].text = text;
        ++used;
    }
    return text;
}

// 解压并整块写文件(true = 成功); 写坏时删掉半截文件(否则"文件存在"会让它永远不再重建)
static bool WriteToFile(const P2dsBlob& b, const char* path) {
    const char* text = Text(b);
    if (!text || !text[0]) return false;
    FILE* f = fopen(path, "wb");
    if (!f) {
        Logf("P2DS: WARNING: cannot open %s for writing (errno=%d)\n", path, errno);
        return false;
    }
    const size_t n = strlen(text);
    const bool ok = (fwrite(text, 1, n, f) == n);
    fclose(f);
    if (!ok) {
        Logf("P2DS: WARNING: short write to %s (want %d bytes)\n", path, static_cast<int>(n));
        DeleteFileA(path);
    }
    return ok;
}

}   // namespace p2dsblob
