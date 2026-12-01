# 开发文档索引

这里放的是**给开发者和接手人看**的文档；面向玩家的说明在仓库根的 [README.md](../README.md) 与 [RELEASE_NOTES.md](../RELEASE_NOTES.md)。

## 怎么读（新人从这四份开始）

| 顺序 | 文档 | 用途 |
| --- | --- | --- |
| 1 | [README.md](../README.md) | 这东西做什么、怎么装、命令与变量全表、常见问题 |
| 2 | [项目总结.md](../项目总结.md) | 架构总览、模块划分、协议与数据结构、踩坑清单（交接必读） |
| 3 | [功能清单.md](功能清单.md) | 现行功能总览：已实现 / 已知限制 / 关键常量 |
| 4 | [开发经验汇总.md](开发经验汇总.md) | 新会话速查与踩坑（原 项目总结.md 第 12 章） |

## 全部文档

| 文档 | 内容 |
| --- | --- |
| **[工作流程.md](工作流程.md)** | **强制流程(2026-11-30 起)**: 开工状态块、取证门禁、编辑纪律(含本仓库踩过的 BOM / 声明顺序 / 删代码事故)、失忆协议、文档四段模板、交付消息六段、开工收工检查清单 |
| [源码结构.md](源码结构.md) | **改 UI 代码前必读**: `P2dsUI.cpp` 拆成骨架 + `src/ui/` 下 23 个片段的名字、职责、拆分前行号换算, 以及 `.inc` 的 BOM / include 约定 |
| [历史变更记录.md](历史变更记录.md) | 逐轮完整变更记录：用户原话 → 现象 → 根因 → 修法 → 教训 → 验证点。**查「某个怪毛病以前修过没」先搜这里** |
| [渲染与绘制踩坑.md](渲染与绘制踩坑.md) | Source 引擎 VGUI 自绘的坑：字体度量、坐标系、闪烁、输入焦点、绘制顺序 |
| [对话历史与上下文.md](对话历史与上下文.md) | 会话历史的文件格式、按模型/模式分流、上下文注入与压缩策略 |
| [开发经验汇总.md](开发经验汇总.md) | 新会话速查与踩坑（原 项目总结.md 第 12 章） |
| [功能清单.md](功能清单.md) | 已实现功能总览（现行；从 项目总结.md 第 6 章拆出） |
| [待办与搁置.md](待办与搁置.md) | **动手前先看**: 搁置的方案（如精灵跟随 `+zoom`）、等实测的改动、未查清的现象、以及想法池 |
| [v0.5.0-开发计划.md](v0.5.0-开发计划.md) | **历史（v0.5.0 时代）**：那一版的计划与完成状态，现行清单见 功能清单.md |
| [发布-v0.5.0-beta.md](发布-v0.5.0-beta.md) | **历史（v0.5.0-beta）**：那一版的发布操作单，仅作模板参考 |
| [deepseek-api/README.md](deepseek-api/README.md) | 用到哪些 DeepSeek 接口、请求体长什么样、实测结论与官方怪癖 |
| [../RELEASE_NOTES.md](../RELEASE_NOTES.md) | 每个版本的新增 / 修复 / 已知问题 / 升级注意 |
| [../版本更新指南.md](../版本更新指南.md) | 升版本号、写发布说明、打 tag 的流程 |
| [../GIT-上传说明.md](../GIT-上传说明.md) | 开发目录 → GitHub 仓库的同步与提交流程 |

## 关于 `docs/deepseek-api/` 里的官方文档

本目录下只提交**我们自己写的那份 [README.md](deepseek-api/README.md)**（用了哪些接口、参数、计费、实测结论）与抓取脚本 [fetch-docs.ps1](deepseek-api/fetch-docs.ps1)。

`docs/deepseek-api/zh-cn/` 与 `en/` 是官方文档的**本地镜像**，体积大且属于 DeepSeek 的版权内容，**不进仓库**（已在 `.gitignore` 里排除）。需要时本地重新抓：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File docs/deepseek-api/fetch-docs.ps1
```

## 维护约定

- **流程与文档纪律以 [工作流程.md](工作流程.md) 为准**：每轮只写两处 —— [待办与搁置.md](待办与搁置.md) 一条（现象/根因/改法/验收，做完即删）与 [项目总结.md](../项目总结.md) 一条教训；历史变更记录与 RELEASE_NOTES 只在用户明确要求时写；
- `.cpp` / `.hpp` / `.ps1` / `.inc` 一律 **UTF-8 with BOM**；`.md` 一律 **UTF-8 无 BOM**；
- `p2ds/src/ui/` 里的 23 个 `.inc` 是 `P2dsUI.cpp` 的组成部分(按序 `#include`, 同一编译单元), **片段之间不要互相 include, 也不要往 `P2dsUI.cpp` 里加代码**; 新增片段要同步 `p2ds.vcxproj` / `p2ds.vcxproj.filters` 与 [源码结构.md](源码结构.md) 的表格；
- `p2ds/src/P2dsPromptData.hpp`、`p2ds/src/P2dsLevelData.hpp`、`p2ds/src/P2dsIconData.hpp` 是**生成物**，改源文件后用 `p2ds/gen_prompt.ps1` / `p2ds/gen_levels.ps1` 重新生成，不要手改；
- 提示词分普通模式（`system_prompt.txt`）与自动游玩（`system_prompt_autoplay.txt`）两版，改一侧就要同步另一侧。
