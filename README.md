# rpp-release-tool

版本：**0.7.0**

reprepro 的**发布前置闸门**：扫描产物目录（默认向下 3 级，可识别按扩展名分目录的发布包；扫描结果按 `Source`/`Version` 自动归类成多个包） → 校验 `.deb` / `.dsc` → 预检目标仓库 → 预览变更树 → 确认 → 真正执行 reprepro → 发布后核对。

TUI 基于 FTXUI，配置用 TOML（默认 `~/.config/rpp-release-tool/config.toml`），界面内置英文源与中文（**en-US / zh-CN**），并通过 `po/*.po` 动态加载其他语言（Weblate 管理，见 [`docs/translating.md`](docs/translating.md)）。

---

## 1. 为什么需要它

踩过的坑固化成规则：

| 规则 | 级别 |
|---|---|
| `.deb` 和 `.dsc` 必须同时在（缺一边只弹窗确认，不硬拦） | 警告 + 确认 |
| `.dsc` 的 `Files:` / `Checksums-Sha256:` 中每个文件存在，size / md5 / sha256 对得上 | 阻塞 |
| `.dsc` 的 `Priority:` 可省略（原生源码包常见，reprepro 可正常处理） | 提示 |
| `.deb` 的 control 也必须有 `Priority:`（实测 reprepro 会 `No priority given, skipping`） | 阻塞 |
| 例外：该包在仓库 `conf/overrides` 里有 Priority 覆盖，reprepro 会自己补上 | 放行（注明来源） |
| `conf/overrides` 的格式是 `<包名> <优先级> [区块]`，写坏的行只警告、不阻塞 | 提示 |
| 一个目录里有多个源码包：逐个按 `Source`/`Version` 归类，各自与自己的 `.deb` 配对校验 | 允许 |
| 同一 `Source` + `Version` 出现两份 `.dsc`（reprepro 只能收一份） | 阻塞 |
| `.dsc` 的 `Version` 与所有 `.deb` 的 `Version` 一致；`Source` 名一致；`Binary:` 列表覆盖所有 deb | 阻塞 |
| `.deb` 覆盖的架构 = 目标架构集合（`all` 单独处理） | 按 policy |
| `.orig.tar.*` 的 `.asc` 签名 | 可选，不强制 |
| 每个 `.deb` 有同架构 `.buildinfo` | 按 policy（默认仅提示） |
| `.changes` 的 `Distribution` 与目标 Codename 一致（`unstable` / `experimental` 允许用 suite 名） | 按 policy（默认警告，可继续） |
| 目录里没被 `.dsc` 引用的真实源码文件（`.orig.tar*`/`.debian.tar*`/原生源码 tar） | 警告（二进制运行包 tar.gz 不算） |

预检还会检查（就是"发布前就知道会不会炸"）：

- codename / component 是否存在于 `conf/distributions`
- 目标 codename 的 `Architectures:` 是否包含 `source`（否则 `.dsc` 会被静默跳过）
- 每个 deb 的架构是否被 `Architectures:` 允许
- `SignWith` 的私钥在当前用户 `GNUPGHOME` 是否可用
- `<base>/{db,pool,dists}` 可写性、`db/lock` 占用、剩余空间
- `conf/options` 的 `basedir` 是否与配置一致
- `.dsc` 的 `Distribution:` 是否与目标 codename 一致

---

## 2. 构建

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

依赖：

- CMake ≥ 3.16、GCC 13+（用到 `std::format`）
- FTXUI：优先系统包（Debian trixie 的 `libftxui-dev`），找不到则 FetchContent `v6.1.9`
- toml++：优先 `find_package(tomlplusplus)`，否则 FetchContent `v3.4.0`
- 打 deb/源码包还需要：`dpkg-dev`、`debhelper`、`fakeroot`、`file`、`xz-utils`

运行时需要：`dpkg-deb`、`md5sum`、`sha256sum`、`gpg`、`reprepro`。

### 打包与发布

发布包用标准的 `dpkg-buildpackage`（debhelper）构建，因此会同时产生 `.buildinfo` 和源码包：

```bash
# 当前架构：.deb + .buildinfo + 原始二进制；--source 同时生成 .dsc 和源码 tar
bash scripts/make-release.sh --source build-out

# 把 deb + dsc + 源码 tar + buildinfo 汇总成一个未压缩 tar（供 reprepro 导入）
# 注意输入和输出用不同目录，脚本会重建输出目录
bash scripts/make-repo-tar.sh build-out dist
```

输出：

