#include "pages.hpp"

namespace rpp::web {

std::string asset_css() {
  return R"CSS(
:root {
  color-scheme: light dark;
  --bg: #f4f6f8; --fg: #18212b; --muted: #68737f; --card: #ffffff; --line: #dde3e8;
  --accent: #1769aa; --accent-fg: #ffffff; --ok: #1b7f4b; --warn: #a15c00; --bad: #b3261e;
  --info: #1769aa; --code: #f0f3f6; --shadow: 0 1px 2px rgba(16,24,40,.06);
}
@media (prefers-color-scheme: dark) {
  :root { --bg:#0f1419; --fg:#e6edf3; --muted:#8b98a5; --card:#161d24; --line:#28323c;
    --accent:#4c9fe0; --accent-fg:#08131c; --ok:#5cc98a; --warn:#e0a44c; --bad:#f07b72;
    --info:#6db3e8; --code:#0c1116; --shadow:none; }
}
* { box-sizing: border-box; }
html, body { margin:0; padding:0; }
body { background:var(--bg); color:var(--fg); font:15px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI","Noto Sans","PingFang SC","Microsoft YaHei",sans-serif; }
a { color:var(--accent); text-decoration:none; }
a:hover { text-decoration:underline; }
.top { display:flex; align-items:center; gap:24px; padding:14px 24px; background:var(--card); border-bottom:1px solid var(--line); position:sticky; top:0; z-index:10; }
.brand a { font-weight:700; font-size:18px; color:var(--fg); letter-spacing:.2px; }
.brand span { font-weight:400; color:var(--muted); }
.top nav { display:flex; gap:6px; flex:1; }
.top nav a { color:var(--muted); padding:6px 10px; border-radius:7px; }
.top nav a.active, .top nav a:hover { color:var(--fg); background:var(--code); text-decoration:none; }
.lang { display:flex; gap:8px; font-size:13px; }
main { max-width:1120px; margin:24px auto 40px; padding:0 20px; }
footer { max-width:1120px; margin:0 auto 32px; padding:0 20px; color:var(--muted); font-size:12px; }
h1 { font-size:22px; margin:0 0 4px; } h2 { font-size:16px; margin:0 0 12px; }
p { margin:8px 0; }
.hero { display:flex; justify-content:space-between; align-items:flex-end; gap:24px; margin-bottom:18px; }
.hero h1 { font-size:28px; margin:0; } .hero p { color:var(--muted); margin:6px 0 0; max-width:640px; }
.stats { display:flex; gap:10px; }
.stats > div { background:var(--card); border:1px solid var(--line); border-radius:12px; padding:10px 14px; min-width:88px; text-align:center; }
.stats b { display:block; font-size:20px; } .stats span { color:var(--muted); font-size:12px; }
.stats.small { margin:14px 0; } .stats.small b { font-size:16px; }
.card { background:var(--card); border:1px solid var(--line); border-radius:14px; padding:18px 20px; margin-bottom:16px; box-shadow:var(--shadow); }
.card-head { display:flex; justify-content:space-between; align-items:flex-start; gap:16px; margin-bottom:10px; }
.card-head h1, .card-head h2 { margin:0; }
.row { display:flex; gap:10px; align-items:center; flex-wrap:wrap; margin-top:10px; }
.muted { color:var(--muted); }
.mono { font-family:ui-monospace,SFMono-Regular,"Cascadia Code",Menlo,Consolas,monospace; font-size:13px; }
.right { text-align:right; }
.button { display:inline-flex; align-items:center; justify-content:center; gap:6px; border:1px solid var(--line); background:var(--card); color:var(--fg); padding:8px 14px; border-radius:9px; cursor:pointer; font:inherit; line-height:1.2; }
.button:hover { background:var(--code); text-decoration:none; }
.button.primary { background:var(--accent); border-color:var(--accent); color:var(--accent-fg); }
.button.primary:hover { filter:brightness(1.08); }
.button.danger { color:var(--bad); border-color:var(--bad); }
.button.small { padding:4px 9px; font-size:13px; }
.button[disabled] { opacity:.45; cursor:not-allowed; }
.badge { display:inline-block; padding:2px 8px; border-radius:999px; font-size:12px; background:var(--code); color:var(--muted); }
.badge.ok { color:var(--ok); background:color-mix(in srgb, var(--ok) 12%, transparent); }
.badge.warn { color:var(--warn); background:color-mix(in srgb, var(--warn) 13%, transparent); }
.badge.bad { color:var(--bad); background:color-mix(in srgb, var(--bad) 13%, transparent); }
.badge.info { color:var(--info); background:color-mix(in srgb, var(--info) 13%, transparent); }
.chips { display:flex; gap:8px; flex-wrap:wrap; margin-top:8px; }
.chip { border:1px solid var(--line); background:var(--code); padding:3px 9px; border-radius:999px; font-size:13px; }
table { width:100%; border-collapse:collapse; margin-top:8px; }
th, td { text-align:left; padding:8px 8px; border-bottom:1px solid var(--line); vertical-align:top; }
th { color:var(--muted); font-weight:600; font-size:12px; text-transform:uppercase; letter-spacing:.03em; }
tr:last-child td { border-bottom:0; }
.drop { display:flex; flex-direction:column; align-items:center; justify-content:center; gap:6px; padding:34px 18px; border:1.5px dashed var(--line); border-radius:12px; background:var(--code); cursor:pointer; text-align:center; }
.drop.drag { border-color:var(--accent); background:color-mix(in srgb, var(--accent) 10%, var(--code)); }
.drop input { display:none; }
.drop-title { font-weight:600; }
.file-list { font-size:13px; color:var(--muted); }
.file-list div { margin-top:2px; }
.progress { height:7px; background:var(--code); border-radius:999px; overflow:hidden; margin-top:12px; }
.progress > div { height:100%; width:0; background:var(--accent); transition:width .2s ease; }
.field { display:flex; flex-direction:column; gap:6px; margin:14px 0; max-width:720px; }
.field > span { color:var(--muted); font-size:13px; }
input[type=text], select { padding:9px 11px; border:1px solid var(--line); border-radius:9px; background:var(--card); color:var(--fg); font:inherit; }
input[type=text] { max-width:420px; }
textarea { padding:9px 11px; border:1px solid var(--line); border-radius:9px; background:var(--card); color:var(--fg); font:inherit; width:100%; min-height:120px; resize:vertical; }
select { max-width:100%; }
.check { display:flex; gap:9px; align-items:flex-start; margin:9px 0; }
.actions { display:flex; gap:10px; flex-wrap:wrap; margin-top:16px; }
.alert { border-radius:10px; padding:11px 13px; margin:12px 0; border:1px solid var(--line); background:var(--code); }
.alert.bad { border-color:color-mix(in srgb, var(--bad) 45%, var(--line)); color:var(--bad); }
.alert.warn { border-color:color-mix(in srgb, var(--warn) 45%, var(--line)); color:var(--warn); }
.alert.info { border-color:color-mix(in srgb, var(--info) 40%, var(--line)); }
.flash { max-width:1120px; margin:16px auto -8px; padding:10px 16px; border-radius:10px; background:color-mix(in srgb, var(--info) 12%, var(--card)); border:1px solid var(--line); }
.crumbs { color:var(--muted); font-size:13px; margin:0 0 10px; }
.issues .issue { border-left:3px solid var(--line); padding:7px 12px; margin:8px 0; background:var(--code); border-radius:0 8px 8px 0; }
.issues .issue.bad { border-left-color:var(--bad); } .issues .issue.warn { border-left-color:var(--warn); } .issues .issue.ok { border-left-color:var(--ok); }
.diff { border:1px solid var(--line); border-radius:10px; padding:9px 10px; background:var(--code); font-size:13px; overflow-x:auto; }
.diff-row { display:flex; gap:9px; padding:2px 0; white-space:nowrap; }
.diff-row .sym { width:12px; font-family:ui-monospace,monospace; font-weight:700; }
.diff-row .sym.add { color:var(--ok); } .diff-row .sym.mod { color:var(--warn); }
.diff-row .name { font-family:ui-monospace,monospace; }
.diff-row .meta { color:var(--muted); }
pre.log { background:var(--code); border:1px solid var(--line); border-radius:10px; padding:12px; overflow:auto; max-height:420px; white-space:pre-wrap; word-break:break-word; font-size:12.5px; }
pre.log.tall { min-height:220px; max-height:60vh; }
.files { margin:6px 0; padding-left:18px; } .files li { margin:3px 0; display:flex; justify-content:space-between; gap:16px; }
.repo { border-top:1px solid var(--line); padding-top:12px; margin-top:14px; }
.repo:first-of-type { border-top:0; margin-top:0; padding-top:0; }
.repo-head { display:flex; gap:12px; align-items:baseline; flex-wrap:wrap; }
details { margin-top:10px; } summary { cursor:pointer; color:var(--muted); }
@media (max-width:760px) {
  .top { flex-wrap:wrap; gap:10px; padding:12px 16px; } .top nav { order:3; width:100%; overflow:auto; }
  .hero { flex-direction:column; align-items:flex-start; } main { padding:0 12px; }
  .card { padding:14px; } th, td { padding:7px 5px; }
}
)CSS";
}

std::string asset_js() {
  return R"JS(
(function(){
  const $ = (s, r) => (r || document).querySelector(s);
  const $$ = (s, r) => Array.from((r || document).querySelectorAll(s));

  // ---- upload form ------------------------------------------------------
  const form = $('#upload-form');
  if (form) {
    const input = $('#files');
    const drop = $('#drop');
    const list = $('#file-list');
    const bar = $('#progress-bar');
    const text = $('#progress-text');
    const renderFiles = () => {
      if (!list || !input) return;
      list.textContent = '';
      const files = Array.from(input.files || []);
      const max = Number(form.dataset.max || 2048) * 1024 * 1024;
      let total = 0;
      files.forEach(f => {
        total += f.size;
        const d = document.createElement('div');
        d.textContent = f.name + ' · ' + (f.size / 1024 / 1024).toFixed(1) + ' MiB';
        list.appendChild(d);
      });
      if (total > max) {
        list.appendChild(Object.assign(document.createElement('div'),
          {className:'bad', textContent: form.dataset.overLimit || 'upload exceeds size limit'}));
      }
    };
    if (input) input.addEventListener('change', renderFiles);
    if (drop) {
      ['dragenter','dragover'].forEach(ev => drop.addEventListener(ev, e => {
        e.preventDefault(); drop.classList.add('drag');
      }));
      ['dragleave','drop'].forEach(ev => drop.addEventListener(ev, e => {
        e.preventDefault(); drop.classList.remove('drag');
      }));
      drop.addEventListener('drop', e => {
        if (input && e.dataTransfer.files.length) { input.files = e.dataTransfer.files; renderFiles(); }
      });
    }
    form.addEventListener('submit', function(e){
      if (!input || !input.files.length || !window.XMLHttpRequest) return;
      e.preventDefault();
      const max = Number(form.dataset.max || 2048) * 1024 * 1024;
      let total = 0; Array.from(input.files).forEach(f => total += f.size);
      if (total > max) { if (text) text.textContent = form.dataset.overLimit || 'upload exceeds size limit'; return; }
      const data = new FormData(form);
      const xhr = new XMLHttpRequest();
      xhr.open('POST', form.action);
      xhr.setRequestHeader('X-Requested-With', 'XMLHttpRequest');
      xhr.upload.onprogress = ev => {
        if (!ev.lengthComputable) return;
        const pct = Math.round(ev.loaded / ev.total * 100);
        if (bar) bar.style.width = pct + '%';
        if (text) text.textContent = pct + '%';
      };
      xhr.onload = () => {
        let res = null;
        try { res = JSON.parse(xhr.responseText); } catch (_) {}
        if (xhr.status >= 200 && xhr.status < 300 && res && res.redirect) {
          location.href = res.redirect;
        } else {
          if (text) text.textContent = (res && res.error) ||
            ((form.dataset.uploadFailed || 'upload failed') + ' (HTTP ' + xhr.status + ')');
        }
      };
      xhr.onerror = () => { if (text) text.textContent = form.dataset.networkError || 'network error'; };
      xhr.send(data);
    });
  }

  // ---- typed confirmation ----------------------------------------------
  $$('form[data-typed]').forEach(f => {
    const typed = f.querySelector('input[name=typed]');
    if (!typed) return;
    const expected = f.dataset.typed;
    const buttons = $$('button[type=submit]', f);
    const sync = () => {
      const ok = typed.value === expected;
      buttons.forEach(b => {
        const action = (b.value || '').toLowerCase();
        if (action === 'export') return;
        if (b.dataset.blocked === '1') { b.disabled = true; return; }
        b.disabled = !ok;
      });
    };
    typed.addEventListener('input', sync);
    sync();
  });

  // ---- job polling ------------------------------------------------------
  const jobPage = $('#job-page');
  if (jobPage) {
    const id = jobPage.dataset.job;
    const next = jobPage.dataset.next || '';
    const stateEl = $('#job-state');
    const stateLabels = {
      queued: jobPage.dataset.stateQueued || 'queued',
      running: jobPage.dataset.stateRunning || 'running',
      done: jobPage.dataset.stateDone || 'done',
      failed: jobPage.dataset.stateFailed || 'failed'
    };
    const logEl = $('#job-log');
    const bar = $('#job-progress');
    const errEl = $('#job-error');
    let redirected = false;
    const tick = async () => {
      try {
        const r = await fetch('/api/jobs/' + encodeURIComponent(id), {cache:'no-store'});
        if (!r.ok) return;
        const j = await r.json();
        if (stateEl) { stateEl.textContent = stateLabels[j.state] || j.state; stateEl.className = 'badge ' + (j.state === 'failed' ? 'bad' : (j.state === 'done' ? 'ok' : 'info')); }
        if (logEl) logEl.textContent = j.log || '';
        if (bar) bar.style.width = (j.progress || 0) + '%';
        if (errEl) { errEl.hidden = !j.error; errEl.textContent = j.error || ''; }
        if (j.state === 'done' || j.state === 'failed') {
          if (!redirected && next && j.state === 'done') {
            redirected = true;
            setTimeout(() => { location.href = next; }, 700);
          }
          return;  // terminal state: no more polling
        }
      } catch (_) {}
      setTimeout(tick, 900);
    };
    tick();
  }

  // ---- select-all helpers ----------------------------------------------
  $$('input[data-select-all]').forEach(master => {
    master.addEventListener('change', () => {
      $$(master.dataset.selectAll).forEach(c => { c.checked = master.checked; });
    });
  });
})();
)JS";
}

}  // namespace rpp::web
