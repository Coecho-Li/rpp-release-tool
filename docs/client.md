# rpp-client

`rpp-client` 是 `rpp-release-tool --web` 的独立 Linux 命令行客户端，直接调用
[`/api/v1`](api-v1.md)。它不依赖 FTXUI、浏览器或 `curl`，通过普通 TCP
（`http://`，可选反向代理路径前缀）或 Unix socket 连接服务端；认证沿用
部署边界，客户端本身不保存认证信息。

## 安装与连接

客户端由独立的 `rpp-client` deb 包提供（`/usr/bin/rpp-client`），可以只安装客户端
而不安装服务端。没有新增运行时库依赖；桌面通知使用可选的 `notify-send`
（Debian/Ubuntu 的 `libnotify-bin`），找不到时会静默跳过。

服务端地址按以下优先级解析：

1. `--server <url>`
2. 环境变量 `RPP_SERVER`（兼容 `RPP_RELEASE_SERVER`）
3. 客户端配置文件中的 `server`
4. 默认 `http://127.0.0.1:8787`

支持 `http://host[:port][/prefix]`、IPv6 `http://[::1]:8787` 和
`unix:/run/rpp-release-tool/web.sock`。当前不支持直接连接 `https://`；
需要 TLS 时请通过本机反向代理或 Unix socket 转发。

客户端配置文件默认为
`${XDG_CONFIG_HOME:-~/.config}/rpp-release-tool/client.toml`（可用
`--config` 或 `RPP_RELEASE_CLIENT_CONFIG` 覆盖），全部字段可选。deb 包内提供
示例文件 `/usr/share/doc/rpp-client/examples/client.toml`，可复制到该路径后修改：

```bash
mkdir -p ~/.config/rpp-release-tool
cp /usr/share/doc/rpp-client/examples/client.toml ~/.config/rpp-release-tool/client.toml
```

示例内容：

```toml
[client]
server = "http://127.0.0.1:8787"
language = "auto"         # 输出语言: auto / en-US / zh-CN / 任一已安装的 PO 语言
notify = true             # 是否发送桌面通知
show_unchanged = false    # 预览变更树是否显示未变更项
```

输出语言默认跟随 `LANGUAGE`/`LC_ALL`/`LANG`（中文 locale 自动使用中文），也可用
`--lang <code>|auto` 或配置文件的 `language` 覆盖（可用语言由运行时发现的 `po/*.po` 决定）；帮助、交互提示、错误和
表格会保持一致。

## Shell 自动补全

deb 包会自动安装 bash、zsh、fish 补全文件，重开 shell 即可使用：

```text
/usr/share/bash-completion/completions/rpp-client
/usr/share/zsh/vendor-completions/_rpp-client
/usr/share/fish/vendor_completions.d/rpp-client.fish
```

服务端包同样提供 `rpp-release-tool` 的补全文件。补全覆盖全局选项、命令、子命令、
`help <command>`、`--config` 文件路径、`--lang`/`--detail` 取值，以及 upload/publish
的文件补全。

## 全局选项

```text
-s, --server <url>     服务端地址
-c, --config <path>    客户端配置文件
    --lang <code>      输出语言: auto 或已安装的 PO 语言（如 zh-CN、en-US）
    --json             在 stdout 输出单个 JSON 文档（错误 JSON 写入 stderr）
    --no-notify        禁用桌面通知
-q, --quiet            不输出上传/任务进度和流式日志
    --non-interactive  脚本模式（别名 --script）：自动启用 JSON 输出、绝不读取
                       stdin 或弹出提示；警告/覆盖/发布/删除等确认必须全部显式
                       传参，失败立即以非零退出码结束

    --show-unchanged   显示预览变更树中的未变更项
-V, --version          显示版本
-h, --help             显示帮助；也可用 `rpp-client help <command>`
```

## 常用命令

```bash
# 服务、仓库和已发布包
rpp-client info
rpp-client repos
rpp-client packages <repo> <codename> [component]

# 上传并等待解包/扫描；可固定目标
rpp-client upload [--target repo|codename|component] <file>...
rpp-client uploads
rpp-client upload-show <upload-id>
rpp-client upload-fix <upload-id> [fix-id...] [--all]

# 预览并发布
rpp-client preview <upload-id> [target options] [--sets i,j,...]
rpp-client preview show <preview-id>
rpp-client publish [options] <file>...
rpp-client publish --upload <upload-id> [options]
rpp-client publish --preview <preview-id> [options]

# 任务、同步、仓库维护
rpp-client job <job-id> [--follow]
rpp-client sync list | show <name> | packages <name> <pkg>... | run <name>
rpp-client repo export <repo> <codename> [--component C]
rpp-client repo clean  <repo> <codename> [--component C] [--confirm C]
rpp-client repo delete <repo> <codename> [--component C] [--confirm C] <item>...
rpp-client repo override <repo> [--yes] <package>...
```