- `rpp-release-tool_0.7.0_<arch>.deb`：服务端，安装 `/usr/bin/rpp-release-tool`、文档与示例配置（`/usr/share/doc/rpp-release-tool/`，示例配置为 `examples/config.toml`），以及 bash/zsh/fish 自动补全（`/usr/share/bash-completion/completions/rpp-release-tool`、`/usr/share/zsh/vendor-completions/_rpp-release-tool`、`/usr/share/fish/vendor_completions.d/rpp-release-tool.fish`）；安装/升级时自动检测已运行的 systemd 部署：活动 socket 存在时只重启 socket，否则活动 service 存在时重启 service，均未部署则跳过。
- `rpp-client_0.7.0_<arch>.deb`：客户端，安装 `/usr/bin/rpp-client`、文档与示例配置（`/usr/share/doc/rpp-client/`，示例配置为 `examples/client.toml`），以及 bash/zsh/fish 自动补全（`/usr/share/bash-completion/completions/rpp-client`、`/usr/share/zsh/vendor-completions/_rpp-client`、`/usr/share/fish/vendor_completions.d/rpp-client.fish`）；可按需单独安装，不会强制安装服务端。
- `rpp-release-tool-0.7.0-linux-<arch>`、`rpp-client-0.7.0-linux-<arch>`：原始二进制（dh_strip 已 strip）。
- `rpp-release-tool_0.7.0_all.tar.gz`：**推荐下载**，包含下面 repo tar 的全部内容 + `SHA256SUMS`，一个包同时用于安装和 reprepro 导入。
- `rpp-release-tool-0.7.0-repo.tar`：**不压缩**，包含：
  - 全部架构的 `.deb`
  - `rpp-release-tool_0.7.0.dsc` + 源码 `rpp-release-tool_0.7.0.tar.xz`
  - 每个架构的 `.buildinfo`
  
  解包后直接指向该目录，本工具会看到完整源码 + 两个二进制 + buildinfo，不再有 “only .deb / missing .buildinfo” 警告。
- `sha256sums.txt`：release 目录内文件的校验和。

CI（`.github/workflows/ci.yml`）用 matrix 在 Debian trixie 里构建两种架构：

| 目标 | 平台 |
|---|---|
| amd64 | `linux/amd64` |
| arm64 | `linux/arm64`（QEMU） |

每个架构用 `dpkg-buildpackage -b` 产出 `.deb` + `.buildinfo` + 原始二进制；amd64 额外用 `dpkg-buildpackage -S` 产出源码包。最后的 `assemble` job 汇总成 `rpp-release-tool-0.7.0-repo.tar`、`rpp-release-tool_0.7.0_all.tar.gz` 和校验和。推送 `v*` 标签时自动创建 GitHub Release，附件为：amd64/arm64 的服务端与客户端 `.deb`（共 4 个）、`rpp-release-tool` 与 `rpp-client` 的原始二进制、repo tar、all tar、校验和文件。

---

## 3. 配置

路径：`${XDG_CONFIG_HOME:-~/.config}/rpp-release-tool/config.toml`
（可用 `--config` 或 `RPP_RELEASE_CONFIG` 覆盖读取路径；首次运行会弹表单创建）

最小配置只需要仓库根目录，其余结构直接从 reprepro 的 `conf/distributions` 读取：

```toml
version = 1

[paths]
artifacts = "/srv/incoming"          # 待发布产物目录
scan_depth = 3                       # 子目录扫描深度：1 只看顶层，0 不限

[policy]
require_both   = true                # 缺 deb/dsc 时弹窗确认
missing_arch   = "warn"              # error | warn | ignore（warn = 发布前弹窗确认）
buildinfo      = "warn"
sha256         = "error"
distribution   = "warn"              # .changes Distribution 与目标不一致时
allow_replace  = false               # 允许同版本覆盖（remove + include）

[ui]
detail         = "normal"            # summary | normal | full
unchanged_fold = 15                  # 未变更折叠阈值；-1 不折叠；0 不显示
language       = "auto"              # auto | zh-CN | en-US | 任一已安装的 PO 语言

[web]                                # 仅 --web 使用；可整段省略
upload_dir     = "~/.local/share/rpp-release-tool/uploads"
listen         = "127.0.0.1:8787"    # 也可写 unix:/run/rpp-release-tool/web.sock
max_upload_mb  = 2048                # 单次上传总大小
max_extract_mb = 8192                # 单个上传解包后的总大小
max_files      = 100000              # 解包后的文件数上限
nested_depth   = 1                   # 嵌套归档最多再展开几层（0 不展开）
retention_days = 7                   # 上传目录保留天数（0 不按时间清理）
max_total_mb   = 20480               # 上传目录总大小上限（0 不限制）

[[repo]]
base = "/srv/reprepro"
# 下面都可以省略：
# name          = "spark"                              # 默认用 base 的目录名
# conf          = "/srv/reprepro/conf/distributions"   # 默认 base/conf/distributions
# codename      = "trixie"                             # 默认用第一个 Codename
# component     = "main"                               # 默认用第一个 Components
# architectures = ["amd64", "arm64", "source"]         # 默认读该 Codename 的 Architectures
# incoming      = "/srv/reprepro/incoming"
```

### 从外部源只同步指定包（可选）

有时只需从 Debian/Ubuntu 等外部源取回少数几个包，而不是镜像整个归档。配置一个或多个 `[[sync]]` 任务即可，Web 界面和 TUI 都会列出它们：

```toml
[[sync]]
name        = "sid-extra"                          # 任务名，Web/TUI 用它标识任务
uri         = "http://mirrors6.tuna.tsinghua.edu.cn/debian"
suite       = "sid"
components  = ["main"]                             # 默认 main
architectures = ["amd64", "arm64"]                 # 省略时读目标仓库的 Architectures
packages    = ["hello", "newpkg=1.2-3"]            # 每项一个包；可用 name=version 固定版本
include_source = true                              # 同时取回源码包（默认 true）
# keyring   = "/etc/apt/keyrings/debian.gpg"        # 可选：signed-by
# trusted   = false                                # true 时显式使用 [trusted=yes]
target_repo      = "spark"                         # 可选：固定发布目标
target_codename  = "trixie"
target_component = "main"
```

同步使用独立的临时 apt 配置（自己的 `sources.list`、lists 和 cache），**不会读写系统 apt 状态**，也不会同步整个源。下载只针对目标仓库接受的二进制架构，以及 `include_source` 为真时的源码包；结果写入一个新的上传目录，随后走和手动上传完全相同的扫描、检查、预览、发布流程。

