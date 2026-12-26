#include "client/messages.hpp"

#include "i18n.hpp"

namespace rpp::client {
namespace {

struct Ent {
  const char* key;
  const char* zh;
  const char* en;
};

constexpr Ent kTable[] = {
    // ---- common ----
    {"c.yes", "是", "yes"},
    {"c.no", "否", "no"},
    {"c.unknown", "未知", "unknown"},
    {"c.none", "无", "none"},
    {"c.none.paren", "(无)", "(none)"},
    {"c.inferred", "自动推断", "inferred"},
    {"c.target", "目标", "Target"},
    {"c.source", "源码", "source"},
    {"c.binary", "二进制", "binary"},
    {"c.ready", "就绪", "ready"},
    {"c.blocked", "阻塞", "BLOCKED"},
    {"c.default", "默认", "default"},
    {"c.error", "错误", "Error"},

    // ---- config ----
    {"c.cfg.not_found", "找不到客户端配置文件: {}", "client config not found: {}"},
    {"c.cfg.parse", "无法解析客户端配置 {}: {}", "cannot parse client config {}: {}"},
    {"c.cfg.read", "无法读取客户端配置 {}: {}", "cannot read client config {}: {}"},
    {"c.cfg.bad_lang", "客户端配置的语言不合法: {}", "invalid language in client config: {}"},

    // ---- HTTP / API errors ----
    {"c.http.network", "网络错误", "network error"},
    {"c.http.empty_address", "服务端地址为空", "server address is empty"},
    {"c.http.unix_path", "unix: 服务端地址需要 socket 路径", "unix: server needs a socket path"},
    {"c.http.https", "不支持 https://；请使用 http://127.0.0.1:<port> 或 unix:/path", "https:// is not supported; use http://127.0.0.1:<port> or unix:/path"},
    {"c.http.scheme", "服务端地址必须以 http:// 或 unix: 开头", "server address must start with http:// or unix:"},
    {"c.http.no_host", "服务端地址缺少主机名", "server address has no host"},
    {"c.http.bad_chars", "服务端地址包含非法字符", "server address contains invalid characters"},
    {"c.http.query", "服务端地址不能包含查询串或片段", "server address must not contain a query or fragment"},
    {"c.http.ipv6_unterminated", "服务端地址里的 IPv6 地址没有闭合", "unterminated IPv6 address in server address"},
    {"c.http.ipv6_chars", "IPv6 地址后存在非法字符", "invalid characters after IPv6 address"},
    {"c.http.ipv6_brackets", "IPv6 地址需放在方括号里，例如 http://[::1]:8787", "put IPv6 addresses in brackets, e.g. http://[::1]:8787"},
    {"c.http.bad_port", "端口不合法: {}", "invalid port: {}"},
    {"c.http.bad_json", "服务端返回了非法 JSON: {}", "invalid JSON response: {}"},
    {"c.http.request_failed", "请求失败", "request failed"},
    {"c.http.socket_too_long", "unix socket 路径过长", "unix socket path is too long"},
    {"c.http.connect_failed", "无法连接 {}", "cannot connect to {}"},
    {"c.http.resolve_failed", "无法解析主机 {}: {}", "cannot resolve {}: {}"},
    {"c.http.bad_response", "HTTP 响应格式错误: {}", "malformed HTTP response: {}"},
    {"c.http.response_too_large", "服务端响应过大", "server response is too large"},
    {"c.http.job_timeout", "任务 {} 超时", "job {} timed out"},
    {"c.http.no_files", "没有选择文件", "no files selected"},
    {"c.http.job_failed", "任务 {} 失败", "job {} failed"},
    {"c.http.open_failed", "无法打开 {}", "cannot open {}"},
    {"c.http.job.kind.state", "[{}] {}", "[{}] {}"},

    // ---- command errors ----
    {"c.err.value", "{} 需要参数", "{} needs a value"},
    {"c.err.unknown_opt", "未知选项: {}", "unknown option: {}"},
    {"c.err.opt_no_value", "选项不接受参数: {}", "option does not take a value: {}"},
    {"c.err.bad_lang", "语言不合法: {}（可用 zh-CN、en-US、auto）", "invalid language: {} (use zh-CN, en-US or auto)"},
    {"c.err.request_failed", "请求失败", "request failed"},
    {"c.err.distribution_not_found", "找不到发行版: {}", "distribution not found: {}"},
    {"c.err.repo_not_found", "找不到仓库: {}", "repository not found: {}"},
    {"c.err.no_command", "没有指定命令", "no command specified"},
    {"c.err.server_address", "服务端地址「{}」不合法: {}", "invalid server address '{}': {}"},
    {"c.err.unknown_command", "未知命令: {}", "unknown command: {}"},
    {"c.progress.canceled", "已取消。", "Canceled."},
    {"c.prompt.sync.title", "同步操作", "Sync action"},
    {"c.prompt.sync.list", "查看同步任务", "List sync jobs"},
    {"c.prompt.sync.show", "查看同步任务详情", "Show sync job details"},
    {"c.prompt.sync.run", "运行同步任务", "Run a sync job"},
    {"c.prompt.sync.packages", "修改同步包列表", "Edit sync package list"},
    {"c.err.usage", "错误: {}", "error: {}"},
    {"c.err.run_help", "运行 'rpp-client --help' 查看用法。", "Run 'rpp-client --help' for usage."},
    {"c.err.api_code", "错误 [{}]: {}", "error [{}]: {}"},
    {"c.err.api", "错误: {}", "error: {}"},
    {"c.err.target_both", "不能同时使用 --target 和 --repo/--codename/--component", "use either --target or --repo/--codename/--component"},
    {"c.err.target_format", "--target 必须写成 repo|codename 或 repo|codename|component", "--target must be repo|codename or repo|codename|component"},
    {"c.err.repo_pair", "--repo 和 --codename 必须一起使用（或使用 --target）", "--repo and --codename are required together (or use --target)"},
    {"c.err.repo_empty", "--repo 和 --codename 不能为空", "--repo and --codename must not be empty"},
    {"c.err.sets_empty", "--sets 至少需要一个索引", "--sets needs at least one index"},
    {"c.err.sets_format", "--sets 必须是逗号分隔的非负整数", "--sets must be comma-separated non-negative integers"},
    {"c.err.sets_range", "--sets 索引超出范围", "--sets index is out of range"},
    {"c.err.no_files", "没有指定文件", "no files specified"},
    {"c.err.too_many_files", "文件太多：服务端一次最多接受 64 个", "too many files: the server accepts at most 64 per upload"},
    {"c.err.file_not_found", "文件不存在: {}", "file not found: {}"},
    {"c.err.file_directory", "不支持目录；请传单个文件或归档: {}", "directories are not supported; pass individual files or an archive: {}"},
    {"c.err.file_regular", "不是普通文件: {}", "not a regular file: {}"},
    {"c.err.file_size", "无法读取 {} 的大小: {}", "cannot read file size for {}: {}"},
    {"c.err.file_name", "文件名不合法: {}", "invalid file name: {}"},
    {"c.err.invalid_upload_response", "上传响应缺少 upload_id 或 job_id", "upload response is missing upload_id or job_id"},
    {"c.err.invalid_publish_response", "发布响应缺少 job_id", "publish response is missing job_id"},
    {"c.err.invalid_sync_response", "同步响应缺少 job_id", "sync response is missing job_id"},
    {"c.err.invalid_manage_response", "维护响应缺少 job_id", "manage response is missing job_id"},
    {"c.err.preview_blocked", "预览被阻塞；请先修复阻塞问题再发布", "preview is blocked; fix blocking issues before publishing"},
    {"c.err.publish_canceled_ack", "发布已取消：未确认警告", "publish canceled; warnings were not acknowledged"},
    {"c.err.ack_required", "警告需要确认；请传入 --ack", "warnings need acknowledgement; pass --ack"},
    {"c.err.replace_canceled", "发布已取消：未确认同版本覆盖", "publish canceled; replacement not confirmed"},
    {"c.err.replace_hint", "同版本覆盖需要输入 codename；请传入 --typed {}", "same-version replacement requires typing the codename; pass --typed {}"},
    {"c.err.replace_mismatch", "输入的 codename 与「{}」不一致", "typed codename does not match \"{}\""},
    {"c.err.publish_canceled", "发布已取消", "publish canceled"},
    {"c.err.yes_required", "需要确认；请传入 --yes 进行发布", "confirmation required; pass --yes to publish"},
    {"c.err.info_args", "info 不接受参数", "info takes no arguments"},
    {"c.err.repos_args", "repos 不接受参数", "repos takes no arguments"},
    {"c.err.packages_args", "packages 需要 <repo> <codename> [component]", "packages needs <repo> <codename> [component]"},
    {"c.err.upload_no_files", "upload 至少需要一个文件", "upload needs at least one file"},
    {"c.err.uploads_args", "uploads 不接受参数", "uploads takes no arguments"},
    {"c.err.upload_show_id", "upload-show 需要一个上传 ID", "upload-show needs an upload id"},
    {"c.err.upload_fix_id", "upload-fix 需要一个上传 ID", "upload-fix needs an upload id"},
    {"c.err.upload_fix_mix", "不能把显式修复 ID 与 --all 混用", "do not combine explicit fix IDs with --all"},
    {"c.err.preview_show_id", "preview show 需要一个预览 ID", "preview show needs a preview id"},
    {"c.err.preview_id", "preview 需要一个上传 ID（或使用 'show <id>'）", "preview needs an upload id (or 'show <id>')"},
    {"c.err.publish_mutual", "--upload 和 --preview 不能同时使用", "--upload and --preview are mutually exclusive"},
    {"c.err.publish_preview_files", "--preview 不能与文件同时使用", "--preview cannot be combined with files"},
    {"c.err.publish_upload_files", "--upload 不能与文件同时使用", "--upload cannot be combined with files"},
    {"c.err.publish_input", "publish 需要文件、--upload <id> 或 --preview <id>", "publish needs files, --upload <id> or --preview <id>"},
    {"c.err.publish_target_scope", "--target/--repo/--sets 只用于创建新预览", "--target/--repo/--sets only apply when creating a new preview"},
    {"c.err.preview_id_empty", "--preview 需要 ID", "--preview needs an id"},
    {"c.err.upload_id_empty", "--upload 需要 ID", "--upload needs an id"},
    {"c.err.job_id", "job 需要一个任务 ID", "job needs a job id"},
    {"c.err.sync_list_args", "sync list 不接受参数", "sync list takes no arguments"},
    {"c.err.sync_show_name", "sync show 需要一个任务名", "sync show needs a job name"},
    {"c.err.sync_packages_name", "sync packages 需要 <name> <package>...（会替换整个列表）", "sync packages needs <name> <package>... (the list is replaced)"},
    {"c.err.sync_run_name", "sync run 需要一个任务名", "sync run needs a job name"},
    {"c.err.sync_unknown", "未知的 sync 子命令: {}", "unknown sync command: {}"},
    {"c.err.repo_need_sub", "repo 需要子命令：export、clean、delete、override", "repo needs a subcommand: export, clean, delete, override"},
    {"c.err.repo_override_args", "repo override 需要 <repo> <package>...", "repo override needs <repo> <package>..."},
    {"c.err.repo_delete_args", "repo delete 需要 <repo> <codename> <item>...", "repo delete needs <repo> <codename> <item>..."},
    {"c.err.repo_clean_args", "repo clean 需要 <repo> <codename>", "repo clean needs <repo> <codename>"},
    {"c.err.repo_export_args", "repo export 需要 <repo> <codename>", "repo export needs <repo> <codename>"},
    {"c.err.repo_extra_args", "repo {} 只接受 <repo> <codename>", "repo {} takes only <repo> <codename>"},
    {"c.err.repo_unknown", "未知的 repo 子命令: {}", "unknown repo command: {}"},
    {"c.err.manage_item", "包条目不合法（包名为空）: {}", "invalid package item (empty name): {}"},
    {"c.err.manage_version", "包条目不合法（'=' 后版本为空）: {}", "invalid package item (empty version after '='): {}"},
    {"c.err.override_required", "需要确认；请传入 --yes 追写 conf/overrides", "confirmation required; pass --yes to append conf/overrides"},
    {"c.err.operation_canceled", "操作已取消", "operation canceled"},
    {"c.err.manage_confirm", "需要输入 codename；请传入 --confirm {}", "typing the codename is required; pass --confirm {}"},

    // ---- prompts / interactive ----
    {"c.prompt.select", "请输入编号", "Select"},
    {"c.prompt.hint_single", "↑/↓ 选择 · Enter 确认 · 输入文字筛选 · 输入编号+Enter（备用）· Esc 取消", "↑/↓ select · Enter confirm · type to filter · number+Enter (fallback) · Esc cancel"},
    {"c.prompt.hint_multi", "↑/↓ 移动 · 空格勾选 · Enter 确认 · 输入文字筛选 · 输入编号+Enter（备用）· Esc 取消", "↑/↓ move · Space toggle · Enter confirm · type to filter · numbers+Enter (fallback) · Esc cancel"},
    {"c.prompt.query_filter", "筛选: {}", "Filter: {}"},
    {"c.prompt.query_number", "编号: {}", "Number: {}"},
    {"c.prompt.selected", "已选择: {}", "Selected: {}"},
    {"c.prompt.window", "第 {}-{} 项 / 共 {} 项", "items {}-{} of {}"},
    {"c.prompt.no_match", "没有匹配项", "No matches"},
    {"c.prompt.total_count", "共 {} 项", "{} items"},
    {"c.prompt.selected_count", "已勾选 {} / {} 项", "{} / {} selected"},
    {"c.prompt.invalid", "无效选择，请重试。", "Invalid selection, try again."},
    {"c.prompt.multi", "选择编号（逗号或空格分隔，可输入 all，留空取消）", "Select numbers (comma or space separated, 'all', blank to cancel)"},
    {"c.prompt.blank_cancel", "留空取消", "blank to cancel"},
    {"c.prompt.files", "文件路径（空格分隔）", "File paths (space separated)"},
    {"c.prompt.packages", "包名（空格或逗号分隔）", "Package names (space or comma separated)"},
    {"c.prompt.target", "选择发布目标", "Select publish target"},
    {"c.prompt.upload", "选择上传", "Select upload"},
    {"c.prompt.preview", "选择预览", "Select preview"},
    {"c.prompt.job", "选择任务", "Select job"},
    {"c.prompt.sync", "选择同步任务", "Select sync job"},
    {"c.prompt.repo", "选择仓库", "Select repository"},
    {"c.prompt.packages_item", "选择要删除的包（支持多选，每一项是一个版本）", "Select packages to delete (one entry per version)"},
    {"c.prompt.package_name", "包名（逗号/空格分隔多个，支持精确/前缀/模糊匹配；留空浏览全部）", "Package name(s) (comma/space separated; exact, prefix or substring; blank to browse all)"},
    {"c.prompt.package_no_match", "没有匹配的包名: {}（请重新输入，留空浏览全部）", "No package name matching: {} (try again, or leave blank to browse all)"},
    {"c.prompt.publish_mode_title", "发布方式", "Publish mode"},
    {"c.prompt.publish_mode_upload", "发布已有上传", "Publish an existing upload"},
    {"c.prompt.publish_mode_preview", "发布已有预览", "Publish an existing preview"},
    {"c.prompt.publish_mode_files", "上传并发布新文件", "Upload and publish new files"},
    {"c.prompt.repo_title", "仓库维护操作", "Repository maintenance action"},
    {"c.prompt.repo.export", "重新导出索引并签名", "Re-export and sign indices"},
    {"c.prompt.repo.clean", "清理未引用的 pool 文件", "Clean unreferenced pool files"},
    {"c.prompt.repo.delete", "删除已发布的包（可按单个版本）", "Delete published packages (single version supported)"},
    {"c.prompt.repo.override", "追写 conf/overrides", "Append conf/overrides entries"},
    {"c.prompt.cancel", "取消", "Cancel"},
    {"c.prompt.no_choices", "没有可用选项。", "No choices available."},
    {"c.prompt.use_auto", "自动推断（推荐）", "Auto (inferred, recommended)"},
    {"c.prompt.codename", "codename", "codename"},
    {"c.prompt.component", "component", "component"},
    {"c.prompt.newline", "\n", "\n"},

    // ---- interactive menu ----
    {"c.menu.title", "rpp-client 交互菜单", "rpp-client interactive menu"},
    {"c.menu.upload", "上传文件", "Upload files"},
    {"c.menu.preview", "为上传生成预览", "Preview an upload"},
    {"c.menu.publish", "发布", "Publish"},
    {"c.menu.uploads", "查看上传列表", "List uploads"},
    {"c.menu.upload_show", "查看上传详情与修复", "Show upload details and fixes"},
    {"c.menu.upload_fix", "应用智能修复", "Apply smart fixes"},
    {"c.menu.packages", "查看已发布的包", "List published packages"},
    {"c.menu.jobs", "查看任务", "Show jobs"},
    {"c.menu.sync", "外部源同步", "Sync from external source"},
    {"c.menu.repo", "仓库维护（删除/清理/导出）", "Repository maintenance"},
    {"c.menu.repos", "查看仓库配置", "List repositories"},
    {"c.menu.info", "查看服务端信息", "Show server info"},
    {"c.menu.quit", "退出", "Quit"},

    // ---- progress / notifications ----
    {"c.progress.uploading_files", "正在上传 {} 个文件，共 {}...", "Uploading {} file(s), {}..."},
    {"c.progress.uploading", "正在上传 {}", "Uploading {}"},
    {"c.progress.upload_started", "上传 {} 已开始，等待解包...", "Upload {} started; waiting for extraction..."},
    {"c.progress.publishing", "正在发布...", "Publishing..."},
    {"c.progress.published", "已发布 {}", "Published {}"},
    {"c.progress.next_publish", "下一步: rpp-client publish --upload {}", "Next: rpp-client publish --upload {}"},
    {"c.progress.no_fixes", "没有可应用的修复。", "No fixes to apply."},
    {"c.progress.sync_started", "同步 {} 已开始，等待完成...", "Sync {} started; waiting..."},
    {"c.progress.maintenance_started", "正在执行 {}: {}/{}/{}...", "Starting {} on {}/{}/{}..."},
    {"c.progress.maintenance_done", "维护 {} 完成: {}", "Maintenance {} complete: {}"},
    {"c.progress.sync_upload", "{} -> 上传 {}", "{} -> upload {}"},
    {"c.notify.publish_failed", "rpp-client: 发布失败", "rpp-client: publish failed"},
    {"c.notify.publish_complete", "rpp-client: 发布完成", "rpp-client: publish complete"},
    {"c.notify.publish_complete_body", "上传 {} -> {}", "Upload {} -> {}"},
    {"c.notify.sync_failed", "rpp-client: 同步失败", "rpp-client: sync failed"},
    {"c.notify.sync_complete", "rpp-client: 同步完成", "rpp-client: sync complete"},
    {"c.notify.repo_failed", "rpp-client: 仓库 {} 失败", "rpp-client: repository {} failed"},
    {"c.notify.repo_complete", "rpp-client: 仓库 {} 完成", "rpp-client: repository {} complete"},

    // ---- confirmation prompts ----
    {"c.confirm.ack_prompt", "警告需要确认。是否确认并继续？[y/N] ", "Warnings require acknowledgement. Acknowledge and continue? [y/N] "},
    {"c.confirm.replace_prompt", "输入 codename「{}」以确认覆盖已有版本: ", "Type the codename \"{}\" to confirm replacing the existing version: "},
    {"c.confirm.publish_prompt", "发布到 {}？[y/N] ", "Publish to {}? [y/N] "},
    {"c.confirm.repo_override_prompt", "向仓库 {} 的 conf/overrides 追加 {} 条记录？[y/N] ", "Append override(s) to {}'s conf/overrides ({} entries)? [y/N] "},
    {"c.confirm.repo_confirm_prompt", "输入 codename「{}」以确认 {}: ", "Type the codename \"{}\" to confirm {}: "},
    {"c.manage.delete_action", "删除", "delete"},
    {"c.manage.clean_action", "清理", "clean"},
    {"c.manage.export_action", "导出", "export"},

    // ---- render: info/repos/packages/uploads ----
    {"c.info.api_version", "API 版本: {}", "API version: {}"},
    {"c.info.features", "功能: {}", "Features: {}"},
    {"c.info.max_upload", "最大上传: {}", "Max upload: {}"},
    {"c.info.max_extract", "最大解包: {}", "Max extract: {}"},
    {"c.info.max_files", "最大文件数: {}", "Max files: {}"},
    {"c.repos.none", "未配置仓库。", "No repositories configured."},
    {"c.repos.title", "仓库:", "Repositories:"},
    {"c.repos.error", "错误: {}", "error: {}"},
    {"c.repos.no_dist", "(无发行版)", "(no distributions)"},
    {"c.repos.suite", "suite={}", "suite={}"},
    {"c.repos.components", "components={}", "components={}"},
    {"c.repos.archs", "archs={}", "archs={}"},
    {"c.packages.target", "目标: {}/{}/{}", "Target: {}/{}/{}"},
    {"c.packages.archs", "架构: {}", "Architectures: {}"},
    {"c.packages.error", "错误: {}", "Error: {}"},
    {"c.packages.none", "没有已发布的包。", "No published packages."},
    {"c.packages.title", "已发布的包:", "Packages:"},
    {"c.packages.pool_title", "pool 文件（{}）:", "Pool files ({}):"},
    {"c.uploads.none", "没有上传记录。", "No uploads."},
    {"c.uploads.id", "ID", "ID"},
    {"c.uploads.created", "创建时间", "CREATED"},
    {"c.uploads.status", "状态", "STATUS"},
    {"c.uploads.files", "文件", "FILES"},
    {"c.uploads.size", "大小", "SIZE"},
    {"c.uploads.target", "目标", "TARGET"},
    {"c.uploads.sync", "同步", "SYNC"},
    {"c.uploads.error_line", "  错误: {}", "  error: {}"},
    {"c.upload.title", "上传 {}", "Upload {}"},
    {"c.upload.created", "创建时间: {}", "Created: {}"},
    {"c.upload.status", "状态: {}", "Status: {}"},
    {"c.upload.error", "错误: {}", "Error: {}"},
    {"c.upload.bytes", "大小: {} ({} 字节)", "Bytes: {} ({})"},
    {"c.upload.files", "文件数: {}", "Files: {}"},
    {"c.upload.target_pinned", "固定目标: {}", "Target pinned: {}"},
    {"c.upload.target_none", "固定目标: (无)", "Target pinned: (none)"},
    {"c.upload.sync_job", "同步任务: {}", "Sync job: {}"},
    {"c.upload.artifacts", "产物: {} deb, {} dsc, {} changes", "Artifacts: {} deb, {} dsc, {} changes"},
    {"c.upload.have_artifacts", "包含产物: {}", "Have artifacts: {}"},
    {"c.upload.uploaded_files", "上传文件:", "Uploaded files:"},
    {"c.upload.candidates", "候选目标{}:", "Candidate targets{}:"},
    {"c.upload.candidate_ambiguous", "（有歧义）", " (ambiguous)"},
    {"c.upload.best_target", "最佳目标: {}", "Best target: {}"},
    {"c.upload.infer_error", "目标推断错误: {}", "Target inference error: {}"},
    {"c.upload.sets", "包集:", "Package sets:"},
    {"c.upload.set_header", "编号", "IDX"},
    {"c.upload.set_sel", "选中", "SEL"},
    {"c.upload.set_source", "源码包", "SOURCE"},
    {"c.upload.set_version", "版本", "VERSION"},
    {"c.upload.set_status", "状态", "STATUS"},
    {"c.upload.set_repo_version", "仓库版本", "REPO VERSION"},
    {"c.upload.set_archs", "架构", "ARCHS"},
    {"c.upload.fixes", "智能修复:", "Smart fixes:"},
    {"c.upload.no_fixes", "没有可应用的修复。", "No fixes to apply."},
    {"c.upload.applied_fixes", "已应用修复: {}", "Applied fixes: {}"},
    {"c.preview.title", "预览 {}", "Preview {}"},
    {"c.preview.upload", "上传: {}", "Upload: {}"},
    {"c.preview.target", "目标: {}", "Target: {}"},
    {"c.preview.created", "创建时间: {}", "Created: {}"},
    {"c.preview.expires", "过期时间: {}", "Expires: {}"},
    {"c.preview.status", "状态: {}", "Status: {}"},
    {"c.preview.status_ready", "就绪", "ready"},
    {"c.preview.status_blocked", "阻塞", "BLOCKED"},
    {"c.preview.needs_ack", "  （警告需要确认）", "  (warnings need acknowledgement)"},
    {"c.preview.replace", "  （同版本覆盖）", "  (same-version replacement)"},
    {"c.preview.replace_disabled", "  覆盖: 策略已禁用（allow_replace=false）", "  Replacement: disabled by policy (allow_replace=false)"},
    {"c.preview.warnings", "需要确认的警告:", "Warnings requiring confirmation:"},
    {"c.preview.checks", "  检查: {} 通过, {} 警告, {} 阻塞", "  Checks: {} ok, {} warnings, {} blocking"},
    {"c.preview.diff", "  变更: +{} ~{} -{} ={}", "  Diff: +{} ~{} -{} ={}"},
    {"c.preview.no_visible_changes", "    （没有可见变更）", "    (no visible changes)"},
    {"c.preview.commands", "  命令:", "  Commands:"},
    {"c.preview.missing_priority", "  缺少 Priority（可用 `repo override` 补齐）: {}", "  Missing Priority (can be added with `repo override`): {}"},
    {"c.tree.files_changed", "{} / {} 个文件有变更", "{} / {} files changed"},
    {"c.tree.index", "[索引] {}", "[index] {}"},
    {"c.job.title", "任务 {}", "Job {}"},
    {"c.job.kind", "类型: {}", "Kind: {}"},
    {"c.job.state", "状态: {}", "State: {}"},
    {"c.job.progress", "进度: {}%", "Progress: {}%"},
    {"c.job.created", "创建时间: {}", "Created: {}"},
    {"c.job.error", "错误: {}", "Error: {}"},
    {"c.job.result", "结果: {}", "Result: {}"},
    {"c.job.upload", "上传: {}", "Upload: {}"},
    {"c.job.log", "日志:", "Log:"},
    {"c.sync.title", "同步任务 {}", "Sync job {}"},
    {"c.sync.uri", "URI: {}", "URI: {}"},
    {"c.sync.suite", "发行版: {}", "Suite: {}"},
    {"c.sync.components", "组件: {}", "Components: {}"},
    {"c.sync.archs", "架构: {}", "Architectures: {}"},
    {"c.sync.include_source", "包含源码: {}", "Include source: {}"},
    {"c.sync.trusted", "信任源: {}", "Trusted: {}"},
    {"c.sync.target", "目标: {}", "Target: {}"},
    {"c.sync.target_inferred", "目标: (自动推断)", "Target: (inferred)"},
    {"c.sync.packages_none", "  包: (无)", "  Packages: (none)"},
    {"c.sync.packages", "  包:", "  Packages:"},
    {"c.sync.none", "未配置同步任务。", "No sync jobs configured."},
    {"c.override.added", "已添加: {}", "Added: {}"},
    {"c.override.skipped", "已跳过: {}", "Skipped: {}"},
    {"c.label.extracting", "解包中", "extracting"},
    {"c.label.uploaded", "已上传", "uploaded"},
    {"c.label.ready", "就绪", "ready"},
    {"c.label.failed", "失败", "failed"},
    {"c.label.published", "已发布", "published"},
    {"c.label.syncing", "同步中", "syncing"},
    {"c.label.new", "新增", "new"},
    {"c.label.upgrade", "可更新", "upgrade"},
    {"c.label.downgrade", "降级", "downgrade"},
    {"c.label.same", "已存在", "same"},
    {"c.label.queued", "排队中", "queued"},
    {"c.label.running", "运行中", "running"},
    {"c.label.done", "完成", "done"},
    {"c.label.extract", "解包", "extract"},
    {"c.label.publish", "发布", "publish"},
    {"c.label.sync", "同步", "sync"},
    {"c.label.maintenance", "维护", "maintenance"},
    {"c.label.old", "旧", "old"},

    // ---- help text ----
    {"c.help.main",
     "用法: rpp-client [全局选项] <命令> [选项]\n\n"
     "rpp-release-tool 的 /api/v1 服务端命令行客户端。\n\n"
     "全局选项:\n"
     "  -s, --server <url>     服务端地址（默认取 RPP_SERVER 或客户端配置，\n"
     "                         否则 http://127.0.0.1:8787）。支持\n"
     "                         http://host[:port][/prefix] 和 unix:/path/to/socket。\n"
     "  -c, --config <path>    客户端配置文件\n"
     "                         （默认 ~/.config/rpp-release-tool/client.toml）\n"
     "      --lang <code>      输出语言: zh-CN|en-US|auto\n"
     "      --json             在 stdout 输出单个 JSON 文档\n"
     "      --no-notify        禁用 Linux 桌面通知（notify-send）\n"
     "  -q, --quiet            不输出进度和任务日志\n"
     "      --non-interactive  脚本模式（别名 --script）：自动启用 JSON、绝不读取\n"
     "                         stdin 或提示；所有确认必须显式传参\n"
     "      --show-unchanged   在预览树中显示未变更项\n"
     "  -V, --version          显示客户端版本\n"
     "  -h, --help             显示帮助\n\n"
     "命令:\n"
     "  info                   显示服务端版本、API 版本和限制\n"
     "  repos                  列出仓库及其发行版\n"
     "  packages <repo> <codename> [component]\n"
     "                         列出已发布包和 pool 文件\n"
     "  upload [目标选项] <file>...\n"
     "                         上传文件，等待解包并显示扫描结果\n"
     "  uploads                列出上传记录\n"
     "  upload-show <id>       查看上传详情、目标、包集和修复建议\n"
     "  upload-fix <id> [fix-id...] [--all]\n"
     "                         应用上传内的智能修复\n"
     "  preview <upload-id> [目标/包集选项]\n"
     "                         创建并显示发布预览\n"
     "  preview show <preview-id>\n"
     "                         显示已有预览\n"
     "  publish [选项] [<file>...]\n"
     "                         上传/预览/确认/发布，或发布已有上传（--upload）或预览（--preview）\n"
     "  job <job-id> [--follow]\n"
     "                         显示任务，可轮询到结束\n"
     "  sync list | show <name> | run <name> | packages <name> <pkg>...\n"
     "                         管理和运行选择性同步任务\n"
     "  repo export <repo> <codename> [--component C]\n"
     "  repo clean  <repo> <codename> [--component C] [--confirm C]\n"
     "  repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n"
     "  repo override <repo> [--yes] <package>...\n"
     "                         仓库维护和 conf/overrides\n"
     "  menu                   打开交互菜单\n\n"
     "目标选项（upload、preview、publish）:\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n\n"
     "发布选项:\n"
     "  --upload <id>          预览/发布已有上传\n"
     "  --preview <id>         发布已有预览\n"
     "  --sets <i,j,...>       显式包集索引（默认智能选择）\n"
     "  --dry-run              只创建/显示预览，不发布\n"
     "  --ack                  确认警告（非交互发布需要）\n"
     "  --typed <codename>     确认同版本覆盖（非交互覆盖需要）\n"
     "  --yes                  跳过最终发布确认\n"
     "  --target/--repo/--codename/--component  预览时显式指定目标\n\n"
     "交互使用:\n"
     "  在终端中省略 ID 或参数时，rpp-client 会显示行内选择列表：\n"
     "  ↑/↓ 移动、Enter 确认、输入文字筛选、空格多选；输入编号+Enter 作为 fallback。\n"
     "  repo delete 等选包操作可直接输入包名（精确/前缀/模糊匹配）并选择版本。\n"
     "  例如直接运行 rpp-client 会打开菜单，repo delete 会选择具体包和版本。\n\n"
     "退出码:\n"
     "  0 成功, 1 预览阻塞, 2 需要确认/取消, 3 配置错误, 4 用法错误,\n"
     "  5 API 或任务失败, 6 网络/协议错误\n\n"
     "示例:\n"
     "  rpp-client upload hello_1.0-1_amd64.deb\n"
     "  rpp-client preview <upload-id> --repo spark --codename trixie\n"
     "  rpp-client publish --upload <upload-id>\n"
     "  rpp-client publish --preview <preview-id>\n"
     "  rpp-client repo delete spark trixie --confirm trixie hello=1.0-1\n",
     "Usage: rpp-client [global options] <command> [options]\n\n"
     "Command-line client for rpp-release-tool's /api/v1 server.\n\n"
     "Global options:\n"
     "  -s, --server <url>     Server address (default: RPP_SERVER or client config,\n"
     "                         otherwise http://127.0.0.1:8787).  Supports\n"
     "                         http://host[:port][/prefix] and unix:/path/to/socket.\n"
     "  -c, --config <path>    Client config file\n"
     "                         (default: ~/.config/rpp-release-tool/client.toml)\n"
     "      --lang <code>      Output language: zh-CN|en-US|auto\n"
     "      --json             Print a single JSON document on stdout\n"
     "      --no-notify        Disable Linux desktop notifications (notify-send)\n"
     "  -q, --quiet            Suppress progress and streamed job logs\n"
     "      --non-interactive  Script mode (alias: --script): enables JSON, never\n"
     "                         reads stdin or prompts; confirmations must be explicit\n"
     "      --show-unchanged   Show unchanged entries in preview trees\n"
     "  -V, --version          Show client version\n"
     "  -h, --help             Show this help\n\n"
     "Commands:\n"
     "  info                   Show server version, API version and limits\n"
     "  repos                  List repositories and distributions\n"
     "  packages <repo> <codename> [component]\n"
     "                         List published packages and pool files\n"
     "  upload [target options] <file>...\n"
     "                         Upload files, wait for extraction and show the scan\n"
     "  uploads                List uploads\n"
     "  upload-show <id>       Show upload details, targets, package sets and fixes\n"
     "  upload-fix <id> [fix-id...] [--all]\n"
     "                         Apply smart fixes inside an upload\n"
     "  preview <upload-id> [target/set options]\n"
     "                         Create and show a publish preview\n"
     "  preview show <preview-id>\n"
     "                         Show an existing preview\n"
     "  publish [options] [<file>...]\n"
     "                         Upload/preview/confirm/publish, or publish an existing\n"
     "                         upload (--upload) or preview (--preview)\n"
     "  job <job-id> [--follow]\n"
     "                         Show a job, optionally polling until it finishes\n"
     "  sync list | show <name> | run <name> | packages <name> <pkg>...\n"
     "                         Manage and run selective sync jobs\n"
     "  repo export <repo> <codename> [--component C]\n"
     "  repo clean  <repo> <codename> [--component C] [--confirm C]\n"
     "  repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n"
     "  repo override <repo> [--yes] <package>...\n"
     "                         Repository maintenance and conf/overrides\n"
     "  menu                   Open the interactive menu\n\n"
     "Target options (upload, preview, publish):\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n\n"
     "Publish options:\n"
     "  --upload <id>          Preview/publish an existing upload\n"
     "  --preview <id>         Publish an existing preview\n"
     "  --sets <i,j,...>       Explicit package-set indices (default: smart selection)\n"
     "  --dry-run              Create/show the preview but do not publish\n"
     "  --ack                  Acknowledge warnings (required for non-interactive)\n"
     "  --typed <codename>     Confirm same-version replacement (required for\n"
     "                         non-interactive replacement)\n"
     "  --yes                  Skip the final publish confirmation prompt\n"
     "  --target/--repo/--codename/--component  Explicit target when previewing\n\n"
     "Interactive use:\n"
     "  On a terminal, omitted IDs and arguments use an inline selector: \u2191/\u2193 to move,\n"
     "  Enter to confirm, type to filter, Space to multi-select, or type a number + Enter\n"
     "  as a fallback. No full-screen TUI is used. Package selection such as repo delete\n"
     "  accepts package names (exact, prefix or substring match) before choosing a version.\n"
     "  Running rpp-client without a command opens a menu.\n\n"
     "Exit codes:\n"
     "  0 ok, 1 preview blocked, 2 confirmation required/canceled, 3 config/usage\n"
     "  config, 4 usage, 5 API or job failed, 6 network/protocol error\n\n"
     "Examples:\n"
     "  rpp-client upload hello_1.0-1_amd64.deb\n"
     "  rpp-client preview <upload-id> --repo spark --codename trixie\n"
     "  rpp-client publish --upload <upload-id>\n"
     "  rpp-client publish --preview <preview-id>\n"
     "  rpp-client repo delete spark trixie --confirm trixie hello=1.0-1\n"},
    {"c.help.upload",
     "用法: rpp-client upload [目标选项] <file>...\n\n"
     "上传一个或多个文件（一次最多 64 个）到 /api/v1/uploads，等待解包并打印扫描结果。\n\n"
     "目标选项:\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n",
     "Usage: rpp-client upload [target options] <file>...\n\n"
     "Uploads one or more files (up to 64) as multipart to /api/v1/uploads, waits for\n"
     "extraction and prints the scan result.\n\n"
     "Target options:\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n"},
    {"c.help.uploads",
     "用法: rpp-client uploads\n\n列出服务端已知的上传。\n",
     "Usage: rpp-client uploads\n\nLists uploads known to the server.\n"},
    {"c.help.upload_show",
     "用法: rpp-client upload-show <upload-id>\n\n显示上传元数据、候选目标、包集和智能修复建议。\n",
     "Usage: rpp-client upload-show <upload-id>\n\nShows upload metadata, candidate targets, package sets and smart fixes.\n"},
    {"c.help.upload_fix",
     "用法: rpp-client upload-fix <upload-id> [fix-id...] [--all]\n\n"
     "在待上传目录内应用智能修复。未指定修复 ID 时应用服务端默认勾选的修复；\n"
     "--all 应用所有建议修复。\n",
     "Usage: rpp-client upload-fix <upload-id> [fix-id...] [--all]\n\n"
     "Applies smart fixes inside the upload directory.  Without fix IDs, all fixes\n"
     "marked selected by the server are applied; --all applies every suggested fix.\n"},
    {"c.help.preview",
     "用法:\n"
     "  rpp-client preview <upload-id> [目标选项] [--sets i,j,...]\n"
     "  rpp-client preview show <preview-id>\n\n"
     "为上传创建预览或显示已有预览。\n\n"
     "目标选项:\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n"
     "  --sets <i,j,...>       显式包集索引（默认智能选择）\n",
     "Usage:\n"
     "  rpp-client preview <upload-id> [target options] [--sets i,j,...]\n"
     "  rpp-client preview show <preview-id>\n\n"
     "Creates a preview for an upload or shows an existing preview.\n\n"
     "Target options:\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n"
     "  --sets <i,j,...>       Explicit package-set indices (default: smart default)\n"},
    {"c.help.publish",
     "用法:\n"
     "  rpp-client publish [上传/目标/包集选项] <file>...\n"
     "  rpp-client publish --upload <upload-id> [目标/包集选项] [选项]\n"
     "  rpp-client publish --preview <preview-id> [选项]\n\n"
     "合并流程：上传 -> 预览 -> 确认 -> 发布 -> 等待。\n"
     "未加 --yes 时，交互终端会依次询问警告确认、同版本覆盖 codename 和最终发布确认。\n"
     "非交互发布需要 --yes；有警告时需要 --ack；同版本覆盖时需要 --typed <codename>。\n\n"
     "选项:\n"
     "  --upload <id>          使用已有上传而不是上传新文件\n"
     "  --preview <id>         发布已有预览\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n"
     "  --sets <i,j,...>       显式包集索引\n"
     "  --dry-run              上传并创建/显示预览后停止\n"
     "  --ack                  确认警告\n"
     "  --typed <codename>     确认同版本覆盖\n"
     "  --yes                  跳过最终确认提示\n"
     "  --non-interactive      绝不提示（别名 --script）；按需显式传入 --ack/--typed/--yes\n",
     "Usage:\n"
     "  rpp-client publish [upload/target/set options] <file>...\n"
     "  rpp-client publish --upload <upload-id> [target/set options] [options]\n"
     "  rpp-client publish --preview <preview-id> [options]\n\n"
     "Combined flow: upload -> preview -> confirmation -> publish -> wait.\n"
     "Without --yes, an interactive terminal is prompted for warnings, replacement\n"
     "confirmation (typing the codename), and the final publish confirmation.\n"
     "Non-interactive publishing requires --yes, plus --ack when warnings need\n"
     "acknowledgement and --typed <codename> for same-version replacement.\n\n"
     "Options:\n"
     "  --upload <id>          Use an existing upload instead of uploading files\n"
     "  --preview <id>         Publish an existing preview\n"
     "  --target <repo|codename[|component]>\n"
     "  --repo <name> --codename <name> [--component <name>]\n"
     "  --sets <i,j,...>       Explicit package-set indices\n"
     "  --dry-run              Upload and create/show the preview, then stop\n"
     "  --ack                  Acknowledge warnings\n"
     "  --typed <codename>     Confirm same-version replacement\n"
     "  --yes                  Skip the final confirmation prompt\n"
     "  --non-interactive      Never prompt on stdin (alias: --script); requires\n"
     "                         --ack/--typed/--yes where applicable\n"},
    {"c.help.job",
     "用法: rpp-client job <job-id> [--follow]\n\n"
     "显示任务。加 --follow 会轮询直到完成或失败，并把新日志输出到 stderr。\n",
     "Usage: rpp-client job <job-id> [--follow]\n\n"
     "Shows a job.  With --follow, polls until state is done or failed and streams\n"
     "new log output to stderr.\n"},
    {"c.help.sync",
     "用法:\n"
     "  rpp-client sync list\n"
     "  rpp-client sync show <name>\n"
     "  rpp-client sync packages <name> <package>...\n"
     "  rpp-client sync run <name>\n\n"
     "选择性同步任务在服务端 config.toml 的 [[sync]] 中配置。\n"
     "`sync packages` 会替换包列表（可用 name=version 固定版本）。\n"
     "`sync run` 启动任务、等待完成并显示结果上传。\n",
     "Usage:\n"
     "  rpp-client sync list\n"
     "  rpp-client sync show <name>\n"
     "  rpp-client sync packages <name> <package>...\n"
     "  rpp-client sync run <name>\n\n"
     "Selective sync jobs are configured as [[sync]] in the server's config.toml.\n"
     "`sync packages` replaces the package list (use name=version to pin a version).\n"
     "`sync run` starts the job, waits for completion and shows the resulting upload.\n"},
    {"c.help.repos",
     "用法: rpp-client repos\n\n列出已配置的仓库和发行版。\n",
     "Usage: rpp-client repos\n\nLists configured repositories and distributions.\n"},
    {"c.help.packages",
     "用法: rpp-client packages <repo> <codename> [component]\n\n"
     "列出某仓库组件的已发布包和 pool 文件。省略 component 时使用发行版的第一个组件。\n",
     "Usage: rpp-client packages <repo> <codename> [component]\n\n"
     "Lists published packages and pool files for a repository component.  If\n"
     "component is omitted, the distribution's first component is used.\n"},
    {"c.help.repo",
     "用法:\n"
     "  rpp-client repo export <repo> <codename> [--component C]\n"
     "  rpp-client repo clean  <repo> <codename> [--component C] [--confirm C]\n"
     "  rpp-client repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n"
     "  rpp-client repo override <repo> [--yes] <package>...\n\n"
     "维护操作在服务端异步执行。\n"
     "`export` 不需要确认。`clean` 和 `delete` 需要输入 codename；交互终端会提示输入，\n"
     "非交互使用需要 --confirm <codename>。`repo override` 会追加缺失的 conf/overrides\n"
     "条目，除 --yes 外会先确认。\n\n"
     "删除条目语法: [deb:|src:|source:]NAME[=VERSION]\n"
     "  hello=1.0-1          删除二进制包 hello 的 1.0-1 版本\n"
     "  hello                删除二进制包 hello 的所有版本\n"
     "  src:hello=1.0-1      删除源码包 hello 的 1.0-1 版本\n",
     "Usage:\n"
     "  rpp-client repo export <repo> <codename> [--component C]\n"
     "  rpp-client repo clean  <repo> <codename> [--component C] [--confirm C]\n"
     "  rpp-client repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n"
     "  rpp-client repo override <repo> [--yes] <package>...\n\n"
     "Maintenance operations run asynchronously on the server.\n"
     "`export` needs no confirmation.  `clean` and `delete` require typing the\n"
     "codename; interactive terminals prompt for it, non-interactive use requires\n"
     "--confirm <codename>.  `repo override` appends missing conf/overrides entries\n"
     "and prompts for confirmation unless --yes is given.\n\n"
     "Delete item syntax: [deb:|src:|source:]NAME[=VERSION]\n"
     "  hello=1.0-1          delete binary package hello version 1.0-1\n"
     "  hello                delete all versions of binary package hello\n"
     "  src:hello=1.0-1      delete source package hello version 1.0-1\n"},
    {"c.help.info",
     "用法: rpp-client info\n\n显示服务端版本、API 版本、功能和限制。\n",
     "Usage: rpp-client info\n\nShows server version, API version, features and limits.\n"},
};

const Ent* find_ent(std::string_view key) {
  for (const auto& e : kTable) {
    if (key == e.key) return &e;
  }
  return nullptr;
}

}  // namespace

std::string ctr_lang(std::string_view key, bool zh) {
  const Ent* e = find_ent(key);
  if (!e) return std::string(key);
  return zh ? e->zh : e->en;
}

std::string ctr(std::string_view key) {
  return ctr_lang(key, rpp::current_lang() == rpp::Lang::ZhCN);
}

}  // namespace rpp::client
