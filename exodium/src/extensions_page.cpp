#include "extensions_page.h"

#include "text_util.h"

namespace exodium {

namespace {

constexpr std::wstring_view kPageHead = LR"html(<!doctype html>
<html><head><meta charset="utf-8"><title>Extensions</title><link rel="icon" href="data:,">
<style>
body { background: #000; color: #fff; font: 13px "Segoe UI", sans-serif; margin: 0 auto; max-width: 900px; padding: 16px; }
#bar { display: flex; align-items: center; gap: 10px; margin: 0 0 10px; min-height: 26px; color: #969696; }
#bar a, button { background: #101010; border: 1px solid #3c3c3c; color: #fff; font: inherit; padding: 3px 10px; cursor: pointer; text-decoration: none; white-space: nowrap; }
#bar a { flex: none; }
#bar a:hover, button:hover { background: #202020; }
p { color: #969696; }
.row { display: flex; align-items: center; gap: 10px; padding: 8px; min-height: 32px; }
.row:hover { background: #101010; }
.row img, .row .letter { flex: none; width: 32px; height: 32px; }
.row .letter { background: #202020; font-size: 18px; line-height: 32px; text-align: center; }
.name { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.about { flex: 1; min-width: 60px; color: #969696; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.asks { display: flex; align-items: center; gap: 10px; padding: 0 8px 12px 50px; }
.asks span { flex: 1; }
.off img, .off .letter, .off .name { opacity: .5; }
input { appearance: none; flex: none; width: 34px; height: 18px; margin: 0; background: #202020; border: 1px solid #3c3c3c; border-radius: 9px; cursor: pointer; }
input::before { content: ''; display: block; width: 12px; height: 12px; margin: 2px; background: #969696; border-radius: 6px; }
input:checked { background: #8ab4f8; border-color: #8ab4f8; }
input:checked::before { margin-left: 18px; background: #000; }
input:focus-visible, a:focus-visible, button:focus-visible { outline: 1px solid #8ab4f8; outline-offset: 1px; }
</style></head><body>
<div id="bar"><a href="https://chromewebstore.google.com/category/extensions">Open the Chrome Web Store</a></div>
<div id="list"></div>
<script>
let extensions = )html";

constexpr std::wstring_view kNotice = L";\nconst notice = ";

constexpr std::wstring_view kPageTail = LR"html(;
const list = document.getElementById('list'), bar = document.getElementById('bar');
let removing = ''; // the id of the one to be removed, if that is said yes to
function add(parent, tag, cls, text) {
  const e = document.createElement(tag);
  e.className = cls; e.textContent = text;
  parent.append(e);
  return e;
}
const say = (what, id) => chrome.webview.postMessage(what + '\n' + id);
function show(now) {
  extensions = now;
  list.textContent = '';
  for (const [id, name, version, picture, on, hasSettings, next, asks] of extensions) {
    const row = add(list, 'div', on ? 'row' : 'row off', '');
    if (picture) add(row, 'img', '', '').src = picture;
    else add(row, 'span', 'letter', name.slice(0, 1));
    add(row, 'span', 'name', name).title = name;
    if (removing === id) {
      add(row, 'span', 'about', 'Remove it, and what it has stored?');
      add(row, 'button', '', 'Remove').onclick = () => { removing = ''; say('remove', id); };
      add(row, 'button', '', 'Keep').onclick = () => { removing = ''; show(extensions); };
      continue;
    }
    add(row, 'span', 'about', next && !asks.length ? version + ', and ' + next + ' once Winamp starts again' : version);
    if (on && hasSettings) add(row, 'button', '', 'Settings').onclick = () => say('settings', id);
    add(row, 'button', '', 'Remove').onclick = () => { removing = id; show(extensions); };
    const box = add(row, 'input', '', '');
    box.type = 'checkbox'; box.checked = on;
    box.title = on ? 'Turn it off' : 'Turn it on';
    box.ariaLabel = name;
    box.onchange = () => say(box.checked ? 'on' : 'off', id);
    if (asks.length) {
      const more = add(list, 'div', 'asks', '');
      add(more, 'span', '', 'Version ' + next + ' asks to be allowed more: ' + asks.join('. ') + '.');
      add(more, 'button', '', 'Allow and update').onclick = () => say('allow', id);
    }
  }
  if (!list.firstChild) {
    add(list, 'p', '', 'No extensions yet. To add one, open its page in the Chrome Web Store and press Add to Chrome.');
  }
}
if (notice) add(bar, 'span', '', notice);
show(extensions);
say('up', '');
</script></body></html>)html";

// The extensions as the page's script takes them.
[[nodiscard]] std::wstring Rows(std::span<const ExtensionRow> extensions) {
    std::wstring rows = L"[";
    for (const ExtensionRow& extension : extensions) {
        rows.append(1, L'[').append(JsStringLiteral(FromUtf8(extension.id)));
        for (const std::wstring* const text : {&extension.name, &extension.version, &extension.picture}) {
            rows.append(1, L',').append(JsStringLiteral(*text));
        }
        rows += extension.on ? L",true" : L",false";
        rows += extension.hasSettings ? L",true," : L",false,";
        rows.append(JsStringLiteral(extension.next)).append(L",[");
        for (const std::wstring& ask : extension.asks) rows.append(JsStringLiteral(ask)).append(1, L',');
        rows += L"]],\n";
    }
    return rows += L']';
}

} // namespace

std::wstring BuildExtensionsPageHtml(std::span<const ExtensionRow> extensions, std::wstring_view notice) {
    std::wstring html(kPageHead);
    html += Rows(extensions);
    html += kNotice;
    html += JsStringLiteral(notice);
    html += kPageTail;
    return html;
}

std::wstring ExtensionsPageUpdate(std::span<const ExtensionRow> extensions) {
    return L"show(" + Rows(extensions) + L")";
}

} // namespace exodium
