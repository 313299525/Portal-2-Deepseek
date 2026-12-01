// ============================================================================
// P2dsAsr.cpp -- 语音输入(ASR)实现: 麦克风录音 -> /v1/tools/asr -> 文本
//               (v0.5.0-beta, 2026-11-14)
//
// 官方接口(见 docs/deepseek-api/zh-cn/api/asr.md 与 guides/asr.md):
//   POST https://api.deepseek.com/v1/tools/asr
//   multipart/form-data, 唯一字段 file(必填); 16 位 PCM WAV 或 Ogg Opus
//   响应 JSON {"request_id":"...","text":"...","duration_ms":1234}
//   限制: <=8 MiB, <=120 秒, 整段上传(没有边说边出字的流式接口)
//
// 设计要点(为什么这么写):
//   1. 采集: winmm waveIn(WAVE_MAPPER) 16 kHz / 16 位 / 单声道, 8 个 100 ms 缓冲轮转,
//      CALLBACK_EVENT + 事件等待收块. 采样率取 16000 是因为语音识别够用且体积最小
//      (官方支持 8000/16000/22050/24000/32000/44100/48000, 见 asr 文档).
//   2. 线程: 与 P2dsVoice 同款 —— 一条常驻工作线程 + 自动复位事件唤醒, 主线程零阻塞.
//      录音与上传都在工作线程里串行完成, 不需要主线程每帧轮询采集.
//   3. 内存: PCM 直接进堆缓冲, 上传时在内存里拼 44 字节 WAV 头与 multipart 体,
//      全程不落盘(游戏目录不留临时文件).
//   4. 结果: 工作线程只填 g_ResultText, 主线程 TakeResult() 取走, 再决定填输入框还是
//      直接发送(由插件侧 cvar p2ds_asr_send 决定) —— 模块本身不碰 UI.
//   5. 卸载: Shutdown() 先置标志再 Join, 防止 DLL 卸载后线程仍在跑本模块代码.
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程启用 /utf-8; 注释只用半角标点.
// ============================================================================

#include "pch.h"
#include "P2dsAsr.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"

#include <winhttp.h>
#include <mmsystem.h>

#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <process.h>

#pragma comment(lib, "winmm.lib")

