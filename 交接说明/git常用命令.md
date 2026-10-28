# Git 常用命令速查（FBOX 项目）

> 适用环境：Windows + PowerShell。本机 git 未加入 PATH，若提示"找不到 git"，先执行：
>
> ```powershell
> $env:PATH="F:\Git\Git\cmd;"+$env:PATH
> ```
>
> 下列命令都在仓库根目录执行，也可以在任何目录用 `git -C "d:\Desktop\项目\FBOX" <命令>` 代替。

## 0. 本仓库固定信息

| 项 | 值 |
|---|---|
| 仓库根 | `d:\Desktop\项目\FBOX` |
| 远程 | `origin` → `https://github.com/NuoAug/FBOX.git` |
| 分支 | `main`（唯一分支，与远程同名） |
| 署名 | 本仓库内为 `NuoxAug0814 / DJH080140@outlook.com` |

## 1. 日常三件套（改完就做）

```powershell
git status                     # 看有哪些改动（红=未暂存，绿=已暂存）
git add -A                     # 全部暂存
git commit -m "v39 说明文字"    # 提交
git push                       # 推到 GitHub
```

一条龙（确认没有多余文件时才用）：

```powershell
git add -A; git commit -m "说明"; git push
```

## 2. 看历史与改动

```powershell
git log --oneline -n 10              # 最近 10 次提交（一行一条）
git log --oneline --graph --all      # 带分支线的图形化历史
git show <提交号>                    # 某次提交改了什么
git show <提交号> --stat             # 只看那次改了哪些文件、增删行数
git diff                             # 未暂存的改动
git diff --cached                    # 已暂存待提交的改动
git diff <旧提交> <新提交>           # 两次提交之间的差异
git log --oneline -- <路径>          # 某个文件/目录的提交历史
```

提交号可只写前 7 位（如 `3049ca8`）；`HEAD` 表示当前提交，`HEAD~1` 表示上一个。

## 3. 撤销与回退

### 3.1 丢弃未提交的改动（回到上次提交的样子）

```powershell
git restore .                                    # 全部
git restore "FBOX_程序/FBOX-FZSZ/FZSZ-38/FZSZ-38.ino"   # 单个文件
git restore --staged .                           # 只取消暂存，改动仍保留
```

> 危险：`git restore .` 会**永久丢弃**未提交的修改，先确认没有要留的东西。

### 3.2 撤销最后一次提交（内容保留在工作区）

```powershell
git reset --soft HEAD~1        # 撤回提交，改动留在暂存区
git reset HEAD~1               # 撤回提交，改动留在工作区（未暂存）
```

### 3.3 已推送过的提交，用 revert（安全）

```powershell
git revert <提交号>            # 生成一次"反向提交"抵消它
git push
```

> **已推送后不要用 `git reset --hard` 改历史**，否则远程会拒绝，只能强推，风险大。

### 3.4 把某个文件/目录恢复到旧版本（不影响其他文件）

```powershell
git restore --source=<提交号> -- "路径"
git restore --source=HEAD~1 -- "FBOX_程序/FBOX-FZSZ/FBOX-FZSZ.ino"
```

### 3.5 临时查看旧版本

```powershell
git switch --detach <提交号>   # 站到那个版本（只读心态）
git switch main                # 看完回到主线
```

### 3.6 误操作后的保命命令

```powershell
git reflog                     # 最近所有 HEAD 变化（含被 reset 掉的提交）
git reset --hard <reflog 里的提交号>   # 回到那个状态
```

## 4. 远程相关

```powershell
git remote -v                  # 看远程地址
git fetch                      # 只抓取远程信息，不合并
git pull                       # 抓取并合并到本地（多设备协作时用）
git push                       # 推送本地提交
git rev-list --left-right --count origin/main...HEAD   # 领先/落后几个提交
```

## 5. 忽略规则（.gitignore）

```powershell
git check-ignore -v "路径"     # 查这个文件为什么被忽略（显示命中的规则和行号）
git rm -r --cached "路径"      # 停止跟踪但保留磁盘文件（改忽略规则后用）
```

## 6. 分支（当前用不到，了解即可）

```powershell
git branch                     # 本地分支列表
git switch -c dev              # 新建并切到 dev 分支
git switch main                # 切回 main
git merge dev                  # 把 dev 合并进当前分支
git branch -d dev              # 删除已合并的分支
```

## 7. 常见报错对照

| 报错 | 原因 | 处理 |
|---|---|---|
| `not a git repository` | 不在仓库目录里 | `cd "d:\Desktop\项目\FBOX"` 或用 `git -C` 指定路径 |
| `Please tell me who you are` | 没设署名 | 已在仓库内设好；新仓库需 `git config user.name/user.email` |
| `failed to push ... rejected (fetch first)` | 远程有新提交 | 先 `git pull`（有冲突按提示解决）再 `git push` |
| `Updates were rejected ... non-fast-forward` | 同上 | 同上，不要用 `--force` |
| `error: pathspec ... did not match` | 路径写错（旧版路径可能含旧目录名） | 用 `git log --oneline -- <路径>` 核对，历史路径以提交时为准 |
| `LF will be replaced by CRLF` | 换行符提示，非错误 | 忽略 |

## 8. GitHub Desktop 对应操作

| 命令 | GitHub Desktop |
|---|---|
| `git status` | Changes 页（自动显示） |
| `git add -A` + `git commit` | 写说明 → 点 `Commit to main` |
| `git push` | 顶部 `Push origin` |
| `git pull` | 顶部 `Pull origin` |
| `git log` | History 页 |
| `git show <提交号>` | History 里点某条提交 |
| `git restore .` | Changes 页右键 → `Discard changes` |
| `git reset --soft HEAD~1` | History 右键最新提交 → `Undo commit` |
| `git revert <提交号>` | History 右键该提交 → `Revert commit` |
| `git switch --detach` | **无**，只能用命令行或 VS Code 的 Git Graph |

## 9. 本项目的提交说明约定

```
v39 CO2 排版：数字与 ppm 分开放        # 版本号 + 做了什么
clock v40 番茄钟圆盘半径 92            # 前缀区分项目：clock / lot / test / doc
```

一致性比格式本身重要：看到说明就知道改了什么、属于哪块。

## 10. 冷备份（可选）

```powershell
git bundle create fbox-2026-10-28.bundle --all
```

生成单个文件，可拷到 U 盘/网盘；还原时 `git clone fbox-2026-10-28.bundle FBOX`。