- 命令行：`rpp-release-tool --sync sid-extra [--sync-dir /path/to/out]`
- Web：导航栏「同步」→ 选择任务 → 「开始同步」；任务列表也可直接在页面里编辑。
- TUI：主页「同步外部源」→ 选择任务 → 回车。
- 未配置 `keyring` 且 `trusted = false` 时不加任何信任属性，仍按 apt 的正常签名规则校验；`uri`/`suite`/包名不得包含空白或前导 `-`。

策略默认值偏向“只提醒，不硬拦”：

- `require_both = true`（默认）：只有 `.deb` 或只有 `.dsc` 时，确认页弹出提醒，需要 `y`/回车确认。
- `missing_arch = "warn"`（默认）：目标架构不齐时确认页弹出提醒，需要确认；设为 `"error"` 才直接阻塞。
- `buildinfo = "warn"`（默认）：缺同架构 `.buildinfo` 只在报告里提示，不阻塞、不弹窗。
- `"ignore"` 完全忽略；`"error"` 直接阻塞。
- `distribution = "warn"`（默认）：`.changes` 的 `Distribution` 与目标 Codename 不一致时提示，仍可继续发布（继续时给 reprepro 加 `--ignore=wrongdistribution`）；`"error"` 直接阻塞，`"ignore"` 不提示。
- `sha256 = "error"` 保持阻塞，因为校验和不匹配是真实的包损坏/污染。
- `allow_replace = false` 保持阻塞/需显式开启，因为覆盖是破坏性操作。

例如 `conf/distributions` 里有：

```
Codename: bookworm
Architectures: amd64 arm64 armhf source
Components: main
SignWith: 3238B26E255818B9

Codename: trixie
Architectures: amd64 arm64 armhf source
Components: main test
SignWith: 3238B26E255818B9
```

TUI 会自动展示并让你选择：

```
spark  /srv/reprepro
  bookworm
    main
  trixie
    main
    test
```

- 一个 reprepro base 只写一个 `[[repo]]`；不要为每个 codename/component 重复写。
- `name`、`conf`、`codename`、`component`、`architectures` 都是可选的；`conf` 读不到时保存配置会直接报错。
- 每个 codename 的架构、组件、SignWith 都以 `conf/distributions` 为准。
- `[ui].detail`：`summary` 只到包节点、`normal` 显示文件、`full` 额外显示 `[index]` 行。
- `[web].upload_dir` 默认是 `${XDG_DATA_HOME:-~/.local/share}/rpp-release-tool/uploads`，可用环境变量 `RPP_RELEASE_UPLOAD` 覆盖；这是浏览器唯一可写的目录，仓库目录只读浏览/下载。
- `[web]` 的所有限制都可以调大或设为 0 关闭，不写死。

---

## 4. 使用

### TUI

```bash
rpp-release-tool /tmp/pub/ccid
```

启动后是**主页菜单**：

```
主页
配置: /real/config.toml
产物目录: /real/pub
▸ 上传 / 更新包
    选择目标仓库和本地包，预览变更后发布
  管理已发布包
    删除包、重新导出索引、清理未引用文件
  设置
    仓库、路径、发布策略、界面
```

- `↑/↓` 选择，`enter` 进入，也可以直接按 `1`~`3`。
- “设置”打开统一设置页，默认在仓库标签；用 `tab` 切到路径、策略、界面。
- 选“上传/更新包”后：仓库树里只有一个仓库、一个 distribution、至多一个 component（即没有可选项）时直接进入本地包集页；否则仍先进目标仓库树选 codename/component。之后是 选择本地包集 → 预览（检查 + 变更树 + 确认同屏）→ 执行。
- 选“管理已发布包”后进入同一个仓库树，选 component 后进入**仓库维护**页。

**统一布局**：每页固定为「标题栏 / 标题与目标（含本页按键提示）/ 可滚动正文 / 状态区 / 底栏」。长列表只滚动正文，仓库目标、按键提示和确认提示不会跟着滚走；底栏只放本页通用的返回、帮助和待处理数量，不重复正文里的按键。

**统一操作约定**（底栏常驻显示当前页最常用的键，不用再反复按 `?`）：

- `Esc`：返回上一级 / 取消，**永远不退出程序**（根页面无操作）。
- `Enter`：进入或激活当前项。预览页第一次按 `Enter` 进入确认态（底部提示），再按 `y`/`Enter` 才真正执行；结果页按 `Enter` 表示“完成”，回到主页。
- `g`：执行当前流程（包集页生成快照并预览，维护页预览并执行删除）。
- `q`：退出程序（仍会弹确认）；`?`：完整快捷键帮助。
- `+` / `-`：标记 / 取消标记（包集页、维护页）；
- 输入状态（设置页文本框、覆盖确认输入 codename、目录筛选）下字母优先作为输入，不触发全局快捷键。

