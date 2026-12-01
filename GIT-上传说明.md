# Git 上传说明（开发目录 → GitHub 仓库）

本文档写给**项目作者本人**：每次改完插件，如何把 `D:\project\c++\Portal-2-Deepseek` 里的开发内容上传到 GitHub 仓库 `https://github.com/313299525/Portal-2-Deepseek`。

> ⛔ **发布闸门(2026-11-14 用户明确要求)**: 只有用户主动说「发布」时, 才允许打 tag / 建 GitHub Release / 上传附件 / `git push`。平时改代码、改文档、编译测试都照常, 但**不要主动推送或发布任何东西**, 也不要催。
>
> 一句话流程：**开发目录改代码 → 同步到仓库目录 → 提交 → 推送**。
> 两个目录是分开的：开发目录用来写代码/编译/测试；仓库目录 `D:\git\Portal-2-Deepseek` 只用来和 GitHub 同步，不直接在里面改代码。

---

## 0. 先确认环境（只做一次）

### 0.1 确认已安装 Git

在 PowerShell 里运行：

```powershell
git --version
```

能看到版本号（如 `git version 2.45.0`）即可。没有的话去 <https://git-scm.com/download/win> 下载安装，一路默认即可。

### 0.2 配置用户名和邮箱（只做一次，很重要）

> 当前 `D:\git\Portal-2-Deepseek` 仓库里已经配置过（`user.name = WoShiNiCheng-hello`、`user.email = 313299525@users.noreply.github.com`），**只要还在这个目录提交就不用重复配置**。只有报 “Please tell me who you are” 时才需要：

```powershell
git config --global user.name "313299525"
git config --global user.email "你的GitHub邮箱@example.com"
```

> 用 GitHub 账号的邮箱（在 GitHub → Settings → Emails 里能看到）。用户名随意，建议和 GitHub 一致。

### 0.3 确认仓库目录存在且已连接远程

```powershell
cd D:\git\Portal-2-Deepseek
git remote -v
```

应该输出两行（fetch 和 push），地址以 `https://github.com/313299525/Portal-2-Deepseek` 结尾（本机用了加速代理 `gh-proxy.com`，可能显示为 `https://gh-proxy.com/https://github.com/...`，属于正常）。

如果目录不存在：重新克隆一次（见文末“常见问题→仓库目录丢了”）。

---

## 1. 同步文件：开发目录 → 仓库目录

每次改完代码后，在 **PowerShell** 里执行下面这一条（**整条复制运行**）：

```powershell
robocopy "D:\project\c++\Portal-2-Deepseek" "D:\git\Portal-2-Deepseek" /MIR /XD .git backups .vs obj bin lib /XF *.user *.log *.tmp /NFL /NDL /NJH /NJS
```

说明：

- `/MIR`：让仓库目录和开发目录的内容**完全一致**（开发目录删掉的文件仓库目录也会删——所以**永远不要在仓库目录里单独改东西**）；
- `/XD .git backups .vs obj bin lib`：不复制这些目录（`.git` 是仓库本身、`backups` 是本地备份、`obj/bin/lib` 是编译产物/第三方库，都不上传）；
- `docs/deepseek-api/zh-cn/`、`docs/deepseek-api/en/`、`_sitemap.xml`：DeepSeek 官方文档的**本地镜像**（约 560KB，且是他家版权内容）虽然会被 robocopy 同步过去，但 `.gitignore` 里已经排除，**永远不会被提交**；仓库里只保留我们自己写的 `docs/deepseek-api/README.md` 与抓取脚本 `fetch-docs.ps1`，要完整镜像就在本地跑 `fetch-docs.ps1` 重新抓；
- 运行后如果显示 “已复制/已移动” 若干文件，说明同步成功；显示 0 个也正常（表示没有变化）。

> 坑：`/MIR` 会**删除**仓库目录里多出来的文件。如果你之前在仓库目录里放过别的东西，先挪走再运行。

---

## 2. 查看改了什么（提交前必看）

```powershell
cd D:\git\Portal-2-Deepseek
git status
```

输出里：

- `modified: xxx` = 改过的文件
- `new file: xxx` = 新增文件
- `deleted: xxx` = 被删的文件

先扫一眼有没有**不该上传的东西**（比如误加入的 `.dll`、日志、备份目录）。有的话不要提交，检查是不是同步命令漏了排除项。

---

## 3. 提交（保存到本地仓库）

```powershell
cd D:\git\Portal-2-Deepseek
git add -A
git commit -m "说明这次改了什么，例如: 提示词重构 + 自动游玩转向修复"
```

