// ============================================================================
// P2dsVoice.cpp -- 语音合成(TTS)朗读模块实现(v0.4.0-beta, 2026-11-14)
//
// 官方接口(见 docs/deepseek-api/zh-cn/api/tts.md):
//   POST https://api.deepseek.com/v1/tools/tts
//   {"text":"...","voice_id":"stella|tide","format":"pcm","filter_markdown":true}
//   响应体是**流式**音频; format=pcm 时 = 24 kHz / 16 位有符号 / 单声道 raw PCM.
//
// 设计要点(为什么这么写):
//   1. 网络: 与 P2dsNet.cpp 同款, 运行时 LoadLibrary("winhttp.dll") 取函数指针,
//      不链接 winhttp.lib(本 DLL 只依赖系统 DLL, 见项目总结 5.2).
//   2. 线程: **一条**常驻工作线程(不是每句一个线程), 通过自动复位事件唤醒.
//      TTS 请求是同步阻塞的, 放在工作线程里做, 主线程(渲染线程)零阻塞.
//   3. 播放: waveOut + 8 个 100ms 缓冲轮转, **边下载边播放**, 首块到齐就出声,
//      不等整段合成完(用户可感知的延迟从"整段"降到"约 100-300ms").
//   4. 音量: 在插件侧对 16 位样本做定标(vol/100), 不改系统音量, 也不碰游戏音量;
//      拖动滑条时对后续缓冲立即生效, 不需要重新请求.
//   5. 打断: 新任务顶掉旧任务(总在说最新一句), Stop() 立即 waveOutReset 静音.
//   6. 卸载: Shutdown() 先置标志再 Join 线程, 防止 DLL 卸载后线程仍在跑本模块代码.
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程启用 /utf-8; 注释只用半角标点.
// ============================================================================

#include "pch.h"
#include "P2dsVoice.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"

#include <winhttp.h>
#include <mmsystem.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <process.h>

#pragma comment(lib, "winmm.lib")

namespace p2dsvoice {
namespace {

// ---------------------------------------------------------------------------
// WinHTTP 动态加载(与 P2dsNet.cpp 同款范式)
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
        ConsoleMsg("P2DS: WARNING: TTS disabled (winhttp.dll symbols missing)\n");
    }
    return g_ApiLoaded;
}

// ---------------------------------------------------------------------------
// 音频格式常量: 官方 pcm = 24 kHz / 16 位有符号 / 单声道
// ---------------------------------------------------------------------------
const int    kSampleRate      = 24000;
const int    kChannels        = 1;
const int    kBitsPerSample   = 16;
const size_t kBytesPerSecond  = 48000;   // 24000 * 16 / 8
const int    kBufferCount     = 8;       // waveOut 缓冲数
const size_t kBufferBytes     = 4800;    // 每块 100 ms
// 2026-11-14 修正: 原来是 40 次 x 10ms = 400ms(注释却写 2 秒), 真实语义是"多久没有
// 新数据就把剩余音频当结束丢掉". TTS 是边合成边下发, 首句之后/句子之间常有 0.4-2 秒
// 的空档, 400ms 会让朗读念出 1-2 个字就戛然而止(用户实测). 现在: 有 Content-Length
// 时精确收满判尾, 没有时给 8 秒空档容忍.
const int    kIdlePollMs      = 50;      // 空闲轮询粒度
const int    kIdleMaxWaitMs   = 8000;    // QueryDataAvailable 连续失败时的容忍上限
// 2026-11-14 实机第二次修正: 官方 pcm 响应是 chunked, 没有 Content-Length 可对照.
// 干等"连续 N 秒无数据"虽然安全, 但整段音频早就收完了还在空转(拖慢下一句朗读).
// 改成"探测读": 空闲 kProbeAfterMs 后做一次同步 WinHttpReadData —— 它阻塞到
// "有新数据"或"响应体结束", 返回 0 字节就是官方的"响应体已完整"信号.
// 探测时把接收超时临时降到 kProbeRecvTimeoutMs, 保证 Stop / 关插件能及时生效.
const int    kProbeAfterMs       = 400;              // 空闲多久后开始探测读
const int    kProbeRecvTimeoutMs = 1500;             // 探测读的接收超时
const int    kMaxPlayMs          = 15 * 60 * 1000;   // 单次朗读总时长防呆(15 分钟)
const int    kTimeoutResolveMs   = 10000;
const int    kTimeoutConnectMs   = 10000;
const int    kTimeoutSendMs      = 15000;
const int    kTimeoutRecvMs      = 30000;