namespace p2dsasr {
namespace {

// ---------------------------------------------------------------------------
// WinHTTP 动态加载(与 P2dsNet.cpp / P2dsVoice.cpp 同款范式: 不链接 winhttp.lib)
// ---------------------------------------------------------------------------
typedef HINTERNET (WINAPI* FnWinHttpOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET (WINAPI* FnWinHttpConnect)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
typedef HINTERNET (WINAPI* FnWinHttpOpenRequest)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR,
                                                 LPCWSTR, LPCWSTR*, DWORD);
typedef BOOL (WINAPI* FnWinHttpAddRequestHeaders)(HINTERNET, LPCWSTR, DWORD, DWORD);
typedef BOOL (WINAPI* FnWinHttpSendRequest)(HINTERNET, LPCWSTR, DWORD, LPVOID,
                                            DWORD, DWORD, DWORD_PTR);
typedef BOOL (WINAPI* FnWinHttpReceiveResponse)(HINTERNET, LPVOID);
typedef BOOL (WINAPI* FnWinHttpQueryDataAvailable)(HINTERNET, LPDWORD);
typedef BOOL (WINAPI* FnWinHttpReadData)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL (WINAPI* FnWinHttpQueryHeaders)(HINTERNET, DWORD, LPCWSTR, LPVOID,
                                             LPDWORD, LPDWORD);
typedef BOOL (WINAPI* FnWinHttpSetTimeouts)(HINTERNET, int, int, int, int);
typedef BOOL (WINAPI* FnWinHttpCloseHandle)(HINTERNET);

struct WinHttpApi {
    FnWinHttpOpen                Open;
    FnWinHttpConnect             Connect;
    FnWinHttpOpenRequest         OpenRequest;
    FnWinHttpAddRequestHeaders   AddRequestHeaders;
    FnWinHttpSendRequest         SendRequest;
    FnWinHttpReceiveResponse     ReceiveResponse;
    FnWinHttpQueryDataAvailable  QueryDataAvailable;
    FnWinHttpReadData            ReadData;
    FnWinHttpQueryHeaders        QueryHeaders;
    FnWinHttpSetTimeouts         SetTimeouts;
    FnWinHttpCloseHandle         CloseHandleFn;
};

WinHttpApi g_Api = {};
bool g_ApiLoaded = false;
bool g_ApiTried = false;

bool LoadWinHttp() {
    if (g_ApiTried) {
        return g_ApiLoaded;
    }
    g_ApiTried = true;
    HMODULE hMod = LoadLibraryA("winhttp.dll");
    if (!hMod) {
        return false;
    }
    g_Api.Open = reinterpret_cast<FnWinHttpOpen>(
        GetProcAddress(hMod, "WinHttpOpen"));
    g_Api.Connect = reinterpret_cast<FnWinHttpConnect>(
        GetProcAddress(hMod, "WinHttpConnect"));
    g_Api.OpenRequest = reinterpret_cast<FnWinHttpOpenRequest>(
        GetProcAddress(hMod, "WinHttpOpenRequest"));
    g_Api.AddRequestHeaders = reinterpret_cast<FnWinHttpAddRequestHeaders>(
        GetProcAddress(hMod, "WinHttpAddRequestHeaders"));
    g_Api.SendRequest = reinterpret_cast<FnWinHttpSendRequest>(
        GetProcAddress(hMod, "WinHttpSendRequest"));
    g_Api.ReceiveResponse = reinterpret_cast<FnWinHttpReceiveResponse>(
        GetProcAddress(hMod, "WinHttpReceiveResponse"));
    g_Api.QueryDataAvailable = reinterpret_cast<FnWinHttpQueryDataAvailable>(
        GetProcAddress(hMod, "WinHttpQueryDataAvailable"));
    g_Api.ReadData = reinterpret_cast<FnWinHttpReadData>(
        GetProcAddress(hMod, "WinHttpReadData"));
    g_Api.QueryHeaders = reinterpret_cast<FnWinHttpQueryHeaders>(
        GetProcAddress(hMod, "WinHttpQueryHeaders"));
    g_Api.SetTimeouts = reinterpret_cast<FnWinHttpSetTimeouts>(
        GetProcAddress(hMod, "WinHttpSetTimeouts"));
    g_Api.CloseHandleFn = reinterpret_cast<FnWinHttpCloseHandle>(
        GetProcAddress(hMod, "WinHttpCloseHandle"));

    g_ApiLoaded = g_Api.Open && g_Api.Connect && g_Api.OpenRequest &&
                  g_Api.AddRequestHeaders && g_Api.SendRequest &&
                  g_Api.ReceiveResponse && g_Api.QueryDataAvailable &&
                  g_Api.ReadData && g_Api.QueryHeaders && g_Api.SetTimeouts &&
                  g_Api.CloseHandleFn;
    if (!g_ApiLoaded) {
        ConsoleMsg("P2DS: WARNING: ASR disabled (winhttp.dll symbols missing)\n");
    }
    return g_ApiLoaded;
}

// ---------------------------------------------------------------------------
// 采集参数
// ---------------------------------------------------------------------------
const int    kSampleRate     = 16000;
const int    kChannels       = 1;
const int    kBitsPerSample  = 16;
const size_t kBytesPerSecond = 32000;                       // 16000 * 16 / 8
const int    kBufferCount    = 8;                           // 8 x 100 ms 在途
const size_t kBufferBytes    = 3200;                        // 每块 100 ms
const size_t kMaxPcmBytes    = 8u * 1024u * 1024u - 8192u;  // 官方 8 MiB 上限留头部余量
const size_t kMinPcmBytes    = 12800u;                      // 0.4 秒以下算误触
const double kSilencePeakDb  = -55.0;                       // 峰值低于此值当作麦克风没采到声音(不上传)
const int    kHardMaxSec     = 120;                         // 官方 120 秒上限
const char*  kBoundary       = "----P2DSAsrBoundary5f3a9c1d";

// ---------------------------------------------------------------------------
// 模块状态(标量用 Interlocked, 缓冲用临界区)
// ---------------------------------------------------------------------------
CRITICAL_SECTION g_Lock;
bool             g_LockReady = false;
HANDLE           g_Thread    = nullptr;
HANDLE           g_Wake      = nullptr;

volatile LONG    g_Shutdown  = 0;
volatile LONG    g_State     = 0;   // 0 = 空闲, 1 = 录音中, 2 = 上传/识别中
volatile LONG    g_HasTask   = 0;
volatile LONG    g_StopCap   = 0;
volatile LONG    g_CancelCap = 0;
volatile LONG    g_HasResult = 0;

char             g_Key[256]  = {0};
int              g_MaxSec    = 60;

char*            g_Pcm       = nullptr;   // 只由工作线程拥有
size_t           g_PcmLen    = 0;

char             g_ResultText[4096] = {0};
int              g_ResultMs  = 0;
char             g_LastError[256]   = {0};

void SetError(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_LastError, sizeof(g_LastError), fmt, ap);
    va_end(ap);
    ConsoleMsg("P2DS: WARNING: asr %s\n", g_LastError);
}

// ---------------------------------------------------------------------------
// 小工具: 小端写入与 WAV 头
// ---------------------------------------------------------------------------
void PutU16LE(char* p, unsigned int v) {
    p[0] = (char)(v & 0xFF);
    p[1] = (char)((v >> 8) & 0xFF);
}

void PutU32LE(char* p, unsigned int v) {
    p[0] = (char)(v & 0xFF);
    p[1] = (char)((v >> 8) & 0xFF);
    p[2] = (char)((v >> 16) & 0xFF);
    p[3] = (char)((v >> 24) & 0xFF);
}

// 44 字节标准 PCM WAV 头(不落盘, 只在内存里拼)
void WriteWavHeader(char* h, unsigned int dataBytes) {
    const unsigned int byteRate   = (unsigned int)(kSampleRate * kChannels * kBitsPerSample / 8);
    const unsigned int blockAlign = (unsigned int)(kChannels * kBitsPerSample / 8);
    memcpy(h, "RIFF", 4);
    PutU32LE(h + 4, 36u + dataBytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    PutU32LE(h + 16, 16u);                      // fmt 块长度
    PutU16LE(h + 20, 1u);                       // 1 = PCM
    PutU16LE(h + 22, (unsigned int)kChannels);
    PutU32LE(h + 24, (unsigned int)kSampleRate);
    PutU32LE(h + 28, byteRate);
    PutU16LE(h + 32, blockAlign);
    PutU16LE(h + 34, (unsigned int)kBitsPerSample);
    memcpy(h + 36, "data", 4);
    PutU32LE(h + 40, dataBytes);
}

// ---------------------------------------------------------------------------
// 采集电平: 16 位小端单声道 -> 峰值 / RMS(dBFS; 全 0 记为 -120)
// 2026-11-30: 服务器回 200 但 text 为空时分不清「麦克风录到静音」还是「服务器没听懂」.
// 上传前算这两个值: 静音直接本地拦掉, 省一次请求与等待.
// ---------------------------------------------------------------------------
void MeasureLevels(const char* pcm, size_t len, double* peakDb, double* rmsDb) {
    *peakDb = -120.0;
    *rmsDb = -120.0;
    const size_t n = len / 2;
    if (n == 0) {
        return;
    }
    const unsigned char* b = reinterpret_cast<const unsigned char*>(pcm);
    int peak = 0;
    double sumSq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const int lo = static_cast<int>(b[i * 2]);
        const int hi = static_cast<int>(b[i * 2 + 1]);
        int s = lo | (hi << 8);
        if (s >= 32768) {
            s -= 65536;
        }
        const int a = s < 0 ? -s : s;
        if (a > peak) {
            peak = a;
        }
        sumSq += static_cast<double>(s) * static_cast<double>(s);
    }
    const double p = static_cast<double>(peak) / 32768.0;
    const double r = sqrt(sumSq / static_cast<double>(n)) / 32768.0;
    *peakDb = p > 0.0 ? 20.0 * log10(p) : -120.0;
    *rmsDb = r > 0.0 ? 20.0 * log10(r) : -120.0;
}

// ---------------------------------------------------------------------------
// 小工具: 极简 JSON 取值(只处理 asr 响应的平坦结构)
// ---------------------------------------------------------------------------
const char* JsonFindValue(const char* json, const char* field) {
    if (!json || !field) {
        return nullptr;
    }
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char* p = strstr(json, pat);
    if (!p) {
        return nullptr;
    }
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    if (*p != ':') {
        return nullptr;
    }
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    return p;
}

unsigned int ParseHex4(const char* p) {
    unsigned int v = 0;
    for (int i = 0; i < 4; ++i) {
        const char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (unsigned int)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= (unsigned int)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= (unsigned int)(c - 'A' + 10);
        }
    }
    return v;
}