| 键 | 作用 |
|---|---|
| `↑/↓` | 移动 |
| `enter` | 继续（包集页直接预览）/ 展开分组 / 预览页进入确认态 |
| `+` / `-` | 标记 / 取消标记（包集页、维护页） |
| `g` | 预览并继续（包集页）/ 预览并执行（维护页） |
| `y` / `enter` | 预览页进入确认态后执行 reprepro |
| `空格` | 包集页切换勾选（分组上全选/全不选）；预览页折叠/展开节点；设置页切换选项 |
| `u` | 显示/隐藏未变更项 |
| `p` | 复制 reprepro 命令 |
| `r` | 重新扫描 |
| `t` | 换仓库 |
| `s` | 设置页（仓库 / 路径 / 策略 / 界面） |
| `l` | 中英切换 |
| `?` | 快捷键浮层（只列当前页 + 全局） |
| `o` | 重新选择本地包集（预览页） |
| `i` | 预览页显示 / 隐藏全部检查（默认只列问题） |
| `d` | 在包集页切换产物目录 |
| `a` / `i` | 包集页全选 / 反选 |
| `v` | 查看仓库详情（仓库页）/ 包集详情（包集页） |
| `esc` | 返回 / 取消 |
| `q` | 退出（弹窗：是 / 否 / 保存状态缓存并退出） |
| `ctrl+s` | 保存配置（设置页内同样生效，不会退出） |

#### 预览页（检查 + 变更 + 确认）

选定包集后进入一个页面，从上到下是：

1. **结论行**：`检查通过` / `N 条提示` / `N 项阻塞`
2. **问题列表**：默认只显示阻塞和提示，`i` 展开全部通过项
3. **变更树**：`↑/↓` 移动，`空格` 折叠，`u` 显示未变更
4. **确认提示**：`enter` 进入确认态。提示固定在正文下方的状态区，不会被长变更树顶出屏幕；底部显示 `[y] 发布  [esc] 取消`，需要覆盖时在同一页输入 codename

即原来的「报告页 → 差异页 → 确认页」三屏合成一屏，`enter` 固定表示“下一步/确认”。发布完成后结果页按 `Enter`（或 `Esc`）直接回到主页，不会退回已经过期的预览；结果页的 reprepro 输出可以用 `↑/↓` 和 `PgUp/PgDn` 翻看（只显示最后 12 行的窗口，滚到哪都有行号提示），长命令行按终端宽度折行，不会把包路径和结果截在右边界外。

#### 选择本地包（集）

选定目标 component 后进入**选择本地包集**页。列表按“相对仓库的状态”分组，类似 aptitude 的包分组：

```
产物目录: /real/fixtures/arts/complete-2.0
▾ 可更新 (1)
+   ccid 2.0-1  [更新 1.8.4-1 → 2.0-1]  1 个 .dsc / 2 个 .deb  amd64 arm64
▸ 已存在 (1)
待发布: 1 个包集
```

- 状态由本地包与当前 codename/component 的仓库内容比较得出：`可更新`、`新增`、`降级`、`已存在`。版本比较用 dpkg 规则（epoch、`~`、revision）。
- `↑/↓` 移动；`enter` 在分组上展开/折叠，在包集上直接生成快照并进入预览；`空格` 切换勾选（在分组上全选/全不选）；`+` 标记，`-` 取消。
- 默认只预标记 `可更新` 和 `新增`；`已存在` 分组默认折叠，需要时可以展开后手动标记（用于强制重发）。
- 光标默认落在第一个已预选的包集上，所以进入页面后直接 `enter` 就是预览；光标在分组标题上时 `enter` 才是展开/折叠，页首提示会跟着光标说明当前含义。
- 可以同时勾选**多个包集**：快照会把它们摊平到同一个目录，rpp 再为每个产物生成一条 reprepro 命令，一次发布多个独立包。
- `enter` 或 `g` = 生成快照并进入预览；`a` 全选，`i` 全不选，`v` 看包集详情，`d` 换目录，`r` 重新扫描并重新比较，`esc` 返回。
- 底栏会显示 `待发布: N 个包集`。
- `d` 打开目录浏览器：列表第一行是“✓ 使用当前目录”，`enter` 直接选中它（或按 `空格`）；其余行 `enter` 进入目录，`←` 返回上级。目录行会显示其中的 `.deb`/`.dsc`/`.changes` 数量。
- 目录浏览器里直接输入字母即可**按前缀跳转**（大小写不敏感），继续输入会不断收窄；`退格` 删除字符，`esc` 清除筛选（再按一次返回）。筛选状态会显示在顶部，`ctrl+r` 重新读取当前目录。
- 回车后立即把选中的文件**快照**到 `~/.cache/rpp-release-tool/stage/run-<pid>-<stamp>/`：优先用 reflink（写时复制），不支持时普通复制。之后校验、diff、预览页和 reprepro 全部使用快照路径，源目录删改都不影响本次发布；正常退出时自动清理，崩溃/被杀留下的快照会在下次暂存时清理（仅删除 7 天前的）。可用 `RPP_RELEASE_STAGE` 指定别的暂存根目录。
- 目录里有 `.changes` 时只能整体发布（按 `include` 语义），列表会显示为“整个上传（含 .changes）”。
- 预览页按 `o` 可重新进入本页换目录或换包集。

> 没有采用“另开 shell + alias 标记 + 硬链接”的方案：alias 只在交互 shell 生效、状态文件要自己维护；硬链接跨文件系统会失败，也挡不住原地改写/截断；而且真正的危险窗口是“预览后到 reprepro 读取前”，在 shell 退出时才做链接并不能消除它。快照在选中时立刻完成，之后所有步骤都只读快照，窗口为零。

#### 管理已发布包（仓库维护）

主页选“管理已发布包” → 选 component 后进入：

```
仓库维护
目标: real/trixie/main
▾ 源码包 (1)
  ccid 2.1.0-1
▾ 二进制包 (1)
  libccid 2.1.0-1  amd64 arm64
待删除: 0 项
```

