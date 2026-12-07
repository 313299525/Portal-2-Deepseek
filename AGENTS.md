# AGENTS.md — 指针(正文不在本仓库)

本仓库(p2ds 插件源码)只保留代码与玩家向 [README.md](README.md)。
**开发须知、交接文档、变更历史全部在仓库外的私有目录**:

    D:\project\c++\Portal-2-Deepseek-private\

新会话 / 新接手人按这个顺序读(都在私有目录里):

1. `AGENTS.md` —— 开工须知(优先级、高危区、失忆协议、编辑硬约束)
2. `docs\待办与搁置.md` §0 当前状态 → §2 等实测
3. `项目总结.md` 顶部铁律 + 最近几轮 + §8 教训
4. `docs\工作流程.md` —— 取证 / 编辑纪律 / 文档模板 / 交接清单

路径约定: 私有文档里的 `p2ds\...`、`gen_prompt.ps1`、`README.md` 相对**仓库根**; `docs\...`、`项目总结.md` 相对**私有目录**。

游戏侧提示词(`p2ds\assets\prompt\system_prompt*.txt`、`ref\*.txt`、生成的 `p2ds\src\P2dsPromptData.hpp`)是游戏资产, **留在仓库、不要移动或删除**。
