# 开发文档索引

这里放的是**给开发者和接手人看**的文档；面向玩家的说明在仓库根的 [README.md](../README.md) 与 [RELEASE_NOTES.md](../RELEASE_NOTES.md)。

## 怎么读（新人从这三份开始）

| 顺序 | 文档 | 用途 |
| --- | --- | --- |
| 1 | [README.md](../README.md) | 这东西做什么、怎么装、命令与变量全表、常见问题 |
| 2 | [项目总结.md](../项目总结.md) | 架构总览、模块划分、协议与数据结构、踩坑清单（交接必读） |
| 3 | [v0.5.0-开发计划.md](v0.5.0-开发计划.md) | 当前版本的功能清单与完成状态 |

## 全部文档

| 文档 | 内容 |
| --- | --- |
| [历史变更记录.md](历史变更记录.md) | 逐轮完整变更记录：用户原话 → 现象 → 根因 → 修法 → 教训 → 验证点。**查「某个怪毛病以前修过没」先搜这里** |
| [渲染与绘制踩坑.md](渲染与绘制踩坑.md) | Source 引擎 VGUI 自绘的坑：字体度量、坐标系、闪烁、输入焦点、绘制顺序 |
| [对话历史与上下文.md](对话历史与上下文.md) | 会话历史的文件格式、按模型/模式分流、上下文注入与压缩策略 |
| [v0.5.0-开发计划.md](v0.5.0-开发计划.md) | v0.5.0 的功能清单、完成状态与遗留项 |
| [发布-v0.5.0-beta.md](发布-v0.5.0-beta.md) | 这一版的发布操作单：推送命令、Release 正文（可直接复制）、自检清单 |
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

- **代码改动必须同时更新** [历史变更记录.md](历史变更记录.md)（记这一轮）与 [项目总结.md](../项目总结.md)（更新轮次索引与相关章节），否则下一个人（或下一个 AI）会重复踩坑；
- `.cpp` / `.hpp` / `.ps1` 一律 **UTF-8 with BOM**；`.md` 一律 **UTF-8 无 BOM**；
- `p2ds/src/P2dsPromptData.hpp`、`p2ds/src/P2dsLevelData.hpp`、`p2ds/src/P2dsIconData.hpp` 是**生成物**，改源文件后用 `p2ds/gen_prompt.ps1` / `p2ds/gen_levels.ps1` 重新生成，不要手改；
- 提示词分普通模式（`system_prompt.txt`）与自动游玩（`system_prompt_autoplay.txt`）两版，改一侧就要同步另一侧。