// 取字符串字段并解 JSON 转义(含 \uXXXX 与代理对) -> UTF-8
bool JsonGetString(const char* json, const char* field, char* out, size_t cap) {
    if (!out || cap == 0) {
        return false;
    }
    out[0] = 0;
    const char* p = JsonFindValue(json, field);
    if (!p || *p != '"') {
        return false;
    }
    ++p;
    size_t o = 0;
    while (*p && *p != '"') {
        unsigned int cp = 0;
        if (*p == '\\') {
            ++p;
            switch (*p) {
                case '"':  cp = '\"';  ++p; break;
                case '\\': cp = '\\'; ++p; break;
                case '/':  cp = '/';  ++p; break;
                case 'b':  cp = '\b'; ++p; break;
                case 'f':  cp = '\f'; ++p; break;
                case 'n':  cp = '\n'; ++p; break;
                case 'r':  cp = '\r'; ++p; break;
                case 't':  cp = '\t'; ++p; break;
                case 'u': {
                    cp = ParseHex4(p + 1);
                    p += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                        const unsigned int lo = ParseHex4(p + 2);
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                            p += 6;
                        }
                    }
                    break;
                }
                default:
                    cp = (unsigned char)(*p);
                    ++p;
                    break;
            }
        } else {
            // 原始字节(非 \u 转义): 响应里的中文本来就是 UTF-8 多字节序列, 必须整段
            // 照抄. 2026-11-14 实测 bug: 原来把每个字节当成一个独立码点再编码一次,
            // "你"(E4 BD A0) 变成 C3 A4 C2 BD C2 A0 -> 显示成 "ä½", 典型 Latin-1 乱码.
            const unsigned char b0 = static_cast<unsigned char>(*p);
            if (b0 < 0x80u) {
                cp = b0;
                ++p;
            } else {
                size_t need = 0;
                if ((b0 & 0xE0u) == 0xC0u) {
                    need = 2;
                } else if ((b0 & 0xF0u) == 0xE0u) {
                    need = 3;
                } else if ((b0 & 0xF8u) == 0xF0u) {
                    need = 4;
                }
                bool okSeq = (need > 0) && (o + need < cap);
                for (size_t k = 1; okSeq && k < need; ++k) {
                    const unsigned char bk = static_cast<unsigned char>(p[k]);
                    if (bk == 0 || (bk & 0xC0u) != 0x80u) {
                        okSeq = false;            // 非法/截断序列
                    }
                }
                if (okSeq) {
                    for (size_t k = 0; k < need; ++k) {
                        out[o++] = *p++;
                    }
                    continue;                     // 已原样写入, 不再走下面的编码分支
                }
                cp = b0;                          // 兜底: 非法序列按单字节处理
                ++p;
            }
        }

        if (cp < 0x80u) {
            if (o + 1 >= cap) break;
            out[o++] = (char)cp;
        } else if (cp < 0x800u) {
            if (o + 2 >= cap) break;
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000u) {
            if (o + 3 >= cap) break;
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (o + 4 >= cap) break;
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o < cap ? o : cap - 1] = 0;
    return o > 0;
}