// ---------------------------------------------------------------------------
// 模块状态
// ---------------------------------------------------------------------------
CRITICAL_SECTION g_Lock;
bool             g_LockReady = false;
HANDLE           g_Thread = nullptr;
HANDLE           g_Wake = nullptr;          // 自动复位事件: 有新任务
volatile LONG    g_StopFlag = 0;            // 1 = 立即停止当前朗读
volatile LONG    g_Busy = 0;                // 1 = 请求中或播放中
volatile LONG    g_Shutdown = 0;            // 1 = 模块正在卸载
volatile LONG    g_Volume = 100;            // 0-100 (2026-11-14: 默认 80 -> 100, 80 偏小)

// 单槽任务: 用新任务覆盖旧任务(总读最新一句)
char  g_TaskKey[512] = {0};
char  g_TaskVoice[16] = {0};
char* g_TaskText = nullptr;
bool  g_HasTask = false;

int ClampVolume(int v) {
    return v < 0 ? 0 : (v > 100 ? 100 : v);
}

// ---------------------------------------------------------------------------
// JSON 字符串转义(只需要处理 text 字段: 引号/反斜杠/控制字符)
// ---------------------------------------------------------------------------
void JsonEscapeInto(const char* src, char* dst, size_t dstCap) {
    size_t o = 0;
    if (!src || !dst || dstCap == 0) {
        return;
    }
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(src);
         *p; ++p) {
        const unsigned char c = *p;
        const char* rep = nullptr;
        char esc[8] = {0};
        if (c == '"') {
            rep = "\\\"";
        } else if (c == '\\') {
            rep = "\\\\";
        } else if (c == '\n') {
            rep = "\\n";
        } else if (c == '\r') {
            rep = "\\r";
        } else if (c == '\t') {
            rep = "\\t";
        } else if (c < 0x20) {
            snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(c));
            rep = esc;
        }
        const size_t n = rep ? strlen(rep) : 1;
        if (o + n + 1 >= dstCap) {
            break;
        }
        if (rep) {
            memcpy(dst + o, rep, n);
        } else {
            dst[o] = static_cast<char>(c);
        }
        o += n;
    }
    dst[o] = '\0';
}

// ---------------------------------------------------------------------------
// waveOut 播放器: 固定缓冲轮转 + 插件侧音量定标
// ---------------------------------------------------------------------------
struct Player {
    HWAVEOUT dev = nullptr;
    WAVEHDR  hdr[kBufferCount];
    BYTE*    mem[kBufferCount];
    bool     prepared[kBufferCount];

    bool Open() {
        dev = nullptr;
        for (int i = 0; i < kBufferCount; ++i) {
            mem[i] = nullptr;
            prepared[i] = false;
            memset(&hdr[i], 0, sizeof(WAVEHDR));
        }
        WAVEFORMATEX wf;
        memset(&wf, 0, sizeof(wf));
        wf.wFormatTag      = WAVE_FORMAT_PCM;
        wf.nChannels       = static_cast<WORD>(kChannels);
        wf.nSamplesPerSec  = static_cast<DWORD>(kSampleRate);
        wf.wBitsPerSample  = static_cast<WORD>(kBitsPerSample);
        wf.nBlockAlign     = static_cast<WORD>(kChannels * kBitsPerSample / 8);
        wf.nAvgBytesPerSec = static_cast<DWORD>(kSampleRate) * wf.nBlockAlign;
        wf.cbSize          = 0;

        // CALLBACK_NULL: 不用回调, 靠轮询 WHDR_DONE 判断缓冲是否播完.
        // (回调在渲染线程里不需要, 轮询更简单也更安全, 10ms 粒度足够.)
        if (waveOutOpen(&dev, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) !=
            MMSYSERR_NOERROR) {
            dev = nullptr;
            return false;
        }
        for (int i = 0; i < kBufferCount; ++i) {
            mem[i] = static_cast<BYTE*>(malloc(kBufferBytes));
            if (!mem[i]) {
                Close();
                return false;
            }
        }
        return true;
    }

