# rpp-release-tool HTTP API v1

`/api/v1/*` is a versioned JSON API served by the same optional `--web`
process as the browser UI. It shares the configured upload directory, preview
cache, asynchronous job manager, repository state and publish pipeline with
the HTML UI.

The API is additive: existing HTML routes, `/healthz` and the legacy
`/api/jobs/{id}` endpoint keep their previous behaviour. Future v1 changes
will be additive and backwards compatible.

## Deployment and authentication

The process has **no built-in authentication**, matching the browser UI. It
is designed to run behind the same deployment boundary as the rest of `--web`:

- loopback TCP (`[web].listen = "127.0.0.1:8787"`), optionally behind a
  reverse proxy that authenticates clients;
- a Unix socket with filesystem permissions or systemd socket activation;
- or another trusted local transport.

Do not expose the listening address directly to untrusted networks. API POST
requests do not require a CSRF token (they do not use browser cookies); the
HTML forms keep their CSRF protection. No CORS headers are emitted because the
intended client is a native Linux CLI/TUI client, not a browser application.

## Conventions

- Response bodies are UTF-8 JSON with
  `Content-Type: application/json; charset=utf-8`.
- Timestamps are ISO-8601 UTC strings, for example `2026-12-24T12:00:00Z`.
- File sizes are integers in bytes.
- Enum values are lowercase (`queued`, `running`, `done`, `failed`,
  `uploaded`, `extracting`, `ready`, `published`, `syncing`, `blocked`,
  `warn`, `ok`, `added`, `modified`, `unchanged`, ...).
- A publish target is an object:
  `{"repo":"spark","codename":"trixie","component":"main"}`.
- JSON request bodies use `Content-Type: application/json`. Requests that
  accept an empty/optional body may omit both the body and `Content-Type`.
- Asynchronous actions return `202 Accepted` with a `job_id` (and usually an
  `upload_id`). Poll `GET /api/v1/jobs/{id}` until `state` is `done` or
  `failed`.
- Uploads remain `multipart/form-data` with one or more `files` fields.

### Errors

Every API error uses one envelope:

```json
{
  "error": {
    "code": "ack_required",
    "message": "confirmation required",
    "details": {}
  }
}
```

`code` is a stable English identifier; `message` is human-readable.
`details` is omitted when empty. Status codes:

| HTTP | Meaning | Typical codes |
|---|---|---|
| 400 | invalid input, malformed JSON, bad target | `invalid_argument`, `invalid_json`, `target_invalid`, `repo_config_error`, `invalid_action` |
| 404 | missing/expired resource or unknown route | `not_found`, `upload_not_found`, `preview_not_found`, `job_not_found`, `repo_not_found`, `sync_job_not_found`, `target_invalid` |
| 405 | unsupported method for the route | `method_not_allowed` |
| 409 | operation blocked, ambiguous target, or not ready | `target_ambiguous`, `preview_blocked` |
| 413 | request/upload too large | `request_too_large`, `upload_too_large` |
| 415 | wrong request media type | `unsupported_media_type` |
| 422 | confirmation or a required choice is missing | `ack_required`, `confirmation_required`, `no_sets_selected`, `empty_packages`, `no_items` |
| 500 | internal failure | `internal_error`, `upload_dir_error`, `upload_store_failed`, `upload_meta_failed`, `config_save_failed`, `override_write_failed`, ... |

405 responses include an `Allow` header. 202 responses include a `Location`
header pointing at the job.

## Endpoints

### Service info

`GET /api/v1/info`

```json
{
  "name": "rpp-release-tool",
  "version": "0.5.0",
  "api_version": 1,
  "features": ["publish", "sync", "repo"],
  "limits": {
    "max_upload_bytes": 2147483648,
    "max_extract_bytes": 8589934592,
    "max_files": 100000
  }
}
```

`GET /api/v1/health` returns `{"ok":true}` and is a convenient API-shaped
liveness check.

### Repositories

`GET /api/v1/repos` lists all configured repositories and their distributions
parsed from each repository's `conf/distributions`:

```json
{
  "repos": [
    {
      "name": "spark",
      "default": true,
      "error": "",
      "distributions": [
        {
          "codename": "trixie",
          "suite": "trixie",
          "components": ["main"],
          "architectures": ["amd64", "arm64", "source"]
        }
      ]
    }
  ]
}
```

If a repository configuration file cannot be parsed, `error` contains the
parse error and `distributions` is empty.

`GET /api/v1/repos/{repo}/{codename}/{component}/packages`

The component segment may be omitted (`GET /api/v1/repos/{repo}/{codename}/packages`)
to use the distribution's first component. The response contains the current
published package index and pool files:

```json
{
  "ok": true,
  "repo": "spark",
  "codename": "trixie",
  "component": "main",
  "architectures": ["amd64", "arm64", "source"],
  "error": "",
  "items": [
    {"source": true,  "name": "hello", "version": "1.0-1", "archs": []},
    {"source": false, "name": "hello", "version": "1.0-1", "archs": ["amd64"]}
  ],
  "pool": [
    {"name": "hello_1.0-1_amd64.deb", "path": "pool/main/h/hello/hello_1.0-1_amd64.deb",
     "sha256": "...", "size": 1234}
  ]
}
```

`ok` is `false` and `error` explains the problem when the repository index
cannot be read; the HTTP status is still 200 so clients can display the
partially available target information.

`POST /api/v1/repos/{repo}/overrides`

Appends missing `conf/overrides` entries (`<package> optional misc`). Existing
entries are returned in `skipped`; newly written packages are returned in
`added`.

```json
{"packages": ["hello", "world"]}
```

Response: `{"added":["hello","world"],"skipped":[]}`.

Overrides are the one confirmed exception to the rule that repository writes
go through reprepro; the manual override flow is the same as the HTML UI.

`POST /api/v1/repos/{repo}/{codename}/{component}/manage`

Starts a repository maintenance job. `action` is one of:

- `export`: re-export and sign indexes (`reprepro export`); no confirmation
  needed and `items` is ignored.
- `delete`: remove selected packages and export; requires `confirm` equal to
  the codename and at least one item.
- `clean`: delete unreferenced pool files (`deleteunreferenced`); requires
  `confirm` equal to the codename and `items` is ignored.

Each item is `{"type":"deb"|"source","name":"hello","version":"1.0-1"}`
(`version` may be empty). Providing `version` deletes only that exact version
of the package (for a `deb` this applies to the binary package in the selected
component; for a `source` it is passed to `reprepro removesrc`). Example:

```json
{
  "action": "delete",
  "confirm": "trixie",
  "items": [{"type": "deb", "name": "hello", "version": "1.0-1"}]
}
```

Response `202`:

```json
{"job_id":"...","result_url":"/repo/spark/trixie/main"}
```

The dangerous operations reject missing or incorrect confirmation with
`422 confirmation_required`; an empty delete list returns `422 no_items`.
The job runs with the same global publish lock as HTML/TUI operations.

### Uploads

`GET /api/v1/uploads` returns `{"uploads":[summary, ...]}` (newest first as
listed by the upload store). A summary is:

```json
{
  "id": "a1b2c3d4",
  "created_at": "2026-12-24T12:00:00Z",
  "status": "ready",
  "error": "",
  "bytes": 12345,
  "files": 3,
  "archives": 1,
  "target_pinned": {"repo":"spark","codename":"trixie","component":"main"},
  "sync": null
}
```

`target_pinned` is `null` for ordinary uploads and an object for uploads pinned
by a selective sync or upload target. `sync` is the producing config job name
or `null`.

`POST /api/v1/uploads`