| 键 | 作用 |
|---|---|
| `-` | 标记删除（在分组上操作整组） |
| `+` | 取消标记 |
| `enter` | 分组展开/折叠；包条目切换标记 |
| `g` | 预览并执行删除（输入 codename 确认；`x`/`d` 同义） |
| `e` | 重新导出索引并签名（`reprepro export`，确认后执行） |
| `c` | 清理 pool 中未引用的文件（`deleteunreferenced`，输入 codename 确认） |
| `r` | 重新读取仓库状态 |
| `esc` | 返回仓库树 |

- 底栏显示 `待删除: N 项`。
- 删除二进制：`reprepro -C <component> -T deb remove <codename> <pkg> <version>`（按条目中的版本删除该版本，不带 `-A`，会删掉该版本的二进制；也可在 CLI/API/网页里用 `NAME=VERSION` 指定单一版本）。
- 删除源码：`reprepro removesrc <codename> <source> <version>`。注意 **`removesrc` 不能限定 component**，并且会连同该源码构建的二进制一起删掉；界面会显式提示。
- 删除后会自动再执行一次 `reprepro export <codename>`，保证 `dists/`、签名和 db 一致。
- 所有维护动作都会先展示将执行的完整命令；删除/清理必须手动输入 codename 才会执行。执行结果（每条命令的 stdout/stderr）会在只读弹窗里列出。

#### 查看详情

- **仓库页按 `v`**：显示仓库名、根目录、`conf/distributions` 路径、codename、component、架构、Suite、components、SignWith、`dists/<codename>` 与 `InRelease` 是否存在，以及该 component 当前已发布的包（按 `包 版本 (架构)` 列出，最多 80 条）。
- **包集页按 `v`**：显示源码包名、版本、产物目录、类型（完整/仅源码/仅二进制）、架构，以及该包集包含的每个 `.dsc` / `.deb` 文件名、架构和大小。
- 详情弹窗只读，`↑/↓` 滚动，`esc` / `?` / `q` 关闭。

#### 仓库写入边界

本工具**只通过 reprepro 写仓库**：发布用 `includedsc` / `includedeb`（覆盖时先按范围 `remove` 再 include），`.changes` 用 `include`；维护用 `remove` / `removesrc` / `export` / `deleteunreferenced`。它不会直接编辑 `conf/distributions`、`dists/` 或 `pool/`，也不会绕过 reprepro 的索引与签名流程。仓库配置的修改仍在设置页里改本工具的 TOML；reprepro 自身的 `conf/distributions` 请用编辑器维护。

设置页用 `tab`（或 `shift+tab`）切换标签页；第一页全是文本框，所以左右键也可切页，选项字段用空格切换。方向键只移动焦点。`ctrl+a` / `ctrl+d` 增删仓库，`[/]` 切换正在编辑的仓库，`esc` 放弃未保存修改并返回。

退出弹窗支持 `←/→` + `enter`，也可直接按 `y` / `n` / `s` 立即执行（不保存退出 / 继续使用 / 保存状态缓存后退出）。默认停在“否”，避免误按回车退出。

UI 选择状态（仓库、codename、component、标签页、是否显示未变更）单独缓存于 `~/.cache/rpp-release-tool/state.toml`（可用 `RPP_RELEASE_STATE` 覆盖），与配置文件分离，损坏或删除都不影响启动。按 `?` 打开的帮助浮层只显示当前页可用快捷键和全局快捷键；底栏只保留 `[?] 帮助`。

发布前会先展示**变更树**（相对当前仓库的 diff）：

```
trixie/
  main/
    amd64/
      libccid  1.8.5-1  变更 1 / 共 1 项
      + [index] libccid 1.8.5-1 新增
      + libccid_1.8.5-1_amd64.deb  832 B
      … 未更改 23 项   [u] 展开
    source/
      ccid  1.8.5-1  变更 3 / 共 3 项
      + ccid_1.8.5-1.dsc
      + ccid_1.8.5-1.debian.tar.xz
      + ccid_1.8.5.orig.tar.xz
```

- `+` 绿：新增；`*` 黄：覆盖（同名文件校验和不同）
- `-` 预留：当前流程不产生（reprepro 发新版会自动清掉旧版本）

### 浏览器界面（可选）

同一个二进制，加 `--web` 即启动浏览器界面（默认 `http://127.0.0.1:8787`）。构建时如果找不到 `libmicrohttpd` / `libarchive`，程序会自动退化为纯 TUI/命令行；也可以显式 `-DRPP_WEB=OFF`。

```bash
rpp-release-tool --web --config ~/.config/rpp-release-tool/config.toml
rpp-release-tool --web --listen unix:/run/rpp-release-tool/web.sock
rpp-release-tool --print-systemd     # 打印 service + TCP/Unix 两种 socket 样例
rpp-release-tool --print-nginx       # 打印可选的反向代理样例
```

同样的样例也装在 `/usr/share/doc/rpp-release-tool/examples/`（`systemd/` 与 `nginx.conf`）。

服务端 deb 不会自动安装或启用 systemd 单元；按上面的样例部署到 `/etc/systemd/system/` 即可。`apt install`/`dpkg -i` 配置或升级服务端包时，包脚本会检测当前部署：如果存在活动的 socket（`rpp-web.socket`、`rpp-release-tool-web.socket`，或触发运行 `/usr/bin/rpp-release-tool` 的活动 socket），只重启该 socket；否则如果存在活动的 service（`rpp-web.service`、`rpp-release-tool-web.service`，或名称含 `rpp` 且运行该二进制的活动 service），重启该 service；两者都未部署时不做任何操作。无 systemd 的容器/chroot 会自动跳过，不影响安装成功。

