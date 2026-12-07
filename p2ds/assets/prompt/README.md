# 提示词目录(p2ds/assets/prompt/)

本目录是 p2ds 的**全部提示词与 AI 参考资料**的唯一来源。编译前由 `gen_prompt.ps1` 打包进 DLL,
运行时不需要这些文件; 玩家看到的副本在游戏目录的 `p2ds_content\` 下。

## 目录结构

| 文件 | 作用 | 运行时去向 | 常驻 token |
| --- | --- | --- | --- |
| `system_prompt.txt` | 主系统提示词(普通对话 / 攻略 / 开发者模式) | `p2ds_content\system_prompt.txt` | 是 |
| `system_prompt_autoplay.txt` | 自动游玩模式系统提示词(<<A:>> 动作协议) | `p2ds_content\system_prompt_autoplay.txt` | 是 |
| `ref/map_list.txt` | 章节顺序 + 全部官方关卡名 + 挑战标记 | `p2ds_content\files\map_list.txt` | 否(按需 <<R:>> 读) |
| `ref/commands.txt` | 控制台指令参考手册(sv_cheats 段 / 非作弊段 / vscript / p2ds 命令与变量) | `p2ds_content\files\commands.txt` | 否(按需 <<R:>> 读) |
| `ref/structures.txt` | Portal 2 实体外观识别常识(方块 / 按钮 / 传送门 / 电梯间等) | `p2ds_content\files\structures.txt` | 否(按需 <<R:>> 读) |

关卡描述(`../level_description/*.txt`, 116 个)不在这里: 它们由 `gen_levels.ps1` 单独打包,
运行时释放到 `p2ds_content\level_description\`, AI 用 `<<RL:地图名.txt>>` 读。

## 为什么要拆

2026-11-17(第八十四轮)重构前: 主提示词 36 KB + autoplay 66 KB **每轮都整段进上下文**, 其中
关卡清单(第 8 节)、指令手册(第 9 节)、结构常识(第 10 节)占了主版约 1/3、autoplay 约 1/2,
而这三块多数回合根本用不到。

拆成 `ref/*.txt` 之后:

- 主版 36,429 B -> 25,522 B; autoplay 66,289 B -> 31,892 B(操作纪律 18 条压缩为 15 条, 重复的关卡清单 / 手册改为指路);
- 缺细节时 AI 自己 `<<R:commands.txt>>` / `<<R:structures.txt>>` / `<<R:map_list.txt>>` 读, **一次只加 6~9 KB**, 不读就完全不加;
- **重要信息仍留在提示词正文**: 切关卡(changelevel / map 的时机与纪律)、sv_cheats 1 与作弊指令清单、
  禁作弊铁律、动作协议、执行流程、显示规则 —— 这些一条都没挪走。

## 硬规则(改文件前先看)

1. **每个 `ref/*.txt` 保持在 16 KB 以内**。理由不是"读不到"了 —— 第百九十一轮起 FileAgent 的读取上限是
   128 KB(`p2ds/src/FileAgent.cpp` 的 `kMaxReadWhole`), 更大的文件按 32 KB 分页也能读完 —— 而是
   **每读一次就占一份上下文**: 一次只加 6~9 KB 最省。超了就切成两个文件, 并在提示词里各指一句路。
2. **正文里的指路句不能删**: 提示词第 8~10 节(autoplay 同)里形如 `<<R:commands.txt>>` 的句子, 是 AI
   找到这些文件的唯一线索, 删了等于文件不存在。
3. **UTF-8 无 BOM、LF 换行**。`gen_prompt.ps1` 逐字节转义, CR 会被丢弃、BOM 会变成正文前三个字节,
   两者都会污染模型输入。
4. 改完必须**重新编译**(提示词内嵌在 DLL 里), 并且在游戏里点一次设置页的 **Update Prompts** —— 运行时
   `p2ds_content\system_prompt.txt` 优先于内嵌版, 不刷新就一直是旧内容。
   (`system_prompt_autoplay.txt` 与 `ref/*.txt` 每次插件加载都会被无条件覆盖, 不用手动刷。)
5. 新增 `ref/` 文件: 文件名任意(`*.txt`), 编译时按文件名排序打包, 无需改 `gen_prompt.ps1` 或工程文件;
   但记得在提示词正文里加一句指路。

## 打包链路

`p2ds/p2ds.vcxproj` 的 PreBuildEvent(Debug / Release 各一条)调用:

~~~
powershell -NoProfile -ExecutionPolicy Bypass -File "$(ProjectDir)gen_prompt.ps1" "$(ProjectDir)assets\prompt\system_prompt.txt" "$(ProjectDir)src\P2dsPromptData.hpp"
~~~

`gen_prompt.ps1` 取同一目录下的 `system_prompt_autoplay.txt` 与 `ref\*.txt`, 生成
`src/P2dsPromptData.hpp`(三个东西: `kP2dsSystemPrompt` / `kP2dsSystemPromptAutoplay` /
`kP2dsRefFiles[] + kP2dsRefFileCount`)。代码侧释放函数是 `p2ds/src/ui/P2dsUi_04_Data.inc` 里的
`ReleaseRefDocs()`(插件启动时、以及设置页 Update Prompts 时各调一次)。