`multipart/form-data` with one or more `files` parts (maximum 64 files per
request). Optional target fields pin the destination: either the form field
`target` in `repo|codename|component` form, or the separate fields
`target_repo`, `target_codename`, `target_component` (component defaults to the
distributions' first component). Invalid targets return `400 target_invalid`.
Upload extraction runs asynchronously.

Response `202`:

```json
{
  "upload_id": "a1b2c3d4",
  "job_id": "e5f6...",
  "status": "extracting",
  "target": {"repo":"spark","codename":"trixie","component":"main"}
}
```

`target` is present only when one was supplied.

Example with curl:

```bash
curl -sS -F 'files=@hello_1.0-1_amd64.deb' \
  -F 'target_repo=spark' -F 'target_codename=trixie' -F 'target_component=main' \
  http://127.0.0.1:8787/api/v1/uploads
```

`GET /api/v1/uploads/{id}` returns the summary plus scan results:

```json
{
  "id": "a1b2c3d4",
  "status": "ready",
  "archives": [{"name":"bundle.tgz","size":12345}],
  "artifacts": {"debs": 2, "dscs": 1, "changes": 0},
  "have_artifacts": true,
  "targets": [
    {"repo":"spark","codename":"trixie","component":"main",
     "archs":["amd64"],"score":10,"best":true}
  ],
  "best_target": {"repo":"spark","codename":"trixie","component":"main"},
  "ambiguous": false,
  "infer_ok": true,
  "infer_error": "",
  "sets": [
    {
      "index": 0,
      "source": "hello",
      "version": "1.0-1",
      "archs": ["amd64"],
      "dscs": 1,
      "debs": 1,
      "status": "upgrade",
      "repo_version": "0.9-1",
      "selected": true,
      "superseded": false
    }
  ],
  "fixes": [
    {"id":"...","kind":"...","title":"...","detail":"...","selected":true}
  ]
}
```

`sets[].status` is `new`, `upgrade`, `downgrade` or `same`. Only sets whose
`selected` flag is true are included in the smart default preview. `fixes`
lists optional smart fixes for duplicate or conflicting artifacts.

`POST /api/v1/uploads/{id}/fixes`

Applies selected smart fixes inside the upload directory (for example moving
duplicate `.dsc` files to `rejected/`). Request:
`{"fix_ids":["..."]}`. Response: `{"applied":["..."],"log":"..."}`.
Unknown IDs are ignored. Fixes never touch the repository.

### Previews and publishing

`GET /api/v1/previews` lists active previews (`{"previews":[summary, ...]}`,
newest first). Each summary contains `id`, `upload_id`, `created_at`,
`expires_at`, `target`, `blocked`, `needs_ack` and `replace`; it is used by the
interactive `rpp-client` selectors.

`POST /api/v1/uploads/{id}/previews`

Creates a single-use publish preview. The body is optional; an empty body or
`{}` uses the upload's pinned target if present, otherwise target inference,
and the smart default set selection.

```json
{
  "target": {"repo":"spark","codename":"trixie","component":"main"},
  "sets": [0]
}
```

- Omit `target` (or send `null`) to infer it. If the upload carries a pinned
  target, the pin wins. An ambiguous inference returns `409 target_ambiguous`;
  an invalid or non-matching target returns `400 target_invalid`.
- Omit `sets` to use the smart default selection (new/upgrade sets, newest
  version, ignoring superseded duplicates). An empty array returns
  `422 no_sets_selected`; an explicit list must contain non-negative integer
  set indices and selects exactly those sets.

Response `201 Created` with `Location: /api/v1/previews/{id}`:

```json
{
  "id": "preview...",
  "upload_id": "a1b2c3d4",
  "created_at": "2026-12-24T12:00:00Z",
  "expires_at": "2026-12-24T13:00:00Z",
  "target": {"repo":"spark","codename":"trixie","component":"main"},
  "blocked": false,
  "needs_ack": true,
  "replace": false,
  "allow_replace": false,
  "warnings": ["missing source package ..."],
  "issues": [
    {"severity":"warn","code":"...","message":"...","detail":"...","file":"..."}
  ],
  "diff": {
    "added": 0,
    "modified": 0,
    "unchanged": 0,
    "tree": [
      {"kind":"codename","name":"trixie","meta":"","change":"modified","children":[]}
    ]
  },
  "commands": [
    {"display":"reprepro ...","argv":["reprepro","..."],"destructive":false}
  ],
  "override_packages": []
}
```

`issues[].severity` is `block`, `warn` or `ok`. `blocked` means publishing is
forbidden (blocking checks or a same-version replacement when
`allow_replace` is disabled). `needs_ack` means the caller must send
`"ack": true` to acknowledge warnings. `replace` means a same-version
replacement will happen and the caller must send the target codename in
`typed`.

Previews expire one hour after creation and are not persisted across server
restarts.

`GET /api/v1/previews/{id}` returns the same preview object, or
`404 preview_not_found` when missing/expired.

`POST /api/v1/previews/{id}/publish`

```json
{"ack": true, "typed": "trixie"}
```

- `ack` is a boolean; required `true` when `needs_ack` is true.
- `typed` must equal the target codename when `replace` is true.
- Validation happens **before** consuming the preview: a missing acknowledgement
  or wrong typed codename returns `422` (`ack_required` or
  `confirmation_required`) and leaves the preview usable.
- A blocked preview returns `409 preview_blocked`.
- A missing/expired preview returns `404 preview_not_found`.
- On success the preview is consumed immediately (single use) and the publish
  job runs asynchronously.

Response `202`:

```json
{"job_id":"...","upload_id":"a1b2c3d4"}
```

### Jobs

`GET /api/v1/jobs` lists recent jobs (`{"jobs":[summary, ...]}`, newest first).
Each summary contains `id`, `kind`, `state`, `progress`, `error`, `created_at`
and `result` (when present); it is used by the interactive client selectors.

`GET /api/v1/jobs/{id}`

```json
{
  "id": "e5f6...",
  "kind": "publish",
  "state": "running",
  "progress": 70,
  "log": "...",
  "error": "",
  "created_at": "2026-12-24T12:00:00Z",
  "result": {"url": "/uploads/a1b2c3d4", "upload_id": "a1b2c3d4"}
}
```

`kind` is `extract`, `sync`, `publish` or `maintenance`. `state` is `queued`,
`running`, `done` or `failed`. `result` is `null` until a result URL is
available; when the URL refers to an upload, `upload_id` is also provided.
Logs are capped (the newest ~64 KiB is returned) to bound response size.

### Sync

`GET /api/v1/sync` returns `{"jobs":[sync_job, ...]}` and
`GET /api/v1/sync/{name}` returns one configured sync job:

```json
{
  "name": "sid-extra",
  "uri": "http://mirror.example/debian",
  "suite": "sid",
  "components": ["main"],
  "architectures": ["amd64"],
  "packages": ["hello"],
  "include_source": true,
  "trusted": false,
  "target": {"repo":"spark","codename":"trixie","component":"main"}
}
```

`target` is `null` when the sync job does not pin a target repository.

`POST /api/v1/sync/{name}/packages`

Replaces the job's package list and saves `config.toml`:

```json
{"packages": ["hello", "world=2.0-1"]}
```

Returns `200` with the updated sync job object. Empty lists return
`422 empty_packages`. Package names must not be empty, contain whitespace or
control characters, or start with `-`.

`POST /api/v1/sync/{name}/run`

Starts a selective sync job (body optional). It downloads only the configured
packages using a private temporary apt configuration and creates an upload
directory, reusing the normal scan/preview/publish flow. The upload's target
is pinned from `target_repo`/`target_codename`/`target_component` when present,
so a later preview without an explicit target uses that pin.

Response `202`:

```json
{
  "job_id": "...",
  "upload_id": "f1e2d3c4",
  "target": {"repo":"spark","codename":"trixie","component":"main"}
}
```

`target` may be `null` if no target was configured. Missing jobs return
`404 sync_job_not_found`; missing `apt-get` returns `400 apt_unavailable`; an
empty package list returns `422 empty_packages`.

## Compatibility notes

- All routes above live under `/api/v1/`; unknown paths return the JSON error
  envelope with `404 not_found`.
- Existing `GET /healthz` (`{"ok":true}`) and `GET /api/jobs/{id}` keep their
  legacy response format for older HTML UI clients.
- The HTML UI's POST routes still require CSRF tokens; API POST routes do not.
- API writes are restricted to the same boundaries as the UI: uploads and
  previews live in the configured upload directory; repository changes go
  through reprepro, except the explicitly confirmed `conf/overrides` append
  endpoint.