目标也可以用 `--repo <name> --codename <name> [--component <name>]` 指定；
省略时由服务端根据上传内容或上传固定的目标推断。

### 交互模式

默认是交互式、人类可读输出。直接运行 `rpp-client` 会打开交互菜单；也可以在具体
命令中省略 ID 或参数，客户端会从服务端读取可选项并显示**行内选择列表**（不是全屏
TUI）：用 `↑/↓` 移动、`Enter` 确认，直接输入文字可实时筛选，多选列表用`空格`
勾选（筛选状态下空格同样用于勾选，状态栏始终显示已选数量）；直接输入编号后回车仍作为
fallback。这样可以免去手工查询和复制 `upload_id`、
`preview_id`、`job_id` 或同步任务名：

- `upload-show`、`upload-fix`、`preview`、`publish`、`job`：省略 ID 时选择上传/预览/任务。
- `upload`、`preview`、`publish`：未指定目标时列出仓库/codename/component，可选自动推断。
- `packages`、`repo export|clean|delete`：选择仓库目标和 component。
- `repo delete`：先按包名匹配（精确优先，其次前缀/模糊；可输入多个，留空浏览全部），
  再列出匹配到的具体版本供选择，可多选；每一项都绑定具体版本，支持只删除某个单一版本，
  而不是整个包的所有版本。
- `sync show|run|packages`：从已配置的 `[[sync]]` 任务中选择。
- `upload`/`publish` 缺文件时可输入空格分隔的文件路径；`publish` 未给 `--upload`/
  `--preview` 或文件时会先询问发布方式。

需要在脚本/CI 中运行时加 `--non-interactive`（别名 `--script`）：它隐含 `--json`，
所有进度和提示关闭，输出为机器可解析的 JSON，任何错误都会立即以非零退出码返回。
单独传 `--json` 也可在交互式运行中只让 stdout 输出 JSON（提示仍写 stderr）。

### 发布确认

`publish` 默认是交互式：在终端会依次询问警告确认、同版本覆盖的 codename、
最终发布确认。加 `--non-interactive`（别名 `--script`）进入脚本模式：即使
stdin 是终端也绝不读取输入或等待提示，所有确认必须通过参数显式给出。
`publish` 的处理顺序：

- 预览被阻塞（`blocked=true`）时直接以退出码 1 结束，不发布。
- 需要警告确认（`needs_ack=true`）时，交互终端会提示确认；脚本模式必须加
  `--ack`，否则退出码 2。
- 同版本覆盖（`replace=true`）交互终端会要求输入目标 codename；脚本模式
  必须用 `--typed <codename>`，否则退出码 2。被拒绝的确认不会消费预览。
- 最后还需要发布确认；交互终端会询问，脚本模式必须加 `--yes`。
  `--ack`/`--typed` 不会被 `--yes` 自动补全，避免非交互误发布。
- `--dry-run` 只创建并显示预览，不发布。

脚本模式发布示例：

```bash
rpp-client --non-interactive publish --upload <upload-id> \
  --ack --typed trixie --yes
```

`--sets 0,2` 可显式选择包集索引，覆盖服务端的智能默认选择。

### 智能修复与维护

```bash
rpp-client upload-fix <upload-id>            # 应用服务端默认勾选的修复
rpp-client upload-fix <upload-id> --all      # 应用所有建议修复
rpp-client repo override spark hello --yes   # 追加 conf/overrides
```

`repo clean` 和 `repo delete` 默认在交互终端提示输入 codename；脚本模式
（`--non-interactive`/`--script`）下必须传入 `--confirm <codename>`，否则
在发送请求前就以退出码 2 结束。删除条目语法为
`[deb:|src:|source:]NAME[=VERSION]`：带 `=VERSION` 时只删除该单一版本，不带时
由 reprepro 删除该包匹配的所有版本；交互式 `repo delete` 会列出每个具体版本
供选择。仓库写入仍只通过 reprepro，唯一例外是显式确认的
`conf/overrides` 追加流程。

### 通知与任务日志

`upload`、`publish`、`sync run` 和仓库维护会轮询异步任务并在终端显示日志；
`publish`、`sync run`、`repo export|clean|delete` 完成或失败时调用
`notify-send -a rpp-client` 发送桌面通知。`--no-notify` 或配置
`notify = false` 可关闭。

## 退出码

| 码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 预览被阻塞 |
| 2 | 需要确认或已取消（警告、覆盖、删除/清理、发布确认） |
| 3 | 配置错误（配置文件、服务端地址） |
| 4 | 用法错误 |
| 5 | API 请求或后台任务失败 |
| 6 | 网络或协议错误 |

## JSON 模式

`--json` 时成功结果在 stdout 输出一个 JSON 对象（服务端原始响应或包含
`upload`/`job` 等字段的汇总）；错误在 stderr 输出统一的
`{"error":{"code":"...","message":"..."}}` 信封，退出码仍按上表返回。
