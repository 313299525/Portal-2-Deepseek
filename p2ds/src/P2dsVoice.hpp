#pragma once

// ============================================================================
// P2dsVoice -- 语音合成(TTS)朗读模块(v0.4.0-beta, 2026-11-14)
// ----------------------------------------------------------------------------
// 官方接口(见 docs/deepseek-api/zh-cn/api/tts.md):
//   POST https://api.deepseek.com/v1/tools/tts
//   body: {"text":"...","voice_id":"stella","format":"pcm","filter_markdown":true}
//   响应: 音频边合成边在响应体中**流式**返回; format=pcm 时为 24 kHz / 16 位
//         有符号 / 单声道 raw PCM(Content-Type: audio/pcm).
// 本模块:
//   - 网络: 与 P2dsNet 同款, 运行时 LoadLibrary("winhttp.dll") 取函数指针
//     (不链接 winhttp.lib), 工作线程同步请求, 主线程零阻塞.
//   - 播放: waveOut(winmm, /utf-8 编译无影响), 8 个 100ms 缓冲轮转,
//     边下载边播放(首块到齐即出声, 不等整段).
//   - 音量: 插件侧对 16 位样本做定标(volume/100), **不改系统音量**,
//     与游戏/系统音量互不影响; 播放在 100ms 粒度上生效(拖动滑条即时可闻).
//   - 打断: 新任务顶掉旧任务(先说新的), Stop() 立即静音.
// 计费提醒: 3 元/万计费字符(汉字算 2 个字符), 调用方负责截断长度.
// ============================================================================

namespace p2dsvoice {

// 朗读一段 UTF-8 文本: 立即返回, 请求与播放全在后台线程.
// key 为空 / text 为空 / 模块已卸载 时返回 false(不朗读).
// volumePercent: 0-100(100 = 原始音量, 默认值由调用方给 80)
// voiceId: "stella"(女声, 默认) / "tide"(男声); 传空 = stella
bool Speak(const char* key, const char* text, int volumePercent,
           const char* voiceId = nullptr);

// 立即停止当前朗读(丢弃待播数据), 并清掉已排队任务; 空闲时无副作用.
void Stop();

// 运行中调整音量(0-100): 对后续数据块生效, 不打断当前朗读.
void SetVolume(int volumePercent);

// 正在请求或播放(状态显示用)
bool IsBusy();

// 卸载前调用: 停止播放 + 等后台线程退出(防止 DLL 卸载后线程仍执行本模块代码)
void Shutdown();

}   // namespace p2dsvoice