能力：

- 上传归档（`tar` / `tar.gz` / `tgz` / `tar.xz` / `tar.zst` / `zip`），每个上传一个独立目录；安全解包（拒绝绝对路径、`..`、符号链接/硬链接、设备文件、稀疏文件、重复条目），可有限层解嵌套归档。
- 也可以直接上传 `.deb` / `.udeb` / `.dsc` / `.changes` / `.buildinfo`，以及 `.orig.tar.*` / `.debian.tar.*` 源码 tarball：这些文件不做解包，原样放进上传目录一起扫描（源码包可一次拖入 `.dsc` + 它的 tarball）。
- 上传后自动解包、扫描 `.deb` / `.dsc` / `.changes`，按 `Source`/`Version` 分组，并结合 `.changes` 的 `Distribution`、目标架构和上次选择**自动推断**发布目标；多个同分候选会标为“需要确认”，不瞎猜。
- 预览：检查项、变更树、将执行的 reprepro 命令、覆盖/警告确认；确认后发布并自动核对。
- 智能修复：只在**上传目录内**整理（重复 `.dsc`，以及没有 `.changes` 时重复的 `(package, version, arch)` `.deb`，移入 `rejected/`），逐项勾选确认；内容不同的 `.deb` 默认不勾选；可从预览页把缺失的 `Priority` 追加进仓库的 `conf/overrides`。
- 从外部 apt 源只下载 `[[sync]]` 任务里列出的包（及其源码），结果作为普通上传进入上面的流程；页面里可编辑包列表并写回 `config.toml`。
- 已发布包管理：浏览仓库目录、下载 pool 文件、删除包 / 重新导出索引 / `deleteunreferenced`。
- 危险操作（覆盖同版本、删除包、`removesrc`、`deleteunreferenced`）都要求在页面里手输 codename；普通发布只需要一次确认。

**没有认证**。默认只监听 `127.0.0.1` 或 Unix socket；如果要暴露到内网/公网，请放在带认证的反向代理后面。服务进程应以仓库和 GPG key 的属主身份运行（systemd 样例里的 `User=` 由部署者修改）。

上传目录清理：服务启动时和每小时按 `retention_days` / `max_total_mb` 清理，正在解包的上传不会被删；`.incoming` 下超过 24 小时的半截上传会被删除。也可以直接用 systemd socket activation（`--print-systemd` 里的 `.socket` 单元），程序会自动接管 `LISTEN_FDS`。

### HTTP API（`/api/v1`）

同一个 `--web` 进程还提供版本化 JSON API，供 `rpp-client` 等 Linux 客户端使用；它与浏览器界面共享上传目录、预览、后台任务和发布逻辑，现有 HTML 路由以及 `/healthz`、`/api/jobs/{id}` 保持兼容。认证沿用部署边界：API 本身没有内置认证，请通过 systemd socket、Unix socket、loopback 或带认证的反向代理暴露。

主要接口（完整字段、示例和错误码见 [`docs/api-v1.md`](docs/api-v1.md)）：

- `GET /api/v1/info`、`GET /api/v1/repos`
- `GET|POST /api/v1/uploads`、`GET /api/v1/uploads/{id}`、`POST /api/v1/uploads/{id}/fixes`
- `POST /api/v1/uploads/{id}/previews`、`GET /api/v1/previews/{id}`、`POST /api/v1/previews/{id}/publish`
- `GET /api/v1/jobs/{id}`
- `GET /api/v1/sync`、`POST /api/v1/sync/{name}/packages`、`POST /api/v1/sync/{name}/run`
- `GET /api/v1/repos/{repo}/{codename}/{component}/packages`
- `POST /api/v1/repos/{repo}/{codename}/{component}/manage`、`POST /api/v1/repos/{repo}/overrides`

调用示例：

```bash
# 上传（不使用浏览器 CSRF）
curl -sS -F 'files=@hello_1.0-1_amd64.deb'   -F 'target_repo=spark' -F 'target_codename=trixie' -F 'target_component=main' \
  http://127.0.0.1:8787/api/v1/uploads

# 用智能默认值生成预览（省略 target 时优先使用上传固定的目标）
curl -sS -H 'Content-Type: application/json' -d '{}' \
  http://127.0.0.1:8787/api/v1/uploads/<upload_id>/previews

# 发布：警告需要 ack，覆盖同版本还需要 typed=codename
curl -sS -H 'Content-Type: application/json' \
  -d '{"ack":true,"typed":"trixie"}' \
  http://127.0.0.1:8787/api/v1/previews/<preview_id>/publish
```

异步操作返回 `202` 和 `job_id`，轮询 `GET /api/v1/jobs/{id}` 即可；错误统一为 `{"error":{"code":"...","message":"..."}}`。

### 命令行客户端（`rpp-client`）

`rpp-client` 是独立的 Linux CLI 客户端（不依赖 FTXUI/浏览器），直接调用上面的 `/api/v1`，支持 loopback TCP、反向代理路径前缀和 Unix socket；认证沿用服务端的部署边界：

