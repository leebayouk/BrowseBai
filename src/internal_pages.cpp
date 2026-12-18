#include "internal_pages.hpp"
#include "core_logic.hpp"

#include <sstream>

namespace browsebai {

namespace {

constexpr const char* kSharedCss = R"CSS(
*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,-apple-system,sans-serif}
:root{--bg:#0e121a;--panel:#141a24;--card:#182030;--border:#253044;--accent:#38bdf8;--accent-hover:#7dd3fc;--ok:#10b981;--warn:#f59e0b;--danger:#e11d48;--text:#e2e8f0;--muted:#94a3b8}
body{background:var(--bg);color:var(--text);min-height:100vh;line-height:1.45}
a{color:var(--accent);text-decoration:none}
.topbar{position:sticky;top:0;z-index:10;background:rgba(14,18,26,.94);backdrop-filter:blur(10px);border-bottom:1px solid var(--border);display:flex;align-items:center;justify-content:space-between;padding:12px 24px;gap:16px}
.brand{font-size:18px;font-weight:700;letter-spacing:.3px;display:flex;align-items:center;gap:8px;cursor:pointer}
.brand span{color:var(--accent)}
.nav{display:flex;gap:6px;flex-wrap:wrap}
.nav button{background:transparent;color:var(--muted);border:1px solid transparent;border-radius:9px;padding:7px 13px;font-size:13px;font-weight:500;cursor:pointer;transition:.15s;display:inline-flex;align-items:center;gap:6px}
.nav button:hover{background:var(--card);color:var(--text)}
.nav button.active{background:var(--card);color:var(--accent);border-color:var(--border)}
.container{max-width:960px;margin:28px auto;padding:0 24px 48px}
.page-head{display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:12px;margin-bottom:20px}
.page-head h1{font-size:22px;font-weight:700}
.sub{color:var(--muted);font-size:13px;margin-top:2px}
.banner{background:#122536;border:1px solid #1e4b6e;color:#bae6fd;border-radius:10px;padding:10px 14px;margin-bottom:18px;font-size:13px;display:none}
.banner.show{display:block}
.card{background:var(--panel);border:1px solid var(--border);border-radius:14px;padding:18px 20px;margin-bottom:16px}
.card h2{font-size:15px;font-weight:600;margin-bottom:12px;color:#f8fafc;display:flex;align-items:center;justify-content:space-between;gap:10px}
.row{display:flex;align-items:center;justify-content:space-between;gap:16px;padding:11px 0;border-top:1px solid rgba(37,48,68,.55)}
.row:first-of-type{border-top:none;padding-top:2px}
.row-title{font-size:14px;font-weight:500}
.row-desc{font-size:12px;color:var(--muted);margin-top:2px}
.btn{background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:9px;padding:8px 14px;font-size:13px;font-weight:500;cursor:pointer;transition:.15s;display:inline-flex;align-items:center;gap:6px}
.btn:hover{border-color:var(--accent);color:#fff}
.btn.primary{background:var(--accent);color:#0b111a;border-color:var(--accent);font-weight:600}
.btn.primary:hover{background:var(--accent-hover)}
.btn.ok{background:var(--ok);color:#052e1e;border-color:var(--ok);font-weight:600}
.btn.danger{background:transparent;color:#fda4af;border-color:#4c1d2b}
.btn.danger:hover{background:var(--danger);color:#fff;border-color:var(--danger)}
.pills{display:flex;gap:8px;flex-wrap:wrap}
.pill{background:var(--card);color:var(--muted);border:1px solid var(--border);border-radius:999px;padding:6px 14px;font-size:12.5px;font-weight:500;cursor:pointer;transition:.15s}
.pill:hover{color:var(--text);border-color:var(--accent)}
.pill.active{background:rgba(56,189,248,.16);color:var(--accent);border-color:var(--accent)}
.switch{position:relative;width:44px;height:24px;flex-shrink:0}
.switch input{opacity:0;width:0;height:0}
.slider{position:absolute;inset:0;background:#263145;border-radius:999px;cursor:pointer;transition:.18s}
.slider:before{content:'';position:absolute;width:18px;height:18px;left:3px;top:3px;background:#cbd5e1;border-radius:50%;transition:.18s}
.switch input:checked+.slider{background:var(--accent)}
.switch input:checked+.slider:before{transform:translateX(20px);background:#0b111a}
.input-row{display:flex;gap:8px;width:100%;flex-wrap:wrap}
input[type=text],select{background:var(--card);border:1px solid var(--border);border-radius:9px;padding:8px 12px;color:var(--text);font-size:13px;outline:none}
input[type=text]{flex:1;min-width:220px}
input[type=text]:focus,select:focus{border-color:var(--accent)}
.list-item{display:flex;align-items:center;justify-content:space-between;gap:12px;background:var(--panel);border:1px solid var(--border);border-radius:12px;padding:12px 16px;margin-bottom:10px}
.list-main{min-width:0;flex:1}
.list-title{font-size:14px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;display:flex;align-items:center;gap:8px}
.list-url{font-size:12px;color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:2px}
.badge{font-size:11px;font-weight:600;padding:2px 8px;border-radius:999px;background:rgba(56,189,248,.15);color:var(--accent);border:1px solid rgba(56,189,248,.3)}
.badge.ok{background:rgba(16,185,129,.15);color:var(--ok);border-color:rgba(16,185,129,.3)}
.badge.muted{background:var(--card);color:var(--muted);border-color:var(--border)}
.actions{display:flex;gap:8px;flex-shrink:0;flex-wrap:wrap}
.empty{text-align:center;color:var(--muted);padding:34px 16px;background:var(--panel);border:1px dashed var(--border);border-radius:14px;font-size:13.5px}
.prog{height:6px;background:var(--card);border-radius:999px;overflow:hidden;margin-top:8px}
.prog>div{height:100%;background:var(--accent);transition:width .2s}
.prog.done>div{background:var(--ok)}
)CSS";

std::string TopNavHtml(std::string_view active_key) {
    auto btn = [&](std::string_view key, std::string_view url, std::string_view label) {
        std::string cls = (active_key == key) ? " class='active'" : "";
        return "<button" + cls + " onclick=\"send('nav','" + std::string(url) + "')\">" + std::string(label) + "</button>";
    };
    return "<header class='topbar'>"
           "<div class='brand' onclick=\"send('nav','browsebai://newtab')\">Browse<span>Bai</span></div>"
           "<nav class='nav'>" +
           btn("settings", "browsebai://settings", "Settings") +
           btn("extensions", "browsebai://extensions", "Extensions") +
           btn("bookmarks", "browsebai://bookmarks", "Bookmarks") +
           btn("history", "browsebai://history", "History") +
           btn("downloads", "browsebai://downloads", "Downloads") +
           "</nav></header>";
}

std::string SharedBridgeScript(const UiPageSnapshot& snap) {
    return "<script>let STATE=" + SerializeSnapshotJson(snap) + ";"
           "function send(action,value=''){if(window.chrome&&window.chrome.webview){window.chrome.webview.postMessage(action+'|'+value);}}"
           "function esc(s){return String(s==null?'':s).replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
           "window.__bbUpdate=function(next){STATE=next;if(typeof render==='function')render();};"
           "</script>";
}

std::string BuildNewTabPage(const UiPageSnapshot& snap) {
    const std::string eng_name(GetSearchEngineName(snap.search_engine));
    const std::string eng_tpl(GetSearchEngineTemplate(snap.search_engine));
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>New Tab - BrowseBai</title><style>"
      << kSharedCss
      << ".hero{min-height:100vh;display:flex;flex-direction:column;align-items:center;justify-content:center;padding:28px 24px}"
      << ".hero-brand{font-size:40px;font-weight:800;letter-spacing:.4px;margin-bottom:4px}.hero-brand span{color:var(--accent)}"
      << ".search-box{width:100%;max-width:660px;display:flex;background:var(--panel);border:1px solid var(--border);border-radius:16px;padding:6px 10px;margin:20px 0 24px;box-shadow:0 8px 24px rgba(0,0,0,.22)}"
      << ".search-box:focus-within{border-color:var(--accent)}"
      << ".search-box input{background:transparent;border:none;font-size:15px;padding:8px 10px;min-width:0}"
      << ".section-lbl{width:100%;max-width:660px;font-size:11px;font-weight:600;text-transform:uppercase;letter-spacing:.8px;color:var(--muted);margin:8px 0 10px}"
      << ".nav-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(120px,1fr));gap:10px;width:100%;max-width:660px;margin-bottom:20px}"
      << ".nav-tile{background:var(--panel);border:1px solid var(--border);border-radius:13px;padding:14px 10px;display:flex;flex-direction:column;align-items:center;gap:7px;color:var(--text);font-size:12.5px;font-weight:600;cursor:pointer;transition:.15s}"
      << ".nav-tile:hover{border-color:var(--accent);background:var(--card);transform:translateY(-1px)}"
      << ".nav-tile svg{width:24px;height:24px;stroke:var(--accent);fill:none;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}"
      << ".nav-tile small{font-size:10.5px;font-weight:400;color:var(--muted)}"
      << ".dials{display:grid;grid-template-columns:repeat(auto-fit,minmax(116px,1fr));gap:10px;width:100%;max-width:660px}"
      << ".dial{background:var(--panel);border:1px solid var(--border);border-radius:12px;padding:11px 12px;display:flex;align-items:center;justify-content:center;gap:8px;color:var(--text);font-size:13px;font-weight:500;cursor:pointer;transition:.15s}.dial svg{width:18px;height:18px;flex-shrink:0}"
      << ".dial:hover{border-color:var(--accent);background:var(--card)}"
      << ".detect-bar{width:100%;max-width:660px;background:#122536;border:1px solid #1e4b6e;border-radius:12px;padding:12px 16px;margin-bottom:18px;display:none;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}"
      << ".detect-bar.show{display:flex}"
      << "</style></head><body><div class='hero'>"
      << "<div class='hero-brand'>Browse<span>Bai</span></div>"
      << "<div class='sub'>Ultra-light &bull; " << HtmlEscape(eng_name) << " &bull; <span id='tab-meta'></span></div>"
      << "<form class='search-box' id='sf'><input id='q' type='text' placeholder='Search with "
      << HtmlEscape(eng_name) << " or enter URL...' autofocus><button class='btn primary' type='submit'>Search</button></form>"
      << "<div id='detect-bar' class='detect-bar'><div id='detect-text' style='font-size:13px'></div>"
      << "<div class='actions'><button class='btn primary' onclick=\"send('nav','browsebai://extensions')\">Review Extensions</button></div></div>"
      << "<div class='section-lbl'>Quick Navigation</div>"
      << "<div class='nav-grid'>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://bookmarks')\"><svg viewBox='0 0 24 24'><path d='M19 21l-7-5-7 5V5a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2z'/></svg><span>Bookmarks</span><small>Ctrl+B</small></button>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://history')\"><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9'/><polyline points='12 7 12 12 15 15'/></svg><span>History</span><small>Ctrl+H</small></button>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://downloads')\"><svg viewBox='0 0 24 24'><path d='M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4'/><polyline points='7 10 12 15 17 10'/><line x1='12' y1='15' x2='12' y2='3'/></svg><span>Downloads</span><small>Ctrl+J</small></button>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://extensions')\"><svg viewBox='0 0 24 24'><path d='M19.4 13a2 2 0 0 0 0-2l-.6-.3a1.5 1.5 0 0 1-.8-1.4V7a2 2 0 0 0-2-2h-2.3a1.5 1.5 0 0 1-1.4-.8L12 3.6a2 2 0 0 0-2 0l-.3.6a1.5 1.5 0 0 1-1.4.8H6a2 2 0 0 0-2 2v2.3a1.5 1.5 0 0 1-.8 1.4l-.6.3a2 2 0 0 0 0 2l.6.3a1.5 1.5 0 0 1 .8 1.4V17a2 2 0 0 0 2 2h2.3a1.5 1.5 0 0 1 1.4.8l.3.6a2 2 0 0 0 2 0l.3-.6a1.5 1.5 0 0 1 1.4-.8H16a2 2 0 0 0 2-2v-2.3a1.5 1.5 0 0 1 .8-1.4z'/></svg><span>Extensions</span><small>Store &amp; ZIP</small></button>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://settings')\"><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='3'/><path d='M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.85 1 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z'/></svg><span>Settings</span><small>Ctrl+,</small></button>"
      << "<button class='nav-tile' onclick=\"send('reopen_tab')\"><svg viewBox='0 0 24 24'><polyline points='1 4 1 10 7 10'/><path d='M3.51 15a9 9 0 1 0 2.13-9.36L1 10'/></svg><span>Reopen Tab</span><small>Ctrl+Shift+T</small></button>"
      << "<button class='nav-tile' onclick=\"send('open_url','https://chromewebstore.google.com/')\"><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9'/><circle cx='12' cy='12' r='3.5'/><line x1='12' y1='8.5' x2='20.5' y2='8.5'/><line x1='8.9' y1='13.8' x2='4.6' y2='6.4'/><line x1='15.1' y1='13.8' x2='10.8' y2='20.8'/></svg><span>Chrome Store</span><small>Add-ons</small></button>"
      << "<button class='nav-tile' onclick=\"send('open_url','https://microsoftedge.microsoft.com/addons/Microsoft-Edge-Extensions-Home')\"><svg viewBox='0 0 24 24'><path d='M6 2L3 6v14a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2V6l-3-4z'/><line x1='3' y1='6' x2='21' y2='6'/><path d='M16 10a4 4 0 0 1-8 0'/></svg><span>Edge Store</span><small>Add-ons</small></button>"
      << "<button class='nav-tile' onclick=\"send('nav','browsebai://settings');send('check_update')\"><svg viewBox='0 0 24 24'><polyline points='23 4 23 10 17 10'/><polyline points='1 20 1 14 7 14'/><path d='M3.51 9a9 9 0 0 1 14.85-3.36L23 10M1 14l4.64 4.36A9 9 0 0 0 20.49 15'/></svg><span>Updates</span><small>v" << HtmlEscape(snap.app_version) << "</small></button>"
      << "<button class='nav-tile' onclick=\"send('new_private_tab')\"><svg viewBox='0 0 24 24'><path d='M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z'/></svg><span>InPrivate</span><small>Ctrl+Shift+N</small></button>"
      << "</div>"
      << "<div class='section-lbl'>Quick Links</div>"
      << "<div class='dials'>"
      << "<a class='dial' href='https://www.youtube.com/'><svg viewBox='0 0 24 24'><rect x='2' y='5' width='20' height='14' rx='4' fill='#ef4444'/><polygon points='10,9 16,12 10,15' fill='#ffffff'/></svg><span>YouTube</span></a>"
      << "<a class='dial' href='https://github.com/leebayouk'><svg viewBox='0 0 24 24' fill='#e2e8f0'><path d='M12 2C6.48 2 2 6.58 2 12.26c0 4.54 2.87 8.39 6.84 9.75.5.09.68-.22.68-.49 0-.24-.01-.88-.01-1.73-2.78.62-3.37-1.37-3.37-1.37-.45-1.18-1.11-1.49-1.11-1.49-.91-.64.07-.63.07-.63 1 .07 1.53 1.05 1.53 1.05.9 1.57 2.36 1.12 2.94.86.09-.67.35-1.12.63-1.38-2.22-.26-4.56-1.14-4.56-5.07 0-1.12.39-2.03 1.03-2.75-.1-.26-.45-1.3.1-2.71 0 0 .84-.28 2.75 1.05A9.38 9.38 0 0 1 12 6.84c.85 0 1.71.12 2.51.35 1.91-1.33 2.75-1.05 2.75-1.05.55 1.41.2 2.45.1 2.71.64.72 1.03 1.63 1.03 2.75 0 3.94-2.34 4.81-4.57 5.06.36.32.68.94.68 1.9 0 1.37-.01 2.48-.01 2.82 0 .27.18.59.69.49A10.26 10.26 0 0 0 22 12.26C22 6.58 17.52 2 12 2z'/></svg><span>GitHub</span></a>"
      << "<a class='dial' href='https://www.reddit.com/'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='10' fill='#f97316'/><circle cx='9' cy='11.5' r='1.3' fill='#ffffff'/><circle cx='15' cy='11.5' r='1.3' fill='#ffffff'/><path d='M8.5 15.2c1.1.9 2.2 1.2 3.5 1.2s2.4-.3 3.5-1.2' stroke='#ffffff' stroke-width='1.5' fill='none' stroke-linecap='round'/><circle cx='16.8' cy='7.2' r='1.2' fill='#ffffff'/></svg><span>Reddit</span></a>"
      << "<a class='dial' href='https://www.twitch.tv/'><svg viewBox='0 0 24 24'><path d='M4 3h17v11l-4 4h-4l-3 3v-3H6V6L4 3z' fill='#9146ff'/><rect x='10' y='7' width='2' height='5' fill='#ffffff'/><rect x='15' y='7' width='2' height='5' fill='#ffffff'/></svg><span>Twitch</span></a>"
      << "<a class='dial' href='https://en.wikipedia.org/'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9.5' fill='#1e293b' stroke='#94a3b8' stroke-width='1.4'/><path d='M6.8 8.2l2.4 7.6 2.8-6.4 2.8 6.4 2.4-7.6' stroke='#e2e8f0' stroke-width='1.6' fill='none' stroke-linecap='round' stroke-linejoin='round'/></svg><span>Wikipedia</span></a>"
      << "</div></div>"
      << SharedBridgeScript(snap)
      << "<script>const tpl='" << JsonEscape(eng_tpl) << "';"
      << "document.getElementById('sf').addEventListener('submit',e=>{e.preventDefault();const v=document.getElementById('q').value.trim();if(!v)return;"
      << "if(/^browsebai:\\/\\//i.test(v)){send('nav',v);return;}"
      << "if(/^https?:\\/\\//i.test(v))location.href=v;"
      << "else if(/^[^\\s]+\\.[^\\s]+$/.test(v))location.href='https://'+v;"
      << "else location.href=tpl+encodeURIComponent(v);});"
      << "function render(){"
      << "document.getElementById('tab-meta').textContent=`${STATE.open_tabs} tabs (${STATE.suspended_tabs} sleeping)`;"
      << "const det=STATE.detected_extensions||[];const bar=document.getElementById('detect-bar');"
      << "if(det.length){document.getElementById('detect-text').textContent=`${det.length} extension${det.length>1?'s':''} detected on this PC — ready to enable or disable.`;bar.classList.add('show');}"
      << "else{bar.classList.remove('show');}}"
      << "render();</script></body></html>";
    return h.str();
}

std::string BuildSettingsPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Settings - BrowseBai</title><style>"
      << kSharedCss << "</style></head><body>"
      << TopNavHtml("settings")
      << "<main class='container'>"
      << "<div class='page-head'><div><h1>Settings</h1><div class='sub'>Search, RAM Guard, extensions, privacy, and GitHub updates</div></div></div>"
      << "<div id='banner' class='banner'></div>"
      << "<section class='card'><h2>Search &amp; Startup</h2>"
      << "<div class='row'><div><div class='row-title'>Default Search Engine</div><div class='row-desc'>Used for address bar searches and the New Tab search box</div></div><div id='se-pills' class='pills'></div></div>"
      << "<div class='row'><div><div class='row-title'>Restore Open Tabs on Startup</div><div class='row-desc'>Reopen your previous browsing session automatically</div></div>"
      << "<label class='switch'><input id='chk-restore' type='checkbox' onchange=\"send('toggle_restore',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row'><div><div class='row-title'>Auto-Detect Extensions on Startup</div><div class='row-desc'>Scan BrowseBai and local Chrome/Edge/Brave folders and prompt to enable or disable</div></div>"
      << "<label class='switch'><input id='chk-autodetect' type='checkbox' onchange=\"send('toggle_autodetect',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "</section>"
      << "<section class='card'><h2>Performance &amp; RAM Guard</h2>"
      << "<div class='row'><div><div class='row-title'>Auto-Suspend Idle Background Tabs</div><div class='row-desc'>Uses WebView2 TrySuspend() to drop memory usage while keeping scroll &amp; form state intact (skips audible tabs)</div></div><div id='ram-pills' class='pills'></div></div>"
      << "</section>"
      << "<section class='card'><h2>Privacy &amp; Downloads</h2>"
      << "<div class='row'><div><div class='row-title'>Tracking Prevention</div><div class='row-desc'>Native Chromium tracker blocking level (applies immediately)</div></div><div id='track-pills' class='pills'></div></div>"
      << "<div class='row'><div><div class='row-title'>Prefer Dark Theme on Websites</div><div class='row-desc'>Requests dark mode, scrollbars, and menus from sites that support it</div></div>"
      << "<label class='switch'><input id='chk-darkweb' type='checkbox' onchange=\"send('toggle_darkweb',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row'><div><div class='row-title'>Clear Cache &amp; Cookies on Exit</div><div class='row-desc'>Wipes site cookies, disk cache, and storage when closing BrowseBai</div></div>"
      << "<label class='switch'><input id='chk-clear-exit' type='checkbox' onchange=\"send('toggle_clear_exit',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row'><div><div class='row-title'>Auto-Handoff Downloads to IDM</div><div class='row-desc'>Route file downloads to Internet Download Manager when installed</div></div>"
      << "<label class='switch'><input id='chk-idm' type='checkbox' onchange=\"send('toggle_idm',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row'><div><div class='row-title'>Clear Browsing Data Now</div><div class='row-desc'>Immediately clears cookies, cache, DOM storage, and download history</div></div>"
      << "<button class='btn danger' onclick=\"send('clear_data_now')\">Clear Data</button></div>"
      << "</section>"
      << "<section class='card'><h2>Updates &amp; About</h2>"
      << "<div class='row'><div><div class='row-title' id='ver-title'></div><div class='row-desc' id='upd-status'></div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('check_update')\">Check for Updates</button><button id='btn-install-upd' class='btn ok' style='display:none' onclick=\"send('apply_update')\">Install Update (SHA-256)</button></div></div>"
      << "</section></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
const ENGINES=[['google','Google'],['duckduckgo','DuckDuckGo'],['brave','Brave Search'],['bing','Bing'],['startpage','Startpage']];
const RAM_OPTS=[[5,'5 min'],[10,'10 min'],[30,'30 min'],[0,'Off']];
const TRACK_OPTS=[[0,'Off'],[1,'Basic'],[2,'Balanced'],[3,'Strict']];
function render(){
  const b=document.getElementById('banner');
  if(STATE.banner_notice){b.textContent=STATE.banner_notice;b.classList.add('show');}else{b.classList.remove('show');}
  document.getElementById('se-pills').innerHTML=ENGINES.map(([id,lbl])=>`<button class="pill ${STATE.search_engine===id?'active':''}" onclick="send('set_search','${id}')">${lbl}</button>`).join('');
  document.getElementById('ram-pills').innerHTML=RAM_OPTS.map(([m,lbl])=>`<button class="pill ${STATE.idle_suspend_minutes===m?'active':''}" onclick="send('set_suspend','${m}')">${lbl}</button>`).join('');
  document.getElementById('track-pills').innerHTML=TRACK_OPTS.map(([lvl,lbl])=>`<button class="pill ${STATE.tracking_prevention_level===lvl?'active':''}" onclick="send('set_tracking','${lvl}')">${lbl}</button>`).join('');
  document.getElementById('chk-darkweb').checked=!!STATE.prefer_dark_web;
  document.getElementById('chk-restore').checked=!!STATE.restore_session;
  document.getElementById('chk-autodetect').checked=!!STATE.auto_detect_extensions;
  document.getElementById('chk-clear-exit').checked=!!STATE.clear_on_exit;
  document.getElementById('chk-idm').checked=!!STATE.external_downloader_handoff;
  document.getElementById('ver-title').textContent=`BrowseBai v${STATE.app_version} • GitHub SHA-256 Auto-Updater`;
  document.getElementById('upd-status').textContent=STATE.update_status||'Click Check for Updates to query github.com/leebayouk/BrowseBai';
  document.getElementById('btn-install-upd').style.display=STATE.update_available?'inline-block':'none';
}
render();
</script></body></html>)JS";
    return h.str();
}

std::string BuildBookmarksPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Bookmarks - BrowseBai</title><style>"
      << kSharedCss << "</style></head><body>"
      << TopNavHtml("bookmarks")
      << "<main class='container'>"
      << "<div class='page-head'><div><h1>Bookmarks</h1><div class='sub'>Your saved sites</div></div>"
      << "<input id='q' type='text' style='max-width:280px' placeholder='Filter bookmarks...' oninput='render()'></div>"
      << "<div id='list'></div></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function render(){
  const q=(document.getElementById('q').value||'').toLowerCase();
  const items=(STATE.bookmarks||[]).map((b,i)=>({...b,idx:i})).filter(b=>!q||b.title.toLowerCase().includes(q)||b.url.toLowerCase().includes(q));
  const el=document.getElementById('list');
  if(!items.length){el.innerHTML='<div class="empty">No bookmarks saved yet. Click the bookmark icon in the toolbar to save any page.</div>';return;}
  el.innerHTML=items.map(b=>`<div class="list-item"><div class="list-main"><div class="list-title">${esc(b.title||b.url)}</div><div class="list-url">${esc(b.url)}</div></div><div class="actions"><button class="btn primary" onclick="send('open_url','${esc(b.url)}')">Open</button><button class="btn danger" onclick="send('delete_bookmark','${b.idx}')">Delete</button></div></div>`).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

std::string BuildHistoryPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>History - BrowseBai</title><style>"
      << kSharedCss << "</style></head><body>"
      << TopNavHtml("history")
      << "<main class='container'>"
      << "<div class='page-head'><div><h1>History</h1><div class='sub'>Recently visited pages</div></div>"
      << "<div class='actions'><input id='q' type='text' style='width:240px' placeholder='Search history...' oninput='render()'>"
      << "<button class='btn danger' onclick=\"send('clear_history')\">Clear History</button></div></div>"
      << "<div id='list'></div></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function render(){
  const q=(document.getElementById('q').value||'').toLowerCase();
  const items=[...(STATE.history||[])].reverse().filter(h=>!q||h.title.toLowerCase().includes(q)||h.url.toLowerCase().includes(q));
  const el=document.getElementById('list');
  if(!items.length){el.innerHTML='<div class="empty">No browsing history yet.</div>';return;}
  el.innerHTML=items.map(h=>`<div class="list-item"><div class="list-main"><div class="list-title">${esc(h.title||h.url)}</div><div class="list-url">${esc(h.url)}</div></div><div class="actions"><button class="btn" onclick="send('open_url','${esc(h.url)}')">Open</button></div></div>`).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

std::string BuildExtensionsPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Extensions - BrowseBai</title><style>"
      << kSharedCss
      << ".ext-grid{display:grid;grid-template-columns:1fr;gap:10px}"
      << ".store-bar{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-top:8px}"
      << "</style></head><body>"
      << TopNavHtml("extensions")
      << "<main class='container'>"
      << "<div class='page-head'><div><h1>Extensions</h1><div class='sub'>Download directly from Chrome Web Store or Microsoft Edge Add-ons, or load local .zip / unpacked folders</div></div>"
      << "<div class='actions'>"
      << "<button class='btn' onclick=\"send('scan_extensions')\">Scan PC</button>"
      << "<button class='btn' onclick=\"send('install_ext_zip')\">Install .zip</button>"
      << "<button class='btn' onclick=\"send('install_ext_folder')\">Install Folder</button>"
      << "</div></div>"
      << "<div id='banner' class='banner'></div>"
      << "<section class='card'><h2>Download from Chrome Web Store or Edge Add-ons</h2>"
      << "<div class='row-desc'>Paste any Chrome Web Store URL, Edge Add-ons URL, or 32-character extension ID (e.g. uBlock Origin Lite, Mister Download Manager, Dark Reader) and press Enter or Download &amp; Install.</div>"
      << "<form class='store-bar' onsubmit='installStore();return false;'>"
      << "<select id='store-sel'><option value='chrome'>Chrome Web Store</option><option value='edge'>Microsoft Edge Add-ons</option></select>"
      << "<input id='store-input' type='text' placeholder='https://chromewebstore.google.com/detail/... or 32-char ID'>"
      << "<button class='btn primary' type='submit'>Download &amp; Install</button>"
      << "</form>"
      << "<div class='actions' style='margin-top:12px'>"
      << "<button class='btn' onclick=\"send('open_url','https://chromewebstore.google.com/')\">Browse Chrome Web Store</button>"
      << "<button class='btn' onclick=\"send('open_url','https://microsoftedge.microsoft.com/addons/Microsoft-Edge-Extensions-Home')\">Browse Edge Add-ons</button>"
      << "</div></section>"
      << "<section id='detected-sec' class='card' style='display:none'>"
      << "<h2><span>Auto-Detected Extensions on This PC</span>"
      << "<span class='actions'><button class='btn ok' onclick=\"send('enable_all_detected')\">Enable All</button>"
      << "<button class='btn' onclick=\"send('disable_all_detected')\">Dismiss All</button></span></h2>"
      << "<div id='detected-list' class='ext-grid'></div></section>"
      << "<section class='card'><h2>Installed Extensions</h2><div id='installed-list' class='ext-grid'></div></section>"
      << "</main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function installStore(){
  const store=document.getElementById('store-sel').value;
  const val=document.getElementById('store-input').value.trim();
  if(!val){
    const b=document.getElementById('banner');
    b.textContent='Paste a Chrome Web Store URL, Edge Add-ons URL, or 32-character extension ID first.';
    b.classList.add('show');
    return;
  }
  send('install_store',store+'::'+val);
}
function render(){
  const b=document.getElementById('banner');
  if(STATE.banner_notice){b.textContent=STATE.banner_notice;b.classList.add('show');}else{b.classList.remove('show');}
  const det=STATE.detected_extensions||[];
  const dsec=document.getElementById('detected-sec');
  if(det.length){
    dsec.style.display='block';
    document.getElementById('detected-list').innerHTML=det.map((d,i)=>`
      <div class="list-item" style="margin-bottom:0"><div class="list-main">
        <div class="list-title">${esc(d.name)} <span class="badge">${esc(d.source)}</span></div>
        <div class="list-url">${esc(d.folder_path)}</div>
      </div><div class="actions">
        <button class="btn ok" onclick="send('enable_detected','${i}')">Enable</button>
        <button class="btn" onclick="send('disable_detected','${i}')">Disable</button>
      </div></div>`).join('');
  } else {
    dsec.style.display='none';
  }
  const exts=STATE.extensions||[];
  const el=document.getElementById('installed-list');
  if(!exts.length){
    el.innerHTML='<div class="empty">No extensions installed yet. Paste a Chrome Web Store / Edge Add-ons link above or click <b>Install .zip</b>.</div>';
    return;
  }
  el.innerHTML=exts.map(e=>`
    <div class="list-item" style="margin-bottom:0"><div class="list-main">
      <div class="list-title">${esc(e.name||e.id)} <span class="badge ${e.enabled?'ok':'muted'}">${e.enabled?'Enabled':'Disabled'}</span></div>
      <div class="list-url">ID: ${esc(e.id)}</div>
    </div><div class="actions">
      <button class="btn ${e.pinned?'primary':''}" onclick="send('pin_ext','${esc(e.id)}::${e.pinned?'0':'1'}')">${e.pinned?'Pinned':'Pin'}</button>
      <button class="btn" onclick="send('toggle_ext','${esc(e.id)}::${e.enabled?'0':'1'}')">${e.enabled?'Disable':'Enable'}</button>
      <button class="btn danger" onclick="send('remove_ext','${esc(e.id)}')">Remove</button>
    </div></div>`).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

std::string BuildDownloadsPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Downloads - BrowseBai</title><style>"
      << kSharedCss << "</style></head><body>"
      << TopNavHtml("downloads")
      << "<main class='container'>"
      << "<div class='page-head'><div><h1>Downloads</h1><div class='sub'>Active and completed downloads this session</div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('toggle_idm',STATE.external_downloader_handoff?'0':'1')\" id='idm-btn'></button></div></div>"
      << "<div id='list'></div></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function fmt(b){if(!b||b<=0)return '0 B';const u=['B','KB','MB','GB'];let i=0,v=b;while(v>=1024&&i<3){v/=1024;i++;}return (i?v.toFixed(1):v)+' '+u[i];}
function render(){
  document.getElementById('idm-btn').textContent='IDM Auto-Handoff: '+(STATE.external_downloader_handoff?'ON':'OFF');
  const dls=[...(STATE.downloads||[])].reverse();
  const el=document.getElementById('list');
  if(!dls.length){el.innerHTML='<div class="empty">No downloads yet this session.</div>';return;}
  el.innerHTML=dls.map(d=>{
    const pct=d.status==='completed'||d.status==='handed_off'?100:(d.total_bytes>0?Math.min(100,Math.round(d.bytes_received*100/d.total_bytes)):0);
    const meta=d.status==='completed'?`Completed (${fmt(d.bytes_received)})`:d.status==='handed_off'?'Sent to IDM':d.status==='paused'?`Paused (${fmt(d.bytes_received)})`:`${fmt(d.bytes_received)}${d.total_bytes>0?' / '+fmt(d.total_bytes):''}`;
    return `<div class="list-item"><div class="list-main"><div class="list-title">${esc(d.filename)}</div><div class="list-url">${meta} &bull; ${esc(d.url)}</div><div class="prog ${d.status==='completed'?'done':''}"><div style="width:${pct}%"></div></div></div><div class="actions">${d.status==='in_progress'||d.status==='paused'?`<button class="btn" onclick="send('dl_pause','${d.id}')">${d.status==='paused'?'Resume':'Pause'}</button>`:''}<button class="btn" onclick="send('dl_folder','${d.id}')">Folder</button><button class="btn danger" onclick="send('dl_dismiss','${d.id}')">Remove</button></div></div>`;
  }).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

} // namespace

std::string SerializeSnapshotJson(const UiPageSnapshot& snap) {
    std::ostringstream j;
    j << "{"
      << "\"app_version\":\"" << JsonEscape(snap.app_version) << "\","
      << "\"search_engine\":\"" << JsonEscape(snap.search_engine) << "\","
      << "\"idle_suspend_minutes\":" << snap.idle_suspend_minutes << ","
      << "\"tracking_prevention_level\":" << snap.tracking_prevention_level << ","
      << "\"prefer_dark_web\":" << (snap.prefer_dark_web ? "true" : "false") << ","
      << "\"restore_session\":" << (snap.restore_session ? "true" : "false") << ","
      << "\"clear_on_exit\":" << (snap.clear_on_exit ? "true" : "false") << ","
      << "\"external_downloader_handoff\":" << (snap.external_downloader_handoff ? "true" : "false") << ","
      << "\"auto_detect_extensions\":" << (snap.auto_detect_extensions ? "true" : "false") << ","
      << "\"open_tabs\":" << snap.open_tabs << ","
      << "\"suspended_tabs\":" << snap.suspended_tabs << ","
      << "\"update_status\":\"" << JsonEscape(snap.update_status) << "\","
      << "\"update_available\":" << (snap.update_available ? "true" : "false") << ","
      << "\"latest_tag\":\"" << JsonEscape(snap.latest_tag) << "\","
      << "\"banner_notice\":\"" << JsonEscape(snap.banner_notice) << "\","
      << "\"bookmarks\":[";
    for (size_t i = 0; i < snap.bookmarks.size(); ++i) {
        if (i) j << ",";
        j << "{\"title\":\"" << JsonEscape(snap.bookmarks[i].title) << "\",\"url\":\"" << JsonEscape(snap.bookmarks[i].url) << "\"}";
    }
    j << "],\"history\":[";
    for (size_t i = 0; i < snap.history.size(); ++i) {
        if (i) j << ",";
        j << "{\"title\":\"" << JsonEscape(snap.history[i].title) << "\",\"url\":\"" << JsonEscape(snap.history[i].url) << "\"}";
    }
    j << "],\"extensions\":[";
    for (size_t i = 0; i < snap.extensions.size(); ++i) {
        if (i) j << ",";
        j << "{\"id\":\"" << JsonEscape(snap.extensions[i].id) << "\",\"name\":\"" << JsonEscape(snap.extensions[i].name)
          << "\",\"enabled\":" << (snap.extensions[i].enabled ? "true" : "false") << "}";
    }
    j << "],\"detected_extensions\":[";
    for (size_t i = 0; i < snap.detected_extensions.size(); ++i) {
        if (i) j << ",";
        const auto& d = snap.detected_extensions[i];
        j << "{\"key\":\"" << JsonEscape(d.key) << "\",\"name\":\"" << JsonEscape(d.name)
          << "\",\"source\":\"" << JsonEscape(d.source) << "\",\"folder_path\":\"" << JsonEscape(d.folder_path) << "\"}";
    }
    j << "],\"downloads\":[";
    for (size_t i = 0; i < snap.downloads.size(); ++i) {
        if (i) j << ",";
        const auto& d = snap.downloads[i];
        j << "{\"id\":" << d.id << ",\"filename\":\"" << JsonEscape(d.filename) << "\",\"url\":\"" << JsonEscape(d.url)
          << "\",\"bytes_received\":" << d.bytes_received << ",\"total_bytes\":" << d.total_bytes
          << ",\"status\":\"" << JsonEscape(d.status) << "\"}";
    }
    j << "]}";
    return j.str();
}

std::string BuildInternalPageHtml(std::string_view internal_url, const UiPageSnapshot& snap) {
    if (internal_url == kSettingsUrl) return BuildSettingsPage(snap);
    if (internal_url == kBookmarksUrl) return BuildBookmarksPage(snap);
    if (internal_url == kHistoryUrl) return BuildHistoryPage(snap);
    if (internal_url == kExtensionsUrl) return BuildExtensionsPage(snap);
    if (internal_url == kDownloadsUrl) return BuildDownloadsPage(snap);
    return BuildNewTabPage(snap);
}

} // namespace browsebai