    // 取一个可写槽位: 空闲则直接用, 已播完则先 unprepare 再复用; -1 = 全忙
    int FreeSlot() {
        for (int i = 0; i < kBufferCount; ++i) {
            if (!prepared[i]) {
                return i;
            }
            if (hdr[i].dwFlags & WHDR_DONE) {
                waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
                prepared[i] = false;
                return i;
            }
        }
        return -1;
    }

    // 写入一块 PCM: 16 位样本按 volume 定标(100 = 原样)
    bool Write(int slot, const unsigned char* src, size_t len, int volume) {
        const size_t bytes = len & ~static_cast<size_t>(1);   // 16 位对齐
        if (bytes == 0) {
            return false;
        }
        const int vol = ClampVolume(volume);
        BYTE* dst = mem[slot];
        const short* s = reinterpret_cast<const short*>(src);
        short* d = reinterpret_cast<short*>(dst);
        const size_t samples = bytes / 2;
        if (vol >= 100) {
            memcpy(dst, src, bytes);
        } else {
            for (size_t i = 0; i < samples; ++i) {
                const long v = static_cast<long>(s[i]) * vol;
                d[i] = static_cast<short>(v / 100);
            }
        }
        memset(&hdr[slot], 0, sizeof(WAVEHDR));
        hdr[slot].lpData = reinterpret_cast<LPSTR>(dst);
        hdr[slot].dwBufferLength = static_cast<DWORD>(bytes);
        if (waveOutPrepareHeader(dev, &hdr[slot], sizeof(WAVEHDR)) !=
            MMSYSERR_NOERROR) {
            return false;
        }
        prepared[slot] = true;
        if (waveOutWrite(dev, &hdr[slot], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            waveOutUnprepareHeader(dev, &hdr[slot], sizeof(WAVEHDR));
            prepared[slot] = false;
            return false;
        }
        return true;
    }

    // 等所有在飞的缓冲播完; 返回 false = 期间被要求停止
    bool Drain() {
        for (;;) {
            if (g_StopFlag) {
                return false;
            }
            bool busy = false;
            for (int i = 0; i < kBufferCount; ++i) {
                if (prepared[i] && !(hdr[i].dwFlags & WHDR_DONE)) {
                    busy = true;
                    break;
                }
            }
            if (!busy) {
                return true;
            }
            Sleep(10);
        }
    }

    void Close() {
        if (dev) {
            waveOutReset(dev);
            for (int i = 0; i < kBufferCount; ++i) {
                if (prepared[i]) {
                    waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
                    prepared[i] = false;
                }
            }
            waveOutClose(dev);
            dev = nullptr;
        }
        for (int i = 0; i < kBufferCount; ++i) {
            free(mem[i]);
            mem[i] = nullptr;
        }
    }
};

// ---------------------------------------------------------------------------
// 边下载边播放: 从已收到的响应里持续读 PCM, 塞进 waveOut 缓冲
// 返回 true = 正常播完; false = 停止/设备错误
// ---------------------------------------------------------------------------
// hSession 只用于临时改接收超时(探测读); hReq 是本次请求句柄.
bool PlayStream(void* hSession, void* hReq, size_t contentLen) {
    Player player;
    if (!player.Open()) {
        ConsoleMsg("P2DS: WARNING: TTS playback device unavailable (no waveOut)\n");
        return false;
    }
    unsigned char* stage = static_cast<unsigned char*>(malloc(kBufferBytes));
    if (!stage) {
        player.Close();
        return false;
    }

    const ULONGLONG t0 = GetTickCount64();
    unsigned long long totalBytes = 0;
    ULONGLONG firstDataMs = 0;
    size_t staged = 0;
    bool netDone = false;
    bool lengthKnown = (contentLen > 0);     // 有 Content-Length: 收满即可精确判尾
    ULONGLONG lastDataMs = t0;               // 上次收到数据的时刻(判空档用)
    bool firstLogged = false;                // 只打一次 first audio
                                             // (原来用 firstDataMs==0 判断, 首块恰好在
                                             //  0 ms 到达时会永远为 0 -> 日志刷屏)
    int  queryFails = 0;                     // 连续 QueryDataAvailable 失败次数
    int  readFails = 0;                      // 连续"读到 0 字节"次数
    const int kReadZeroRetries = 20;         // 读到 0 字节先重试这么多回再当真结束
    const char* endReason = "loop";          // 流为什么结束(诊断用)
    bool ok = true;

    for (;;) {
        if (g_StopFlag) {
            ok = false;
            break;
        }
        if (!netDone &&
            GetTickCount64() - t0 > static_cast<ULONGLONG>(kMaxPlayMs)) {
            netDone = true;                  // 防呆: 单次朗读最多 15 分钟
            endReason = "max play time";
        }

        if (lengthKnown && totalBytes >= contentLen) {
            netDone = true;                  // 整段收完, 不必再等空档
            endReason = "content-length reached";
        }

        // 只在 stage 还有空间时读数据. 2026-11-14 实机 0.9 秒截断的根因就在这里:
        // staged == kBufferBytes(8 个 waveOut 缓冲全忙, 写不出去)时, want 会被算成 0,
        // 而 WinHttpReadData(hReq, p, 0, &got) 返回 TRUE + got == 0, 被误判成
        // "流结束"(日志特征: avail 3386 却 read returned 0) -> 后面的音频全丢.
        if (!netDone && staged < kBufferBytes) {
            DWORD avail = 0;
            if (!g_Api.QueryDataAvailable(hReq, &avail)) {
                // 查询失败可能是瞬时的(至少比"静默截断"值得多等一会儿):
                // 时间预算(kIdleMaxWaitMs)用完才真的收尾, 并打出 Win32 错误码.
                const DWORD err = GetLastError();
                if (++queryFails <= (kIdleMaxWaitMs / kIdlePollMs)) {
                    Sleep(kIdlePollMs);
                } else {
                    netDone = true;
                    endReason = "query-data failed";
                    ConsoleMsg("P2DS: WARNING: tts query-data failed (win32 err %lu)\n",
                               static_cast<unsigned long>(err));
                }
            } else if (avail == 0) {
                // 没数据: 可能只是服务器还在合成下一段, 也可能整段已经传完.
                // 先短轮询; 空闲 kProbeAfterMs 后做一次"探测读"(见常量注释),
                // chunked 响应靠它立刻收尾, 而不是干等好几秒.
                const ULONGLONG now = GetTickCount64();
                if (now - lastDataMs < static_cast<ULONGLONG>(kProbeAfterMs)) {
                    Sleep(kIdlePollMs);
                } else {
                    DWORD want = static_cast<DWORD>(kBufferBytes - staged);
                    DWORD got = 0;
                    g_Api.SetTimeouts(hSession, kTimeoutResolveMs, kTimeoutConnectMs,
                                      kTimeoutSendMs, kProbeRecvTimeoutMs);
                    const BOOL rd = g_Api.ReadData(hReq, stage + staged, want, &got);
                    const DWORD err = GetLastError();
                    g_Api.SetTimeouts(hSession, kTimeoutResolveMs, kTimeoutConnectMs,
                                      kTimeoutSendMs, kTimeoutRecvMs);
                    if (rd && got > 0) {
                        readFails = 0;
                        lastDataMs = GetTickCount64();
                        staged += got;
                        totalBytes += got;
                        if (!firstLogged) {
                            firstLogged = true;
                            firstDataMs = GetTickCount64() - t0;
                            ConsoleMsg("P2DS: tts first audio after %llu ms\n",
                                       static_cast<unsigned long long>(firstDataMs));
                        }
                    } else if (rd) {
                        // TRUE + 0 字节 = 响应体已完整传完(官方语义), 正常收尾
                        netDone = true;
                        endReason = "body complete";
                    } else if (err == ERROR_WINHTTP_TIMEOUT) {
                        lastDataMs = GetTickCount64();   // 只是暂时没数据, 继续等
                    } else {
                        netDone = true;
                        endReason = "read error";
                        ConsoleMsg("P2DS: WARNING: tts read failed (win32 err %lu)\n",
                                   static_cast<unsigned long>(err));
                    }
                }
            } else {
                queryFails = 0;
                lastDataMs = GetTickCount64();
                DWORD want = static_cast<DWORD>(kBufferBytes - staged);
                if (want > avail) {
                    want = avail;
                }
                DWORD got = 0;
                if (!g_Api.ReadData(hReq, stage + staged, want, &got) || got == 0) {
                    // want 已保证 > 0(上面 staged < kBufferBytes), 所以 got == 0 才算异常:
                    // chunked 响应偶发空读, 先给几次机会, 连续失败才当真结束.
                    const DWORD err = GetLastError();
                    if (++readFails <= kReadZeroRetries) {
                        Sleep(kIdlePollMs);
                    } else {
                        netDone = true;
                        endReason = "read returned 0";
                        ConsoleMsg("P2DS: WARNING: tts read returned 0 (avail %lu, win32 err %lu)\n",
                                   static_cast<unsigned long>(avail),
                                   static_cast<unsigned long>(err));
                    }
                } else {
                    readFails = 0;
                    staged += got;
                    totalBytes += got;
                    if (!firstLogged) {
                        firstLogged = true;
                        firstDataMs = GetTickCount64() - t0;
                        ConsoleMsg("P2DS: tts first audio after %llu ms\n",
                                   static_cast<unsigned long long>(firstDataMs));
                    }
                }
            }
        }

        if (staged >= kBufferBytes || (netDone && staged > 0)) {
            const int slot = player.FreeSlot();
            if (slot < 0) {
                Sleep(10);                 // 8 个缓冲都在播: 等一个空出来
                continue;
            }
            const size_t usable = staged & ~static_cast<size_t>(1);
            if (usable > 0 &&
                !player.Write(slot, stage, usable, static_cast<int>(g_Volume))) {
                ConsoleMsg("P2DS: WARNING: tts waveOut write failed (slot %d)\n", slot);
                ok = false;
                break;
            }
            staged = 0;
        }

        if (netDone && staged == 0) {
            break;
        }
    }

    free(stage);

    if (ok) {
        ok = player.Drain();               // 网络已结束, 等最后几块播完
    }
    const ULONGLONG elapsed = GetTickCount64() - t0;
    player.Close();

    if (!ok) {
        ConsoleMsg("P2DS: tts stopped (%llu bytes, %llu ms)\n",
                   totalBytes, static_cast<unsigned long long>(elapsed));
    } else {
        // 诊断: 字节数 / 真实音频秒数 / 结束原因.
        // 秒数 = bytes / (24000 x 2). 原来写成 bytes*1000/kBytesPerSecond,
        // 输出的是毫秒却印成 "s"(日志里的 900.0 s audio 其实是 0.9 秒).
        ConsoleMsg("P2DS: tts finished (%llu bytes, %llu ms, %.2f s audio, end=%s)\n",
                   totalBytes, static_cast<unsigned long long>(elapsed),
                   static_cast<double>(totalBytes) /
                       static_cast<double>(kBytesPerSecond),
                   endReason);
    }
    return ok;
}

// 把错误响应体前若干字节打到控制台, 便于排查(429/503/400 ...)
void LogErrorBody(void* hReq, DWORD status) {
    char buf[512];
    DWORD total = 0;
    for (;;) {
        DWORD avail = 0;
        if (!g_Api.QueryDataAvailable(hReq, &avail) || avail == 0) {
            break;
        }
        if (total >= sizeof(buf) - 1) {
            break;
        }
        DWORD want = static_cast<DWORD>(sizeof(buf) - 1 - total);
        if (want > avail) {
            want = avail;
        }
        DWORD got = 0;
        if (!g_Api.ReadData(hReq, buf + total, want, &got) || got == 0) {
            break;
        }
        total += got;
    }
    buf[total] = '\0';
    ConsoleMsg("P2DS: WARNING: tts http %lu: %.400s\n",
               static_cast<unsigned long>(status), buf);
}

// ---------------------------------------------------------------------------
// 一次完整朗读: 请求 -> 边收边播
// ---------------------------------------------------------------------------
void RunTask(const char* key, const char* voice, const char* text) {
    if (!LoadWinHttp()) {
        return;
    }

    // ---- 请求体(转义后的 text + voice_id + pcm 格式) ----
    const size_t textLen = strlen(text);
    const size_t escCap = textLen * 6 + 8;
    char* esc = static_cast<char*>(malloc(escCap));
    if (!esc) {
        return;
    }
    JsonEscapeInto(text, esc, escCap);
    const size_t bodyCap = strlen(esc) + 256;
    char* body = static_cast<char*>(malloc(bodyCap));
    if (!body) {
        free(esc);
        return;
    }
    snprintf(body, bodyCap,
             "{\"text\":\"%s\",\"voice_id\":\"%s\",\"format\":\"pcm\","
             "\"filter_markdown\":true}",
             esc, (voice && voice[0]) ? voice : "stella");
    free(esc);

    // 诊断(2026-11-14): 一起打出"送进 TTS 的正文有多长", 用来区分
    // "回复正文本来就短/被过滤掉" 和 "音频流被提前截断" 这两类问题.
    ConsoleMsg("P2DS: tts request (%u bytes body, text=%u bytes, voice=%s, volume=%d)\n",
               static_cast<unsigned>(strlen(body)),
               static_cast<unsigned>(textLen),
               (voice && voice[0]) ? voice : "stella",
               static_cast<int>(g_Volume));

    // ---- HTTP ----
    HINTERNET hSession = g_Api.Open(L"P2DS-TTS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        ConsoleMsg("P2DS: WARNING: tts http session failed (error %lu)\n",
                   static_cast<unsigned long>(GetLastError()));
        free(body);
        return;
    }
    HINTERNET hConn = nullptr;
    HINTERNET hReq = nullptr;