```bash
# 连接正在运行的 --web 服务（也可写 unix:/run/rpp-release-tool/web.sock）
rpp-client --server http://127.0.0.1:8787 info
rpp-client repos

# 上传、查看详情、应用智能修复
rpp-client upload --target spark|trixie|main hello_1.0-1_amd64.deb
rpp-client upload-show <upload-id>
rpp-client upload-fix <upload-id> --all

# 预览 / 单步发布（交互终端会提示确认；非交互用 --dry-run 或显式参数）
rpp-client preview <upload-id> --repo spark --codename trixie
rpp-client publish --upload <upload-id> --dry-run
rpp-client publish --upload <upload-id> --ack --typed trixie --yes

# 任务、同步、仓库维护
rpp-client job <job-id> --follow
rpp-client sync list
rpp-client sync packages sid-extra hello world=2.0-1
rpp-client repo override spark hello --yes
rpp-client repo delete spark trixie --confirm trixie hello=1.0-1
```

- 默认交互式且人类可读：直接运行 `rpp-client` 会打开交互菜单；在终端中省略 ID、目标、包或任务名时会显示行内选择列表，可用 `↑/↓` + `Enter`、输入文字实时筛选、空格多选；直接输入编号后回车仍作为 fallback。`repo delete` 等选包操作可直接输入包名（精确/前缀/模糊匹配），无需翻列表。不使用全屏 TUI；`preview`/`publish` 仍会提示确认。
- 脚本模式加 `--non-interactive`（别名 `--script`）：自动使用 JSON 机器可读输出（等价于 `--json`）、绝不读取 stdin 或弹出提示、任何失败立即以非零退出码结束，所有确认必须通过参数给出。
- 警告需 `--ack`、同版本覆盖需输入 codename（或 `--typed <codename>`），最后发布默认还要确认（`--yes` 跳过）；被拒绝的确认不会消费预览。
- `repo clean/delete` 需要输入 codename 或 `--confirm <codename>`；`repo override` 追加 `conf/overrides` 默认需要确认，脚本模式用 `--yes`。
- 发布、同步和维护任务完成/失败时通过 `notify-send` 发 Linux 桌面通知（缺失自动跳过，`--no-notify` 可关闭）。
- 输出语言自动跟随 locale，可用 `--lang <code>|auto` 或 `client.toml` 的 `language` 覆盖；可用语言由运行时发现的 `po/*.po` 决定（见 [`docs/translating.md`](docs/translating.md)，Weblate 新增语言后无需重新编译）；`rpp-client` 的帮助、提示、错误和表格标签会与语言一致。
- 默认配置 `~/.config/rpp-release-tool/client.toml`（`RPP_SERVER`、`--server`、`--config` 可覆盖），`--json` 输出单文档 JSON；默认包提供 bash/zsh/fish 补全。完整命令、配置与退出码见 [`docs/client.md`](docs/client.md)。

### 非交互（CI）

```bash
rpp-release-tool --no-tui --check-only --config cfg.toml /tmp/pub/ccid
rpp-release-tool --no-tui --print-cmd --config cfg.toml /tmp/pub/ccid
rpp-release-tool --no-tui --ack --config cfg.toml /tmp/pub/ccid      # 真发布
rpp-release-tool --no-tui --ack --replace --config cfg.toml /tmp/pub/ccid  # 覆盖同版本
rpp-release-tool --no-tui --check-only --depth 0 --config cfg.toml /tmp/pub  # 不限扫描深度
rpp-release-tool --no-tui --check-only --no-cache --config cfg.toml /tmp/pub  # 忽略元数据缓存
```

扫描时只读 `.deb` 的 control 字段（`dpkg-deb -f`），并按 `路径 + 大小 + mtime` 缓存在
`~/.cache/rpp-release-tool/deb-index.tsv`（`RPP_RELEASE_CACHE` 可改）。包体从不读入内存，
所以切换包集或反复扫描不会重复解析，几十个包也只占几 KB 内存。文件被重新构建（大小或 mtime 变了）时自动重新读取。

- 缺 `.deb`/`.dsc`：`--ack` 确认即可
- 同版本覆盖：`--ack` **不够**，必须显式加 `--replace`（未加时退出码 2，且不会执行任何命令）

退出码：

| 码 | 含义 |
|---|---|
| 0 | 成功 / 无需变更 |
| 1 | 存在阻塞问题 |
| 2 | 需要确认（缺一边 / 覆盖 / 非交互） |
| 3 | 配置错误 |
| 4 | 用法错误 |
| 5 | reprepro 执行失败 |
| 6 | 发布后核对失败 |

### 发布后核对

自动做四件事：

1. 新版本是否出现在 `Packages` / `Sources` 索引
2. `reprepro ls` 视角的包版本
3. `dists/<codename>/InRelease` 是否存在
4. `gpg --verify InRelease`

---

## 5. 变更树的语义

- 数据来源全部本地：`dists/<cod>/<comp>/{binary-<arch>/Packages,source/Sources}` + `pool/` 文件校验和
- 同名文件校验和一致 → 未变更；不同 → `*`；仓库里没有 → `+`
- 首列符号，目录/包节点不带符号
- 每个架构单独成组（`amd64` / `arm64` / `all` / `source`），component 分开
- **未变更的目录自动折叠成一行**；展开的目录里未变更项超过 `unchanged_fold` 就折叠成 `… 未更改 N 项`
- 同一版本已存在且内容一致 → 提示"无变更"，**不执行 reprepro**（避免 `already exists`）
- 覆盖流程：按变更范围精确 `remove`，再 `includedsc` / `includedeb`
  - 源码：`reprepro -C <comp> -T dsc remove <codename> <source>`
  - 二进制：`reprepro -C <comp> -A <arch> -T deb remove <codename> <pkg>`
  - `Architecture: all` 的包会注册到每个具体架构，且 `-A all` 无效，因此退化为按类型整体 remove
  - 只移除真正发生 `*` 变更的包；其他架构（如仓库里的 arm64）不会被误删
