# p2ds v0.3.0-beta 发布说明

> 《传送门 2》(Portal 2) 游戏内 AI 助手插件 —— 由 DeepSeek 大模型驱动
> 版本: **v0.3.0-beta** ｜ 日期: 2026-08-24 ｜ 开发者: 我是个昵称-hello(WoShiNiCheng-hello)

## 安装

1. 把 `p2ds.dll` 复制到游戏根目录:
   `D:\SteamLibrary\steamapps\common\Portal 2\`
2. 启动游戏, 控制台执行: `plugin_load p2ds`
3. 右下角圆形按钮 → Settings → 填入 DeepSeek API Key → Save → Test
4. 卸载: `plugin_print` 查编号 → `plugin_unload <编号>`

**环境**: Windows + Portal 2(仅 32 位), 静态 CRT 无需额外运行库; 需要 DeepSeek API Key(platform.deepseek.com)。

## 本版新功能(相对 v0.2.0-beta)

- **截图命令** `p2ds_screenshot [名字]`: 无名字默认时间戳命名(YYYYMMDD_HHMMSS), 同秒/重名自动 `_1/_2`, 引擎 jpeg 异步写出后自动移动到 `p2ds_content\screenshots\`
- **识图模式**: 设置页 Model 栏选 **Vision**(模型 `deepseek-v4-flash-vision-exp`), 会话历史独立存 `conv_vision_*.txt`(切换模型即切换历史, 互不混写)
- **`<<SEE:文件名>>` 看图工具**: 模型把截图交给视觉模型识别, 描述回传对话(支持 .jpg/.jpeg/.png, 无扩展名自动补 .jpg)
- **Snap「截图并发送」**(仅看图模式): 输入框右侧按钮或 `p2ds_snap` 命令 —— 一键时间戳截图 + 系统标记提示词自动发送; 截图前自动**关控制台/取消暂停、隐藏插件 UI, 0.2 秒后截取干净画面**
- **输入框光标修复**: Unicode 编辑框 + 镜像同款度量点击定位(点哪插哪, 光标不再恒在末尾/不再偏左)
- **系统提示词强化**: 回复正文禁止推理过程; 截图与 SEE 必须分两轮; 重名截图实际文件名回传; 换图必读关卡描述; `[系统截图: 文件名]` 标记说明

## 主要修复

- 截图执行通道改用 `ExecuteClientCmd`(虚表 104), 绕过 FCVAR_CLIENTCMD_CAN_EXECUTE 对 jpeg 的拦截
- 识图挂起期间输入框**全程锁定**(ChatBusy = 思考中/识图挂起/Snap 延迟发送), 杜绝"解锁空隙"打断工具循环
- 重名截图(\_1/_2)实际文件名自动回传给 AI, 不会读错旧图
- Clear 按钮画在聊天文本之后, 不再被文字盖住
- 编译侧修复: 双 BOM(C2014/C1010)、前向声明作用域(LNK2001)、声明顺序(C2065)

## 已知问题与注意

- 视觉模型为 **Exp 版**: 图片大小上限/效果/延迟待实测; 当前原图未缩放直接 base64, **>8MB 会拒绝**
- **TGA 截图不支持识图**(视觉模型吃不了), 请用 jpeg 截图
- 截图前取消暂停依赖 `gameui_hide`/`unpause`, 若个别版本无效, 截图可能仍带暂停菜单(备选方案待落地)
- 独占全屏下输入法候选窗可见性由输入法自身决定; 鼠标拖选文本暂不可用
- 升级后若 AI 不认识 `<<SEE:>>`, 请在设置页点 **Update Prompts**(或删除 `p2ds_content\system_prompt.txt`)刷新运行时提示词

## 命令速查

| 命令/变量 | 类型 | 说明 |
| --- | --- | --- |
| `p2ds_screenshot [名字]` | 命令 | 截图(时间戳命名/防重名/自动移动) |
| `p2ds_snap` | 命令 | 看图模式: 截图并自动发送 |
| `p2ds_ui_status` | 命令 | 全套诊断 |
| `p2ds_openui` | 命令 | 切换弹窗 |
| `p2ds_chat_clear` | 命令 | 清空对话上下文 |
| `p2ds_history` | 命令 | 打印对话记忆 |
| `p2ds_model` | 变量 | flash/1、pro/2、vision/3 |
| `p2ds_key` | 变量 | API Key(受保护) |
| `p2ds_thinking` | 变量 | 深度思考 0/1 |
| `p2ds_search` | 变量 | 联网搜索 0/1 |

## 发布文件

- `p2ds.dll`(约 328 KB, Release|Win32)
- SHA256: `93eba82bf4b35cc9524ebb5e694dbd07cf15608d4164fbd50ba674a8beda2396`
  (重新构建后请以 `certutil -hashfile p2ds.dll SHA256` 结果为准)

## 相关链接

- 仓库: https://github.com/313299525/Portal-2-Deepseek
- 使用说明: README.md ｜ 开发文档: 项目总结.md
