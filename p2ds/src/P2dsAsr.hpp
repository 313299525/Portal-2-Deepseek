// ============================================================================
// P2dsAsr.hpp -- 语音输入(ASR)模块: 麦克风录音 -> 官方 /v1/tools/asr -> 文本
//                (v0.5.0-beta, 2026-11-14)
//
// 用起来是这样(控制台 / bind):
//   bind v "+p2ds_voice"   按住 V 说话, 松手上传识别
//
// 设计要点:
//   1. 录音在**工作线程**里做(winmm waveIn, CALLBACK_EVENT + 事件等待), 主线程零阻塞,
//      也不需要主线程每帧轮询采集状态.
//   2. 录音结束 -> 内存里拼 44 字节 WAV 头 + multipart 体 -> 上传 -> 解析 JSON,
//      全程不落盘(游戏目录不留临时文件).
//   3. 结果只写进内部缓冲, 由主线程 TakeResult() 取走, 再决定是填输入框还是直接发送
//      (由插件侧的 cvar p2ds_asr_send 决定), 模块本身不碰 UI.
//   4. 官方接口是**整段非流式**(没有边说边出字), 所以本模块天然是"松手才出文本".
//
// 注意: 本文件为 UTF-8 编码(带 BOM); 注释只用半角标点.
// ============================================================================
#pragma once

#include <cstddef>

namespace p2dsasr {

// 开始录音(主线程调用, 立即返回). key 为空或不支持的采样率环境会直接 false.
// maxSec: 本次录音最长秒数(会被夹到 1..120).
bool BeginCapture(const char* key, int maxSec);

// 结束录音并提交识别任务(主线程调用, 立即返回). 未在录音时无副作用.
void EndCapture();

// 放弃本次录音(不上传, 不产生结果). 用于玩家中途取消.
void Cancel();

bool IsRecording();
bool IsBusy();          // 录音中或上传/识别中

// 主线程取识别结果(取走即清空). 返回 false 表示暂时没有新结果.
bool TakeResult(char* out, size_t cap, int* durationMs);

// 最近一次错误(没有错误时返回空串).
const char* LastError();

// 卸载: 停止录音 + Join 工作线程 + 释放缓冲(插件 Shutdown 时调用).
void Shutdown();

} // namespace p2dsasr