- `Architecture: all` 的包放在 `all/` 节点，不重复出现在每个架构下

---

## 6. 测试

```bash
ctest --test-dir build --output-on-failure
```

- `tests/unit_tests.cpp`：dsc 解析（clearsign）、配置往返、diff、折叠阈值、检查规则、i18n、目标推断/状态分类、上传目录修复，以及（启用浏览器界面时）归档安全解包（路径穿越、绝对路径、符号链接、大小限制）
- `tests/integration.sh`：用真实 `dpkg-source` / `dpkg-deb` 造包，跑 `--check-only` 的各种场景（含多源码包目录、重复 `.dsc`、嵌套目录、`.changes`）
- `tests/web_smoke.sh`：启动真实 HTTP 服务，上传 tar.gz、解包扫描、生成预览、浏览/下载仓库，并验证路径穿越被拒绝（缺少 curl/tar/dpkg-deb/python3 时自动跳过）
- `tests/api_smoke.sh`：端到端验证 `/api/v1` 错误信封、上传/预览/确认门控、智能修复、同步配置、overrides 与兼容路由
- `tests/client_smoke.sh`：启动真实服务测试 `rpp-client` 的 TCP/Unix socket 连接、短选项/语言/脚本模式、上传/任务日志、预览/发布确认门控、智能修复、同步、overrides、JSON 输出和退出码
- `tests/completion_smoke.sh`：验证 bash 补全脚本的语法与关键补全项（命令、子命令、选项、`--lang`、`help`）
- `tests/deb_postinst_smoke.sh`：用假 `systemctl` 验证服务端包 postinst 的部署识别（优先重启活动 socket、否则重启活动 service、未部署不操作、失败不阻断升级；无 systemd 环境跳过）
- `tests/make_pkg.sh`：可复用的小包生成器
- `tests/make_fixtures.sh`：生成完整测试矩阵（见下）

翻译维护：修改 `src/i18n.cpp` 的 key→英文源表后运行 `python3 scripts/i18n_extract.py --write-pot` 和 `python3 scripts/i18n_extract.py --check`；PO 文件位于 `po/`，格式与 Weblate 配置见 [`docs/translating.md`](docs/translating.md)。

### 测试夹具（包 + 仓库变体）

`tests/make_fixtures.sh` 一次生成完整的测试矩阵：

```bash
RPP_TEST_KEY=<gpg-key-id> bash tests/make_fixtures.sh /tmp/rpp-real/fixtures
```

- `arts/`：完整包、`Architecture: all`、仅源码、仅二进制、缺架构，以及校验和 / Priority / 版本 / Source / 缺文件 / 截断 deb 等破坏样本
- `repos/`：`main-src`、`main-nosrc`、`main-contrib-src`、`src-only`
- `configs/`：容器路径（`/real/fixtures/...`）
- `configs-host/`：宿主路径（`/tmp/rpp-real/fixtures/...`）

仓库只是骨架，首次使用前在容器里 `reprepro -b <repo> export` 即可（详见生成的 `fixtures/README.md`）。

### 用容器跑真实 reprepro

基础镜像只读使用，所有安装都在容器层；用 `--name`、不加 `--rm`，容器可复用，基础镜像不受影响（不做派生镜像）：

```bash
docker run -d --name rpp-trixie --network host \
  -v "$PWD":/work -v /tmp/rpp-real:/real debian:trixie sleep infinity

docker exec rpp-trixie bash -c 'cat > /etc/apt/sources.list.d/debian.sources <<EOF
Types: deb
URIs: http://mirrors6.tuna.tsinghua.edu.cn/debian
Suites: trixie
Components: main
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg
EOF'
docker exec rpp-trixie apt-get -o Acquire::ForceIPv6=true update
docker exec rpp-trixie apt-get install -y reprepro gnupg \
  libftxui-component5.0.0 libftxui-dom5.0.0 libftxui-screen5.0.0

# 生成签名密钥、初始化仓库、造包、发布
docker exec rpp-trixie /work/build/rpp-release-tool --no-tui --ack --config /real/config.toml
```

> 容器内所有命令默认以 **root**（uid 0）执行；GPG 密钥在容器的 `/root/.gnupg` 中，与宿主完全隔离，不会读取宿主密钥。宿主的 `/tmp/rpp-real` 挂载为 `/real`，容器写入的文件在宿主上属于 root。

已验证：首次发布、重复发布（无变更跳过）、升级发布、`InRelease` 验签、`reprepro ls` 核对。

---

## 7. 已知限制

- 只支持本机路径（不做远程/ssh 传输）
- 覆盖（`*`）默认关闭，需要 `[policy].allow_replace = true`；非交互下还要 `--replace`
- `.asc` 签名不强制；`.buildinfo` 缺失默认只提示（CPack 可能只有 `_source.buildinfo`）
- `conf/overrides` 只用来补 Priority；Section 仍以 control 为准，也不会替你生成这个文件
- 未实现 `incoming/` + `processincoming` 路径（配置里保留了 `incoming` 字段）
- `rpp-client` 暂不直接支持 `https://`，请连接本机 `--web`、Unix socket 或本机反向代理

---

## 8. 许可证

MIT，见 [LICENSE](LICENSE)。
