// Music library browser, shared by the phone app (index.html) and the now-playing display.
// Open it with PhilcoLibrary.open('NET') or PhilcoLibrary.open('USB').
//   NET: media servers on the network (Plex with DLNA on, Jellyfin, Emby, MiniDLNA, NAS).
//   USB: the drive plugged into the WiiM, grouped by album.
// It talks to /api/lib on the radio: each request returns a number, then /api/lib is polled
// until it answers that number. With PhilcoLibrary.init({ demo: true, onPlay }) it uses made-up data.
(function () {
  'use strict';
  let opts = { demo: false, onPlay: null };
  const $ = (s, el = document) => el.querySelector(s);
  const esc = s => String(s == null ? '' : s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
  const fmtD = ms => { const t = Math.round(ms / 1000); return `${Math.floor(t / 60)}:${String(t % 60).padStart(2, '0')}`; };
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  // ---------------------------------------------------------------- styles + markup (once)
  let root = null;
  function build() {
    const css = document.createElement('style');
    css.textContent = `
#plib { position: fixed; inset: 0; z-index: 40; display: none; background: #000b; font-family: -apple-system, "Segoe UI", Roboto, Helvetica, Arial, sans-serif; }
#plib.open { display: flex; align-items: flex-end; justify-content: center; }
#plib .pl-sheet { width: min(100%, 900px); height: min(92%, 900px); background: var(--walnut, #2a1a10); color: var(--cream, #f2e6c9);
  border: 1px solid var(--line, #4a3322); border-bottom: 0; border-radius: 18px 18px 0 0; display: flex; flex-direction: column; overflow: hidden;
  box-shadow: 0 -10px 40px #000a; animation: plibUp .25s ease; }
@keyframes plibUp { from { transform: translateY(40px); opacity: 0; } }
#plib * { box-sizing: border-box; }
#plib button { margin: 0; flex: 0 0 auto; line-height: 1; font-family: inherit; width: auto; }
#plib .pl-bar, #plib .pl-tools { flex: 0 0 auto; }
#plib .pl-bar { display: flex; align-items: center; gap: 10px; padding: 14px 14px 10px; }
#plib .pl-bar h3 { flex: 1; margin: 0; font: italic 600 20px Georgia, serif; color: var(--amber, #e8a33c); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
#plib .pl-bar button, #plib .pl-tools button { appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px;
  min-width: 40px; height: 40px; font-size: 18px; cursor: pointer; padding: 0 12px; }
#plib .pl-tools { display: flex; gap: 8px; padding: 0 14px 10px; }
#plib .pl-tools input { flex: 1; min-width: 0; background: #00000040; border: 1px solid var(--line, #4a3322); color: inherit; border-radius: 99px; padding: 0 14px; height: 40px; font-size: 15px; }
#plib .pl-tools .pl-play { background: var(--amber, #e8a33c); color: #241509; border-color: var(--amber, #e8a33c); font-size: 14px; letter-spacing: .08em; text-transform: uppercase; }
#plib .pl-list { flex: 1; overflow-y: auto; -webkit-overflow-scrolling: touch; padding: 0 6px 20px; }
#plib .pl-row { display: flex; align-items: center; gap: 12px; padding: 9px 10px; border-radius: 12px; cursor: pointer; }
#plib .pl-row:active, #plib .pl-row:hover { background: #ffffff0d; }
#plib .pl-thumb { width: 48px; height: 48px; border-radius: 8px; flex: 0 0 48px; background: #00000040 center/cover; display: flex; align-items: center; justify-content: center; font-size: 22px; color: var(--amber, #e8a33c); }
#plib .pl-num { width: 28px; flex: 0 0 28px; text-align: right; color: var(--dim, #a8987a); font-variant-numeric: tabular-nums; font-size: 14px; }
#plib .pl-txt { flex: 1; min-width: 0; }
#plib .pl-t { font-size: 16px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
#plib .pl-s { font-size: 13px; color: var(--dim, #a8987a); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; margin-top: 2px; }
#plib .pl-r { color: var(--dim, #a8987a); font-size: 13px; font-variant-numeric: tabular-nums; }
#plib .pl-msg { padding: 30px 20px; text-align: center; color: var(--dim, #a8987a); line-height: 1.5; }
#plib .pl-more { display: block; margin: 10px auto; appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px; padding: 10px 18px; font-size: 14px; cursor: pointer; }
#plib .pl-spin { display: inline-block; width: 18px; height: 18px; border: 2px solid #ffffff30; border-top-color: var(--amber, #e8a33c); border-radius: 50%; animation: plibSpin 1s linear infinite; vertical-align: -3px; margin-right: 8px; }
@keyframes plibSpin { to { transform: rotate(360deg); } }`;
    document.head.appendChild(css);
    root = document.createElement('div');
    root.id = 'plib';
    root.innerHTML = `<div class="pl-sheet" role="dialog" aria-label="Music library">
  <div class="pl-bar"><button class="pl-back" title="Back">‹</button><h3>Library</h3><button class="pl-close" title="Close">✕</button></div>
  <div class="pl-tools"><input type="search" placeholder="Filter" aria-label="Filter"><button class="pl-play" hidden>▶ Play all</button></div>
  <div class="pl-list"></div></div>`;
    document.body.appendChild(root);
    root.addEventListener('click', e => { e.stopPropagation(); if (e.target === root) close(); });
    root.addEventListener('pointerdown', e => e.stopPropagation());
    $('.pl-close', root).onclick = close;
    $('.pl-back', root).onclick = back;
    $('input', root).oninput = draw;
    addEventListener('keydown', e => { if (e.key === 'Escape' && root.classList.contains('open')) close(); });
  }

  // ---------------------------------------------------------------- talking to the radio
  async function ask(path) {
    if (opts.demo) return demoAsk(path);
    const r = await (await fetch(path)).json();
    if (!r.req) throw new Error('The radio is busy — try again.');
    const t0 = Date.now();
    for (;;) {
      await sleep(250);
      const s = await (await fetch('/api/lib')).json();
      if (s.answered >= r.req) return s;
      if (Date.now() - t0 > 25000) throw new Error('No answer from the library.');
    }
  }

  // ---------------------------------------------------------------- state + navigation
  // A view: { kind: 'servers' | 'browse' | 'usbAlbums' | 'usbTracks', title, ... }
  let mode = 'NET', stack = [], cur = null, servers = [], usbTracks = [], loading = '', error = '';

  function open(m) {
    if (!root) build();
    mode = m === 'USB' ? 'USB' : 'NET';
    stack = []; cur = null; error = '';
    $('input', root).value = '';
    root.classList.add('open');
    if (mode === 'USB') loadUsb(); else loadServers(false);
  }
  function close() { if (root) root.classList.remove('open'); }
  function back() { if (stack.length) { cur = stack.pop(); $('input', root).value = ''; error = ''; draw(); } else close(); }
  function go(view) { if (cur) stack.push(cur); cur = view; $('input', root).value = ''; error = ''; draw(); }

  async function run(label, fn) {
    loading = label; error = ''; draw();
    try { await fn(); } catch (e) { error = e.message || String(e); }
    loading = ''; draw();
  }

  function loadServers(force) {
    run('Looking for media servers…', async () => {
      let s = !force && !opts.demo ? await (await fetch('/api/lib')).json() : null;
      if (!s || !s.servers || !s.servers.length) s = await ask('/api/lib/discover');
      servers = s.servers || [];
      if (!servers.length) { error = s.error || 'No media servers found.'; cur = { kind: 'servers', title: 'Media servers' }; return; }
      cur = { kind: 'servers', title: 'Media servers' };
      let last = null; try { last = localStorage.getItem('philcoLibServer'); } catch (e) {}
      const pick = servers.length === 1 ? 0 : servers.findIndex(x => x.name === last);
      if (pick >= 0) openServer(pick, true);
    });
  }
  function openServer(i, replace) {
    try { localStorage.setItem('philcoLibServer', servers[i].name); } catch (e) {}
    const v = { kind: 'browse', title: servers[i].name.replace(/^Plex Media Server:\s*/, 'Plex: '), server: i, id: '0', entries: [], total: 0 };
    if (replace) { stack.push(cur); cur = v; } else go(v);
    loadBrowse(v, 0);
  }
  function loadBrowse(v, start) {
    run('Loading…', async () => {
      const s = await ask(`/api/lib/browse?server=${v.server}&id=${encodeURIComponent(v.id)}&start=${start}`);
      if (s.error) throw new Error(s.error);
      v.entries = start ? v.entries.concat(s.entries || []) : (s.entries || []);
      v.total = s.total || v.entries.length;
    });
  }
  function loadUsb() {
    run('Reading the USB drive…', async () => {
      const s = await ask('/api/lib/usb');
      if (s.error) throw new Error(s.error);
      usbTracks = (s.tracks || []).map((t, i) => ({ ...t, i: i + 1 }));
      cur = { kind: 'usbAlbums', title: 'USB drive' };
    });
  }
  function playDlna(v, trackIndex) {
    run('Starting…', async () => {
      const s = await ask(`/api/lib/play?server=${v.server}&id=${encodeURIComponent(v.id)}&i=${trackIndex}`);
      if (s.error) throw new Error(s.error);
      const tr = v.entries.filter(e => !e.c)[trackIndex];
      if (opts.onPlay) opts.onPlay('NET', tr);
      close();
    });
  }
  function playUsb(t) {
    run('Starting…', async () => {
      await ask(`/api/lib/usbplay?i=${t.i}`);
      if (opts.onPlay) opts.onPlay('USB', t);
      close();
    });
  }

  // ---------------------------------------------------------------- drawing
  const row = (thumb, title, sub, right, data) =>
    `<div class="pl-row" ${data}>${thumb}<div class="pl-txt"><div class="pl-t">${esc(title)}</div>${sub ? `<div class="pl-s">${esc(sub)}</div>` : ''}</div>${right ? `<div class="pl-r">${right}</div>` : ''}</div>`;
  const art = (url, icon) => url ? `<div class="pl-thumb" style="background-image:url('${esc(url)}')"></div>` : `<div class="pl-thumb">${icon}</div>`;

  function draw() {
    if (!root) return;
    const list = $('.pl-list', root), q = $('input', root).value.trim().toLowerCase(), playBtn = $('.pl-play', root);
    const hit = (...f) => !q || f.some(x => x && String(x).toLowerCase().includes(q));
    $('h3', root).textContent = cur ? cur.title : (mode === 'USB' ? 'USB drive' : 'Library');
    $('.pl-back', root).style.display = stack.length ? '' : 'none';
    playBtn.hidden = true;
    let h = '';
    if (loading) h = `<div class="pl-msg"><span class="pl-spin"></span>${esc(loading)}</div>`;
    else if (error) h = `<div class="pl-msg">${esc(error)}${mode === 'NET' && (!cur || cur.kind === 'servers') ? '<br><br><button class="pl-more" data-act="rescan">Search again</button>' : ''}</div>`;
    if (!loading && cur) {
      if (cur.kind === 'servers') {
        servers.forEach((s, i) => { if (hit(s.name)) h += row(art('', '🖥'), s.name, s.kind === 'dlna' ? 'Media server' : s.kind, '›', `data-server="${i}"`); });
        if (servers.length) h += '<button class="pl-more" data-act="rescan">Search again</button>';
      } else if (cur.kind === 'browse') {
        const tracks = cur.entries.filter(e => !e.c);
        if (tracks.length) { playBtn.hidden = false; playBtn.onclick = () => playDlna(cur, 0); }
        let ti = -1;
        cur.entries.forEach((e, k) => {
          if (!e.c) ti++;
          if (!hit(e.t, e.a, e.al)) return;
          if (e.c) h += row(art(e.art, '♫'), e.t, [e.a, e.n >= 0 ? `${e.n} items` : ''].filter(Boolean).join(' · '), '›', `data-k="${k}"`);
          else h += row(`<div class="pl-num">${ti + 1}</div>`, e.t, [e.a, e.al].filter(Boolean).join(' · '), e.d ? fmtD(e.d) : '', `data-track="${ti}"`);
        });
        if (!cur.entries.length && !error) h += '<div class="pl-msg">Nothing here.</div>';
        if (cur.entries.length < cur.total) h += `<button class="pl-more" data-act="more">Load more (${cur.entries.length} of ${cur.total})</button>`;
      } else if (cur.kind === 'usbAlbums') {
        const albums = new Map();
        usbTracks.forEach(t => { const k = t.al || 'Other'; if (!albums.has(k)) albums.set(k, []); albums.get(k).push(t); });
        if (hit('all songs')) h += row(art('', '☰'), 'All songs', `${usbTracks.length} tracks`, '›', 'data-album="*"');
        for (const [name, ts] of albums) if (hit(name, ts[0].a)) h += row(art('', '♫'), name, [ts[0].a, `${ts.length} tracks`].filter(Boolean).join(' · '), '›', `data-album="${esc(name)}"`);
        if (q) usbTracks.forEach(t => { if (hit(t.t, t.a)) h += row(`<div class="pl-num">♪</div>`, t.t, [t.a, t.al].filter(Boolean).join(' · '), t.d ? fmtD(t.d) : '', `data-usb="${t.i}"`); });
        if (!usbTracks.length && !error) h += '<div class="pl-msg">No tracks.</div>';
      } else if (cur.kind === 'usbTracks') {
        if (cur.tracks.length) { playBtn.hidden = false; playBtn.onclick = () => playUsb(cur.tracks[0]); }
        cur.tracks.forEach((t, n) => { if (hit(t.t, t.a)) h += row(`<div class="pl-num">${n + 1}</div>`, t.t, t.a, t.d ? fmtD(t.d) : '', `data-usb="${t.i}"`); });
      }
    }
    list.innerHTML = h;
    list.querySelectorAll('[data-server]').forEach(el => el.onclick = () => openServer(+el.dataset.server));
    list.querySelectorAll('[data-k]').forEach(el => el.onclick = () => {
      const e = cur.entries[+el.dataset.k], v = { kind: 'browse', title: e.t, server: cur.server, id: e.id, entries: [], total: 0 };
      go(v); loadBrowse(v, 0);
    });
    list.querySelectorAll('[data-track]').forEach(el => el.onclick = () => playDlna(cur, +el.dataset.track));
    list.querySelectorAll('[data-album]').forEach(el => el.onclick = () => {
      const a = el.dataset.album, ts = a === '*' ? usbTracks : usbTracks.filter(t => (t.al || 'Other') === a);
      go({ kind: 'usbTracks', title: a === '*' ? 'All songs' : a, tracks: ts });
    });
    list.querySelectorAll('[data-usb]').forEach(el => el.onclick = () => playUsb(usbTracks[+el.dataset.usb - 1]));
    list.querySelectorAll('[data-act=more]').forEach(el => el.onclick = () => loadBrowse(cur, cur.entries.length));
    list.querySelectorAll('[data-act=rescan]').forEach(el => el.onclick = () => { stack = []; cur = null; loadServers(true); });
  }

  // ---------------------------------------------------------------- demo data
  const DEMO_ALBUMS = [
    { id: 'al1', t: 'Kind of Blue', a: 'Miles Davis', tracks: [['So What', 562], ['Freddie Freeloader', 589], ['Blue in Green', 337], ['All Blues', 693], ['Flamenco Sketches', 566]] },
    { id: 'al2', t: 'Time Out', a: 'The Dave Brubeck Quartet', tracks: [['Blue Rondo à la Turk', 404], ['Strange Meadow Lark', 442], ['Take Five', 324], ['Three to Get Ready', 324]] },
    { id: 'al3', t: 'Ellington at Newport', a: 'Duke Ellington', tracks: [['Newport Jazz Festival Suite', 1034], ['Jeep\'s Blues', 401], ['Diminuendo and Crescendo in Blue', 864]] },
  ];
  const tracksOf = al => al.tracks.map(([t, d], i) => ({ c: false, id: `${al.id}/${i}`, t, a: al.a, al: al.t, d: d * 1000 }));
  const DEMO_TREE = {
    '0': [{ c: true, id: 'music', t: 'Music', n: 3 }, { c: true, id: 'photos', t: 'Photos', n: 0 }],
    music: [{ c: true, id: 'albums', t: 'Albums', n: 3 }, { c: true, id: 'artists', t: 'Artists', n: 3 }, { c: true, id: 'all', t: 'All tracks', n: 12 }],
    albums: DEMO_ALBUMS.map(al => ({ c: true, id: al.id, t: al.t, a: al.a, n: al.tracks.length })),
    artists: DEMO_ALBUMS.map(al => ({ c: true, id: 'ar-' + al.id, t: al.a, n: 1 })),
    all: DEMO_ALBUMS.flatMap(tracksOf),
    photos: [],
  };
  DEMO_ALBUMS.forEach(al => { DEMO_TREE[al.id] = tracksOf(al); DEMO_TREE['ar-' + al.id] = [{ c: true, id: al.id, t: al.t, a: al.a, n: al.tracks.length }]; });
  const DEMO_USB = DEMO_ALBUMS.flatMap(tracksOf).map(t => ({ t: t.t, a: t.a, al: t.al, d: t.d }));
  async function demoAsk(path) {
    await sleep(350);
    const p = new URL(path, location.href), g = k => p.searchParams.get(k);
    if (p.pathname.endsWith('/discover')) return { servers: [{ name: 'Plex Media Server: Den', kind: 'dlna' }, { name: 'Jellyfin', kind: 'dlna' }] };
    if (p.pathname.endsWith('/browse')) { const e = DEMO_TREE[g('id')] || []; return { entries: e, total: e.length }; }
    if (p.pathname.endsWith('/usb')) return { tracks: DEMO_USB };
    return {};
  }

  window.PhilcoLibrary = { init(o) { opts = { ...opts, ...o }; }, open, close };
})();
