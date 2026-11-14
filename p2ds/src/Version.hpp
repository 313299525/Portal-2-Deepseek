#pragma once

// ============================================================================
// Version -- P2DS 版本与开发者信息(唯一来源, 各模块引用, 勿在别处硬编码版本号)
//
// 版本号规则(语义化): 主版本.次版本.修订-预发布标签
//   - 首个公开 Beta 测试版(2026-08-22 定版): 0.1.0-beta
//   - 2026-08-23: 0.2.0-beta(输入框原生化/IME 标准合成/合作菜单打开判定/
//     智能体行为修复/专业版系统提示词/大量绘制与暂停判定修复)
//   - 2026-08-24: 0.3.0-beta(截图命令 p2ds_screenshot + 识图模式(Vision 模型 +
//     conv_vision_* 独立历史) + <<SEE:>> 识图工具 + Snap 截图并发送按钮/命令 +
//     输入框光标修复 + 系统提示词防推理/截图时序/换图必读等强化)
//   - 2026-11-14: 0.4.0-beta(适配官方最新模型阵容: 默认 deepseek-flash(V4.1, 内置
//     图像理解) / deepseek-v4-pro; 识图模式改为逻辑模式复用 Flash 的视觉能力;
//     联网搜索工具名改 deepseek_web_search; Responses API 参数校正
//     reasoning.effort + max_output_tokens)
//     注: 本版最初草记为 0.3.1-beta, 发布前按用户要求统一升为 0.4.0-beta
//     (0.3.1 从未编译发布过); 开始编辑时间: 2026-11-14 12:16
//   - 2026-11-14: 0.5.0-beta(语音输入 ASR: 按住热键说话 -> 识别 -> 直接提问
//     (+p2ds_voice / p2ds_asr / p2ds_asr_send / p2ds_asr_max_sec, 识别结果可自动发送);
//     语音合成 TTS 设置页三件套默认关/音量 100/音色切换; 关卡要点: 进关首问自动附带
//     要点(p2ds_levelbrief) + 进关控制台回声; 顶部卡片(p2ds_levelcard)已按用户要求
//     于 2026-11-14 取消; 朗读会被玩家开口/换对话/Stop 立刻打断; 提速: 回复缓冲 2048->24576,
//     max_tokens 4096, 历史 16 轮批量丢 8 条, 截图质量 78, usage 缓存命中率日志)
//     注: 承 0.4.0 未发布之改动一并计入; 开始编辑时间: 2026-11-14 12:49
//   - 之后按: 0.6.0 ... (功能迭代), 1.0.0 (正式发布)
// 开发者: 我是个昵称-hello
// ============================================================================

#define P2DS_VERSION_MAJOR 0
#define P2DS_VERSION_MINOR 5
#define P2DS_VERSION_PATCH 0
#define P2DS_BUILD_TAG     "beta"          // 预发布标签: "beta" / "" (正式版留空)

// 完整版本串, 例如 "v0.5.0-beta"
#define P2DS_VERSION_STR   "v0.5.0-beta"

// 插件显示名(plugin_print 用; 纯英文: 引擎控制台/游戏字体不支持中文)
#define P2DS_PLUGIN_NAME   "Portal2DeepSeek"
#define P2DS_DISPLAY_NAME  "Portal2DeepSeek v0.5.0-beta"

// 开发者(中文名仅用于源码注释/系统提示词/文档; UI 与控制台一律英文)
#define P2DS_DEV_NAME      "我是个昵称-hello"
#define P2DS_DEV_NAME_ASCII "WoShiNiCheng-hello"
