#include "internal_pages.hpp"
#include "chrome_layout.hpp"
#include <charconv>
#include <cmath>
#include "core_logic.hpp"

#include <sstream>

namespace browsebai {

namespace {

constexpr const char* kSharedCss = R"CSS(
*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,-apple-system,sans-serif}
:root{--bg:#05070a;--panel:#0a0d12;--card:#0e1218;--card2:#151b23;--border:#222934;--accent:#38bdf8;--accent-hover:#7dd3fc;--ok:#10b981;--warn:#f59e0b;--danger:#e11d48;--text:#e6edf3;--muted:#8b949e}
body{background:var(--bg);color:var(--text);min-height:100vh;line-height:1.4;font-size:13px}
a{color:var(--accent);text-decoration:none}
.topbar{position:sticky;top:0;z-index:20;background:var(--panel);backdrop-filter:blur(10px);border-bottom:1px solid var(--border);display:flex;align-items:center;justify-content:space-between;padding:8px 20px;gap:12px}
.brand{font-size:15px;font-weight:700;letter-spacing:.2px;display:flex;align-items:center;gap:6px;cursor:pointer}
.brand span{color:var(--accent)}
.nav{display:flex;gap:4px;flex-wrap:wrap}
.nav button{background:transparent;color:var(--muted);border:1px solid transparent;border-radius:7px;padding:5px 10px;font-size:12.5px;font-weight:500;cursor:pointer;transition:background .14s ease,color .14s ease,border-color .14s ease;display:inline-flex;align-items:center;gap:5px}
.nav button:hover{background:var(--card);color:var(--text)}
.nav button.active{background:var(--card);color:var(--accent);border-color:var(--border)}
.container{max-width:960px;margin:20px auto;padding:0 20px 40px}
.page-head{display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:10px;margin-bottom:14px}
.page-head h1{font-size:19px;font-weight:700;letter-spacing:-.2px}
.sub{color:var(--muted);font-size:12px;margin-top:2px}
.banner{background:var(--card);border:1px solid var(--accent);color:var(--text);border-radius:8px;padding:8px 12px;margin-bottom:12px;font-size:12.5px;display:none;align-items:center;justify-content:space-between;gap:10px}
.banner.show{display:flex}
.banner-close{background:transparent;border:none;color:#94a3b8;cursor:pointer;font-size:15px;line-height:1;padding:0 4px;border-radius:4px}
.banner-close:hover{color:#f8fafc;background:rgba(255,255,255,.08)}
.card{background:var(--panel);border:1px solid var(--border);border-radius:11px;padding:12px 15px;margin-bottom:12px}
.card h2{font-size:12.5px;font-weight:700;text-transform:uppercase;letter-spacing:.5px;margin-bottom:8px;color:var(--muted);display:flex;align-items:center;justify-content:space-between;gap:8px}
.row{display:flex;align-items:center;justify-content:space-between;gap:14px;padding:8px 0;border-top:1px solid rgba(41,53,72,.55)}
.row:first-of-type{border-top:none;padding-top:2px}
.row:last-of-type{padding-bottom:2px}
.row-title{font-size:13px;font-weight:500;color:#f1f5f9}
.row-desc{font-size:11.5px;color:var(--muted);margin-top:1px}
.btn{background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:7px;padding:5px 11px;font-size:12px;font-weight:500;cursor:pointer;transition:background .14s ease,border-color .14s ease,color .14s ease,transform .1s ease;display:inline-flex;align-items:center;gap:5px;white-space:nowrap}
.btn:hover{border-color:var(--accent);background:var(--card2);color:#fff}
.btn:active{transform:scale(.97)}
.btn.primary{background:var(--accent);color:#0b111a;border-color:var(--accent);font-weight:600}
.btn.primary:hover{background:var(--accent-hover)}
.btn.ok{background:var(--ok);color:#052e1e;border-color:var(--ok);font-weight:600}
.btn.danger{background:transparent;color:#fda4af;border-color:#4c1d2b}
.btn.danger:hover{background:var(--danger);color:#fff;border-color:var(--danger)}
.pills{display:flex;gap:5px;flex-wrap:wrap;justify-content:flex-end}
.pill{background:var(--card);color:var(--muted);border:1px solid var(--border);border-radius:7px;padding:4px 10px;font-size:11.5px;font-weight:500;cursor:pointer;transition:background .14s ease,border-color .14s ease,color .14s ease,transform .1s ease}
.pill:hover{color:var(--text);border-color:var(--accent)}
.pill:active{transform:scale(.97)}
.pill.active{background:rgba(56,189,248,.16);color:var(--accent);border-color:var(--accent)}
.switch{position:relative;width:36px;height:20px;flex-shrink:0}
.switch input{opacity:0;width:0;height:0}
.slider{position:absolute;inset:0;background:#263145;border-radius:999px;cursor:pointer;transition:.15s}
.slider:before{content:'';position:absolute;width:14px;height:14px;left:3px;top:3px;background:#cbd5e1;border-radius:50%;transition:.15s}
.switch input:checked+.slider{background:var(--accent)}
.switch input:checked+.slider:before{transform:translateX(16px);background:#0b111a}
.input-row{display:flex;gap:6px;width:100%;flex-wrap:wrap}
input[type=text],.inp,select{background:var(--card);border:1px solid var(--border);border-radius:7px;padding:6px 10px;color:var(--text);font-size:12.5px;outline:none}
input[type=text],.inp{flex:1;min-width:180px}
input[type=text]:focus,.inp:focus,select:focus{border-color:var(--accent)}
.list-item{display:flex;align-items:center;justify-content:space-between;gap:10px;background:var(--panel);border:1px solid var(--border);border-radius:9px;padding:9px 12px;margin-bottom:7px}
.list-main{min-width:0;flex:1}
.list-title{font-size:13px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;display:flex;align-items:center;gap:7px}
.list-url{font-size:11.5px;color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:1px}
.badge{font-size:10.5px;font-weight:600;padding:1px 7px;border-radius:999px;background:rgba(56,189,248,.15);color:var(--accent);border:1px solid rgba(56,189,248,.3)}
.badge.ok{background:rgba(16,185,129,.15);color:var(--ok);border-color:rgba(16,185,129,.3)}
.badge.warn{background:rgba(245,158,11,.15);color:var(--warn);border-color:rgba(245,158,11,.3)}
.badge.muted{background:var(--card);color:var(--muted);border-color:var(--border)}
.actions{display:flex;gap:6px;flex-shrink:0;flex-wrap:wrap;align-items:center}
.empty{text-align:center;color:var(--muted);padding:24px 14px;background:var(--panel);border:1px dashed var(--border);border-radius:10px;font-size:12.5px}
.prog{height:5px;background:var(--card);border-radius:999px;overflow:hidden;margin-top:6px}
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
           btn("tasks", "browsebai://tasks", "Tasks") +
           "</nav></header>";
}

std::string SharedBridgeScript(const UiPageSnapshot& snap) {
    return "<script>let STATE=" + SerializeSnapshotJson(snap) + ";" +
           std::string(R"JS(function send(action,value=''){if(window.chrome&&window.chrome.webview){window.chrome.webview.postMessage(action+'|'+value);}}
function esc(s){return String(s==null?'':s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
function escJsAttr(s){return esc(String(s==null?'':s).split('\\').join('\\\\').split("'").join("\\'").split('\r').join('\\r').split('\n').join('\\n'));}
const ACCENTS={cyan:['#38bdf8','#7dd3fc'],frost:['#7dd3fc','#bae6fd'],neon:['#22d3ee','#c084fc'],indigo:['#818cf8','#a5b4fc'],violet:['#a855f7','#c084fc'],emerald:['#34d399','#6ee7b7'],amber:['#fbbf24','#fde68a'],rose:['#fb7185','#fda4af']};
function applyAccent(){const a=ACCENTS[STATE.accent_color]||ACCENTS.cyan;const r=document.documentElement.style;r.setProperty('--accent',a[0]);r.setProperty('--accent-hover',a[1]);const isSlate=(STATE.chrome_theme==='slate');r.setProperty('--bg',isSlate?'#0c111c':'#05070a');r.setProperty('--panel',isSlate?'#131b29':'#0a0d12');r.setProperty('--card',isSlate?'#161f2e':'#0e1218');r.setProperty('--card2',isSlate?'#1e293b':'#151b23');r.setProperty('--border',isSlate?'#253247':'#222934');r.setProperty('--text',isSlate?'#e2e8f0':'#e6edf3');r.setProperty('--muted',isSlate?'#94a3b8':'#8b949e');}
applyAccent();
window.__bbUpdate=function(next){STATE=next;applyAccent();if(typeof render==='function')render();};)JS") +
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
      << ".search-box{width:100%;max-width:680px;display:flex;background:var(--panel);border:1px solid var(--border);border-radius:16px;padding:6px 10px;margin:20px 0 22px;box-shadow:0 8px 24px rgba(0,0,0,.22)}"
      << ".search-box:focus-within{border-color:var(--accent)}"
      << ".search-box input{background:transparent;border:none;font-size:15px;padding:8px 10px;min-width:0}"
      << ".sec-head{width:100%;max-width:680px;display:flex;align-items:center;justify-content:space-between;margin:8px 0 10px}"
      << ".section-lbl{font-size:11px;font-weight:600;text-transform:uppercase;letter-spacing:.8px;color:var(--muted)}"
      << ".mini-btn{background:var(--panel);border:1px solid var(--border);color:var(--muted);border-radius:8px;padding:4px 10px;font-size:11.5px;cursor:pointer;transition:.15s}"
      << ".mini-btn:hover{border-color:var(--accent);color:var(--text)}"
      << ".nav-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(122px,1fr));gap:10px;width:100%;max-width:680px;margin-bottom:20px}"
      << ".nav-tile{background:var(--panel);border:1px solid var(--border);border-radius:13px;padding:14px 10px;display:flex;flex-direction:column;align-items:center;gap:7px;color:var(--text);font-size:12.5px;font-weight:600;cursor:pointer;transition:.15s;user-select:none}"
      << ".nav-tile:hover{border-color:var(--accent);background:var(--card);transform:translateY(-1px)}"
      << ".nav-tile:active{transform:translateY(0)}"
      << ".nav-tile svg{width:24px;height:24px;stroke:var(--accent);fill:none;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round;pointer-events:none}"
      << ".nav-tile span,.nav-tile small{pointer-events:none}"
      << ".nav-tile small{font-size:10.5px;font-weight:400;color:var(--muted)}"
      << ".dials{display:grid;grid-template-columns:repeat(auto-fit,minmax(124px,1fr));gap:10px;width:100%;max-width:680px}"
      << ".dial-wrap{position:relative;display:flex}"
      << ".dial{flex:1;background:var(--panel);border:1px solid var(--border);border-radius:12px;padding:11px 12px;display:flex;align-items:center;justify-content:center;gap:8px;color:var(--text);font-size:13px;font-weight:500;cursor:pointer;transition:.15s;min-width:0}"
      << ".dial:hover{border-color:var(--accent);background:var(--card)}"
      << ".dial svg,.dial img{width:18px;height:18px;flex-shrink:0;border-radius:4px}"
      << ".dial-badge{width:18px;height:18px;border-radius:5px;background:rgba(56,189,248,.16);color:var(--accent);font-size:11px;font-weight:700;display:inline-flex;align-items:center;justify-content:center;flex-shrink:0}"
      << ".dial span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
      << ".dial-ctrls{position:absolute;top:-7px;right:-6px;display:none;gap:4px}"
      << ".dial-wrap:hover .dial-ctrls,.editing .dial-ctrls{display:flex}"
      << ".dial-ctl{width:20px;height:20px;border-radius:999px;border:1px solid var(--border);background:var(--card);color:var(--text);font-size:11px;line-height:1;cursor:pointer;display:inline-flex;align-items:center;justify-content:center}"
      << ".dial-ctl:hover{border-color:var(--accent);background:var(--card2)}"
      << ".dial-ctl.del:hover{background:var(--danger);border-color:var(--danger)}"
      << ".ql-editor{width:100%;max-width:680px;background:var(--panel);border:1px solid var(--accent);border-radius:12px;padding:12px 14px;margin-top:12px;display:none;gap:8px;flex-wrap:wrap;align-items:center}"
      << ".ql-editor.show{display:flex}"
      << ".detect-bar{width:100%;max-width:680px;background:var(--card);border:1px solid var(--accent);border-radius:12px;padding:12px 16px;margin-bottom:18px;display:none;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}"
      << ".detect-bar.show{display:flex}"
      << "</style></head><body><div class='hero'>"
      << "<div class='hero-brand'>Browse<span>Bai</span></div>"
      << "<div class='sub'>Ultra-light &bull; " << HtmlEscape(eng_name) << " &bull; <span id='tab-meta'></span></div>"
      << "<form class='search-box' id='sf'><input id='q' type='text' placeholder='Search with "
      << HtmlEscape(eng_name) << " or enter URL...' autofocus><button class='btn primary' type='submit'>Search</button></form>"
      << "<div id='detect-bar' class='detect-bar'><div id='detect-text' style='font-size:13px'></div>"
      << "<div class='actions'><button type='button' class='btn primary' data-action='nav' data-value='browsebai://extensions'>Review Extensions</button></div></div>"
      << "<div class='sec-head'><div class='section-lbl'>Quick Navigation</div></div>"
      << "<div class='nav-grid' id='nav-grid'>"
      << "<button type='button' class='nav-tile' data-action='nav' data-value='browsebai://bookmarks'><svg viewBox='0 0 24 24'><path d='M19 21l-7-5-7 5V5a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2z'/></svg><span>Bookmarks</span><small>Ctrl+B</small></button>"
      << "<button type='button' class='nav-tile' data-action='nav' data-value='browsebai://history'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9'/><polyline points='12 7 12 12 15 15'/></svg><span>History</span><small>Ctrl+H</small></button>"
      << "<button type='button' class='nav-tile' data-action='nav' data-value='browsebai://downloads'><svg viewBox='0 0 24 24'><path d='M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4'/><polyline points='7 10 12 15 17 10'/><line x1='12' y1='15' x2='12' y2='3'/></svg><span>Downloads</span><small>Ctrl+J</small></button>"
      << "<button type='button' class='nav-tile' data-action='nav' data-value='browsebai://extensions'><svg viewBox='0 0 24 24'><path d='M19.4 13a2 2 0 0 0 0-2l-.6-.3a1.5 1.5 0 0 1-.8-1.4V7a2 2 0 0 0-2-2h-2.3a1.5 1.5 0 0 1-1.4-.8L12 3.6a2 2 0 0 0-2 0l-.3.6a1.5 1.5 0 0 1-1.4.8H6a2 2 0 0 0-2 2v2.3a1.5 1.5 0 0 1-.8 1.4l-.6.3a2 2 0 0 0 0 2l.6.3a1.5 1.5 0 0 1 .8 1.4V17a2 2 0 0 0 2 2h2.3a1.5 1.5 0 0 1 1.4.8l.3.6a2 2 0 0 0 2 0l.3-.6a1.5 1.5 0 0 1 1.4-.8H16a2 2 0 0 0 2-2v-2.3a1.5 1.5 0 0 1 .8-1.4z'/></svg><span>Extensions</span><small>Store &amp; ZIP</small></button>"
      << "<button type='button' class='nav-tile' data-action='nav' data-value='browsebai://settings'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='3'/><path d='M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.85 1 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z'/></svg><span>Settings</span><small>Ctrl+,</small></button>"
      << "<button type='button' class='nav-tile' data-action='reopen_tab' data-value=''><svg viewBox='0 0 24 24'><polyline points='1 4 1 10 7 10'/><path d='M3.51 15a9 9 0 1 0 2.13-9.36L1 10'/></svg><span>Reopen Tab</span><small>Ctrl+Shift+T</small></button>"
      << "<button type='button' class='nav-tile' data-action='open_url' data-value='https://chromewebstore.google.com/'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9'/><circle cx='12' cy='12' r='3.5'/><line x1='12' y1='8.5' x2='20.5' y2='8.5'/><line x1='8.9' y1='13.8' x2='4.6' y2='6.4'/><line x1='15.1' y1='13.8' x2='10.8' y2='20.8'/></svg><span>Chrome Store</span><small>Add-ons</small></button>"
      << "<button type='button' class='nav-tile' data-action='open_url' data-value='https://microsoftedge.microsoft.com/addons/Microsoft-Edge-Extensions-Home'><svg viewBox='0 0 24 24'><path d='M6 2L3 6v14a2 2 0 0 0 2 2h14a2 2 0 0 0 2-2V6l-3-4z'/><line x1='3' y1='6' x2='21' y2='6'/><path d='M16 10a4 4 0 0 1-8 0'/></svg><span>Edge Store</span><small>Add-ons</small></button>"
      << "<button type='button' class='nav-tile' data-action='open_updates' data-value=''><svg viewBox='0 0 24 24'><polyline points='23 4 23 10 17 10'/><polyline points='1 20 1 14 7 14'/><path d='M3.51 9a9 9 0 0 1 14.85-3.36L23 10M1 14l4.64 4.36A9 9 0 0 0 20.49 15'/></svg><span>Updates</span><small>v" << HtmlEscape(snap.app_version) << "</small></button>"
      << "<button type='button' class='nav-tile' data-action='new_private_tab' data-value=''><svg viewBox='0 0 24 24'><path d='M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z'/></svg><span>InPrivate</span><small>Ctrl+Shift+N</small></button>"
      << "</div>"
      << "<div class='sec-head'><div class='section-lbl'>Quick Links</div>"
      << "<div class='actions'>"
      << "<button type='button' class='mini-btn' id='btn-ql-add'>+ Add Link</button>"
      << "<button type='button' class='mini-btn' id='btn-ql-edit'>Edit</button>"
      << "<button type='button' class='mini-btn' id='btn-ql-reset'>Reset</button>"
      << "</div></div>"
      << "<div class='dials' id='dials'></div>"
      << "<form class='ql-editor' id='ql-form'>"
      << "<input id='ql-title' type='text' placeholder='Site name (e.g. YouTube)' style='min-width:160px;flex:1'>"
      << "<input id='ql-url' type='text' placeholder='https://example.com' style='min-width:220px;flex:2'>"
      << "<button class='btn primary' type='submit'>Save</button>"
      << "<button class='btn' type='button' id='btn-ql-cancel'>Cancel</button>"
      << "</form></div>"
      << SharedBridgeScript(snap)
      << "<script>const tpl='" << JsonEscape(eng_tpl) << "';"
      << R"JS(
let editingIdx=-1;
let editMode=false;
document.addEventListener('click',e=>{
  const btn=e.target.closest('[data-action]');
  if(btn){
    e.preventDefault();
    send(btn.getAttribute('data-action'),btn.getAttribute('data-value')||'');
  }
});
document.getElementById('sf').addEventListener('submit',e=>{
  e.preventDefault();
  const v=document.getElementById('q').value.trim();
  if(!v)return;
  if(/^browsebai:\/\//i.test(v)){send('nav',v);return;}
  if(/^https?:\/\//i.test(v))location.href=v;
  else if(/^[^\s]+\.[^\s]+$/.test(v))location.href='https://'+v;
  else location.href=tpl+encodeURIComponent(v);
});
function brandSvg(url){
  const u=(url||'').toLowerCase();
  if(u.includes('youtube.com')||u.includes('youtu.be'))return "<svg viewBox='0 0 24 24'><rect x='2' y='5' width='20' height='14' rx='4' fill='#ef4444'/><polygon points='10,9 16,12 10,15' fill='#ffffff'/></svg>";
  if(u.includes('github.com'))return "<svg viewBox='0 0 24 24' fill='#e2e8f0'><path d='M12 2C6.48 2 2 6.58 2 12.26c0 4.54 2.87 8.39 6.84 9.75.5.09.68-.22.68-.49 0-.24-.01-.88-.01-1.73-2.78.62-3.37-1.37-3.37-1.37-.45-1.18-1.11-1.49-1.11-1.49-.91-.64.07-.63.07-.63 1 .07 1.53 1.05 1.53 1.05.9 1.57 2.36 1.12 2.94.86.09-.67.35-1.12.63-1.38-2.22-.26-4.56-1.14-4.56-5.07 0-1.12.39-2.03 1.03-2.75-.1-.26-.45-1.3.1-2.71 0 0 .84-.28 2.75 1.05A9.38 9.38 0 0 1 12 6.84c.85 0 1.71.12 2.51.35 1.91-1.33 2.75-1.05 2.75-1.05.55 1.41.2 2.45.1 2.71.64.72 1.03 1.63 1.03 2.75 0 3.94-2.34 4.81-4.57 5.06.36.32.68.94.68 1.9 0 1.37-.01 2.48-.01 2.82 0 .27.18.59.69.49A10.26 10.26 0 0 0 22 12.26C22 6.58 17.52 2 12 2z'/></svg>";
  if(u.includes('reddit.com'))return "<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='10' fill='#f97316'/><circle cx='9' cy='11.5' r='1.3' fill='#ffffff'/><circle cx='15' cy='11.5' r='1.3' fill='#ffffff'/><path d='M8.5 15.2c1.1.9 2.2 1.2 3.5 1.2s2.4-.3 3.5-1.2' stroke='#ffffff' stroke-width='1.5' fill='none' stroke-linecap='round'/><circle cx='16.8' cy='7.2' r='1.2' fill='#ffffff'/></svg>";
  if(u.includes('twitch.tv'))return "<svg viewBox='0 0 24 24'><path d='M4 3h17v11l-4 4h-4l-3 3v-3H6V6L4 3z' fill='#9146ff'/><rect x='10' y='7' width='2' height='5' fill='#ffffff'/><rect x='15' y='7' width='2' height='5' fill='#ffffff'/></svg>";
  if(u.includes('wikipedia.org'))return "<svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='9.5' fill='#1e293b' stroke='#94a3b8' stroke-width='1.4'/><path d='M6.8 8.2l2.4 7.6 2.8-6.4 2.8 6.4 2.4-7.6' stroke='#e2e8f0' stroke-width='1.6' fill='none' stroke-linecap='round' stroke-linejoin='round'/></svg>";
  let host='';
  try{host=new URL(url).hostname;}catch(_){}
  const letter=esc((host.replace(/^www\./,'')[0]||'W').toUpperCase());
  if(host){
    return `<img src="https://www.google.com/s2/favicons?sz=32&domain=${encodeURIComponent(host)}" onerror="this.outerHTML='<span class=dial-badge>${letter}</span>'">`;
  }
  return `<span class="dial-badge">${letter}</span>`;
}
function openEditor(idx,title,url){
  editingIdx=idx;
  document.getElementById('ql-title').value=title||'';
  document.getElementById('ql-url').value=url||'';
  document.getElementById('ql-form').classList.add('show');
  document.getElementById('ql-title').focus();
}
function closeEditor(){
  editingIdx=-1;
  document.getElementById('ql-form').classList.remove('show');
}
document.getElementById('btn-ql-add').addEventListener('click',()=>openEditor(-1,'',''));
document.getElementById('btn-ql-edit').addEventListener('click',()=>{
  editMode=!editMode;
  document.getElementById('dials').classList.toggle('editing',editMode);
  document.getElementById('btn-ql-edit').textContent=editMode?'Done':'Edit';
});
document.getElementById('btn-ql-reset').addEventListener('click',()=>{closeEditor();send('reset_quick_links');});
document.getElementById('btn-ql-cancel').addEventListener('click',closeEditor);
document.getElementById('ql-form').addEventListener('submit',e=>{
  e.preventDefault();
  const t=document.getElementById('ql-title').value.trim();
  const u=document.getElementById('ql-url').value.trim();
  if(!u)return;
  if(editingIdx>=0) send('edit_quick_link',editingIdx+'\t'+(t||u)+'\t'+u);
  else send('add_quick_link',(t||u)+'\t'+u);
  closeEditor();
});
function editQuickLink(i){
  const ql=(STATE.quick_links||[])[i];
  if(ql) openEditor(i,ql.title,ql.url);
}
function deleteQuickLink(i){send('delete_quick_link',String(i));}
function render(){
  document.getElementById('tab-meta').textContent=`${STATE.open_tabs} tabs (${STATE.suspended_tabs} sleeping)`;
  const det=STATE.detected_extensions||[];
  const bar=document.getElementById('detect-bar');
  if(det.length){
    document.getElementById('detect-text').textContent=`${det.length} extension${det.length>1?'s':''} detected on this PC — ready to enable or disable.`;
    bar.classList.add('show');
  } else {
    bar.classList.remove('show');
  }
  const qls=STATE.quick_links||[];
  const el=document.getElementById('dials');
  if(!qls.length){
    el.innerHTML='<div class="empty" style="grid-column:1/-1;padding:16px">No Quick Links yet. Click <b>+ Add Link</b> above.</div>';
    return;
  }
  el.innerHTML=qls.map((q,i)=>`
    <div class="dial-wrap">
      <a class="dial" href="${esc(q.url)}">${brandSvg(q.url)}<span>${esc(q.title||q.url)}</span></a>
      <div class="dial-ctrls">
        <button type="button" class="dial-ctl" title="Edit" onclick="editQuickLink(${i})">&#9998;</button>
        <button type="button" class="dial-ctl del" title="Remove" onclick="deleteQuickLink(${i})">&times;</button>
      </div>
    </div>`).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

std::string BuildSettingsPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Settings - BrowseBai</title><style>"
      << kSharedCss
      << R"CSS(
.set-shell{max-width:1020px;margin:16px auto;padding:0 18px 40px;display:grid;grid-template-columns:192px minmax(0,1fr);gap:18px;align-items:start}
.set-side{position:sticky;top:64px;display:flex;flex-direction:column;gap:4px}
.set-search{width:100%;min-width:0!important;margin-bottom:8px;padding:6px 10px!important;font-size:12px!important;background:var(--panel)!important}
.snav{display:flex;align-items:center;justify-content:space-between;background:transparent;border:1px solid transparent;border-radius:8px;padding:7px 10px;color:var(--muted);font-size:12.5px;font-weight:500;cursor:pointer;text-align:left;transition:.12s}
.snav:hover{background:var(--panel);color:var(--text)}
.snav.active{background:var(--card);color:var(--accent);border-color:var(--border);font-weight:600}
.snav-dot{width:6px;height:6px;border-radius:99px;background:currentColor;opacity:.5}
.snav.active .snav-dot{opacity:1}
.set-pane{display:none}
.set-pane.active{display:block}
.set-shell.searching .set-pane{display:block}
.set-row.hidden{display:none}
.card.hidden{display:none}
.ram-strip{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-bottom:10px}
.ram-box{background:var(--card);border:1px solid var(--border);border-radius:8px;padding:8px 10px}
.ram-v{font-size:16px;font-weight:700;color:var(--accent)}
.ram-l{font-size:11px;color:var(--muted);margin-top:1px}
@media(max-width:720px){.set-shell{grid-template-columns:1fr}.set-side{position:static;flex-direction:row;flex-wrap:wrap}.set-search{flex-basis:100%}}
)CSS"
      << "</style></head><body>"
      << TopNavHtml("settings")
      << "<div class='set-shell' id='set-shell'>"
      << "<aside class='set-side'>"
      << "<input id='set-q' class='set-search' type='text' placeholder='Search settings...' oninput='applySettingsFilter()'>"
      << "<button class='snav active' data-cat='general' onclick=\"selectCat('general')\"><span>General</span><span class='snav-dot'></span></button>"
      << "<button class='snav' data-cat='appearance' onclick=\"selectCat('appearance')\"><span>Appearance</span><span class='snav-dot'></span></button>"
      << "<button class='snav' data-cat='performance' onclick=\"selectCat('performance')\"><span>Performance</span><span class='snav-dot'></span></button>"
      << "<button class='snav' data-cat='privacy' onclick=\"selectCat('privacy')\"><span>Privacy</span><span class='snav-dot'></span></button>"
      << "<button class='snav' data-cat='downloads' onclick=\"selectCat('downloads')\"><span>Downloads</span><span class='snav-dot'></span></button>"
      << "<button class='snav' data-cat='system' onclick=\"selectCat('system')\"><span>System &amp; Updates</span><span class='snav-dot'></span></button>"
      << "</aside>"
      << "<main class='set-main'>"
      << "<div id='banner' class='banner'><span id='banner-txt'></span><button class='banner-close' title='Dismiss' onclick=\"send('dismiss_banner')\">&times;</button></div>"
      << "<div id='set-empty' class='empty' style='display:none'>No settings match your search.</div>"

      // 1. GENERAL
      << "<div class='set-pane active' data-pane='general'>"
      << "<section class='card'><h2>Search &amp; Startup</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Default Search Engine</div><div class='row-desc'>Address bar, New Tab, and @yt/@gh/@rd/@w quick search shortcuts</div></div><div id='se-pills' class='pills'></div></div>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:6px'><div class='row-title'>Custom Search Engine URL (use %s for query)</div><div class='actions'><input id='inp-custom-se' class='inp' placeholder='https://example.com/search?q=%s' onkeydown=\"if(event.key==='Enter')send('set_custom_search',this.value)\"><button class='btn primary' onclick=\"send('set_custom_search',document.getElementById('inp-custom-se').value)\">Save URL</button></div></div>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:6px'><div class='row-title'>Address Bar Search Keywords</div><div class='row-desc'>Built-in: yt, gh, rd, w, wiki, ddg (plus @ aliases). Add custom prefixes below (e.g. mdn + https://developer.mozilla.org/en-US/search?q=%s)</div><div class='actions'><input id='inp-kw-key' class='inp' style='max-width:110px' placeholder='Keyword (e.g. mdn)'><input id='inp-kw-url' class='inp' placeholder='https://site.com/search?q=%s' onkeydown=\"if(event.key==='Enter'){const k=document.getElementById('inp-kw-key');send('add_search_keyword',k.value+'\\t'+this.value);k.value='';this.value='';}\"><button class='btn primary' onclick=\"const k=document.getElementById('inp-kw-key'),u=document.getElementById('inp-kw-url');send('add_search_keyword',k.value+'\\t'+u.value);k.value='';u.value='';\">Add</button></div><div id='kw-list' class='list'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Mouse Gestures (Right-Click + Drag)</div><div class='row-desc'>Drag Left = Back, Right = Forward, Down = Close Tab, Up = Reopen Tab</div></div><label class='switch'><input id='chk-gestures' type='checkbox' onchange=\"send('toggle_mouse_gestures',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Restore Open Tabs on Startup</div><div class='row-desc'>Reopen your previous tabs automatically</div></div><label class='switch'><input id='chk-restore' type='checkbox' onchange=\"send('toggle_restore',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "</section>"
      << "<section class='card'><h2>Isolated Profiles <span id='active-prof-badge' class='badge'>Default</span></h2>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:6px'><div class='row-title'>Window-Level Isolated Profiles (Zero Extra Browser Processes)</div><div class='row-desc'>Separate logins, cookies, and storage under one shared WebView2 runtime</div><div class='actions'><input id='inp-new-prof' class='inp' placeholder='Profile name (e.g. Dev, Gaming, Work)' onkeydown=\"if(event.key==='Enter'&&this.value.trim()){send('create_profile',this.value);this.value='';}\"><button class='btn primary' onclick=\"const el=document.getElementById('inp-new-prof');if(el&&el.value.trim()){send('create_profile',el.value);el.value='';}\">Create &amp; Open</button></div><div id='profiles-list' class='list'></div></div>"
      << "</section>"
      << "<section class='card'><h2>Browser Defaults</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Default Windows Browser <span id='def-br-badge' class='badge muted'>Not Set</span></div><div class='row-desc' id='def-br-desc'>Register BrowseBai for HTTP/HTTPS links and .html/.pdf files (per-user, no admin required)</div></div><div class='actions'><button id='btn-unreg-default' class='btn danger' style='display:none' onclick=\"send('unregister_default_browser')\">Unregister</button><button id='btn-set-default' class='btn primary' onclick=\"send('set_default_browser')\">Set as Default</button></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Auto-Detect Extensions on Startup</div><div class='row-desc'>Scan local Chrome, Edge, and Brave extension folders</div></div><label class='switch'><input id='chk-autodetect' type='checkbox' onchange=\"send('toggle_autodetect',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Backup &amp; Restore Settings</div><div class='row-desc'>Export or import bookmarks, Quick Links, blocklists, zooms, and preferences</div></div><div class='actions'><button class='btn' onclick=\"send('export_backup')\">Export Backup</button><button class='btn primary' onclick=\"send('import_backup')\">Import Backup</button></div></div>"
      << "</section></div>"

      // 2. APPEARANCE
      << "<div class='set-pane' data-pane='appearance'>"
      << "<section class='card'><h2>Theme &amp; Layout</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Chrome Theme</div><div class='row-desc'>Switch between pitch-black True OLED Stealth and Classic Slate chrome, flyouts, and internal pages.</div></div><div class='pills' id='chrome-theme-pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Accent Color</div><div class='row-desc'>Tabs, focus ring, menu, and internal pages</div></div><div id='accent-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Tab &amp; Chrome Corner Style</div><div class='row-desc'>Adjust corner roundness across tabs, URL bar, and Start Page cards</div></div><div id='corner-style-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Compact Mode</div><div class='row-desc'>Ultra-slim tab strip, nav bar, bookmarks bar, and vertical rail</div></div><label class='switch'><input id='chk-compact' type='checkbox' onchange=\"send('toggle_compact_mode',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Vertical Tabs Sidebar (Ctrl+Shift+Y)</div><div class='row-desc'>Single-row top bar with a collapsible left tab rail</div></div><label class='switch'><input id='chk-vtabs' type='checkbox' onchange=\"send('toggle_vertical_tabs',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Show Bookmarks Bar (Ctrl+Shift+B)</div><div class='row-desc'>Compact bookmarks strip below the address bar</div></div><label class='switch'><input id='chk-bmbar' type='checkbox' onchange=\"send('toggle_bmbar',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Prefer Dark Theme on Websites</div><div class='row-desc'>Request dark mode from websites that support it</div></div><label class='switch'><input id='chk-darkweb' type='checkbox' onchange=\"send('toggle_darkweb',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>UI Sound Effects</div><div class='row-desc'>Subtle chimes for tabs and toolbar actions</div></div><div class='actions'><button class='btn' onclick=\"send('test_ui_sound')\">Test</button><label class='switch'><input id='chk-sounds' type='checkbox' onchange=\"send('toggle_ui_sounds',this.checked?'1':'0')\"><span class='slider'></span></label></div></div>"
      << "</section>"
      << "<section class='card'><h2>Start Page</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Start Page Background</div><div class='row-desc'>Frosted backdrop and radial glow preset</div></div><div id='startbg-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Start Page Custom Wallpaper</div><div class='row-desc' id='wp-desc'>None (using frosted color preset)</div></div><div class='actions'><button class='btn primary' onclick=\"send('pick_start_wallpaper')\">Choose Image...</button><button class='btn' id='btn-clear-wp' onclick=\"send('clear_start_wallpaper')\">Clear</button></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Wallpaper Dimmer</div><div class='row-desc'>Dark overlay strength over custom wallpapers for crisp shortcut text</div></div><div id='wp-dim-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Ambient Effect Intensity</div><div class='row-desc'>Controls particle density for Start Page background effects (Snow, Sakura, Aurora, Fireflies, Stars, Embers)</div></div><div id='snow-int-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Start Page Card Style</div><div class='row-desc'>Switch search bar and shortcut cards between frosted glass, solid, or minimal outline</div></div><div id='card-style-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Start Page Brand Header</div><div class='row-desc'>Display the BrowseBai logo, a time-of-day greeting, or hide the header</div></div><div id='header-style-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Show Start Page Clock</div><div class='row-desc'>Display the frosted date and time pill in the top-right corner</div></div><label class='switch'><input id='chk-start-clock' type='checkbox' onchange=\"send('toggle_start_clock',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Show Quick Links Grid</div><div class='row-desc'>Display shortcut cards below the Start Page search bar</div></div><label class='switch'><input id='chk-start-ql' type='checkbox' onchange=\"send('toggle_start_ql',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Shortcut Grid Density</div><div class='row-desc'>Columns per row on the native Start Page (up to 16 shortcuts)</div></div><div id='grid-cols-pills' class='pills'></div></div>"
      << "</section>"
      << "<section class='card'><h2>Page Zoom</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Default Page Zoom</div><div class='row-desc'>Applied to websites without a custom per-site zoom</div></div><div id='def-zoom-pills' class='pills'></div></div>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:6px'><div class='row-title'>Saved Per-Site Zoom Levels</div><div id='site-zoom-list'></div></div>"
      << "</section></div>"

      // 3. PERFORMANCE
      << "<div class='set-pane' data-pane='performance'>"
      << "<section class='card'><h2>Performance &amp; RAM Guard</h2>"
      << "<div class='ram-strip' id='ram-cards'></div>"
      << "<div class='row set-row'><div><div class='row-title'>Live Memory &amp; Tab State</div><div class='row-desc' id='ram-live-desc'>Calculating live RAM usage...</div></div><div class='actions'><button class='btn' onclick=\"send('nav','browsebai://tasks')\">Task Manager</button><button class='btn danger' onclick=\"send('discard_all_bg')\">Discard All Background</button></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Boost Mode (HighQoS &amp; Fast Prewarm)</div><div class='row-desc'>Locks BrowseBai &amp; active WebView2 processes to HighQoS, keeps a warm tab pool, and speeds up tab hover-wake</div></div><label class='switch'><input id='chk-boost' type='checkbox' onchange=\"send('toggle_boost_mode',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Memory Mode</div><div class='row-desc'>Balanced keeps a fast pool; Ultra-Light closes idle controllers immediately</div></div><div id='mem-mode-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Auto-Suspend Idle Background Tabs</div><div class='row-desc'>Stage 1: pauses scripts via TrySuspend while preserving scroll state</div></div><div id='ram-pills' class='pills'></div></div>"
      << "<div class='row set-row'><div><div class='row-title'>Hard Discard Sleeping Tabs</div><div class='row-desc'>Stage 2: closes long-sleeping background WebViews to reclaim 100% renderer RAM</div></div><div id='discard-pills' class='pills'></div></div>"
      << "</section>"
      << "<section class='card'><h2>RAM Guard Exceptions (Never Sleep)</h2>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:6px'><div class='row-title'>Protect active web apps from RAM trimming &amp; tab sleep</div><div class='row-desc'>Sites listed here stay at full memory priority and never auto-suspend (e.g. gemini.google.com)</div><div class='actions'><input id='inp-never-sleep' class='inp' placeholder='e.g. gemini.google.com' onkeydown=\"if(event.key==='Enter'&&this.value.trim()){send('add_never_sleep',this.value);this.value='';}\"><button class='btn primary' onclick=\"const el=document.getElementById('inp-never-sleep');send('add_never_sleep',el.value);el.value=''\">Protect Site</button></div><div class='pills' style='margin-top:4px'><button class='pill' onclick=\"send('add_never_sleep','gemini.google.com')\">+ gemini.google.com</button><button class='pill' onclick=\"send('add_never_sleep','discord.com')\">+ discord.com</button><button class='pill' onclick=\"send('add_never_sleep','music.youtube.com')\">+ music.youtube.com</button></div></div>"
      << "<div id='never-sleep-list' class='list'></div>"
      << "</section></div>"

      // 4. PRIVACY
      << "<div class='set-pane' data-pane='privacy'>"
      << "<section class='card'><h2>Privacy</h2>"
      << "<div class='row set-row'><div><div class='row-title'>YouTube Ad Guard (Wi-Fi / Premium Safeguard)</div><div class='row-desc'>Strips YouTube ad placements and auto-skips fallback ads even when switching Wi-Fi/WLAN or if extensions pause</div></div><label class='switch'><input id='chk-yt-adguard' type='checkbox' onchange=\"send('toggle_yt_ad_guard',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Clear Cache on Exit</div><div class='row-desc'>Clears only disk cache automatically on close (keeps cookies, logins, history, saved passwords, downloads, and site storage intact)</div></div><label class='switch'><input id='chk-clear-exit' type='checkbox' onchange=\"send('toggle_clear_exit',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "</section>"
      << "<section class='card'><h2>Social Seen Blocker (Instagram, Facebook &amp; Messenger)</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Hide Story Seen</div><div class='row-desc'>Blocks story view receipts on Instagram and Facebook stories</div></div><label class='switch'><input id='chk-seen-stories' type='checkbox' onchange=\"send('toggle_seen_stories',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Hide Message Read Receipts</div><div class='row-desc'>Blocks DM &amp; Messenger Seen receipts without blocking outgoing messages</div></div><label class='switch'><input id='chk-seen-msgs' type='checkbox' onchange=\"send('toggle_seen_messages',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row'><div><div class='row-title'>Hide Typing Indicator</div><div class='row-desc'>Stops sending the &quot;is typing...&quot; signal while writing replies</div></div><label class='switch'><input id='chk-seen-typing' type='checkbox' onchange=\"send('toggle_seen_typing',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "</section>"
      << "</div>"

      // 5. DOWNLOADS
      << "<div class='set-pane' data-pane='downloads'>"
      << "<section class='card'><h2>Downloads</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Download Folder</div><div class='row-desc' id='dl-dir-desc'>Windows Default Downloads folder</div></div><div class='actions'><button class='btn primary' onclick=\"send('pick_download_dir')\">Choose Folder...</button><button class='btn' id='btn-reset-dldir' onclick=\"send('reset_download_dir')\">Reset</button></div></div>"
      << "</section></div>"

      // 6. SYSTEM & UPDATES
      << "<div class='set-pane' data-pane='system'>"
      << "<section class='card'><h2>PC Runtime &amp; Dependency Health</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Required Windows Files</div><div class='row-desc' id='rt-summary'>Scans WebView2 Evergreen, VC++ x64, Direct2D, and system DLLs</div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('copy_runtime_diag')\">Copy Diagnostics</button><button class='btn' onclick=\"send('rescan_runtime_deps')\">Re-Scan PC</button><button id='btn-install-missing-rt' class='btn primary' style='display:none' onclick=\"send('install_missing_deps')\">Install Missing</button></div></div>"
      << "<div id='rt-dep-list' style='margin-top:4px'></div></section>"
      << "<section class='card'><h2>Updates &amp; About</h2>"
      << "<div class='row set-row'><div><div class='row-title'>Auto-Update on Every Launch</div><div class='row-desc'>Checks GitHub Releases on launch, verifies SHA-256, and restarts</div></div><label class='switch'><input id='chk-autoupd' type='checkbox' onchange=\"send('toggle_autoupdate',this.checked?'1':'0')\"><span class='slider'></span></label></div>"
      << "<div class='row set-row' style='flex-direction:column;align-items:stretch;gap:8px'><div style='display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap'>"
      << "<div><div class='row-title' id='ver-title'></div><div class='row-desc' id='upd-status'></div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('check_update')\">Check for Updates</button><button id='btn-install-upd' class='btn ok' style='display:none' onclick=\"send('apply_update')\">Install Update (SHA-256)</button></div></div>"
      << "<div id='upd-prog-wrap' class='prog' style='display:none'><div id='upd-prog-fill' style='width:0%'></div></div></div>"
      << "</section></div>"

      << "</main></div>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
const ENGINES=[['google','Google'],['duckduckgo','DuckDuckGo'],['brave','Brave Search'],['bing','Bing'],['startpage','Startpage'],['custom','Custom']];
const MEM_MODES=[['balanced','Balanced'],['ultralight','Ultra-Light']];
const START_BGS=[['winter','Winter Snow'],['aurora','Aurora'],['sakura','Sakura'],['forest','Pine'],['slate','Slate'],['indigo','Indigo'],['emerald','Emerald'],['crimson','Crimson'],['obsidian','OLED']];
const SNOW_INTS=[['off','Off'],['gentle','Gentle'],['normal','Normal'],['heavy','Rich']];
const CARD_STYLES=[['glass','Glass'],['solid','Solid'],['outline','Outline']];
const CHROME_THEMES=[['oled','OLED Stealth'],['slate','Classic Slate']];
const CORNER_STYLES=[['sharp','Sharp'],['rounded','Rounded'],['pill','Pill']];
const HEADER_STYLES=[['logo','Logo'],['greeting','Greeting'],['hidden','Hidden']];
const ZOOM_OPTS=[80,90,100,110,125,150];
const RAM_OPTS=[[5,'5m'],[10,'10m'],[30,'30m'],[0,'Off']];
const DISCARD_OPTS=[[15,'15m'],[30,'30m'],[60,'60m'],[0,'Off']];
const ACCENT_OPTS=[['cyan','Cyan','#38bdf8'],['frost','Frost','#7dd3fc'],['neon','Neon','#22d3ee'],['indigo','Indigo','#818cf8'],['violet','Violet','#a855f7'],['emerald','Emerald','#34d399'],['amber','Amber','#fbbf24'],['rose','Rose','#fb7185']];
let ACTIVE_CAT='general';
let LAST_CAT_SEQ=0;

function selectCat(cat){
  ACTIVE_CAT=cat;
  const q=document.getElementById('set-q');
  if(q && q.value){q.value='';}
  document.getElementById('set-shell').classList.remove('searching');
  document.querySelectorAll('.snav').forEach(b=>b.classList.toggle('active',b.getAttribute('data-cat')===cat));
  document.querySelectorAll('.set-pane').forEach(p=>p.classList.toggle('active',p.getAttribute('data-pane')===cat));
  document.querySelectorAll('.set-row,.card').forEach(el=>el.classList.remove('hidden'));
  const emp=document.getElementById('set-empty'); if(emp) emp.style.display='none';
}

function applySettingsFilter(){
  const qEl=document.getElementById('set-q');
  const q=(qEl?qEl.value:'').trim().toLowerCase();
  const shell=document.getElementById('set-shell');
  const emp=document.getElementById('set-empty');
  if(!q){
    shell.classList.remove('searching');
    document.querySelectorAll('.set-row,.card').forEach(el=>el.classList.remove('hidden'));
    if(emp) emp.style.display='none';
    return;
  }
  shell.classList.add('searching');
  let shown=0;
  document.querySelectorAll('.set-pane .card').forEach(card=>{
    const rows=card.querySelectorAll('.set-row');
    let cardHits=0;
    const h2=card.querySelector('h2');
    const hdrMatch=h2 && (h2.innerText||'').toLowerCase().includes(q);
    if(rows.length){
      rows.forEach(r=>{
        const m=hdrMatch || (r.innerText||'').toLowerCase().includes(q);
        r.classList.toggle('hidden',!m);
        if(m){cardHits++;shown++;}
      });
    } else {
      const m=(card.innerText||'').toLowerCase().includes(q);
      if(m){cardHits++;shown++;}
    }
    card.classList.toggle('hidden',cardHits===0);
  });
  if(emp) emp.style.display=shown?'none':'block';
}

function render(){
  const b=document.getElementById('banner');
  const bt=document.getElementById('banner-txt');
  if(STATE.banner_notice){if(bt)bt.textContent=STATE.banner_notice;else b.textContent=STATE.banner_notice;b.classList.add('show');}else{b.classList.remove('show');}
  if((STATE.settings_cat_seq||0)>LAST_CAT_SEQ && STATE.settings_cat_target){LAST_CAT_SEQ=STATE.settings_cat_seq;selectCat(STATE.settings_cat_target);}
  document.getElementById('se-pills').innerHTML=ENGINES.map(([id,lbl])=>`<button class="pill ${STATE.search_engine===id?'active':''}" onclick="send('set_search','${id}')">${lbl}</button>`).join('');
  const mmEl=document.getElementById('mem-mode-pills'); if(mmEl) mmEl.innerHTML=MEM_MODES.map(([id,lbl])=>`<button class="pill ${(STATE.memory_mode||'balanced')===id?'active':''}" onclick="send('set_memory_mode','${id}')">${lbl}</button>`).join('');
  document.getElementById('ram-pills').innerHTML=RAM_OPTS.map(([m,lbl])=>`<button class="pill ${STATE.idle_suspend_minutes===m?'active':''}" onclick="send('set_suspend','${m}')">${lbl}</button>`).join('');
  document.getElementById('discard-pills').innerHTML=DISCARD_OPTS.map(([m,lbl])=>`<button class="pill ${STATE.hard_discard_minutes===m?'active':''}" onclick="send('set_discard','${m}')">${lbl}</button>`).join('');
  const activeTabs=Math.max(0,(STATE.open_tabs||0)-(STATE.suspended_tabs||0)-(STATE.discarded_tabs||0));
  const rcEl=document.getElementById('ram-cards');
  if(rcEl){
    rcEl.innerHTML=`<div class='ram-box'><div class='ram-v'>${STATE.total_ram_mb||0} MB</div><div class='ram-l'>Total RAM</div></div>`
      +`<div class='ram-box'><div class='ram-v'>${activeTabs}</div><div class='ram-l'>Active Tabs</div></div>`
      +`<div class='ram-box'><div class='ram-v'>${STATE.suspended_tabs||0}</div><div class='ram-l'>Sleeping</div></div>`
      +`<div class='ram-box'><div class='ram-v'>${STATE.discarded_tabs||0}</div><div class='ram-l'>Discarded</div></div>`;
  }
  const rEl=document.getElementById('ram-live-desc');
  if(rEl) rEl.textContent=`Total RAM: ${STATE.total_ram_mb||0} MB  ·  ${activeTabs} active  ·  ${STATE.suspended_tabs||0} sleeping  ·  ${STATE.discarded_tabs||0} hard-discarded`;
  const ssEl=document.getElementById('chk-seen-stories'); if(ssEl) ssEl.checked=!!STATE.seen_block_stories;
  const smEl=document.getElementById('chk-seen-msgs'); if(smEl) smEl.checked=!!STATE.seen_block_messages;
  const styEl=document.getElementById('chk-seen-typing'); if(styEl) styEl.checked=!!STATE.seen_block_typing;
  const ytaEl=document.getElementById('chk-yt-adguard'); if(ytaEl) ytaEl.checked=(STATE.youtube_ad_guard!==false);
  const bstEl=document.getElementById('chk-boost'); if(bstEl) bstEl.checked=!!STATE.boost_mode;
  const cseEl=document.getElementById('inp-custom-se'); if(cseEl && document.activeElement!==cseEl) cseEl.value=STATE.custom_search_url||'';
  const nsEl=document.getElementById('never-sleep-list');
  if(nsEl){const ns=STATE.never_sleep_sites||[];nsEl.innerHTML=ns.length?ns.map(d=>`<div class='row'><div class='row-main'><div class='row-title'>${esc(d)}</div><div class='row-desc'>Never suspended or RAM-trimmed</div></div><button class='btn danger' onclick="send('remove_never_sleep','${escJsAttr(d)}')">Remove</button></div>`).join(''):`<div class='empty'>No protected sites yet.</div>`;}
  document.getElementById('chk-darkweb').checked=!!STATE.prefer_dark_web;
  document.getElementById('chk-restore').checked=!!STATE.restore_session;
  const gsEl=document.getElementById('chk-gestures'); if(gsEl) gsEl.checked=(STATE.mouse_gestures!==false);
  const apb=document.getElementById('active-prof-badge'); if(apb) apb.textContent=STATE.active_profile||'Default';
  const pfEl=document.getElementById('profiles-list');
  if(pfEl){
    const curP=STATE.active_profile||'';
    const listP=['',...(STATE.profiles||[])];
    pfEl.innerHTML=listP.map(p=>{
      const lbl=p||'Default';
      const isCur=(p===curP);
      return `<div class='row' style='padding:5px 0'><div class='row-main'><div class='row-title'>${esc(lbl)}${isCur?` <span class='badge ok'>Current Window</span>`:''}</div><div class='row-desc'>${p?'Isolated cookies, logins &amp; site data':'Primary BrowseBai profile'}</div></div><div class='actions'><button class='btn primary' onclick=\"send('open_profile','${escJsAttr(p)}')\">Open Window</button>`+(p?`<button class='btn danger' onclick=\"send('delete_profile','${escJsAttr(p)}')\">Delete</button>`:'')+`</div></div>`;
    }).join('');
  }
  const kwEl=document.getElementById('kw-list'); if(kwEl){const kws=STATE.search_keywords||[];kwEl.innerHTML=kws.length?kws.map(x=>`<div class='row' style='padding:5px 0'><div class='row-main'><div class='row-title'>${esc(x.keyword)}</div><div class='row-desc'>${esc(x.url_template)}</div></div><button class='btn danger' onclick="send('delete_search_keyword','${escJsAttr(x.keyword)}')">Remove</button></div>`).join(''):`<div class='row-desc'>No custom keywords yet. Built-in yt, gh, rd, w, wiki, and ddg are active.</div>`;}
  document.getElementById('accent-pills').innerHTML=ACCENT_OPTS.map(([id,lbl,hex])=>`<button class="pill ${STATE.accent_color===id?'active':''}" onclick="send('set_accent','${id}')"><span style="display:inline-block;width:8px;height:8px;border-radius:999px;background:${hex};margin-right:5px;vertical-align:middle"></span>${lbl}</button>`).join('');
  document.getElementById('chk-bmbar').checked=!!STATE.show_bookmarks_bar;
  const cmpEl=document.getElementById('chk-compact'); if(cmpEl) cmpEl.checked=!!STATE.compact_mode;
  const sndEl=document.getElementById('chk-sounds'); if(sndEl) sndEl.checked=!!STATE.ui_sounds_enabled;
  const vtEl=document.getElementById('chk-vtabs'); if(vtEl) vtEl.checked=!!STATE.vertical_tabs_enabled;
  const bgEl=document.getElementById('startbg-pills'); if(bgEl) bgEl.innerHTML=START_BGS.map(([id,lbl])=>`<button class="pill ${(STATE.start_bg_preset||'winter')===id?'active':''}" onclick="send('set_start_bg','${id}')">${lbl}</button>`).join('');
  const snEl=document.getElementById('snow-int-pills'); if(snEl) snEl.innerHTML=SNOW_INTS.map(([id,lbl])=>`<button class="pill ${(STATE.snow_intensity||'normal')===id?'active':''}" onclick="send('set_snow_intensity','${id}')">${lbl}</button>`).join('');
  const csEl=document.getElementById('card-style-pills'); if(csEl) csEl.innerHTML=CARD_STYLES.map(([id,lbl])=>`<button class="pill ${(STATE.start_card_style||'glass')===id?'active':''}" onclick="send('set_start_card_style','${id}')">${lbl}</button>`).join('');
  const ctEl=document.getElementById('chrome-theme-pills'); if(ctEl) ctEl.innerHTML=CHROME_THEMES.map(([id,lbl])=>`<button class="pill ${(STATE.chrome_theme||'oled')===id?'active':''}" onclick="send('set_chrome_theme','${id}')">${lbl}</button>`).join('');
  const cnEl=document.getElementById('corner-style-pills'); if(cnEl) cnEl.innerHTML=CORNER_STYLES.map(([id,lbl])=>`<button class="pill ${(STATE.chrome_corner_style||'rounded')===id?'active':''}" onclick="send('set_chrome_corner_style','${id}')">${lbl}</button>`).join('');
  const hsEl=document.getElementById('header-style-pills'); if(hsEl) hsEl.innerHTML=HEADER_STYLES.map(([id,lbl])=>`<button class="pill ${(STATE.start_header_style||'logo')===id?'active':''}" onclick="send('set_start_header_style','${id}')">${lbl}</button>`).join('');
  const scEl=document.getElementById('chk-start-clock'); if(scEl) scEl.checked=(STATE.show_start_clock!==false);
  const sqlEl=document.getElementById('chk-start-ql'); if(sqlEl) sqlEl.checked=(STATE.show_start_quick_links!==false);
  const dimEl=document.getElementById('wp-dim-pills'); if(dimEl) dimEl.innerHTML=[['light','Light'],['medium','Medium'],['deep','Deep']].map(([id,lbl])=>`<button class="pill ${(STATE.start_wallpaper_dim||'medium')===id?'active':''}" onclick="send('set_wallpaper_dim','${id}')">${lbl}</button>`).join('');
  const gcEl=document.getElementById('grid-cols-pills'); if(gcEl) gcEl.innerHTML=[[4,'4 Columns'],[5,'5 Columns']].map(([n,lbl])=>`<button class="pill ${(STATE.start_grid_cols||4)===n?'active':''}" onclick="send('set_start_grid_cols','${n}')">${lbl}</button>`).join('');
  const wpDesc=document.getElementById('wp-desc');
  const wpClear=document.getElementById('btn-clear-wp');
  const dldEl=document.getElementById('dl-dir-desc'); const dldReset=document.getElementById('btn-reset-dldir');
  if(dldEl){const dd=STATE.custom_download_dir||''; dldEl.textContent=dd?('Saving to: '+dd):'Windows Default Downloads folder'; if(dldReset) dldReset.style.display=dd?'inline-block':'none';}
  if(wpDesc){const wp=STATE.start_wallpaper_path||''; wpDesc.textContent=wp?('Active: '+wp.split(/[\\/]/).pop()):'None (using frosted color preset)'; if(wpClear) wpClear.style.display=wp?'inline-block':'none';}
  const rtList=document.getElementById('rt-dep-list');
  const rtSum=document.getElementById('rt-summary');
  const rtBtn=document.getElementById('btn-install-missing-rt');
  if(rtList){
    const deps=STATE.runtime_deps||[];
    const miss=deps.filter(d=>!d.installed);
    if(rtSum) rtSum.textContent=!deps.length?'Scanning PC runtime & storage health...':(miss.length?(miss.length+' issue(s) detected on this PC'):('All '+deps.length+' required PC runtime & storage checks verified'));
    if(rtBtn) rtBtn.style.display=miss.length?'inline-block':'none';
    rtList.innerHTML=deps.map(d=>`<div class='row set-row' style='padding:6px 0'><div><div class='row-title'>${esc(d.name)} <span class='badge ${d.installed?'ok':'warn'}'>${d.installed?'Installed':'Missing'}</span></div><div class='row-desc'>${esc(d.detail)}</div></div>${(!d.installed&&d.can_install)?`<button class='btn primary' onclick="send('install_runtime_dep','${escJsAttr(d.id)}')">Install</button>`:''}</div>`).join('');
  }
  const dzEl=document.getElementById('def-zoom-pills'); if(dzEl) dzEl.innerHTML=ZOOM_OPTS.map(p=>`<button class="pill ${(STATE.default_zoom_pct||100)===p?'active':''}" onclick="send('set_default_zoom','${p}')">${p}%</button>`).join('');
  const szEl=document.getElementById('site-zoom-list'); if(szEl){const sz=STATE.site_zooms||[]; szEl.innerHTML=sz.length?sz.map(z=>`<div class='row' style='padding:5px 0'><div><div class='row-title'>${esc(z.host)}</div><div class='row-desc'>Saved at ${z.pct}%</div></div><button class='btn' onclick="send('clear_site_zoom','${escJsAttr(z.host)}')">Reset</button></div>`).join(''):`<div class='row-desc'>No custom per-site zoom overrides saved yet.</div>`;}
  const dbBadge=document.getElementById('def-br-badge');
  const dbDesc=document.getElementById('def-br-desc');
  const dbBtn=document.getElementById('btn-set-default');
  const dbUnreg=document.getElementById('btn-unreg-default');
  if(dbBadge){
    if(STATE.is_default_browser){dbBadge.textContent='Default';dbBadge.className='badge ok';if(dbDesc)dbDesc.textContent='BrowseBai is your active Windows default browser for HTTP/HTTPS links.';if(dbBtn)dbBtn.textContent='Open Default Apps';}
    else if(STATE.default_browser_registered){dbBadge.textContent='Registered';dbBadge.className='badge';if(dbDesc)dbDesc.textContent='Registered with Windows for HTTP/HTTPS and .html/.pdf. Pick BrowseBai in Windows Default Apps.';if(dbBtn)dbBtn.textContent='Open Default Apps';}
    else{dbBadge.textContent='Not Set';dbBadge.className='badge muted';if(dbDesc)dbDesc.textContent='Register BrowseBai for HTTP/HTTPS links and .html/.pdf files (per-user, no admin required)';if(dbBtn)dbBtn.textContent='Set as Default';}
  }
  if(dbUnreg) dbUnreg.style.display=STATE.default_browser_registered?'inline-block':'none';
  document.getElementById('chk-autodetect').checked=!!STATE.auto_detect_extensions;
  document.getElementById('chk-autoupd').checked=!!STATE.auto_install_updates;
  document.getElementById('chk-clear-exit').checked=!!STATE.clear_on_exit;
  document.getElementById('ver-title').textContent=`BrowseBai v${STATE.app_version} • GitHub SHA-256 Auto-Updater`;
  document.getElementById('upd-status').textContent=STATE.update_status||'Click Check for Updates to query github.com/leebayouk/BrowseBai';
  document.getElementById('btn-install-upd').style.display=(STATE.update_available&&!STATE.update_in_progress)?'inline-block':'none';
  const pw=document.getElementById('upd-prog-wrap');
  if(STATE.update_in_progress){pw.style.display='block';document.getElementById('upd-prog-fill').style.width=(STATE.update_percent||0)+'%';}else{pw.style.display='none';}
  const sq=document.getElementById('set-q');
  if(sq && sq.value.trim()) applySettingsFilter();
}
window.__bbSelectCat=selectCat;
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
      << "<div class='page-head'><div><h1>Bookmarks</h1><div class='sub'>Your saved sites (supports Chrome/Edge/Brave HTML import &amp; export)</div></div>"
      << "<div class='actions'><input id='q' type='text' style='width:220px' placeholder='Filter bookmarks...' oninput='render()'>"
      << "<button class='btn' onclick=\"send('import_bookmarks')\">Import HTML</button>"
      << "<button class='btn primary' onclick=\"send('export_bookmarks')\">Export HTML</button></div></div>"
      << "<div id='banner' class='banner'></div>"
      << "<div id='list'></div></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function render(){
  const b=document.getElementById('banner');if(b){if(STATE.banner_notice){b.textContent=STATE.banner_notice;b.classList.add('show');}else{b.classList.remove('show');}}
  const q=(document.getElementById('q').value||'').toLowerCase();
  const items=(STATE.bookmarks||[]).map((b,i)=>({...b,idx:i})).filter(b=>!q||b.title.toLowerCase().includes(q)||b.url.toLowerCase().includes(q));
  const el=document.getElementById('list');
  if(!items.length){el.innerHTML='<div class="empty">No bookmarks saved yet. Click the bookmark icon in the toolbar to save any page.</div>';return;}
  el.innerHTML=items.map(b=>`<div class="list-item"><div class="list-main"><div class="list-title">${esc(b.title||b.url)}</div><div class="list-url">${esc(b.url)}</div></div><div class="actions"><button class="btn primary" onclick="send('open_url','${escJsAttr(b.url)}')">Open</button><button class="btn danger" onclick="send('delete_bookmark','${b.idx}')">Delete</button></div></div>`).join('');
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
  el.innerHTML=items.map(h=>`<div class="list-item"><div class="list-main"><div class="list-title">${esc(h.title||h.url)}</div><div class="list-url">${esc(h.url)}</div></div><div class="actions"><button class="btn" onclick="send('open_url','${escJsAttr(h.url)}')">Open</button></div></div>`).join('');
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
      <button class="btn ${e.pinned?'primary':''}" onclick="send('pin_ext','${escJsAttr(e.id)}::${e.pinned?'0':'1'}')">${e.pinned?'Pinned':'Pin'}</button>
      <button class="btn" onclick="send('toggle_ext','${escJsAttr(e.id)}::${e.enabled?'0':'1'}')">${e.enabled?'Disable':'Enable'}</button>
      <button class="btn danger" onclick="send('remove_ext','${escJsAttr(e.id)}')">Remove</button>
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
      << "<div class='page-head'><div><h1>Downloads</h1><div class='sub' id='dl-sub'>Active and completed downloads this session</div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('pick_download_dir')\">Download Folder...</button>"
      << "</div></div>"
      << "<div id='list'></div></main>"
      << SharedBridgeScript(snap)
      << R"JS(<script>
function fmt(b){if(!b||b<=0)return '0 B';const u=['B','KB','MB','GB'];let i=0,v=b;while(v>=1024&&i<3){v/=1024;i++;}return (i?v.toFixed(1):v)+' '+u[i];}
function render(){
  const sub=document.getElementById('dl-sub');
  if(sub) sub.textContent=STATE.custom_download_dir?('Saving to: '+STATE.custom_download_dir):'Saving to Windows Default Downloads folder';
  const dls=[...(STATE.downloads||[])].reverse();
  const el=document.getElementById('list');
  if(!dls.length){el.innerHTML='<div class="empty">No downloads yet this session.</div>';return;}
  el.innerHTML=dls.map(d=>{
    const pct=d.status==='completed'?100:(d.total_bytes>0?Math.min(100,Math.round(d.bytes_received*100/d.total_bytes)):0);
    const spd=d.speed_text?(' &bull; '+d.speed_text):'';
    const eta=d.eta_text?(' &bull; '+d.eta_text):'';
    const meta=d.status==='completed'?`Completed (${fmt(d.bytes_received)})`:d.status==='interrupted'?`Interrupted (${fmt(d.bytes_received)})`:d.status==='paused'?`Paused (${fmt(d.bytes_received)})`:`${fmt(d.bytes_received)}${d.total_bytes>0?' / '+fmt(d.total_bytes):''}${spd}${eta}`;
    return `<div class="list-item"><div class="list-main"><div class="list-title">${esc(d.filename)}</div><div class="list-url">${meta} &bull; ${esc(d.url)}</div><div class="prog ${d.status==='completed'?'done':''}"><div style="width:${pct}%"></div></div></div><div class="actions">${d.status==='completed'?`<button class="btn primary" onclick="send('dl_open','${d.id}')">Open</button>`:''}${d.status==='in_progress'||d.status==='paused'?`<button class="btn" onclick="send('dl_pause','${d.id}')">${d.status==='paused'?'Resume':'Pause'}</button>`:''}${d.status==='interrupted'?`<button class="btn primary" onclick="send('dl_retry','${d.id}')">Retry</button>`:''}<button class="btn" onclick="send('dl_folder','${d.id}')">Folder</button><button class="btn danger" onclick="send('dl_dismiss','${d.id}')">Remove</button></div></div>`;
  }).join('');
}
render();
</script></body></html>)JS";
    return h.str();
}

} // namespace

std::string SerializeSnapshotJson(const UiPageSnapshot& snap) {
    std::string j;
    j.reserve(1024 + (snap.bookmarks.size() + snap.history.size() + snap.extensions.size()) * 96);

    auto append_str = [&](std::string_view sv) {
        j.push_back('"');
        AppendJsonEscaped(j, sv);
        j.push_back('"');
    };
    auto append_bool = [&](bool v) {
        j.append(v ? "true" : "false");
    };
    auto append_u64 = [&](uint64_t v) {
        char num[24];
        const auto [ptr, ec] = std::to_chars(num, num + sizeof(num), v);
        if (ec == std::errc{}) j.append(num, static_cast<size_t>(ptr - num));
    };
    auto append_i64 = [&](int64_t v) {
        char num[24];
        const auto [ptr, ec] = std::to_chars(num, num + sizeof(num), v);
        if (ec == std::errc{}) j.append(num, static_cast<size_t>(ptr - num));
    };

    j.append("{\"app_version\":"); append_str(snap.app_version);
    j.append(",\"active_profile\":"); append_str(snap.active_profile);
    j.append(",\"profiles\":[");
    for (size_t i = 0; i < snap.profiles.size(); ++i) {
        if (i) j.push_back(',');
        append_str(snap.profiles[i]);
    }
    j.push_back(']');
    j.append(",\"search_engine\":"); append_str(snap.search_engine);
    j.append(",\"custom_search_url\":"); append_str(snap.custom_search_url);
    j.append(",\"accent_color\":"); append_str(snap.accent_color);
    j.append(",\"memory_mode\":"); append_str(snap.memory_mode);
    j.append(",\"start_bg_preset\":"); append_str(snap.start_bg_preset);
    j.append(",\"snow_intensity\":"); append_str(NormalizeSnowIntensity(snap.snow_intensity));
    j.append(",\"start_card_style\":"); append_str(NormalizeStartCardStyle(snap.start_card_style));
    j.append(",\"chrome_theme\":"); append_str(NormalizeChromeTheme(snap.chrome_theme));
    j.append(",\"chrome_corner_style\":"); append_str(NormalizeChromeCornerStyle(snap.chrome_corner_style));
    j.append(",\"start_header_style\":"); append_str(NormalizeStartHeaderStyle(snap.start_header_style));
    j.append(",\"show_start_clock\":"); append_bool(snap.show_start_clock);
    j.append(",\"show_start_quick_links\":"); append_bool(snap.show_start_quick_links);
    j.append(",\"start_wallpaper_path\":"); append_str(snap.start_wallpaper_path);
    j.append(",\"start_grid_cols\":"); append_i64(NormalizeStartGridCols(snap.start_grid_cols));
    j.append(",\"start_wallpaper_dim\":"); append_str(NormalizeWallpaperDim(snap.start_wallpaper_dim));
    j.append(",\"custom_download_dir\":"); append_str(snap.custom_download_dir);
    j.append(",\"runtime_deps\":[");
    for (size_t i = 0; i < snap.runtime_deps.size(); ++i) {
        if (i) j.push_back(',');
        const auto& d = snap.runtime_deps[i];
        j.append("{\"id\":"); append_str(d.id);
        j.append(",\"name\":"); append_str(d.name);
        j.append(",\"detail\":"); append_str(d.detail);
        j.append(",\"installed\":"); append_bool(d.installed);
        j.append(",\"critical\":"); append_bool(d.critical);
        j.append(",\"can_install\":"); append_bool(!d.installer_url.empty() || d.id == "webview2_loader");
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"task_tabs\":[");
    for (size_t i = 0; i < snap.task_tabs.size(); ++i) {
        if (i) j.push_back(',');
        const auto& t = snap.task_tabs[i];
        j.append("{\"tab_index\":"); append_i64(t.tab_index);
        j.append(",\"tab_id\":"); append_i64(t.tab_id);
        j.append(",\"title\":"); append_str(t.title);
        j.append(",\"host\":"); append_str(t.host);
        j.append(",\"active\":"); append_bool(t.active);
        j.append(",\"is_protected\":"); append_bool(t.is_protected);
        j.append(",\"suspended\":"); append_bool(t.suspended);
        j.append(",\"discarded\":"); append_bool(t.discarded);
        j.append(",\"low_mem\":"); append_bool(t.low_mem);
        j.append(",\"is_private\":"); append_bool(t.is_private);
        j.append(",\"audible\":"); append_bool(t.audible);
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"processes\":[");
    for (size_t i = 0; i < snap.processes.size(); ++i) {
        if (i) j.push_back(',');
        const auto& p = snap.processes[i];
        j.append("{\"pid\":"); append_u64(p.pid);
        j.append(",\"kind\":"); append_str(p.kind);
        j.append(",\"ram_mb\":"); append_u64(p.ram_mb);
        j.append(",\"can_kill\":"); append_bool(p.can_kill);
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"never_sleep_sites\":[");
    for (size_t i = 0; i < snap.never_sleep_sites.size(); ++i) {
        if (i) j.push_back(',');
        append_str(snap.never_sleep_sites[i]);
    }
    j.push_back(']');
    j.append(",\"idle_suspend_minutes\":"); append_u64(snap.idle_suspend_minutes);
    j.append(",\"hard_discard_minutes\":"); append_u64(snap.hard_discard_minutes);
    j.append(",\"prefer_dark_web\":"); append_bool(snap.prefer_dark_web);
    j.append(",\"restore_session\":"); append_bool(snap.restore_session);
    j.append(",\"clear_on_exit\":"); append_bool(snap.clear_on_exit);
    j.append(",\"auto_detect_extensions\":"); append_bool(snap.auto_detect_extensions);
    j.append(",\"show_bookmarks_bar\":"); append_bool(snap.show_bookmarks_bar);
    j.append(",\"ui_sounds_enabled\":"); append_bool(snap.ui_sounds_enabled);
    j.append(",\"vertical_tabs_enabled\":"); append_bool(snap.vertical_tabs_enabled);
    j.append(",\"compact_mode\":"); append_bool(snap.compact_mode);
    j.append(",\"auto_install_updates\":"); append_bool(snap.auto_install_updates);
    j.append(",\"seen_block_stories\":"); append_bool(snap.seen_block_stories);
    j.append(",\"seen_block_messages\":"); append_bool(snap.seen_block_messages);
    j.append(",\"seen_block_typing\":"); append_bool(snap.seen_block_typing);
    j.append(",\"youtube_ad_guard\":"); append_bool(snap.youtube_ad_guard);
    j.append(",\"auto_translate_english\":"); append_bool(snap.auto_translate_english);
    j.append(",\"translate_target_lang\":"); append_str(NormalizeTranslateLangCode(snap.translate_target_lang));
    j.append(",\"mouse_gestures\":"); append_bool(snap.mouse_gestures);
    j.append(",\"boost_mode\":"); append_bool(snap.boost_mode);
    j.append(",\"open_tabs\":"); append_u64(snap.open_tabs);
    j.append(",\"suspended_tabs\":"); append_u64(snap.suspended_tabs);
    j.append(",\"discarded_tabs\":"); append_u64(snap.discarded_tabs);
    j.append(",\"total_ram_mb\":"); append_u64(snap.total_ram_mb);
    j.append(",\"open_windows\":"); append_u64(snap.open_windows);
    j.append(",\"update_status\":"); append_str(snap.update_status);
    j.append(",\"update_available\":"); append_bool(snap.update_available);
    j.append(",\"update_in_progress\":"); append_bool(snap.update_in_progress);
    j.append(",\"update_percent\":"); append_i64(snap.update_percent);
    j.append(",\"latest_tag\":"); append_str(snap.latest_tag);
    j.append(",\"banner_notice\":"); append_str(snap.banner_notice);
    j.append(",\"settings_cat_target\":"); append_str(snap.settings_cat_target);
    j.append(",\"settings_cat_seq\":"); append_u64(snap.settings_cat_seq);

    j.append(",\"quick_links\":[");
    for (size_t i = 0; i < snap.quick_links.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"title\":"); append_str(snap.quick_links[i].title);
        j.append(",\"url\":"); append_str(snap.quick_links[i].url);
        j.push_back('}');
    }
    j.append("],\"bookmarks\":[");
    for (size_t i = 0; i < snap.bookmarks.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"title\":"); append_str(snap.bookmarks[i].title);
        j.append(",\"url\":"); append_str(snap.bookmarks[i].url);
        j.push_back('}');
    }
    j.append("],\"history\":[");
    for (size_t i = 0; i < snap.history.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"title\":"); append_str(snap.history[i].title);
        j.append(",\"url\":"); append_str(snap.history[i].url);
        j.push_back('}');
    }
    j.append("],\"extensions\":[");
    for (size_t i = 0; i < snap.extensions.size(); ++i) {
        if (i) j.push_back(',');
        const auto& e = snap.extensions[i];
        j.append("{\"id\":"); append_str(e.id);
        j.append(",\"name\":"); append_str(e.name);
        j.append(",\"enabled\":"); append_bool(e.enabled);
        j.append(",\"pinned\":"); append_bool(e.pinned);
        j.push_back('}');
    }
    j.append("],\"detected_extensions\":[");
    for (size_t i = 0; i < snap.detected_extensions.size(); ++i) {
        if (i) j.push_back(',');
        const auto& d = snap.detected_extensions[i];
        j.append("{\"key\":"); append_str(d.key);
        j.append(",\"name\":"); append_str(d.name);
        j.append(",\"source\":"); append_str(d.source);
        j.append(",\"folder_path\":"); append_str(d.folder_path);
        j.push_back('}');
    }
    j.append("],\"downloads\":[");
    for (size_t i = 0; i < snap.downloads.size(); ++i) {
        if (i) j.push_back(',');
        const auto& d = snap.downloads[i];
        j.append("{\"id\":"); append_i64(d.id);
        j.append(",\"filename\":"); append_str(d.filename);
        j.append(",\"url\":"); append_str(d.url);
        j.append(",\"bytes_received\":"); append_i64(d.bytes_received);
        j.append(",\"total_bytes\":"); append_i64(d.total_bytes);
        j.append(",\"status\":"); append_str(d.status);
        j.append(",\"speed_text\":"); append_str(FormatDownloadSpeed(d.speed_bps));
        j.append(",\"eta_text\":"); append_str(FormatEtaSeconds(d.eta_seconds));
        j.push_back('}');
    }
    j.append("],\"permissions\":[");
    for (size_t i = 0; i < snap.permissions.size(); ++i) {
        if (i) j.push_back(',');
        const auto& p = snap.permissions[i];
        j.append("{\"key\":"); append_str(p.key);
        j.append(",\"host\":"); append_str(p.host);
        j.append(",\"kind\":"); append_str(p.kind);
        j.append(",\"allow\":"); append_bool(p.allow);
        j.push_back('}');
    }
    j.append("],\"active_bookmarked\":"); append_bool(snap.active_bookmarked);
    j.append(",\"active_bookmarkable\":"); append_bool(snap.active_bookmarkable);
    j.append(",\"active_title\":"); append_str(snap.active_title);
    j.append(",\"active_url\":"); append_str(snap.active_url);
    j.append(",\"active_host\":"); append_str(snap.active_host);
    j.append(",\"active_site_dark_mode\":"); append_bool(snap.active_site_dark_mode);
    j.append(",\"active_site_copy_unlock\":"); append_bool(snap.active_site_copy_unlock);
    j.append(",\"active_site_protected\":"); append_bool(snap.active_site_protected);
    j.append(",\"split_view_active\":"); append_bool(snap.split_view_active);
    j.append(",\"active_zoom_pct\":"); append_i64(snap.active_zoom_pct);
    j.append(",\"active_auto_refresh_sec\":"); append_i64(snap.active_auto_refresh_sec);
    j.append(",\"active_media_speed\":");
    {
        char spbuf[32]{};
        std::snprintf(spbuf, sizeof(spbuf), "%.2f", ClampMediaPlaybackSpeed(snap.active_media_speed));
        j.append(spbuf);
    }
    j.append(",\"active_media_boost_pct\":"); append_i64(ClampVolumeBoostPct(snap.active_media_boost_pct));
    j.append(",\"search_keywords\":[");
    for (size_t i = 0; i < snap.search_keywords.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"keyword\":"); append_str(snap.search_keywords[i].keyword);
        j.append(",\"url_template\":"); append_str(snap.search_keywords[i].url_template);
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"reading_list\":[");
    for (size_t i = 0; i < snap.reading_list.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"title\":"); append_str(snap.reading_list[i].title);
        j.append(",\"url\":"); append_str(snap.reading_list[i].url);
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"default_browser_registered\":"); append_bool(snap.default_browser_registered);
    j.append(",\"is_default_browser\":"); append_bool(snap.is_default_browser);
    j.append(",\"default_zoom_pct\":"); append_i64(static_cast<int64_t>(std::lround(ClampDefaultZoom(snap.default_zoom) * 100.0)));
    j.append(",\"site_zooms\":[");
    for (size_t i = 0; i < snap.site_zooms.size(); ++i) {
        if (i) j.push_back(',');
        j.append("{\"host\":"); append_str(snap.site_zooms[i].first);
        j.append(",\"pct\":"); append_i64(static_cast<int64_t>(std::lround(ClampZoomFactor(snap.site_zooms[i].second) * 100.0)));
        j.push_back('}');
    }
    j.push_back(']');
    j.append(",\"media_tabs\":[");
    for (size_t i = 0; i < snap.media_tabs.size(); ++i) {
        if (i) j.push_back(',');
        const auto& m = snap.media_tabs[i];
        j.append("{\"tab_index\":"); append_i64(m.tab_index);
        j.append(",\"title\":"); append_str(m.title);
        j.append(",\"url\":"); append_str(m.url);
        j.append(",\"audible\":"); append_bool(m.audible);
        j.append(",\"muted\":"); append_bool(m.muted);
        j.push_back('}');
    }
    j.append("]}");
    return j;
}


std::string BuildTasksPage(const UiPageSnapshot& snap) {
    std::ostringstream h;
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><title>Task Manager - BrowseBai</title><style>"
      << kSharedCss << "</style></head><body>"
      << TopNavHtml("tasks")
      << "<main class='container'>"
      << "<section class='card'><div style='display:flex;align-items:center;justify-content:space-between;gap:10px;flex-wrap:wrap'>"
      << "<div><h2 style='margin-bottom:4px'>BrowseBai Task Manager</h2><div class='row-desc' id='tm-summary'>Live tabs and BrowseBai engine processes</div></div>"
      << "<div class='actions'><button class='btn' onclick=\"send('refresh_tasks')\">Refresh</button>"
      << "<button class='btn primary' onclick=\"send('trim_ram_now')\">Trim RAM Now</button></div></div>"
      << "<div class='ram-strip' id='tm-kpis' style='margin-top:12px'></div></section>"
      << "<section class='card'><h2>Open Tabs (Current Window)</h2><div id='tm-tabs' class='list'></div></section>"
      << "<section class='card'><h2>BrowseBai Engine Processes</h2><div id='tm-procs' class='list'></div></section>"
      << "</main>" << SharedBridgeScript(snap) << R"JS(<script>
function renderPage(){
  const tabs=STATE.task_tabs||[];
  const procs=STATE.processes||[];
  let liveCnt=0,sleepCnt=0,discCnt=0;
  tabs.forEach(t=>{if(t.discarded)discCnt++;else if(t.suspended)sleepCnt++;else liveCnt++;});
  const sumEl=document.getElementById('tm-summary');
  if(sumEl) sumEl.textContent=`${liveCnt} live · ${sleepCnt} sleeping · ${discCnt} discarded · processes sorted by highest RAM`;
  const kpiEl=document.getElementById('tm-kpis');
  if(kpiEl){
    kpiEl.innerHTML=`<div class='ram-card'><div class='ram-val'>${STATE.total_ram_mb||0} MB</div><div class='ram-lbl'>Total Working Set</div></div>`
      +`<div class='ram-card'><div class='ram-val'>${liveCnt}/${tabs.length}</div><div class='ram-lbl'>Live Tabs</div></div>`
      +`<div class='ram-card'><div class='ram-val'>${procs.length}</div><div class='ram-lbl'>Engine Processes</div></div>`
      +`<div class='ram-card'><div class='ram-val'>${STATE.open_windows||1}</div><div class='ram-lbl'>Open Windows</div></div>`;
  }
  const tEl=document.getElementById('tm-tabs');
  if(tEl){
    tEl.innerHTML=tabs.length?tabs.map(t=>{
      const badges=[];
      if(t.active) badges.push('Active');
      if(t.is_protected) badges.push('Protected');
      if(t.is_private) badges.push('InPrivate');
      if(t.audible) badges.push('Audio');
      if(t.discarded) badges.push('Discarded');
      else if(t.suspended) badges.push('Sleeping');
      else if(t.low_mem) badges.push('Low Mem');
      const sub=(t.host||'Internal Page')+(badges.length?(' · '+badges.join(' · ')):'');
      return `<div class='row'><div class='row-main'><div class='row-title'>${esc(t.title||'New Tab')}</div><div class='row-desc'>${esc(sub)}</div></div>`
        +`<div class='actions'>`
        +`<button class='btn' onclick="send('jump_tab','${t.tab_index}')">Focus</button>`
        +(!t.active&&!t.suspended&&!t.discarded?`<button class='btn' onclick="send('sleep_tab','${t.tab_index}')">Sleep</button>`:'')
        +(t.host?`<button class='btn ${t.is_protected?'primary':''}' onclick="send('toggle_tab_protect','${t.tab_index}')">${t.is_protected?'Protected':'Protect'}</button>`:'')
        +`<button class='btn danger' onclick="send('close_tab_idx','${t.tab_index}')">Close</button></div></div>`;
    }).join(''):`<div class='empty'>No tabs open.</div>`;
  }
  const pEl=document.getElementById('tm-procs');
  if(pEl){
    pEl.innerHTML=procs.length?procs.map(p=>`<div class='row'><div class='row-main'><div class='row-title'>${esc(p.kind)} <span style='color:var(--muted);font-weight:500'>PID ${p.pid}</span></div><div class='row-desc'>Working Set: ${p.ram_mb} MB</div></div>`
      +`<div class='actions'>`+(p.can_kill?`<button class='btn danger' onclick="send('kill_process','${p.pid}')">End Process</button>`:`<span class='row-desc'>Core</span>`)+`</div></div>`).join('')
      :`<div class='empty'>No WebView2 engine processes active yet.</div>`;
  }
}
renderPage();
</script></body></html>)JS";
    return h.str();
}

std::string BuildInternalPageHtml(std::string_view internal_url, const UiPageSnapshot& snap) {
    if (internal_url == kSettingsUrl) return BuildSettingsPage(snap);
    if (internal_url == kBookmarksUrl) return BuildBookmarksPage(snap);
    if (internal_url == kHistoryUrl) return BuildHistoryPage(snap);
    if (internal_url == kExtensionsUrl) return BuildExtensionsPage(snap);
    if (internal_url == kDownloadsUrl) return BuildDownloadsPage(snap);
    if (internal_url == kTasksUrl) return BuildTasksPage(snap);
    return BuildNewTabPage(snap);
}


std::string BuildToolbarFlyoutHtml(std::string_view kind, const UiPageSnapshot& snap) {
    const std::string acc = std::string(GetAccentPalette(snap.accent_color).hex);
    const std::string snap_json = SerializeSnapshotJson(snap);
    std::string kind_s = "bookmarks";
    if (kind == "downloads" || kind == "extensions" || kind == "history" || kind == "shield" ||
        kind == "media" || kind == "shortcuts") {
        kind_s = std::string(kind);
    }

    std::ostringstream h;
    const bool is_slate = (NormalizeChromeTheme(snap.chrome_theme) == "slate");
    h << "<!doctype html><html lang='en'><head><meta charset='utf-8'><style>"
      << (is_slate ? ":root{--bg:#131b29;--card:#161f2e;--card2:#1e293b;--bd:#253247;--tx:#e2e8f0;--mu:#94a3b8;--ac:"
                   : ":root{--bg:#0a0d12;--card:#0e1218;--card2:#151b23;--bd:#222934;--tx:#e6edf3;--mu:#8b949e;--ac:") << acc << ";--ok:#34d399;--dg:#f43f5e}"
      << R"CSS(*{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',system-ui,sans-serif}
body{background:var(--bg);color:var(--tx);width:100%;overflow-x:hidden;user-select:none}
.wrap{display:flex;flex-direction:column;max-height:584px}
.hd{display:flex;align-items:center;justify-content:space-between;gap:6px;padding:8px 10px;border-bottom:1px solid var(--bd)}
.hd-title{font-size:12.5px;font-weight:700;display:flex;align-items:center;gap:6px;letter-spacing:.1px}
.hd-acts{display:flex;align-items:center;gap:4px}
.cnt{font-size:10.5px;font-weight:600;background:var(--card2);color:var(--mu);padding:1px 6px;border-radius:999px}
.hd-act{background:transparent;color:var(--mu);border:1px solid var(--bd);border-radius:6px;padding:2px 7px;font-size:11px;font-weight:600;cursor:pointer;transition:background .14s ease,border-color .14s ease,color .14s ease,transform .1s ease}
.hd-act:hover{background:var(--card2);color:var(--tx)}
.hd-act:active{transform:scale(.97)}
.hd-act.on{border-color:var(--ac);color:var(--ac)}
.qwrap{padding:6px 8px 0}
.qbox{width:100%;background:var(--bg);color:var(--tx);border:1px solid var(--bd);border-radius:6px;padding:4px 8px;font-size:11.5px;outline:none}
.qbox:focus{border-color:var(--ac)}
.list{flex:1;overflow-y:auto;padding:6px 8px;display:flex;flex-direction:column;gap:4px;max-height:380px}
.list::-webkit-scrollbar{width:4px}.list::-webkit-scrollbar-thumb{background:var(--bd);border-radius:99px}
.hero{margin:6px 8px 0;background:var(--card);border:1px solid var(--bd);border-radius:7px;padding:7px 9px;display:flex;align-items:center;justify-content:space-between;gap:8px}
.hero-info{min-width:0;flex:1}.hero-t{font-size:12px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.hero-u{font-size:10.5px;color:var(--mu);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:1px}
.stat-grid{display:grid;grid-template-columns:1fr 1fr;gap:6px;padding:6px 8px 0}
.qstrip{display:grid;grid-template-columns:repeat(4,1fr);gap:4px;padding:6px 8px 0}
.qstrip .btn{text-align:center;padding:5px 4px;font-size:11px}
.blk-card{margin:6px 8px 0;background:var(--card);border:1px solid var(--bd);border-radius:7px;padding:6px 8px}
.blk-hd{display:flex;align-items:center;justify-content:space-between;gap:6px;margin-bottom:5px}
.blk-hd .row-t{font-size:11.5px}
.pill-row{display:grid;grid-template-columns:repeat(3,1fr);gap:4px}
.pill-row .btn{text-align:center;padding:4px 4px;font-size:11px}
.stat{background:var(--card);border:1px solid var(--bd);border-radius:7px;padding:6px 9px}
.stat-v{font-size:15px;font-weight:700;color:var(--ac)}.stat-l{font-size:10.5px;color:var(--mu);margin-top:1px}
.btn{background:var(--card2);color:var(--tx);border:1px solid var(--bd);border-radius:6px;padding:3px 8px;font-size:11px;font-weight:600;cursor:pointer;white-space:nowrap;transition:background .14s ease,border-color .14s ease,color .14s ease,filter .14s ease,transform .1s ease}
.btn.pri{background:var(--ac);color:#05070a;border-color:var(--ac)}
.btn.dg{color:#fda4af;border-color:rgba(244,63,94,.35)}
.btn:hover{filter:brightness(1.1);border-color:var(--ac)}
.btn:active{transform:scale(.97)}
.row{background:var(--card);border:1px solid transparent;border-radius:7px;padding:6px 8px;display:flex;align-items:center;gap:6px;transition:background .14s ease,border-color .14s ease}
.row:hover{background:var(--card2);border-color:var(--bd)}
.row-main{min-width:0;flex:1;cursor:pointer}
.row-t{font-size:12px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;line-height:1.25}
.row-sub{font-size:10.5px;color:var(--mu);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:1px}
.row-acts{display:flex;align-items:center;gap:3px;flex-shrink:0}
.ico-btn{background:transparent;color:var(--mu);border:1px solid transparent;border-radius:5px;width:22px;height:22px;display:inline-flex;align-items:center;justify-content:center;font-size:11px;cursor:pointer;flex-shrink:0}
.ico-btn:hover{background:rgba(255,255,255,.08);color:var(--tx);border-color:var(--bd)}
.ico-btn.on{color:var(--ac);border-color:rgba(56,189,248,.38);background:rgba(56,189,248,.12)}
.dot{width:6px;height:6px;border-radius:50%;flex-shrink:0}
.dot.on{background:var(--ok)}.dot.off{background:#64748b}
.bar{height:3px;background:var(--bg);border-radius:99px;overflow:hidden;margin-top:4px}
.bar>div{height:100%;background:var(--ac);border-radius:99px}
.empty{padding:16px 10px;text-align:center;font-size:11.5px;color:var(--mu)}
.ft{display:flex;align-items:center;justify-content:space-between;gap:6px;padding:6px 10px;border-top:1px solid var(--bd);background:var(--bg)}
.ft-link{background:transparent;border:none;color:var(--ac);font-size:11px;font-weight:600;cursor:pointer;padding:2px 4px;border-radius:5px}
.ft-link:hover{background:rgba(255,255,255,.06)}
.subtabs{display:grid;grid-template-columns:repeat(2,1fr);gap:4px;padding:6px 8px 0}
.subtabs .btn{padding:4px 6px;font-size:11px;text-align:center}
.sel{background:var(--card2);color:var(--tx);border:1px solid var(--bd);border-radius:6px;padding:2px 4px;font-size:10.5px;font-weight:600;outline:none;cursor:pointer}
.qstrip .btn{display:inline-flex;align-items:center;justify-content:center;gap:4px}
.svg-ico{width:13px;height:13px;stroke:currentColor;fill:none;stroke-width:1.7;stroke-linecap:round;stroke-linejoin:round;flex-shrink:0}
.hd-ico{width:14px;height:14px;stroke:var(--ac);fill:none;stroke-width:1.75;stroke-linecap:round;stroke-linejoin:round;flex-shrink:0}
.kbd{background:var(--bg);border:1px solid var(--bd);border-radius:5px;padding:1px 6px;font:600 10.5px Consolas,monospace;color:var(--ac);white-space:nowrap}
.sec{font-size:10px;font-weight:700;text-transform:uppercase;letter-spacing:.6px;color:var(--mu);padding:4px 2px 1px})CSS"
      << "</style></head><body><div class='wrap' id='app'></div><script>"
      << "let KIND='" << kind_s << "';"
      << "let STATE=" << snap_json << ";"
      << "let FILTER='';let BMTAB='bm';"
      << R"JS(
function esc(s){return String(s==null?'':s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
function escJsAttr(s){return esc(String(s==null?'':s).split('\\').join('\\\\').split("'").join("\\'").split('\r').join('\\r').split('\n').join('\\n'));}
function fmtB(b){if(!b||b<=0)return '0 B';const u=['B','KB','MB','GB'];let i=0,v=b;while(v>=1024&&i<3){v/=1024;i++;}return (i?v.toFixed(1):v)+' '+u[i];}
function send(act,val=''){if(window.chrome&&window.chrome.webview){window.chrome.webview.postMessage('flyout:'+act+'::'+val);}}
function switchView(k,sub){if(k)KIND=k;if(sub)BMTAB=sub;FILTER='';render();requestAnimationFrame(()=>send('resize_flyout'));}
function onFilter(el){FILTER=el.value.trim().toLowerCase();renderListOnly();}
function renderListOnly(){
  const listEl=document.getElementById('fly-list'); if(!listEl) return;
  if(KIND==='bookmarks'){
    const bms=(STATE.bookmarks||[]).filter(b=>!FILTER||(b.title||'').toLowerCase().includes(FILTER)||(b.url||'').toLowerCase().includes(FILTER));
    listEl.innerHTML=bms.length?bms.slice(0,40).map(b=>`<div class='row'>`
      +`<div class='row-main' onclick="send('nav','${escJsAttr(b.url)}')"><div class='row-t'>${esc(b.title||b.url)}</div><div class='row-sub'>${esc(b.url)}</div></div>`
      +`<div class='row-acts'><button class='ico-btn' title='Open in new tab' onclick="send('open_url','${escJsAttr(b.url)}')">+</button>`
      +`<button class='ico-btn' title='Delete' onclick="send('delete_bookmark','${escJsAttr(b.url)}')">&times;</button></div></div>`).join('')
      :`<div class='empty'>${FILTER?'No matching bookmarks.':'No bookmarks saved yet.'}</div>`;
  } else if(KIND==='history'){
    const hist=(STATE.history||[]).slice().reverse().filter(x=>!FILTER||(x.title||'').toLowerCase().includes(FILTER)||(x.url||'').toLowerCase().includes(FILTER));
    listEl.innerHTML=hist.length?hist.slice(0,40).map(x=>`<div class='row'>`
      +`<div class='row-main' onclick="send('nav','${escJsAttr(x.url)}')"><div class='row-t'>${esc(x.title||x.url)}</div><div class='row-sub'>${esc(x.url)}</div></div>`
      +`<button class='ico-btn' title='Open in new tab' onclick="send('open_url','${escJsAttr(x.url)}')">+</button></div>`).join('')
      :`<div class='empty'>${FILTER?'No matching history.':'No browsing history yet.'}</div>`;
  } else if(KIND==='extensions'){
    const exts=(STATE.extensions||[]).filter(e=>!FILTER||(e.name||'').toLowerCase().includes(FILTER)||(e.id||'').toLowerCase().includes(FILTER));
    listEl.innerHTML=exts.length?exts.map(e=>`<div class='row'>`
      +`<span class='dot ${e.enabled?'on':'off'}'></span>`
      +`<div class='row-main' onclick="send('open_ext_popup','${escJsAttr(e.id)}')"><div class='row-t'>${esc(e.name||e.id)}</div></div>`
      +`<div class='row-acts'><button class='ico-btn ${e.pinned?'on':''}' title='${e.pinned?'Unpin':'Pin to bar'}' onclick="send('pin_ext','${escJsAttr(e.id)}::${e.pinned?'0':'1'}')">&#9733;</button>`
      +`<button class='btn ${e.enabled?'':'pri'}' onclick="send('toggle_ext','${escJsAttr(e.id)}::${e.enabled?'0':'1'}')">${e.enabled?'On':'Off'}</button></div></div>`).join('')
      :`<div class='empty'>${FILTER?'No matching extensions.':'No extensions installed yet.'}</div>`;
  }
}
function applyFlyTheme(){const r=document.documentElement.style;const sl=(STATE.chrome_theme==='slate');r.setProperty('--bg',sl?'#131b29':'#0a0d12');r.setProperty('--card',sl?'#161f2e':'#0e1218');r.setProperty('--card2',sl?'#1e293b':'#151b23');r.setProperty('--bd',sl?'#253247':'#222934');r.setProperty('--tx',sl?'#e2e8f0':'#e6edf3');r.setProperty('--mu',sl?'#94a3b8':'#8b949e');}
const FLY_ICO={
  bm:"<path d='M5 3h10a1 1 0 0 1 1 1v13l-6-3.6L4 17V4a1 1 0 0 1 1-1z'/>",
  hist:"<path d='M3.5 10a6.5 6.5 0 1 0 1.9-4.6L3.5 7.2'/><path d='M3.5 3.5v3.7h3.7'/><path d='M10 6.5v3.8l2.5 1.5'/>",
  dl:"<circle cx='10' cy='10' r='7'/><path d='M10 6.5v6.5'/><path d='M7.2 10.4L10 13.2l2.8-2.8'/>",
  shield:"<path d='M10 2.5l6 2.5v4.5c0 4-2.6 6.7-6 8-3.4-1.3-6-4-6-8V5l6-2.5z'/><path d='M7.5 10.2l1.8 1.8 3.5-3.6'/>",
  find:"<circle cx='8.8' cy='8.8' r='5.2'/><path d='M16.5 16.5l-3.6-3.6'/>",
  split:"<rect x='3' y='4' width='14' height='12' rx='2'/><path d='M10 4v12'/>",
  pip:"<rect x='3' y='4' width='14' height='12' rx='2'/><rect x='10' y='9.5' width='5' height='4' rx='1'/>",
  reader:"<path d='M3.5 5.2A2.5 2.5 0 0 1 6 4h4v12H6a2.5 2.5 0 0 0-2.5 1.2z'/><path d='M16.5 5.2A2.5 2.5 0 0 0 14 4h-4v12h4a2.5 2.5 0 0 1 2.5 1.2z'/>",
  shot:"<path d='M4 7h2.4l1.2-2h4.8l1.2 2H16a1.5 1.5 0 0 1 1.5 1.5v6A1.5 1.5 0 0 1 16 16H4a1.5 1.5 0 0 1-1.5-1.5v-6A1.5 1.5 0 0 1 4 7z'/><circle cx='10' cy='11.2' r='2.4'/>",
  png:"<rect x='3.5' y='4' width='13' height='12' rx='2'/><circle cx='7.5' cy='8' r='1.2'/><path d='M16.5 13l-3.5-3.5-5.5 5.5'/>",
  pdf:"<path d='M6 3h5.5L15 6.5V16a1.5 1.5 0 0 1-1.5 1.5h-7.5A1.5 1.5 0 0 1 4.5 16V4.5A1.5 1.5 0 0 1 6 3z'/><path d='M11.5 3v3.5H15'/>",
  print:"<path d='M6 7V3.5h8V7'/><rect x='3.5' y='7' width='13' height='6.5' rx='1.5'/><path d='M6 12h8v4.5H6z'/>",
  ext:"<path d='M4 7.5h3a2 2 0 1 1 4 0h3a1.5 1.5 0 0 1 1.5 1.5v2.2a2 2 0 1 1 0 3.6V16a1.5 1.5 0 0 1-1.5 1.5H4A1.5 1.5 0 0 1 2.5 16V9A1.5 1.5 0 0 1 4 7.5z'/>",
  keys:"<rect x='2.5' y='5' width='15' height='10' rx='2'/><path d='M5.5 8.5h1M9.5 8.5h1M13.5 8.5h1M6.5 12h7'/>",
  media:"<path d='M4 8.2h2.8L11 4.8v10.4L6.8 11.8H4z'/><path d='M13.8 7.5a3.5 3.5 0 0 1 0 5M16 5.5a6.2 6.2 0 0 1 0 9'/>",
};
function ico(name,cls='svg-ico'){return `<svg class='${cls}' viewBox='0 0 20 20'>${FLY_ICO[name]||''}</svg>`;}
function render(){
  applyFlyTheme();
  const app=document.getElementById('app'); if(!app) return;
  if(KIND==='bookmarks'){
    const bms=STATE.bookmarks||[];
    const rls=STATE.reading_list||[];
    const tabsBar=`<div class='subtabs'>`
      +`<button class='btn ${BMTAB==='bm'?'pri':''}' onclick="switchView('bookmarks','bm')">Marks (${bms.length})</button>`
      +`<button class='btn ${BMTAB==='rl'?'pri':''}' onclick="switchView('bookmarks','rl')">Later (${rls.length})</button>`
      +`</div>`;
    if(BMTAB==='rl'){
      const addHero=STATE.active_bookmarkable?`<div class='hero'><div class='hero-info'><div class='hero-t'>${esc(STATE.active_title||STATE.active_url)}</div><div class='hero-u'>Stash to read once &amp; auto-clear</div></div><button class='btn pri' onclick="send('add_read_later')">+ Later</button></div>`:'';
      const rlRows=rls.length?rls.map(r=>`<div class='row'><div class='row-main' onclick="send('open_read_later','${escJsAttr(r.url)}')"><div class='row-t'>${esc(r.title||r.url)}</div><div class='row-sub'>${esc(r.url)}</div></div><button class='ico-btn' title='Remove' onclick="send('delete_read_later','${escJsAttr(r.url)}')">&times;</button></div>`).join(''):`<div class='empty'>Reading list is empty.</div>`;
      app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('bm','hd-ico')} Read Later <span class='cnt'>${rls.length}</span></div>`
        +(rls.length?`<button class='hd-act' onclick="send('clear_read_later')">Clear</button>`:'')+`</div>`
        +tabsBar+addHero+`<div class='list'>${rlRows}</div>`;
    } else {
      const hero=STATE.active_bookmarkable?`<div class='hero'><div class='hero-info'><div class='hero-t'>${esc(STATE.active_title||STATE.active_url)}</div><div class='hero-u'>${esc(STATE.active_url)}</div></div>`
        +`<div class='row-acts'><button class='btn' title='Add to Read Later' onclick="send('add_read_later')">Later</button><button class='btn ${STATE.active_bookmarked?'dg':'pri'}' onclick="send('toggle_active_bookmark')">${STATE.active_bookmarked?'Remove':'Save'}</button></div></div>`:'';
      app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('bm','hd-ico')} Bookmarks <span class='cnt'>${bms.length}</span></div>`
        +`<button class='hd-act ${STATE.show_bookmarks_bar?'on':''}' onclick="send('toggle_bmbar','${STATE.show_bookmarks_bar?'0':'1'}')">${STATE.show_bookmarks_bar?'Bar On':'Bar Off'}</button></div>`
        +tabsBar+hero+(bms.length>4?`<div class='qwrap'><input class='qbox' placeholder='Filter bookmarks...' value='${esc(FILTER)}' oninput='onFilter(this)'></div>`:'')
        +`<div class='list' id='fly-list'></div>`
        +`<div class='ft'><button class='ft-link' onclick="send('open_internal','browsebai://bookmarks')">All Bookmarks &rarr;</button>`
        +`<button class='ft-link' onclick="send('import_bookmarks')">Import</button></div>`;
      renderListOnly();
    }
  } else if(KIND==='history'){
    const hist=STATE.history||[];
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('hist','hd-ico')} History <span class='cnt'>${hist.length}</span></div>`
      +`<button class='hd-act' onclick="send('clear_history')">Clear</button></div>`
      +(hist.length>4?`<div class='qwrap'><input class='qbox' placeholder='Search recent history...' value='${esc(FILTER)}' oninput='onFilter(this)'></div>`:'')
      +`<div class='list' id='fly-list'></div>`
      +`<div class='ft'><button class='ft-link' onclick="send('open_internal','browsebai://history')">All History &rarr;</button>`
      +`<button class='ft-link' onclick="send('reopen_tab')">Reopen Tab</button></div>`;
    renderListOnly();
  } else if(KIND==='downloads'){
    const dls=(STATE.downloads||[]).slice().reverse();
    const rows=dls.length?dls.slice(0,15).map(d=>{
      const act=d.status==='in_progress'||d.status==='paused';
      const pct=d.total_bytes>0?Math.min(100,Math.round(d.bytes_received*100/d.total_bytes)):(d.status==='completed'?100:0);
      const spd=d.speed_text?(' · '+d.speed_text):'';
      const eta=d.eta_text?(' · '+d.eta_text):'';
      const lbl=d.status==='completed'?'Done':d.status==='interrupted'?'Failed':d.status==='paused'?'Paused':'';
      const sub=act?(fmtB(d.bytes_received)+(d.total_bytes>0?' / '+fmtB(d.total_bytes):'')+spd+eta):(lbl+(d.total_bytes>0?' · '+fmtB(d.total_bytes):''));
      return `<div class='row'><div class='row-main' onclick="send('dl_open','${d.id}')"><div class='row-t'>${esc(d.filename)}</div><div class='row-sub'>${esc(sub)}</div>`
        +(act?`<div class='bar'><div style='width:${pct}%'></div></div>`:'')+`</div>`
        +`<div class='row-acts'>`
        +(act?`<button class='ico-btn' title='Pause / Resume' onclick="send('dl_pause','${d.id}')">${d.status==='paused'?'&#9654;':'&#10074;&#10074;'}</button>`:'')
        +(d.status==='interrupted'?`<button class='btn pri' title='Retry download' onclick="send('dl_retry','${d.id}')">Retry</button>`:'')
        +`<button class='ico-btn' title='Open folder' onclick="send('dl_folder','${d.id}')">&#128193;</button>`
        +`<button class='ico-btn' title='Remove' onclick="send('dl_dismiss','${d.id}')">&times;</button></div></div>`;
    }).join(''):`<div class='empty'>No downloads yet.</div>`;
    const liveSpd=dls.find(d=>d.status==='in_progress'&&d.speed_text);
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('dl','hd-ico')} Downloads <span class='cnt'>${dls.length}</span>${liveSpd?`<span class='cnt' style='color:var(--ac)'>${esc(liveSpd.speed_text)}</span>`:''}</div>`
      +`<div class='hd-acts'><button class='hd-act' onclick="send('pick_download_dir')">Folder</button>`
      +`<button class='hd-act' onclick="send('open_internal','browsebai://downloads')">All</button></div></div>`
      +`<div class='list'>${rows}</div>`
      +`<div class='ft'><button class='ft-link' onclick="send('open_internal','browsebai://downloads')">All Downloads &rarr;</button></div>`;
  } else if(KIND==='shield'){
    const sSt=!!STATE.seen_block_stories,sMs=!!STATE.seen_block_messages,sTy=!!STATE.seen_block_typing;
    const seenAny=sSt||sMs||sTy,seenAll=sSt&&sMs&&sTy;
    const zPct=STATE.active_zoom_pct||100;
    const boost=STATE.active_media_boost_pct||100;
    const boostBtns=[[100,'100%'],[150,'150%'],[200,'200%']].map(([v,lbl])=>`<button class='btn ${boost===v?'pri':''}' onclick="send('set_volume_boost','${v}')">${lbl}</button>`).join('');
    const tLang=STATE.translate_target_lang||'en';
    const langOpts=[['en','EN'],['tl','TL'],['es','ES'],['fr','FR'],['de','DE'],['ja','JA'],['ko','KO'],['zh-CN','ZH'],['pt','PT'],['id','ID']].map(([c,l])=>`<option value='${c}' ${tLang===c?'selected':''}>${l}</option>`).join('');
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('shield','hd-ico')} Tools <span class='cnt'>${seenAny?'Blocker On':'Ready'}</span></div><div class='hd-acts'><button class='hd-act' title='Keyboard Shortcuts (Ctrl+/)' onclick="switchView('shortcuts')">Keys</button><span class='cnt'>${STATE.total_ram_mb||0} MB RAM</span></div></div>`
      +`<div class='qstrip'>`
      +`<button class='btn' title='Find in page (Ctrl+F)' onclick="send('open_find_bar')">${ico('find')}Find</button>`
      +`<button class='btn' title='Clean dark Reader Mode (Alt+R)' onclick="send('toggle_reader_mode')">${ico('reader')}Reader</button>`
      +`<button class='btn ${STATE.split_view_active?'pri':''}' title='Toggle Split View' onclick="send('toggle_split_view')">${ico('split')}Split</button>`
      +`<button class='btn' title='Picture-in-Picture video' onclick="send('trigger_pip')">${ico('pip')}PiP</button>`
      +`<button class='btn' title='Copy screenshot to clipboard' onclick="send('copy_screenshot')">${ico('shot')}Shot</button>`
      +`<button class='btn' title='Save screenshot as PNG' onclick="send('save_screenshot')">${ico('png')}PNG</button>`
      +`<button class='btn' title='Save page directly as PDF' onclick="send('save_pdf')">${ico('pdf')}PDF</button>`
      +`<button class='btn' title='Print dialog (Ctrl+P)' onclick="send('print_page')">${ico('print')}Print</button>`
      +`</div>`
      +`<div class='blk-card'><div class='blk-hd'><div class='row-t'>Social Tools &amp; Blocker (FB / IG)</div><div class='row-acts'><button class='btn pri' title='Download active Facebook Story (video/HD DASH/photo)' onclick="send('save_fb_story')">Save Story</button><button class='btn ${seenAll?'pri':''}' onclick="send('toggle_seen_all','${seenAll?'0':'1'}')">${seenAll?'All Off':'All On'}</button></div></div>`
      +`<div class='pill-row'>`
      +`<button class='btn ${sSt?'pri':''}' title='Hide Story Seen' onclick="send('toggle_seen_stories','${sSt?'0':'1'}')">Stories</button>`
      +`<button class='btn ${sMs?'pri':''}' title='Hide Read Receipts' onclick="send('toggle_seen_messages','${sMs?'0':'1'}')">Seen</button>`
      +`<button class='btn ${sTy?'pri':''}' title='Hide Typing Indicator' onclick="send('toggle_seen_typing','${sTy?'0':'1'}')">Typing</button>`
      +`</div></div>`
      +`<div class='list'>`
      +`<div class='sec'>Page &amp; Translation</div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Translate</div></div><div class='row-acts'><select class='sel' title='Target language' onchange="send('set_translate_lang',this.value)">${langOpts}</select><button class='btn' title='Translate or restore page (scroll-aware)' onclick="send('translate_active_tab')">Go</button><button class='btn ${STATE.auto_translate_english?'pri':''}' onclick="send('toggle_auto_translate','${STATE.auto_translate_english?'0':'1'}')">Auto</button></div></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Page Zoom</div></div><div class='row-acts'><button class='btn' onclick="send('zoom_out')">&minus;</button><button class='btn' onclick="send('zoom_reset')">${zPct}%</button><button class='btn' onclick="send('zoom_in')">+</button></div></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Native Dark Mode</div></div><button class='btn ${STATE.active_site_dark_mode?'pri':''}' onclick="send('toggle_site_dark')">${STATE.active_site_dark_mode?'On':'Off'}</button></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Copy &amp; Paste Unlock</div></div><button class='btn ${STATE.active_site_copy_unlock?'pri':''}' onclick="send('toggle_site_copy_unlock')">${STATE.active_site_copy_unlock?'Unlocked':'Off'}</button></div>`
      +`<div class='sec'>Media</div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Volume Boost</div></div><div class='row-acts'>${boostBtns}</div></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>YouTube Ad Guard</div></div><button class='btn ${STATE.youtube_ad_guard!==false?'pri':''}' onclick="send('toggle_yt_ad_guard','${STATE.youtube_ad_guard!==false?'0':'1'}')">${STATE.youtube_ad_guard!==false?'On':'Off'}</button></div>`
      +`<div class='sec'>Performance</div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Boost Mode (HighQoS)</div></div><button class='btn ${STATE.boost_mode?'pri':''}' onclick="send('toggle_boost_mode','${STATE.boost_mode?'0':'1'}')">${STATE.boost_mode?'Boosted':'Off'}</button></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Memory Mode</div></div><div class='row-acts'><button class='btn ${STATE.memory_mode!=='ultralight'?'pri':''}' onclick="send('set_memory_mode','balanced')">Balanced</button><button class='btn ${STATE.memory_mode==='ultralight'?'pri':''}' onclick="send('set_memory_mode','ultralight')">Ultralight</button></div></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Keep Awake (RAM Guard)</div></div><button class='btn ${STATE.active_site_protected?'pri':''}' onclick="send('toggle_site_never_sleep')">${STATE.active_site_protected?'Protected':'Auto'}</button></div>`
      +`</div><div class='ft'><button class='ft-link' onclick="send('clear_site_data')">Clear Site Data &amp; Reload</button>`
      +`<button class='ft-link' onclick="send('open_internal','browsebai://settings')">Settings &rarr;</button></div>`;
  } else if(KIND==='shortcuts'){
    const scs=[
      ['Ctrl + K','Quick Switcher (Tabs & Commands)'],
      ['Ctrl + Tab','MRU Recent Tab Strip'],
      ['Ctrl + /','Keyboard Shortcuts Cheat Sheet'],
      ['Ctrl + Shift + V','Toggle Split View'],
      ['Ctrl + Shift + Y','Toggle Vertical Tabs'],
      ['Alt + R','Toggle Reader Mode'],
      ['Shift + Click','Link Preview Modal'],
      ['Right-Drag','Mouse Gestures (Back/Fwd/Close/Reopen)'],
      ['yt / gh / rd / w','Address Bar Search Keywords'],
      ['Ctrl + F','Find in Page'],
      ['Ctrl + Shift + P','Picture-in-Picture Video'],
      ['Ctrl + Shift + U','Copy & Paste Unlock'],
      ['Alt + M','Mute / Unmute Active Tab'],
      ['Shift + Esc','Task Manager']
    ];
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('keys','hd-ico')} Shortcuts <span class='cnt'>Ctrl+/</span></div><button class='hd-act' onclick="switchView('shield')">Tools</button></div>`
      +`<div class='list'>`+scs.map(([k,d])=>`<div class='row'><div class='row-main'><div class='row-t'>${esc(d)}</div></div><span class='kbd'>${esc(k)}</span></div>`).join('')+`</div>`;
  } else if(KIND==='media'){
    const mt=STATE.media_tabs||[];
    const spd=STATE.active_media_speed||1;
    const spdBtns=[[1,'1x'],[1.25,'1.25x'],[1.5,'1.5x'],[2,'2x']].map(([v,lbl])=>`<button class='btn ${Math.abs(spd-v)<0.05?'pri':''}' onclick="send('set_media_speed','${v}')">${lbl}</button>`).join('');
    const boost=STATE.active_media_boost_pct||100;
    const boostBtns=[[100,'100%'],[150,'150%'],[200,'200%']].map(([v,lbl])=>`<button class='btn ${boost===v?'pri':''}' onclick="send('set_volume_boost','${v}')">${lbl}</button>`).join('');
    const rows=mt.length?mt.map(m=>`<div class='row'><span class='dot ${m.muted?'off':'on'}'></span>`
      +`<div class='row-main' onclick="send('jump_tab','${m.tab_index}')"><div class='row-t'>${esc(m.title||m.url)}</div>`
      +`<div class='row-sub'>${m.muted?'Muted':'Playing'}</div></div>`
      +`<button class='btn ${m.muted?'pri':''}' onclick="send('toggle_tab_mute','${m.tab_index}')">${m.muted?'Unmute':'Mute'}</button></div>`).join('')
      :`<div class='empty'>No tabs playing audio.</div>`;
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('media','hd-ico')} Media <span class='cnt'>${mt.length}</span></div></div>`
      +`<div class='list'>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Active Speed</div></div><div class='row-acts'>${spdBtns}</div></div>`
      +`<div class='row'><div class='row-main'><div class='row-t'>Volume Boost</div></div><div class='row-acts'>${boostBtns}</div></div>`
      +rows+`</div>`;
  } else {
    const exts=STATE.extensions||[];
    app.innerHTML=`<div class='hd'><div class='hd-title'>${ico('ext','hd-ico')} Extensions <span class='cnt'>${exts.length}</span></div>`
      +`<div class='hd-acts'><button class='hd-act' onclick="send('scan_extensions')">Scan</button>`
      +`<button class='hd-act' onclick="send('open_url','https://chromewebstore.google.com/')">+ Store</button></div></div>`
      +(exts.length>4?`<div class='qwrap'><input class='qbox' placeholder='Filter extensions...' value='${esc(FILTER)}' oninput='onFilter(this)'></div>`:'')
      +`<div class='list' id='fly-list'></div>`
      +`<div class='ft'><button class='ft-link' onclick="send('open_internal','browsebai://extensions')">Manage Extensions &rarr;</button></div>`;
    renderListOnly();
  }
}
window.__bbUpdate=function(next){STATE=next;const ae=document.activeElement;const q=document.querySelector('.qbox');const hadFocus=q&&(ae===q);if(hadFocus&&document.getElementById('fly-list')){renderListOnly();return;}render();};
window.__bbSetFlyout=function(k,next){BMTAB='bm';KIND=k;STATE=next;FILTER='';render();};
render();
)JS"
      << "</script></body></html>";
    return h.str();
}
} // namespace browsebai
