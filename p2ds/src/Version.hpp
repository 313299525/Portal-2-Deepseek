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
//   - 之后按: 0.4.0 ... (功能迭代), 1.0.0 (正式发布)
// 开发者: 我是个昵称-hello
// ============================================================================

#define P2DS_VERSION_MAJOR 0
#define P2DS_VERSION_MINOR 3
#define P2DS_VERSION_PATCH 0
#define P2DS_BUILD_TAG     "beta"          // 预发布标签: "beta" / "" (正式版留空)

// 完整版本串, 例如 "v0.3.0-beta"
#define P2DS_VERSION_STR   "v0.3.0-beta"

// 插件显示名(plugin_print 用; 纯英文: 引擎控制台/游戏字体不支持中文)
#define P2DS_PLUGIN_NAME   "Portal2DeepSeek"
#define P2DS_DISPLAY_NAME  "Portal2DeepSeek v0.3.0-beta"

// 开发者(中文名仅用于源码注释/系统提示词/文档; UI 与控制台一律英文)
#define P2DS_DEV_NAME      "我是个昵称-hello"
#define P2DS_DEV_NAME_ASCII "WoShiNiCheng-hello"