bool JsonGetInt(const char* json, const char* field, int* out) {
    const char* p = JsonFindValue(json, field);
    if (!p) {
        return false;
    }
    if (*p == '"') {
        ++p;
    }
    char* end = nullptr;
    const long v = strtol(const_cast<char*>(p), &end, 10);
    if (end == p) {
        return false;
    }
    if (out) {
        *out = (int)v;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 录音(工作线程调用); 返回时 g_PcmLen 就是有效字节数
// ---------------------------------------------------------------------------
bool CaptureLoop() {
    HANDLE hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!hEvent) {
        SetError("CreateEvent failed");
        return false;
    }

    WAVEFORMATEX fmt = {};
    fmt.wFormatTag      = WAVE_FORMAT_PCM;
    fmt.nChannels       = (WORD)kChannels;
    fmt.nSamplesPerSec  = (DWORD)kSampleRate;
    fmt.wBitsPerSample  = (WORD)kBitsPerSample;
    fmt.nBlockAlign     = (WORD)(kChannels * kBitsPerSample / 8);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize          = 0;

    HWAVEIN hWave = nullptr;
    const MMRESULT mr = waveInOpen(&hWave, WAVE_MAPPER, &fmt, (DWORD_PTR)hEvent, 0, CALLBACK_EVENT);
    if (mr != MMSYSERR_NOERROR) {
        CloseHandle(hEvent);
        SetError("waveInOpen failed (code %u) - no microphone?", (unsigned int)mr);
        return false;
    }

    char*   bufs[kBufferCount] = {};
    WAVEHDR hdrs[kBufferCount] = {};
    bool    ok = true;
    for (int i = 0; i < kBufferCount; ++i) {
        bufs[i] = static_cast<char*>(malloc(kBufferBytes));
        if (!bufs[i]) {
            SetError("out of memory (%u bytes)", (unsigned int)kBufferBytes);
            ok = false;
            break;
        }
        ZeroMemory(&hdrs[i], sizeof(WAVEHDR));
        hdrs[i].lpData         = bufs[i];
        hdrs[i].dwBufferLength = (DWORD)kBufferBytes;
        if (waveInPrepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
            waveInAddBuffer(hWave, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            SetError("waveInPrepareHeader/AddBuffer failed");
            ok = false;
            break;
        }
    }

    if (ok && waveInStart(hWave) != MMSYSERR_NOERROR) {
        SetError("waveInStart failed");
        ok = false;
    }

    const unsigned long long startTick = GetTickCount64();
    const unsigned long long maxMs = (unsigned long long)g_MaxSec * 1000ull;

    while (ok) {
        if (InterlockedCompareExchange(&g_Shutdown, 0, 0) != 0 ||
            InterlockedCompareExchange(&g_StopCap, 0, 0) != 0) {
            break;
        }
        if (GetTickCount64() - startTick >= maxMs) {
            break;
        }
        if (WaitForSingleObject(hEvent, 40) == WAIT_FAILED) {
            break;
        }
        for (int i = 0; i < kBufferCount; ++i) {
            if (!(hdrs[i].dwFlags & WHDR_DONE)) {
                continue;
            }
            DWORD got = hdrs[i].dwBytesRecorded;
            if (got > 0) {
                const size_t room = kMaxPcmBytes - g_PcmLen;
                if ((size_t)got > room) {
                    got = (DWORD)room;
                }
                memcpy(g_Pcm + g_PcmLen, hdrs[i].lpData, got);
                g_PcmLen += got;
            }
            hdrs[i].dwFlags &= ~WHDR_DONE;
            waveInUnprepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR));
            if (g_PcmLen >= kMaxPcmBytes) {
                ok = false;          // 触到体积上限, 直接收工
                break;
            }
            if (waveInPrepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
                waveInAddBuffer(hWave, &hdrs[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                ok = false;
                break;
            }
        }
    }

    waveInStop(hWave);
    waveInReset(hWave);
    for (int i = 0; i < kBufferCount; ++i) {
        if (hdrs[i].lpData) {
            waveInUnprepareHeader(hWave, &hdrs[i], sizeof(WAVEHDR));
        }
        if (bufs[i]) {
            free(bufs[i]);
        }
    }
    waveInClose(hWave);
    CloseHandle(hEvent);
    return g_PcmLen > 0;
}

// ---------------------------------------------------------------------------
// 上传: 内存里拼 WAV + multipart, 一次 POST 发完, 解析 text / duration_ms
// ---------------------------------------------------------------------------
bool UploadPcm(const char* key, const char* pcm, size_t pcmLen, double sec, double peakDb) {
    if (!LoadWinHttp()) {
        SetError("winhttp.dll unavailable");
        return false;
    }

    const size_t wavLen = 44 + pcmLen;
    char* wav = static_cast<char*>(malloc(wavLen));
    if (!wav) {
        SetError("out of memory (%u bytes)", (unsigned int)wavLen);
        return false;
    }
    WriteWavHeader(wav, (unsigned int)pcmLen);
    memcpy(wav + 44, pcm, pcmLen);

    char pre[512];
    const int preLen = snprintf(pre, sizeof(pre),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n", kBoundary);
    char post[160];
    const int postLen = snprintf(post, sizeof(post), "\r\n--%s--\r\n", kBoundary);
    if (preLen <= 0 || postLen <= 0) {
        free(wav);
        SetError("multipart buffer too small");
        return false;
    }

    const size_t bodyLen = (size_t)preLen + wavLen + (size_t)postLen;
    char* body = static_cast<char*>(malloc(bodyLen));
    if (!body) {
        free(wav);
        SetError("out of memory (%u bytes)", (unsigned int)bodyLen);
        return false;
    }
    memcpy(body, pre, (size_t)preLen);
    memcpy(body + preLen, wav, wavLen);
    memcpy(body + preLen + wavLen, post, (size_t)postLen);
    free(wav);

    bool      ok       = false;
    HINTERNET hSession = nullptr;
    HINTERNET hConn    = nullptr;
    HINTERNET hReq     = nullptr;
    char*     resp     = nullptr;

    do {
        hSession = g_Api.Open(L"P2DS-ASR/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) {
            SetError("WinHttpOpen failed");
            break;
        }
        // 解析/连接/发送/接收 单次超时; 识别本身要几秒, 接收给足 120 秒
        g_Api.SetTimeouts(hSession, 10000, 10000, 30000, 120000);

        hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
        if (!hConn) {
            SetError("connect api.deepseek.com failed");
            break;
        }

        hReq = g_Api.OpenRequest(hConn, L"POST", L"/v1/tools/asr", nullptr,
                                 WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 WINHTTP_FLAG_SECURE);
        if (!hReq) {
            SetError("OpenRequest failed");
            break;
        }

        char headers[512];
        snprintf(headers, sizeof(headers),
                 "Content-Type: multipart/form-data; boundary=%s\r\n", kBoundary);
        wchar_t wHeaders[512];
        MultiByteToWideChar(CP_UTF8, 0, headers, -1, wHeaders, 512);

        char auth[512];
        snprintf(auth, sizeof(auth), "Authorization: Bearer %s\r\n", key ? key : "");
        wchar_t wAuth[512];
        MultiByteToWideChar(CP_UTF8, 0, auth, -1, wAuth, 512);

        g_Api.AddRequestHeaders(hReq, wHeaders, (DWORD)-1L,
                                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        g_Api.AddRequestHeaders(hReq, wAuth, (DWORD)-1L,
                                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

        if (!g_Api.SendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, body,
                               (DWORD)bodyLen, (DWORD)bodyLen, 0)) {
            SetError("SendRequest failed (error %lu)", GetLastError());
            break;
        }
        free(body);
        body = nullptr;

        if (!g_Api.ReceiveResponse(hReq, nullptr)) {
            SetError("no response from server (error %lu)", GetLastError());
            break;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        g_Api.QueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                           WINHTTP_NO_HEADER_INDEX);

        const size_t kMaxResp = 65536;
        resp = static_cast<char*>(malloc(kMaxResp));
        if (!resp) {
            SetError("out of memory (%u bytes)", (unsigned int)kMaxResp);
            break;
        }
        size_t respLen = 0;
        for (;;) {
            DWORD avail = 0;
            if (!g_Api.QueryDataAvailable(hReq, &avail) || avail == 0) {
                break;
            }
            const size_t room = (kMaxResp - 1) - respLen;
            if (room == 0) {
                break;
            }
            const DWORD want = (DWORD)(avail < room ? avail : room);
            DWORD got = 0;
            if (!g_Api.ReadData(hReq, resp + respLen, want, &got) || got == 0) {
                break;
            }
            respLen += got;
        }
        resp[respLen] = 0;

        if (status != 200) {
            SetError("http %u: %.300s", (unsigned int)status, respLen ? resp : "(empty)");
            break;
        }

        char text[sizeof(g_ResultText)];
        if (!JsonGetString(resp, "text", text, sizeof(text))) {
            SetError("heard nothing in %.2f s (peak %.1f dBFS) - speak closer to the mic", sec, peakDb);
            break;
        }
        int ms = 0;
        JsonGetInt(resp, "duration_ms", &ms);

        if (g_LockReady) {
            EnterCriticalSection(&g_Lock);
        }
        snprintf(g_ResultText, sizeof(g_ResultText), "%s", text);
        g_ResultMs = ms;
        if (g_LockReady) {
            LeaveCriticalSection(&g_Lock);
        }
        InterlockedExchange(&g_HasResult, 1);
        ConsoleMsg("P2DS: asr: text (%d ms): %.120s\n", ms, text);
        ok = true;
    } while (false);

    if (resp)     free(resp);
    if (hReq)     g_Api.CloseHandleFn(hReq);
    if (hConn)    g_Api.CloseHandleFn(hConn);
    if (hSession) g_Api.CloseHandleFn(hSession);
    if (body)     free(body);
    return ok;
}

// ---------------------------------------------------------------------------
// 工作线程: 等任务 -> 录音 -> (未被取消则)上传 -> 复位状态
// ---------------------------------------------------------------------------
unsigned __stdcall WorkerProc(void* /*param*/) {
    p2dscrash::SetThreadTag("asr");
    p2dscrash::SetStage("AsrWorker: record/upload");
    for (;;) {
        WaitForSingleObject(g_Wake, 100);
        if (InterlockedCompareExchange(&g_Shutdown, 0, 0) != 0) {
            break;
        }
        if (InterlockedCompareExchange(&g_HasTask, 0, 0) == 0) {
            continue;
        }
        InterlockedExchange(&g_HasTask, 0);

        char key[sizeof(g_Key)];
        int  maxSec = 60;
        if (g_LockReady) {
            EnterCriticalSection(&g_Lock);
        }
        memcpy(key, g_Key, sizeof(key));
        maxSec = g_MaxSec;
        if (g_LockReady) {
            LeaveCriticalSection(&g_Lock);
        }

        // 1) 录音
        InterlockedExchange(&g_StopCap, 0);
        g_PcmLen = 0;
        g_Pcm = static_cast<char*>(malloc(kMaxPcmBytes));
        bool captured = false;
        if (!g_Pcm) {
            SetError("out of memory (%u bytes)", (unsigned int)kMaxPcmBytes);
        } else {
            ConsoleMsg("P2DS: asr: recording (max %d s, %d Hz mono) - speak now\n",
                       maxSec, kSampleRate);
            captured = CaptureLoop();
        }

        const double sec = (double)g_PcmLen / (double)kBytesPerSecond;
        double peakDb = -120.0;
        double rmsDb = -120.0;
        if (g_Pcm && g_PcmLen) {
            MeasureLevels(g_Pcm, g_PcmLen, &peakDb, &rmsDb);
        }
        if (g_Pcm) {
            ConsoleMsg("P2DS: asr: captured %.2f s (%u bytes, peak %.1f dBFS, rms %.1f dBFS)\n",
                       sec, (unsigned int)g_PcmLen, peakDb, rmsDb);
        }

        const bool cancelled = InterlockedCompareExchange(&g_CancelCap, 0, 0) != 0;
        if (!captured || cancelled) {
            if (!cancelled && g_Pcm && g_PcmLen < kMinPcmBytes) {
                SetError("too short (%.2f s) - hold the key while speaking", sec);
            }
            if (g_Pcm) {
                free(g_Pcm);
                g_Pcm = nullptr;
            }
            g_PcmLen = 0;
            InterlockedExchange(&g_CancelCap, 0);
            InterlockedExchange(&g_State, 0);
            continue;
        }

        // 1b) 静音直接本地拦: 麦没采到声音时上传必然空文本, 白等 3 秒
        if (peakDb <= kSilencePeakDb) {
            SetError("the microphone captured no sound (peak %.1f dBFS, %.2f s) - check the Windows input device",
                     peakDb, sec);
            free(g_Pcm);
            g_Pcm = nullptr;
            g_PcmLen = 0;
            InterlockedExchange(&g_CancelCap, 0);
            InterlockedExchange(&g_State, 0);
            continue;
        }

        // 2) 上传识别
        InterlockedExchange(&g_State, 2);
        ConsoleMsg("P2DS: asr: uploading %u bytes ...\n", (unsigned int)(44 + g_PcmLen));
        const bool uploaded = UploadPcm(key, g_Pcm, g_PcmLen, sec, peakDb);
        if (!uploaded && g_LastError[0] == 0) {
            SetError("recognition failed");
        }

        free(g_Pcm);
        g_Pcm = nullptr;
        g_PcmLen = 0;
        InterlockedExchange(&g_CancelCap, 0);
        InterlockedExchange(&g_State, 0);
    }
    return 0;
}

bool EnsureThread() {
    if (g_Thread) {
        return true;
    }
    if (!g_LockReady) {
        InitializeCriticalSection(&g_Lock);
        g_LockReady = true;
    }
    if (!g_Wake) {
        g_Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (!g_Wake) {
        return false;
    }
    unsigned int tid = 0;
    const uintptr_t h = _beginthreadex(nullptr, 0, WorkerProc, nullptr, 0, &tid);
    if (!h) {
        return false;
    }
    g_Thread = reinterpret_cast<HANDLE>(h);
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------
bool BeginCapture(const char* key, int maxSec) {
    if (!key || !key[0]) {
        SetError("no API key set");
        return false;
    }
    if (InterlockedCompareExchange(&g_State, 0, 0) != 0) {
        SetError("already busy");
        return false;
    }
    if (!EnsureThread()) {
        SetError("cannot start worker thread");
        return false;
    }

    int sec = (maxSec <= 0) ? 60 : maxSec;
    if (sec > kHardMaxSec) {
        sec = kHardMaxSec;
    }

    if (g_LockReady) {
        EnterCriticalSection(&g_Lock);
    }
    snprintf(g_Key, sizeof(g_Key), "%s", key);
    g_MaxSec = sec;
    if (g_LockReady) {
        LeaveCriticalSection(&g_Lock);
    }

    g_LastError[0] = 0;
    InterlockedExchange(&g_StopCap, 0);
    InterlockedExchange(&g_CancelCap, 0);
    InterlockedExchange(&g_State, 1);    // 先占位, 连按两次不会排两条任务
    InterlockedExchange(&g_HasTask, 1);
    if (g_Wake) {
        SetEvent(g_Wake);
    }
    return true;
}

void EndCapture() {
    if (InterlockedCompareExchange(&g_State, 0, 0) != 1) {
        return;    // 不在录音状态
    }
    InterlockedExchange(&g_StopCap, 1);
    if (g_Wake) {
        SetEvent(g_Wake);
    }
}

void Cancel() {
    InterlockedExchange(&g_CancelCap, 1);
    InterlockedExchange(&g_StopCap, 1);
    if (g_Wake) {
        SetEvent(g_Wake);
    }
}

bool IsRecording() {
    return InterlockedCompareExchange(&g_State, 0, 0) == 1;
}

bool IsBusy() {
    return InterlockedCompareExchange(&g_State, 0, 0) != 0;
}

bool TakeResult(char* out, size_t cap, int* durationMs) {
    if (!out || cap == 0) {
        return false;
    }
    if (InterlockedCompareExchange(&g_HasResult, 0, 0) == 0) {
        return false;
    }
    if (g_LockReady) {
        EnterCriticalSection(&g_Lock);
    }
    snprintf(out, cap, "%s", g_ResultText);
    if (durationMs) {
        *durationMs = g_ResultMs;
    }
    g_ResultText[0] = 0;
    g_ResultMs = 0;
    if (g_LockReady) {
        LeaveCriticalSection(&g_Lock);
    }
    InterlockedExchange(&g_HasResult, 0);
    return true;
}

const char* LastError() {
    return g_LastError;
}

void Shutdown() {
    InterlockedExchange(&g_Shutdown, 1);
    InterlockedExchange(&g_StopCap, 1);
    InterlockedExchange(&g_CancelCap, 1);
    if (g_Wake) {
        SetEvent(g_Wake);
    }
    if (g_Thread) {
        WaitForSingleObject(g_Thread, 5000);
        CloseHandle(g_Thread);
        g_Thread = nullptr;
    }
    if (g_Wake) {
        CloseHandle(g_Wake);
        g_Wake = nullptr;
    }
    if (g_Pcm) {
        free(g_Pcm);
        g_Pcm = nullptr;
    }
    g_PcmLen = 0;
    if (g_LockReady) {
        DeleteCriticalSection(&g_Lock);
        g_LockReady = false;
    }
    g_Key[0]        = 0;
    g_ResultText[0] = 0;
    g_ResultMs      = 0;
    g_MaxSec        = 60;
    InterlockedExchange(&g_Shutdown, 0);
    InterlockedExchange(&g_State, 0);
    InterlockedExchange(&g_HasTask, 0);
    InterlockedExchange(&g_HasResult, 0);
    InterlockedExchange(&g_StopCap, 0);
    InterlockedExchange(&g_CancelCap, 0);
}

}  // namespace p2dsasr