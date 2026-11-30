// Music library browser, shared by the phone app (index.html) and the now-playing display.
// Open it with ShantymanLibrary.open('NET' | 'USB' | 'RADIO' | 'INTERNET').
//   RADIO: your saved AM / FM / SW stations (favorites first); INTERNET: your saved internet stations.
//   NET: media servers on the network (Plex with DLNA on, Jellyfin, Emby, MiniDLNA, NAS).
//   USB: the drive plugged into the WiiM, grouped by album.
// It talks to /api/lib on the radio: each request returns a number, then /api/lib is polled
// until it answers that number. With ShantymanLibrary.init({ demo: true, onPlay }) it uses made-up data.
(function () {
  'use strict';
  let opts = { demo: false, onPlay: null, send: null, state: () => ({}) };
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
#plib.open { display: flex; align-items: center; justify-content: center; padding: 3vmin; }
@media (orientation: portrait) and (max-width: 600px) { #plib.open { align-items: flex-end; padding: 0; } #plib .pl-sheet { border-radius: 18px 18px 0 0 !important; border-bottom: 0 !important; height: 92% !important; } }
#plib .pl-sheet { width: min(100%, 900px, 70vw + 200px); height: min(100%, 900px); background: var(--walnut, #2a1a10); color: var(--cream, #f2e6c9);
  border: 1px solid var(--line, #4a3322); border-radius: 18px; display: flex; flex-direction: column; overflow: hidden;
  box-shadow: 0 -10px 40px #000a; animation: plibUp .25s ease; }
@keyframes plibUp { from { transform: translateY(40px); opacity: 0; } }
#plib * { box-sizing: border-box; }
#plib button { margin: 0; flex: 0 0 auto; line-height: 1; font-family: inherit; width: auto; }
#plib .pl-bar, #plib .pl-tools { flex: 0 0 auto; }
#plib .pl-bar { display: flex; align-items: center; gap: 10px; padding: 14px 14px 10px; }
#plib .pl-bar h3 { flex: 1; margin: 0; font: italic 600 20px Georgia, serif; color: var(--amber, #e8a33c); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
#plib .pl-bar button, #plib .pl-tools button { appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px;
  min-width: 40px; height: 40px; font-size: 18px; cursor: pointer; padding: 0 12px; }
#plib .pl-tools { display: flex; flex-wrap: wrap; gap: 8px; padding: 0 14px 6px; }
#plib .pl-tools select { appearance: none; background: #00000040 url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='10' height='6'%3E%3Cpath d='M0 0l5 6 5-6z' fill='%23a8987a'/%3E%3C/svg%3E") no-repeat right 12px center;
  border: 1px solid var(--line, #4a3322); color: inherit; border-radius: 99px; height: 40px; padding: 0 30px 0 14px; font: 14px -apple-system, "Segoe UI", Roboto, sans-serif; max-width: 46%; flex: 0 1 auto; }
#plib .pl-tools select.on { border-color: var(--amber, #e8a33c); color: var(--amber, #e8a33c); }
#plib .pl-tools select option { background: #2a1a10; color: #f2e6c9; }
#plib .pl-bands { display: flex; gap: 8px; padding: 2px 8px 10px; }
#plib .pl-bands button { appearance: none; flex: 1; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px; height: 38px; font-size: 14px; letter-spacing: .15em; cursor: pointer; }
#plib .pl-bands button.on { background: var(--amber, #e8a33c); color: #241509; border-color: var(--amber, #e8a33c); }
#plib .pl-freq { font: 600 12px Georgia, serif; letter-spacing: -.02em; color: var(--glow, #ffcf7a); }
#plib .pl-freq.on { background: var(--amber, #e8a33c); color: #241509; }
#plib .pl-add { margin: 14px 10px 4px; padding-top: 12px; border-top: 1px solid #ffffff12; }
#plib .pl-addrow { display: flex; gap: 8px; margin-top: 8px; }
#plib .pl-addrow input { flex: 1; min-width: 0; margin: 0; width: auto; background: #00000040; border: 1px solid var(--line, #4a3322); color: inherit; border-radius: 99px; padding: 0 14px; height: 40px; font-size: 15px; }
#plib .pl-addrow button, #plib .pl-man button { appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px; height: 40px; padding: 0 16px; cursor: pointer; }
#plib .pl-man { display: flex; align-items: center; gap: 8px; padding: 6px 4px; font-size: 14px; } #plib .pl-man span { flex: 1; }
#plib .pl-man button { height: 32px; padding: 0 12px; }
#plib .pl-count { padding: 0 20px 6px; font-size: 12px; color: var(--dim, #a8987a); min-height: 18px; }
#plib .pl-tools input { flex: 1 1 220px; width: auto; min-width: 0; margin: 0; background: #00000040; border: 1px solid var(--line, #4a3322); color: inherit; border-radius: 99px; padding: 0 14px; height: 40px; font-size: 15px; }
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
@media (max-width: 560px) { #plib .pl-tools input { flex: 1 1 100%; } #plib .pl-tools select { max-width: none; flex: 1 1 40%; } }
@keyframes plibSpin { to { transform: rotate(360deg); } }`;
    document.head.appendChild(css);
    root = document.createElement('div');
    root.id = 'plib';
    root.innerHTML = `<div class="pl-sheet" role="dialog" aria-label="Music library">
  <div class="pl-bar"><button class="pl-back" title="Back">‹</button><h3>Library</h3><button class="pl-close" title="Close">✕</button></div>
  <div class="pl-tools"><input type="search" placeholder="Search title, artist, album" aria-label="Search">
    <select class="pl-sort" aria-label="Sort"></select><select class="pl-filter" aria-label="Filter"></select><button class="pl-play" hidden>▶ Play all</button></div>
  <div class="pl-count"></div>
  <div class="pl-list"></div></div>`;
    document.body.appendChild(root);
    root.addEventListener('click', e => { e.stopPropagation(); if (e.target === root) close(); });
    root.addEventListener('pointerdown', e => e.stopPropagation());
    $('.pl-close', root).onclick = close;
    $('.pl-back', root).onclick = back;
    $('input', root).oninput = () => { if (cur) cur.q = $('input', root).value; wantAll(); draw(); };
    $('.pl-sort', root).onchange = e => { if (cur) { cur.sort = e.target.value; remember(); } draw(); };
    $('.pl-filter', root).onchange = e => { if (cur) cur.filter = e.target.value; wantAll(); draw(); };
    addEventListener('keydown', e => { if (e.key === 'Escape' && root.classList.contains('open')) close(); });
  }

  // ---------------------------------------------------------------- talking to the radio
  // Guest pages add their session (?t=…) to every library request.
  const authed = p => { const q = opts.auth ? opts.auth() : ''; return q ? p + (p.includes('?') ? '&' : '?') + q : p; };
  async function ask(path) {
    if (opts.demo) return demoAsk(path);
    const r = await (await fetch(authed(path))).json();
    if (!r.req) throw new Error('The radio is busy — try again.');
    const t0 = Date.now();
    for (;;) {
      await sleep(250);
      const s = await (await fetch(authed('/api/lib'))).json();
      if (s.answered >= r.req) return s;
      if (Date.now() - t0 > 25000) throw new Error('No answer from the library.');
    }
  }

  // ---------------------------------------------------------------- state + navigation
  // A view: { kind: 'servers' | 'browse' | 'usbAlbums' | 'usbTracks', title, ... }
  let mode = 'NET', stack = [], cur = null, servers = [], usbTracks = [], loading = '', error = '';

  function open(m) {
    if (!root) build();
    mode = ['USB', 'RADIO', 'INTERNET'].includes(m) ? m : 'NET';
    stack = []; cur = null; error = '';
    root.classList.add('open');
    if (mode === 'USB') loadUsb(); else if (mode === 'RADIO' || mode === 'INTERNET') loadStations(); else loadServers(false);
  }
  function close() { if (root) root.classList.remove('open'); }
  function back() { if (stack.length) { cur = stack.pop(); error = ''; draw(); } else close(); }
  function go(view) { if (cur) stack.push(cur); cur = view; error = ''; draw(); }
  // The chosen sort is remembered per kind of list (folders vs. a track list).
  let sortPref = {}; try { sortPref = JSON.parse(localStorage.getItem('shantymanLibSort') || '{}'); } catch (e) {}
  function remember() { if (!cur) return; sortPref[sortKey(cur)] = cur.sort; try { localStorage.setItem('shantymanLibSort', JSON.stringify(sortPref)); } catch (e) {} }
  const sortKey = v => v.kind === 'stations' || v.kind === 'inet' ? v.kind : v.kind === 'usbTracks' || (v.kind === 'browse' && v.entries.length && v.entries.every(e => !e.c)) ? 'tracks' : 'folders';
  // Searching or filtering a long list fetches the rest of it first (up to 500), so nothing is missed.
  function wantAll() {
    if (!cur || cur.kind !== 'browse' || cur.entries.length >= cur.total || cur.loadingAll) return;
    if (!(cur.q || (cur.filter && cur.filter !== 'all'))) return;
    cur.loadingAll = true;
    const v = cur;
    (async () => { while (v.entries.length < Math.min(v.total, 500)) { const n = v.entries.length; await loadBrowseNow(v, n); if (v.entries.length === n) break; } v.loadingAll = false; draw(); })();
  }

  async function run(label, fn) {
    loading = label; error = ''; draw();
    try { await fn(); } catch (e) { error = e.message || String(e); }
    loading = ''; draw();
  }

  function loadServers(force) {
    run('Looking for media servers…', async () => {
      let s = !force && !opts.demo ? await (await fetch(authed('/api/lib'))).json() : null;
      if (!s || !s.servers || !s.servers.length) s = await ask('/api/lib/discover');
      servers = s.servers || []; manualServers = s.manual || [];
      if (!servers.length) { error = s.error || 'No media servers found.'; cur = { kind: 'servers', title: 'Media servers' }; return; }  // the add-by-address box still shows
      cur = { kind: 'servers', title: 'Media servers' };
      let last = null; try { last = localStorage.getItem('shantymanLibServer'); } catch (e) {}
      const pick = servers.length === 1 ? 0 : servers.findIndex(x => x.name === last);
      if (pick >= 0) openServer(pick, true);
    });
  }
  function openServer(i, replace) {
    try { localStorage.setItem('shantymanLibServer', servers[i].name); } catch (e) {}
    const v = { kind: 'browse', title: servers[i].name.replace(/^Plex Media Server:\s*/, 'Plex: '), server: i, id: '0', entries: [], total: 0 };
    if (replace) { stack.push(cur); cur = v; } else go(v);
    loadBrowse(v, 0);
  }
  async function loadBrowseNow(v, start) {
    const s = await ask(`/api/lib/browse?server=${v.server}&id=${encodeURIComponent(v.id)}&start=${start}`);
    if (s.error) throw new Error(s.error);
    // keep each entry's place in the server's order (for "Default" sort and track numbers)
    let ti = v.entries.filter(e => !e.c).length;
    const add = (s.entries || []).map((e, k) => ({ ...e, ord: start + k, ti: e.c ? -1 : ti++ }));
    v.entries = start ? v.entries.concat(add) : add;
    v.total = s.total || v.entries.length;
  }
  function loadBrowse(v, start) { run('Loading…', () => loadBrowseNow(v, start)); }
  function loadUsb() {
    run('Reading the USB drive…', async () => {
      const s = await ask('/api/lib/usb');
      if (s.error) throw new Error(s.error);
      usbTracks = (s.tracks || []).map((t, i) => ({ ...t, i: i + 1 }));
      cur = { kind: 'usbAlbums', title: 'USB drive' };
    });
  }
  // Saved stations (the same list the app's Stations tab edits).
  let saved = { stations: [], internet: [] };
  let manualServers = [];
  // Owners can add a media server by address (one on another VLAN/subnet, which discovery can't see).
  function addServer(addr) {
    run('Looking for media servers…', async () => {
      const s = await ask('/api/lib/addserver?addr=' + encodeURIComponent(addr));
      servers = s.servers || []; manualServers = s.manual || [];
      if (!servers.length) error = s.error || 'No media servers found at that address.';
      cur = { kind: 'servers', title: 'Media servers' };
    });
  }
  function removeServer(addr) {
    run('Updating…', async () => {
      const s = await ask('/api/lib/rmserver?addr=' + encodeURIComponent(addr));
      servers = s.servers || []; manualServers = s.manual || [];
      cur = { kind: 'servers', title: 'Media servers' };
    });
  }
  function loadStations() {
    run('Loading your stations…', async () => {
      const have = opts.getStations && opts.getStations();
      saved = have ? JSON.parse(JSON.stringify(have)) : opts.demo ? DEMO_STATIONS : await (await fetch(opts.stationsUrl ? opts.stationsUrl() : '/api/stations')).json();
      saved.stations = saved.stations || []; saved.internet = saved.internet || [];
      const st = opts.state() || {};
      cur = mode === 'INTERNET' ? { kind: 'inet', title: 'Internet stations' } : { kind: 'stations', title: 'Stations', band: st.band || 'FM' };
    });
  }
  const fmtF = (band, khz) => band === 'FM' ? `${(khz / 1000).toFixed(1)} MHz` : `${khz} kHz`;
  function tuneTo(band, khz, name) {
    if (opts.send) { opts.send({ cmd: 'source', name: band }); opts.send({ cmd: 'tune', khz }); }
    if (opts.onPlay) opts.onPlay('RADIO', { band, khz, name });
    close();
  }
  function playInternet(i) {
    if (opts.send) opts.send({ cmd: 'playInternet', i });
    if (opts.onPlay) opts.onPlay('INTERNET', { i, name: (saved.internet[i] || {}).name });
    close();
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
  // Artwork URLs come from media servers and the internet station directory: only http(s) and
  // image data, with anything that could end the CSS url() percent-encoded.
  const cssUrl = u => /^(https?:\/\/|data:image\/)/i.test(u) ? u.replace(/["'()\\\s<>]/g, c => '%' + c.charCodeAt(0).toString(16).padStart(2, '0')) : '';
  const art = (url, icon) => cssUrl(url || '') ? `<div class="pl-thumb" style="background-image:url('${esc(cssUrl(url))}')"></div>` : `<div class="pl-thumb">${icon}</div>`;

  // Each list is turned into items, then searched, filtered and sorted the same way.
  // item: { c (folder?), title, artist, album, dur, count, ord, html, act }
  function itemsFor(v) {
    if (v.kind === 'servers') return servers.map((x, i) => ({ c: true, title: x.name, artist: '', album: '', ord: i,
      html: row(art('', '🖥'), x.name, x.kind === 'dlna' ? 'Media server' : x.kind, '›', `data-server="${i}"`) }));
    if (v.kind === 'browse') return v.entries.map((e, k) => ({ c: !!e.c, title: e.t, artist: e.a || '', album: e.al || '', dur: e.d || 0, count: e.n, ord: e.ord != null ? e.ord : k,
      html: e.c ? row(art(e.art, '♫'), e.t, [e.a, e.n >= 0 ? `${e.n} items` : ''].filter(Boolean).join(' · '), '›', `data-k="${k}"`)
                : row(`<div class="pl-num">${(e.ti != null ? e.ti : k) + 1}</div>`, e.t, [e.a, e.al].filter(Boolean).join(' · '), e.d ? fmtD(e.d) : '', `data-track="${e.ti != null ? e.ti : k}"`) }));
    if (v.kind === 'usbAlbums') {
      const albums = new Map();
      usbTracks.forEach(t => { const k = t.al || 'Other'; if (!albums.has(k)) albums.set(k, []); albums.get(k).push(t); });
      const out = [{ c: true, pin: true, title: 'All songs', artist: '', album: '', ord: -1, count: usbTracks.length, html: row(art('', '☰'), 'All songs', `${usbTracks.length} tracks`, '›', 'data-album="*"') }];
      let n = 0;
      for (const [name, ts] of albums) out.push({ c: true, title: name, artist: ts[0].a || '', album: name, count: ts.length, ord: n++, dur: ts.reduce((a, t) => a + (t.d || 0), 0),
        html: row(art('', '♫'), name, [ts[0].a, `${ts.length} tracks`].filter(Boolean).join(' · '), '›', `data-album="${esc(name)}"`) });
      // While searching, matching songs show too.
      usbTracks.forEach(t => out.push({ c: false, searchOnly: true, title: t.t, artist: t.a || '', album: t.al || '', dur: t.d || 0, ord: 10000 + t.i,
        html: row(`<div class="pl-num">♪</div>`, t.t, [t.a, t.al].filter(Boolean).join(' · '), t.d ? fmtD(t.d) : '', `data-usb="${t.i}"`) }));
      return out;
    }
    if (v.kind === 'stations') {
      const st = opts.state() || {}, favs = v.band === st.band ? (st.favorites || []) : [];
      const list = saved.stations.filter(x => x.band === v.band).map(x => ({ ...x }));
      favs.forEach(khz => { if (!list.some(x => x.khz === khz)) list.push({ band: v.band, khz, name: '' }); });  // a favorite with no saved name
      return list.map(x => {
        const fav = favs.includes(x.khz), on = st.source === 'RADIO' && st.band === v.band && st.khz === x.khz;
        const win = (x.windows || []).map(w => `${w.days ? w.days + ' ' : ''}${w.from}–${w.to}`).join(', ');
        return { c: false, fav, title: x.name || fmtF(v.band, x.khz), artist: fmtF(v.band, x.khz), album: win, ord: x.khz, dur: 0,
          html: row(`<div class="pl-thumb pl-freq${on ? ' on' : ''}">${v.band === 'FM' ? (x.khz / 1000).toFixed(1) : x.khz}</div>`, x.name || fmtF(v.band, x.khz),
            [fmtF(v.band, x.khz), win].filter(Boolean).join(' · '), (fav ? '★ ' : '') + (on ? 'Playing' : ''), `data-tune="${x.khz}"`) };
      });
    }
    if (v.kind === 'inet') {
      const st = opts.state() || {};
      return saved.internet.map((x, i) => ({ c: false, title: x.name || '(unnamed)', artist: x.preset ? 'WiiM preset ' + x.preset : '', album: x.src || '', ord: i,
        html: row(art(x.favicon || x.art || '', '◎'), x.name || '(unnamed)', x.preset ? `WiiM preset ${x.preset}${x.src ? ' · ' + x.src : ''}` : 'Internet stream',
          st.source === 'INTERNET' && st.internetIdx === i ? 'Playing' : '', `data-inet="${i}"`) }));
    }
    if (v.kind === 'usbTracks') return v.tracks.map((t, n) => ({ c: false, title: t.t, artist: t.a || '', album: t.al || '', dur: t.d || 0, ord: n,
      html: row(`<div class="pl-num">${n + 1}</div>`, t.t, [t.a, t.al].filter(Boolean).join(' · '), t.d ? fmtD(t.d) : '', `data-usb="${t.i}"`) }));
    return [];
  }
  const SORTS = {
    def: ['Default order', (a, b) => a.ord - b.ord],
    freq: ['Frequency', (a, b) => a.ord - b.ord],
    fav: ['Favorites first', (a, b) => (b.fav - a.fav) || a.ord - b.ord],
    az: ['Name A–Z', (a, b) => cmp(a.title, b.title)],
    za: ['Name Z–A', (a, b) => cmp(b.title, a.title)],
    artist: ['Artist', (a, b) => cmp(a.artist, b.artist) || cmp(a.album, b.album) || a.ord - b.ord],
    album: ['Album', (a, b) => cmp(a.album, b.album) || a.ord - b.ord],
    long: ['Longest', (a, b) => (b.dur || 0) - (a.dur || 0)],
    short: ['Shortest', (a, b) => (a.dur || 0) - (b.dur || 0)],
    most: ['Most items', (a, b) => (b.count || 0) - (a.count || 0)],
  };
  const coll = typeof Intl !== 'undefined' ? new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' }) : null;
  const cmp = (a, b) => (!a && b ? 1 : a && !b ? -1 : coll ? coll.compare(a || '', b || '') : String(a || '').localeCompare(b || ''));
  // "The Beatles" sorts under B
  const plain = s => String(s || '').replace(/^(the|a|an)\s+/i, '');

  function draw() {
    if (!root) return;
    const list = $('.pl-list', root), input = $('input', root), playBtn = $('.pl-play', root), sortSel = $('.pl-sort', root), filtSel = $('.pl-filter', root);
    $('h3', root).textContent = cur ? cur.title : (mode === 'USB' ? 'USB drive' : 'Library');
    $('.pl-back', root).style.display = stack.length ? '' : 'none';
    playBtn.hidden = true;
    let h = '', count = '';
    if (loading) h = `<div class="pl-msg"><span class="pl-spin"></span>${esc(loading)}</div>`;
    else if (error) h = `<div class="pl-msg">${esc(error)}${mode === 'NET' && (!cur || cur.kind === 'servers') && !servers.length ? '<br><br><button class="pl-more" data-act="rescan">Search again</button>' : ''}</div>`;
    const all = !loading && cur ? itemsFor(cur) : [];
    // controls for this list
    if (cur) {
      if (input.value !== (cur.q || '')) input.value = cur.q || '';
      input.placeholder = cur.kind === 'stations' || cur.kind === 'inet' ? 'Search stations' : cur.kind === 'servers' ? 'Search servers' : 'Search title, artist, album';
      const hasC = all.some(x => x.c && !x.pin), hasT = all.some(x => !x.c && !x.searchOnly), hasDur = all.some(x => x.dur), hasArtist = all.some(x => x.artist), hasAlbum = all.some(x => x.album && x.album !== x.title);
      const sorts = cur.kind === 'stations' ? ['fav', 'freq', 'az', 'za'] : cur.kind === 'inet' ? ['def', 'az', 'za'] : ['def', 'az', 'za'].concat(hasArtist ? ['artist'] : [], hasAlbum && hasT ? ['album'] : [], hasDur ? ['long', 'short'] : [], hasC && all.some(x => x.count > 0) ? ['most'] : []);
      if (!cur.sort) cur.sort = sorts.includes(sortPref[sortKey(cur)]) ? sortPref[sortKey(cur)] : sorts[0];
      if (!sorts.includes(cur.sort)) cur.sort = sorts[0];
      sortSel.innerHTML = sorts.map(k => `<option value="${k}">Sort: ${cur.kind === 'inet' && k === 'def' ? 'Saved order' : SORTS[k][0]}</option>`).join('');
      sortSel.value = cur.sort; sortSel.classList.toggle('on', cur.sort !== sorts[0]);
      sortSel.hidden = cur.kind === 'servers' || all.length < 2;
      const artists = [...new Set(all.filter(x => !x.searchOnly).map(x => x.artist).filter(Boolean))].sort(cmp);
      let fo = '<option value="all">Show: everything</option>';
      if (hasC && hasT) fo += '<option value="c">Show: folders &amp; albums</option><option value="t">Show: tracks</option>';
      if (artists.length > 1) fo += '<optgroup label="Artist">' + artists.map(a => `<option value="a:${esc(a)}">${esc(a)}</option>`).join('') + '</optgroup>';
      filtSel.innerHTML = fo;
      if (![...filtSel.options].some(o => o.value === cur.filter)) cur.filter = 'all';
      filtSel.value = cur.filter; filtSel.classList.toggle('on', cur.filter !== 'all');
      filtSel.hidden = filtSel.options.length < 2 || cur.kind === 'stations' || cur.kind === 'inet';
    }
    if (!loading && cur) {
      const q = (cur.q || '').trim().toLowerCase(), words = q.split(/\s+/).filter(Boolean);
      const f = cur.filter || 'all';
      let items = all.filter(x => {
        if (x.searchOnly && !words.length) return false;
        if (x.pin && (words.length || f !== 'all')) return false;
        if (f === 'c' && !x.c) return false;
        if (f === 't' && x.c) return false;
        if (f.startsWith('a:') && x.artist !== f.slice(2)) return false;
        // every word must appear in the title, artist or album
        const hay = `${x.title} ${x.artist} ${x.album}`.toLowerCase();
        return words.every(w => hay.includes(w));
      });
      const sorter = SORTS[cur.sort] ? SORTS[cur.sort][1] : SORTS.def[1];
      const pinned = items.filter(x => x.pin);
      items = pinned.concat(items.filter(x => !x.pin).sort((a, b) => (a.searchOnly - b.searchOnly) || (cur.sort === 'az' || cur.sort === 'za' || cur.sort === 'artist'
        ? sorter({ ...a, title: plain(a.title), artist: plain(a.artist) }, { ...b, title: plain(b.title), artist: plain(b.artist) }) : sorter(a, b))));
      if (cur.kind === 'stations') h = `<div class="pl-bands">${['AM', 'FM', 'SW'].map(b => `<button data-band="${b}" class="${b === cur.band ? 'on' : ''}">${b}</button>`).join('')}</div>` + h;
      h += items.map(x => x.html).join('');
      const shown = items.filter(x => !x.pin).length, of = all.filter(x => !x.pin && !x.searchOnly).length;
      if (cur.kind === 'stations') count = (words.length || f !== 'all' ? `${shown} match${shown === 1 ? '' : 'es'}` : `${of} ${cur.band} station${of === 1 ? '' : 's'}`) + ' · tap one to tune';
      else if (cur.kind === 'inet') count = words.length ? `${shown} match${shown === 1 ? '' : 'es'}` : `${of} station${of === 1 ? '' : 's'} · tap one to play`;
      else if (cur.kind !== 'servers') count = words.length || f !== 'all' ? `${shown} match${shown === 1 ? '' : 'es'}` : `${of} item${of === 1 ? '' : 's'}`;
      if (cur.kind === 'browse' && cur.entries.length < cur.total) count += ` · ${cur.entries.length} of ${cur.total} loaded${cur.loadingAll ? ' (loading the rest…)' : ''}`;
      if (!all.length && !error) h += `<div class="pl-msg">${cur.kind === 'servers' ? '' : cur.kind === 'stations' ? `No ${cur.band} stations saved yet — add them on the app's Stations tab.` : cur.kind === 'inet' ? 'No internet stations saved yet — add them on the app\'s Stations tab.' : 'Nothing here.'}</div>`;
      else if (!items.length && !error) h += '<div class="pl-msg">Nothing matches.</div>';
      if (cur.kind === 'servers' && servers.length) h += '<button class="pl-more" data-act="rescan">Search again</button>';
      if (cur.kind === 'servers' && (!opts.owner || opts.owner())) h += `<div class="pl-add"><div class="pl-s">On another network (VLAN)? Add the server by address:</div>
        <div class="pl-addrow"><input class="pl-addr" placeholder="e.g. 192.168.10.5 or nas.lan:32469" autocapitalize="off" spellcheck="false"><button data-act="add">Add</button></div>
        ${manualServers.map(a => `<div class="pl-man"><span>${esc(a)}</span><button data-rm="${esc(a)}" title="Remove">✕</button></div>`).join('')}</div>`;
      if (cur.kind === 'browse' && cur.entries.length < cur.total && !cur.loadingAll) h += `<button class="pl-more" data-act="more">Load more (${cur.entries.length} of ${cur.total})</button>`;
      // Play all plays the list as the server or drive orders it.
      if (cur.kind === 'browse' && cur.entries.some(e => !e.c)) { playBtn.hidden = false; playBtn.onclick = () => playDlna(cur, 0); }
      if (cur.kind === 'usbTracks' && cur.tracks.length) { playBtn.hidden = false; playBtn.onclick = () => playUsb(cur.tracks[0]); }
    }
    $('.pl-count', root).textContent = count;
    list.innerHTML = h;
    list.querySelectorAll('[data-band]').forEach(el => el.onclick = () => { cur.band = el.dataset.band; draw(); });
    list.querySelectorAll('[data-tune]').forEach(el => el.onclick = () => { const x = saved.stations.find(y => y.band === cur.band && y.khz === +el.dataset.tune); tuneTo(cur.band, +el.dataset.tune, x && x.name); });
    list.querySelectorAll('[data-inet]').forEach(el => el.onclick = () => playInternet(+el.dataset.inet));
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
    list.querySelectorAll('[data-act=add]').forEach(el => el.onclick = () => { const v = list.querySelector('.pl-addr').value.trim(); if (v) addServer(v); });
    list.querySelectorAll('.pl-addr').forEach(el => el.onkeydown = e => { if (e.key === 'Enter' && el.value.trim()) addServer(el.value.trim()); });
    list.querySelectorAll('[data-rm]').forEach(el => el.onclick = () => removeServer(el.dataset.rm));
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
  const DEMO_STATIONS = { stations: [
    { band: 'AM', khz: 700, name: 'Example News 700' }, { band: 'AM', khz: 1010, name: 'Example Talk 1010' }, { band: 'AM', khz: 1380, name: 'Example Oldies 1380' },
    { band: 'FM', khz: 89900, name: 'Example Public Radio 89.9' }, { band: 'FM', khz: 92700, name: 'Example Classic Rock 92.7' }, { band: 'FM', khz: 96900, name: 'Example Country 96.9' },
    { band: 'FM', khz: 101100, name: 'Example Jazz 101.1' }, { band: 'FM', khz: 104500, name: 'Example Hits 104.5' },
    { band: 'SW', khz: 9410, name: 'Example World Service', windows: [{ from: '18:00', to: '23:00' }] }, { band: 'SW', khz: 9580, name: 'Radio Australia' },
  ], internet: [{ name: 'SomaFM Groove Salad' }, { name: 'WWOZ New Orleans' }, { name: 'Jazz24' }, { name: 'BBC World Service', preset: 2, src: 'TuneIn' }] };
  let demoManual = [];
  async function demoAsk(path) {
    await sleep(350);
    const p = new URL(path, location.href), g = k => p.searchParams.get(k);
    if (p.pathname.endsWith('/addserver')) { demoManual.push(g('addr')); return { servers: [{ name: 'Plex Media Server: Den', kind: 'dlna' }, { name: 'Jellyfin', kind: 'dlna' }, { name: 'NAS (' + g('addr') + ')', kind: 'dlna' }], manual: demoManual }; }
    if (p.pathname.endsWith('/rmserver')) { demoManual = demoManual.filter(a => a !== g('addr')); return { servers: [{ name: 'Plex Media Server: Den', kind: 'dlna' }, { name: 'Jellyfin', kind: 'dlna' }], manual: demoManual }; }
    if (p.pathname.endsWith('/discover')) return { manual: demoManual, servers: [{ name: 'Plex Media Server: Den', kind: 'dlna' }, { name: 'Jellyfin', kind: 'dlna' }] };
    if (p.pathname.endsWith('/browse')) { const e = DEMO_TREE[g('id')] || []; return { entries: e, total: e.length }; }
    if (p.pathname.endsWith('/usb')) return { tracks: DEMO_USB };
    return {};
  }

  window.ShantymanLibrary = { init(o) { opts = { ...opts, ...o }; }, open, close };
})();