    do {
        // WinHttpSetTimeouts 语义: 解析 / 连接 / 发送 / **接收**.
        // 接收超时是"两次收数据之间的最大间隔", 不是整段上限(TTS 边合成边传,
        // 长文本也不会超时; 真正的流结束由 PlayStream 的探测读判定).
        g_Api.SetTimeouts(hSession, kTimeoutResolveMs, kTimeoutConnectMs,
                          kTimeoutSendMs, kTimeoutRecvMs);

        hConn = g_Api.Connect(hSession, L"api.deepseek.com", 443, 0);
        if (!hConn) {
            ConsoleMsg("P2DS: WARNING: tts connect failed (error %lu)\n",
                       static_cast<unsigned long>(GetLastError()));
            break;
        }

        const wchar_t* acceptTypes[] = {L"audio/pcm", nullptr};
        hReq = g_Api.OpenRequest(hConn, L"POST", L"/v1/tools/tts", nullptr,
                                 nullptr, acceptTypes, WINHTTP_FLAG_SECURE);
        if (!hReq) {
            ConsoleMsg("P2DS: WARNING: tts open request failed (error %lu)\n",
                       static_cast<unsigned long>(GetLastError()));
            break;
        }

        char headerA[1200] = {0};
        snprintf(headerA, sizeof(headerA),
                 "Content-Type: application/json\r\n"
                 "Authorization: Bearer %s\r\n",
                 key);
        wchar_t headerW[1200] = {0};
        MultiByteToWideChar(CP_UTF8, 0, headerA, -1, headerW,
                            static_cast<int>(sizeof(headerW) / sizeof(headerW[0])));
        if (!g_Api.AddRequestHeaders(hReq, headerW,
                                     static_cast<DWORD>(-1L),
                                     WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
            ConsoleMsg("P2DS: WARNING: tts add headers failed (error %lu)\n",
                       static_cast<unsigned long>(GetLastError()));
            break;
        }

        const DWORD bodyLen = static_cast<DWORD>(strlen(body));
        if (!g_Api.SendRequest(hReq, nullptr, 0, body, bodyLen, bodyLen, 0)) {
            ConsoleMsg("P2DS: WARNING: tts send failed (error %lu)\n",
                       static_cast<unsigned long>(GetLastError()));
            break;
        }
        if (!g_Api.ReceiveResponse(hReq, nullptr)) {
            ConsoleMsg("P2DS: WARNING: tts receive failed (error %lu)\n",
                       static_cast<unsigned long>(GetLastError()));
            break;
        }

        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        if (!g_Api.QueryHeaders(hReq,
                                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                &statusSize, nullptr)) {
            status = 0;
        }
        if (status != 200) {
            LogErrorBody(hReq, status);
            break;
        }

        // 有 Content-Length 就能精确判尾(短句常见); 官方响应是 chunked(没有长度),
        // 由 PlayStream 的"探测读"判尾
        size_t contentLen = 0;
        {
            DWORD cl = 0;
            DWORD clSize = sizeof(cl);
            if (g_Api.QueryHeaders(hReq,
                                   WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                   WINHTTP_HEADER_NAME_BY_INDEX, &cl, &clSize, nullptr)) {
                contentLen = static_cast<size_t>(cl);
            }
        }
        if (contentLen > 0) {
            ConsoleMsg("P2DS: tts stream start (content-length=%llu bytes)\n",
                       static_cast<unsigned long long>(contentLen));
        } else {
            ConsoleMsg("P2DS: tts stream start (no content-length, chunked)\n");
        }
        PlayStream(hSession, hReq, contentLen);
    } while (false);

    if (hReq) {
        g_Api.CloseHandleFn(hReq);
    }
    if (hConn) {
        g_Api.CloseHandleFn(hConn);
    }
    g_Api.CloseHandleFn(hSession);
    free(body);
}

// ---------------------------------------------------------------------------
// 常驻工作线程: 等事件 -> 取任务 -> 朗读(新任务会打断当前句)
// ---------------------------------------------------------------------------
unsigned __stdcall VoiceThread(void* /*param*/) {
    p2dscrash::SetThreadTag("voice");
    p2dscrash::SetStage("VoiceThread: tts worker");
    for (;;) {
        if (g_Shutdown) {
            break;
        }
        WaitForSingleObject(g_Wake, 100);
        if (g_Shutdown) {
            break;
        }

        char key[512] = {0};
        char voice[16] = {0};
        char* text = nullptr;
        EnterCriticalSection(&g_Lock);
        if (g_HasTask) {
            memcpy(key, g_TaskKey, sizeof(key) - 1);
            memcpy(voice, g_TaskVoice, sizeof(voice) - 1);
            text = g_TaskText;
            g_TaskText = nullptr;
            g_HasTask = false;
        }
        LeaveCriticalSection(&g_Lock);

        if (!text) {
            continue;
        }

        // 开始新任务前清掉停止标志: Speak() 会把它置 1 以打断上一句.
        InterlockedExchange(&g_StopFlag, 0);
        InterlockedExchange(&g_Busy, 1);
        RunTask(key, voice, text);
        InterlockedExchange(&g_Busy, 0);
        free(text);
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
    if (g_Shutdown) {
        return false;
    }
    if (!g_Wake) {
        g_Wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        if (!g_Wake) {
            ConsoleMsg("P2DS: WARNING: tts cannot create wake event\n");
            return false;
        }
    }
    uintptr_t h = _beginthreadex(nullptr, 0, VoiceThread, nullptr, 0, nullptr);
    if (!h) {
        ConsoleMsg("P2DS: WARNING: tts cannot start worker thread\n");
        return false;
    }
    g_Thread = reinterpret_cast<HANDLE>(h);
    return true;
}

}   // namespace

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------
bool Speak(const char* key, const char* text, int volumePercent,
           const char* voiceId) {
    if (g_Shutdown || !key || !key[0] || !text || !text[0]) {
        return false;
    }
    if (!EnsureThread()) {
        return false;
    }

    const size_t len = strlen(text);
    char* copy = static_cast<char*>(malloc(len + 1));
    if (!copy) {
        return false;
    }
    memcpy(copy, text, len + 1);

    // 顺序很重要: 先置停止标志打断上一句, 再把新任务排队;
    // 工作线程取到新任务时会自己把停止标志清 0.
    InterlockedExchange(&g_StopFlag, 1);
    InterlockedExchange(&g_Volume, ClampVolume(volumePercent));

    EnterCriticalSection(&g_Lock);
    free(g_TaskText);                       // 顶掉尚未开始朗读的旧任务
    g_TaskText = copy;
    snprintf(g_TaskKey, sizeof(g_TaskKey), "%s", key);
    snprintf(g_TaskVoice, sizeof(g_TaskVoice), "%s",
             (voiceId && voiceId[0]) ? voiceId : "stella");
    g_HasTask = true;
    LeaveCriticalSection(&g_Lock);

    SetEvent(g_Wake);
    return true;
}

void Stop() {
    InterlockedExchange(&g_StopFlag, 1);
    if (!g_LockReady) {
        return;
    }
    EnterCriticalSection(&g_Lock);
    free(g_TaskText);
    g_TaskText = nullptr;
    g_HasTask = false;
    LeaveCriticalSection(&g_Lock);
}

void SetVolume(int volumePercent) {
    InterlockedExchange(&g_Volume, ClampVolume(volumePercent));
}

bool IsBusy() {
    if (g_Busy) {
        return true;
    }
    if (!g_LockReady) {
        return false;
    }
    EnterCriticalSection(&g_Lock);
    const bool pending = g_HasTask || g_TaskText != nullptr;
    LeaveCriticalSection(&g_Lock);
    return pending;
}

void Shutdown() {
    InterlockedExchange(&g_Shutdown, 1);
    InterlockedExchange(&g_StopFlag, 1);
    if (g_Wake) {
        SetEvent(g_Wake);                   // 叫醒工作线程让它看到卸载标志
    }
    if (g_Thread) {
        // 播放循环每 10-50ms 检查一次停止标志, 5s 足够退出
        WaitForSingleObject(g_Thread, 5000);
        CloseHandle(g_Thread);
        g_Thread = nullptr;
    }
    if (g_LockReady) {
        EnterCriticalSection(&g_Lock);
        free(g_TaskText);
        g_TaskText = nullptr;
        g_HasTask = false;
        LeaveCriticalSection(&g_Lock);
        DeleteCriticalSection(&g_Lock);
        g_LockReady = false;
    }
    if (g_Wake) {
        CloseHandle(g_Wake);
        g_Wake = nullptr;
    }
    g_Shutdown = 0;                         // 允许下次加载后重新使用
    InterlockedExchange(&g_Busy, 0);
    InterlockedExchange(&g_StopFlag, 0);
}

}   // namespace p2dsvoice
