// Saved guest links: named links ("Grandma", "Kitchen card") that keep working past the daily
// guest code, each with its own expiry, QR code and Remove. Admins only (/api/guestlinks).
// Used by the remote (index.html) and the now-playing display's Settings → Guests.
//   ShantymanGuestLinks.mount(el, { base: () => 'https://192.168.1.50', demo: false })
(function () {
  const CSS = `
  .gl { margin-top: 14px; }
  .gl + .gl, .gl .gl { margin-top: 18px; }
  .gl h4 { margin: 0 0 4px; font-size: 1em; }
  .gl .gl-note { color: var(--dim, #a8987a); font-size: .85em; margin: 0 0 10px; line-height: 1.4; }
  .gl .gl-row { display: flex; align-items: center; gap: 10px; padding: 10px 0; border-bottom: 1px solid #ffffff14; flex-wrap: wrap; }
  .gl .gl-name { flex: 1 1 10em; min-width: 0; }
  .gl .gl-name b { display: block; font-weight: 600; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .gl .gl-name small { color: var(--dim, #a8987a); }
  .gl .gl-name small.gone { color: #e0806a; }
  .gl .gl-acts { display: flex; gap: 6px; flex-wrap: wrap; }
  .gl .gl-qr { flex-basis: 100%; display: flex; gap: 12px; align-items: center; flex-wrap: wrap; }
  .gl .gl-qr .code { background: #fff; padding: 8px; border-radius: 10px; line-height: 0; width: 150px; }
  .gl .gl-qr .code svg { width: 100%; height: auto; }
  .gl .gl-qr .url { flex: 1; min-width: 12em; word-break: break-all; color: var(--dim, #a8987a); font-size: .85em; }
  .gl .gl-add { display: flex; gap: 8px; flex-wrap: wrap; margin-top: 12px; align-items: center; }
  .gl .gl-add input { flex: 1 1 10em; min-width: 0; width: auto !important; }
  .gl .gl-add select { width: auto; flex: 0 0 auto; }
  .gl .gl-err { color: #e0806a; font-size: .85em; min-height: 1.2em; margin-top: 6px; }
  .gl .gl-none { color: var(--dim, #a8987a); padding: 8px 0; }`;
  const LASTS = [[7, '1 week'], [30, '1 month'], [90, '3 months'], [365, '1 year'], [0, 'Never expires']];
  const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const qr = text => {
    if (typeof qrcode !== 'function') return '';
    const q = qrcode(0, 'M'); q.addData(text); q.make();
    return q.createSvgTag({ cellSize: 4, margin: 0, scalable: true });
  };
  // A printable card: the QR, who it's for, and how long it works. Opens the browser's print dialog.
  function printCard({ name = '', link, line = '' }) {
    const w = window.open('', '_blank'); if (!w) return false;
    const q = typeof qrcode === 'function' ? (() => { const c = qrcode(0, 'M'); c.addData(link); c.make(); return c.createSvgTag({ cellSize: 4, margin: 0, scalable: true }); })() : '';
    w.document.write(`<!doctype html><title>Shantyman — guest remote${name ? ' · ' + esc(name) : ''}</title><style>body{font-family:Georgia,serif;text-align:center;padding:40px}
      .c{display:inline-block;border:2px solid #2a1a10;border-radius:18px;padding:28px 36px;max-width:320px}h1{font-style:italic;color:#8a4b12;margin:0 0 6px}
      h2{font:600 15px system-ui,sans-serif;color:#2a1a10;margin:2px 0 0}p{font-family:system-ui,sans-serif;color:#444;margin:6px 0}svg{width:220px;height:220px;margin:14px}
      .u{font-size:10px;color:#777;word-break:break-all}</style>
      <div class="c"><h1>Shantyman</h1>${name ? `<h2>${esc(name)}</h2>` : ''}<p>Scan to play the radio from your phone</p>${q}
      ${line ? `<p style="font-size:12px">${esc(line)}</p>` : ''}<p class="u">${esc(link.replace(/^https?:\/\//, ''))}</p></div>
      <script>setTimeout(()=>print(),300)<\/script>`);
    w.document.close();
    return true;
  }
  const until = l => {
    if (!l.expires) return 'Never expires';
    const d = new Date(l.expires * 1000).toLocaleDateString(undefined, { month: 'short', day: 'numeric', year: 'numeric' });
    return l.live === false ? 'Expired ' + d : 'Until ' + d;
  };

  // Styles go in at once: the pages' "Automatic guest link" heading uses them too.
  if (!document.getElementById('glCss')) { const st = document.createElement('style'); st.id = 'glCss'; st.textContent = CSS; document.head.appendChild(st); }
  function mount(el, opts) {
    if (!el || el.dataset.gl) return;
    el.dataset.gl = '1';
    let links = [], open = '', confirmId = '', busy = false;
    const demo = [];  // demo: kept in this page
    const linkUrl = l => `${opts.base()}/guest?k=${l.key}`;

    el.innerHTML = `<div class="gl">
      <h4>Saved guest links</h4>
      <p class="gl-note">For people who come back — family, a sitter, a card by the door. Each has its own code and
        keeps working when the automatic link changes. Removing one signs its guests out.</p>
      <div class="gl-list"></div>
      <div class="gl-add"><input type="text" class="gl-nm txt" maxlength="40" placeholder="Name, e.g. Grandma" autocomplete="off">
        <select class="gl-days">${LASTS.map(([d, t]) => `<option value="${d}"${d === 30 ? ' selected' : ''}>${t}</option>`).join('')}</select>
        <button class="gl-go">Add link</button></div>
      <div class="gl-err" role="status"></div></div>`;
    const $ = s => el.querySelector(s);

    async function call(body) {
      if (opts.demo) {
        if (body && body.add) {
          const n = (body.add.name || '').trim();
          if (!n) throw new Error('Give the link a name (up to 40 characters).');
          if (demo.some(l => l.name.toLowerCase() === n.toLowerCase())) throw new Error("There's already a link with that name.");
          const rnd = k => Array.from({ length: k }, () => 'abcdefghjkmnpqrstuvwxyz23456789'[Math.floor(Math.random() * 31)]).join('');
          const now = Math.floor(Date.now() / 1000);
          demo.push({ id: rnd(8), name: n, key: rnd(16), created: now, expires: body.add.days ? now + body.add.days * 86400 : 0, live: true });
        } else if (body && body.remove) demo.splice(demo.findIndex(l => l.id === body.remove), 1);
        return { links: demo.slice() };
      }
      const r = await fetch('/api/guestlinks', body ? { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) } : {});
      let j = {}; try { j = await r.json(); } catch (e) {}
      if (!r.ok && !j.links) throw new Error(j.error || (r.status === 403 ? 'Only admins can manage guest links.' : 'The radio didn’t answer.'));
      if (j.error) { links = j.links || links; draw(); throw new Error(j.error); }
      return j;
    }
    function draw() {
      const list = $('.gl-list');
      if (!links.length) { list.innerHTML = '<div class="gl-none">No saved links yet.</div>'; return; }
      list.innerHTML = links.map(l => `<div class="gl-row" data-id="${esc(l.id)}">
        <div class="gl-name"><b>${esc(l.name)}</b><small class="${l.live === false ? 'gone' : ''}">${esc(until(l))}</small></div>
        <div class="gl-acts"><button data-act="qr">${open === l.id ? 'Hide code' : 'Show code'}</button><button data-act="copy">Copy link</button>
          <button data-act="print"${l.live === false ? ' disabled' : ''}>Print a card</button>
          <button data-act="rm">${confirmId === l.id ? 'Tap again to remove' : 'Remove'}</button></div>
        ${open === l.id ? `<div class="gl-qr"><div class="code">${qr(linkUrl(l))}</div><div class="url">${esc(linkUrl(l).replace(/^https?:\/\//, ''))}</div></div>` : ''}
      </div>`).join('');
    }
    const say = t => { $('.gl-err').textContent = t || ''; };
    async function refresh() { try { links = (await call()).links || []; draw(); say(''); } catch (e) { say(e.message); } }

    el.addEventListener('click', async e => {
      const b = e.target.closest('button'); if (!b || busy) return;
      if (b.classList.contains('gl-go')) {
        busy = true;
        try { links = (await call({ add: { name: $('.gl-nm').value, days: +$('.gl-days').value } })).links || []; $('.gl-nm').value = ''; open = (links[links.length - 1] || {}).id || ''; draw(); say(''); }
        catch (x) { say(x.message); }
        busy = false; return;
      }
      const row = b.closest('.gl-row'); if (!row) return;
      const id = row.dataset.id, l = links.find(x => x.id === id); if (!l) return;
      if (b.dataset.act === 'qr') { open = open === id ? '' : id; draw(); }
      else if (b.dataset.act === 'print') {
        if (!printCard({ name: l.name, link: linkUrl(l), line: l.expires ? until(l).replace(/^Until/, 'Works until') : 'Works any time' })) say('Your browser blocked the card — allow pop-ups for this page and try again.');
      }
      else if (b.dataset.act === 'copy') {
        try { await navigator.clipboard.writeText(linkUrl(l)); b.textContent = 'Copied'; }
        catch (x) { open = id; draw(); say('Copy isn’t allowed here — the link is shown under the name.'); }
        setTimeout(() => draw(), 1500);
      } else if (b.dataset.act === 'rm') {
        if (confirmId !== id) { confirmId = id; draw(); setTimeout(() => { if (confirmId === id) { confirmId = ''; draw(); } }, 4000); return; }
        confirmId = ''; busy = true;
        try { links = (await call({ remove: id })).links || []; if (open === id) open = ''; draw(); say(''); } catch (x) { say(x.message); }
        busy = false;
      }
    });
    $('.gl-nm').addEventListener('keydown', e => { if (e.key === 'Enter') $('.gl-go').click(); });
    el.glRefresh = refresh;
    refresh();
  }
  window.ShantymanGuestLinks = { mount };
})();