- `git add -A` 把全部改动加入暂存区（包括新文件、删除）；
- `-m` 后面是提交说明，**中文可以**（仓库里已经有中文提交记录）；
- 提交成功会显示类似 `[main 1234567] xxx`。

> 建议提交前跑一下 `git diff --stat` 看一眼改了哪些文件、多少行，防止误提交。

---

## 4. 推送到 GitHub（关键一步）

```powershell
cd D:\git\Portal-2-Deepseek
git push
```

- 第一次推送如果提示需要认证：输入 GitHub 的**用户名** + **Personal Access Token**（不是密码！）。Token 在 GitHub → Settings → Developer settings → Personal access tokens 生成，勾选 `repo` 权限。输入 Token 时屏幕上不显示是正常的，输完按回车；
- 成功会显示 `main -> main`；
- 失败常见原因见文末“常见问题”。

---

## 5. 一次完整操作（复制粘贴版）

```powershell
# 1. 同步文件
robocopy "D:\project\c++\Portal-2-Deepseek" "D:\git\Portal-2-Deepseek" /MIR /XD .git backups .vs obj bin lib /XF *.user *.log *.tmp /NFL /NDL /NJH /NJS

# 2. 进仓库目录，看看改了什么
cd D:\git\Portal-2-Deepseek
git status

# 3. 提交
git add -A
git commit -m "本次改动说明"

# 4. 推送
git push
```

---

## 6. 版本发布（想发正式版时）

如果这次是**大版本**（比如从 v0.4.0-beta 升到 v0.5.0-beta），额外做：

1. 改版本号：照 `版本更新指南.md` 第 2 节 —— 改 `p2ds/src/Version.hpp` **六个字段**（含两个手写字符串 `P2DS_VERSION_STR` / `P2DS_DISPLAY_NAME`）+ 两个提示词 §1 身份行，并在 Version.hpp 版本历史注释里补 **开始编辑时间**；`.vcxproj` 里没有版本字符串（已确认），别去工程文件里找；
2. 更新 `RELEASE_NOTES.md`（写清楚这版新增/修复了什么）和 `README.md` 里的版本段；
3. 更新 `项目总结.md` 头部“最后更新”与版本记录；
4. 按上面 5 步提交推送后，在 GitHub 网页打 tag：

```powershell
git tag v0.5.0-beta
git push origin v0.5.0-beta
```

5. 到 GitHub 仓库 → Releases → “Draft a new release” → 选刚推的 tag → 写说明 → 发布。

> 打 tag 前确认 `git status` 干净（没有未提交改动），tag 会指向最新提交。

---

## 7. 常见问题

### 推送失败：网络超时 / 连不上 GitHub

本机远程用的是 `gh-proxy.com` 加速代理（`git remote -v` 能看到）。如果它失效：

```powershell
cd D:\git\Portal-2-Deepseek
git remote set-url origin https://github.com/313299525/Portal-2-Deepseek.git
```

或换其他镜像：`https://ghfast.top/https://github.com/313299525/Portal-2-Deepseek.git`。

### 推送失败：`fatal: Authentication failed`

Token 过期或没填对。重新生成 Personal Access Token（勾 `repo`），或用凭据管理器：Windows 设置 → 凭据管理器 → Windows 凭据 → 删除 github 相关条目后重新 `git push`（会重新弹认证）。

### 推送失败：`updates were rejected` / `non-fast-forward`

GitHub 上有你没拉取的提交（比如在网页上改过东西）：

```powershell
git pull --rebase
git push
```

### 中文文件名/内容乱码

确认使用了上面给出的 `robocopy` 命令（它按字节复制，不会转码）。若 `项目总结.md` 在 GitHub 网页上显示乱码，检查文件是否为 UTF-8（开发目录里的 `.md` 应保持 UTF-8）。

### 仓库目录丢了 / 想重新克隆

```powershell
cd D:\git
rmdir /s /q Portal-2-Deepseek   # 删除旧目录（先确认没用的东西）
git clone https://gh-proxy.com/https://github.com/313299525/Portal-2-Deepseek.git
```

克隆后重新配置远程（见 0.3），然后从第 1 步开始。

### 想撤销刚才的提交（还没推送）

```powershell
git reset --mixed HEAD~1    # 撤销提交，改动保留在工作区
```

已经推送过的提交不要随意撤销，在 GitHub 上可 revert。

---

## 8. 一句话记住流程

**改代码（开发目录）→ robocopy 同步到仓库目录 → git add -A → git commit -m "说明" → git push**
