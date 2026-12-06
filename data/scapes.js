// Scapes: full-screen scenic video (coastlines, mountains, Earth from space, real fireplaces…) that
// follows the music. Scenes come in packs from a hosted site; each tablet downloads the packs it
// wants into browser storage (Cache Storage), so they play offline and never touch the radio's flash.
// Without a download, scenes stream from the site; with neither, the effect says how to get some.
//
// The site has  <base>/index.json :
//   { "version": 1, "packs": [ { "id": "coast", "name": "Coastlines", "scenes": [
//       { "id": "acadia-waves-1", "title": "Waves, Acadia", "credit": "Courtesy of the National Park Service",
//         "license": "Public domain", "loop": 22.5, "poster": "coast/acadia-waves-1.jpg",
//         "videos": { "1920": "coast/acadia-waves-1-1080.mp4", "3840": "coast/acadia-waves-1-4k.mp4" } } ] } ] }
// (tools/scapes/scapes.py builds exactly this; run it on your own videos and host the result anywhere,
// a NAS included, to have your own library). The base is set in the display's settings, or with
// window.SHANTYMAN_SCAPES before this file loads; scapes/ beside the page (an app bundle) is tried first.
// "My scenes": videos and photos added from the tablet itself, kept only on it (Settings › Scenes).
(function () {
  'use strict';
  const V = window.ShantymanVis;
  if (!V) return;
  const TAU = Math.PI * 2, CACHE = 'shantyman-scapes-v1';
  const store = (k, v) => { try { if (v === undefined) return localStorage.getItem('shantymanScapes.' + k); if (v === null) localStorage.removeItem('shantymanScapes.' + k); else localStorage.setItem('shantymanScapes.' + k, v); } catch (e) {} return null; };
  const PACKS = [  // the effects offered (a pack the site doesn't have yet just shows the hint)
    ['scapes', 'Scenes (all)'], ['scapes-coast', 'Scenes: Coastlines'], ['scapes-mountains', 'Scenes: Mountains'],
    ['scapes-water', 'Scenes: Water'], ['scapes-forest', 'Scenes: Forest'], ['scapes-desert', 'Scenes: Desert'],
    ['scapes-space', 'Scenes: Earth from space'], ['scapes-fire', 'Scenes: Fireplaces'], ['scapes-mine', 'Scenes: My own'],
  ];
  const canStore = () => typeof caches !== 'undefined' && window.isSecureContext;
  const base = () => { let b = store('base') || window.SHANTYMAN_SCAPES || 'https://scapes.shantyman.app/'; if (b && !b.endsWith('/')) b += '/'; return b; };
  const bases = () => ['scapes/', base()].filter(Boolean);

  // ---------------------------------------------------------------- index
  let index = null, indexBase = '', indexP = null;
  function loadIndex(force) {
    if (indexP && !force) return indexP;
    return indexP = (async () => {
      for (const b of bases()) {
        try {
          const r = await fetch(b + 'index.json', { cache: 'no-cache' });
          if (!r.ok) continue;
          index = await r.json(); indexBase = b; store('index', JSON.stringify({ base: b, index })); return index;
        } catch (e) {}
      }
      try { const o = JSON.parse(store('index') || 'null'); if (o) { index = o.index; indexBase = o.base; } } catch (e) {}  // offline: the last one seen
      return index;
    })();
  }
  const need = () => Math.max(innerWidth, innerHeight) * Math.min(2, devicePixelRatio || 1);
  function pickVideo(scene) {  // the smallest version that is sharp here (a downloaded one wins)
    const ks = Object.keys(scene.videos || {}).map(Number).sort((a, b) => a - b);
    const k = ks.find(x => x >= need()) || ks[ks.length - 1];
    return k ? scene.videos[k] : null;
  }
  const absUrl = rel => new URL(rel, new URL(indexBase || base() || './', location.href)).href;

  // ---------------------------------------------------------------- downloads (browser storage)
  const downloaded = () => { try { return JSON.parse(store('packs') || '{}'); } catch (e) { return {}; } };  // pack id -> { files: [urls], bytes }
  const progress = {};  // pack id -> 0..1 while downloading
  async function download(packId, onTick) {
    if (!canStore()) throw new Error('Downloads need the display opened on its secure address');
    await loadIndex();
    const pack = index && index.packs.find(p => p.id === packId); if (!pack) throw new Error('No such pack');
    try { if (navigator.storage && navigator.storage.persist) await navigator.storage.persist(); } catch (e) {}
    const c = await caches.open(CACHE), files = [];
    for (const s of pack.scenes) { const v = pickVideo(s); if (v) files.push(absUrl(v)); if (s.poster) files.push(absUrl(s.poster)); }
    let bytes = 0;
    for (let i = 0; i < files.length; i++) {
      progress[packId] = i / files.length; onTick && onTick();
      if (await c.match(files[i])) continue;
      const r = await fetch(files[i], { mode: 'cors' });
      if (!r.ok) throw new Error(`${r.status} for ${files[i]}`);
      const blob = await r.blob(); bytes += blob.size;
      await c.put(files[i], new Response(blob, { headers: { 'Content-Type': r.headers.get('Content-Type') || 'video/mp4' } }));
    }
    const d = downloaded(); d[packId] = { files, bytes: (d[packId] && d[packId].bytes || 0) + bytes, at: Date.now() }; store('packs', JSON.stringify(d));
    delete progress[packId]; onTick && onTick();
  }
  async function remove(packId) {
    const d = downloaded(), p = d[packId]; if (!p) return;
    if (canStore()) { const c = await caches.open(CACHE); for (const f of p.files) await c.delete(f); }
    delete d[packId]; store('packs', JSON.stringify(d));
  }
  const blobs = new Map();  // url -> object URL (kept while used)
  async function sourceFor(url) {
    if (canStore()) {
      try {
        const c = await caches.open(CACHE), r = await c.match(url);
        if (r) { if (!blobs.has(url)) blobs.set(url, URL.createObjectURL(await r.blob())); return blobs.get(url); }
      } catch (e) {}
    }
    return navigator.onLine === false ? null : url;  // stream it
  }

  // ---------------------------------------------------------------- my scenes (from this tablet)
  const mine = () => { try { return JSON.parse(store('mine') || '[]'); } catch (e) { return []; } };
  const mineUrl = id => new URL('__myscenes/' + id, location.href).href;  // a key in browser storage, never fetched
  function minePack() {
    const l = mine();
    return l.length ? { id: 'mine', name: 'My scenes', scenes: l.map(m => ({ id: m.id, title: m.title, credit: '', image: m.kind === 'image', videos: { 1: m.url } })) } : null;
  }
  async function addMine(files, onTick) {
    if (!canStore()) throw new Error('Adding your own needs the display opened on its secure address');
    try { if (navigator.storage && navigator.storage.persist) await navigator.storage.persist(); } catch (e) {}
    const c = await caches.open(CACHE), l = mine();
    let n = 0;
    for (const f of files) {
      const kind = f.type.startsWith('image/') ? 'image' : f.type.startsWith('video/') ? 'video' : '';
      if (!kind) continue;
      const id = 'm' + Date.now().toString(36) + Math.random().toString(36).slice(2, 6), url = mineUrl(id);
      await c.put(url, new Response(f, { headers: { 'Content-Type': f.type } }));
      l.push({ id, title: f.name.replace(/\.[^.]+$/, '').replace(/[_-]+/g, ' ').slice(0, 60), kind, size: f.size, url });
      store('mine', JSON.stringify(l));
      onTick && onTick(++n, files.length);
    }
    return n;
  }
  async function removeMine(id) {
    const l = mine(), m = l.find(x => x.id === id); if (!m) return;
    if (canStore()) { const c = await caches.open(CACHE); await c.delete(m.url); }
    store('mine', JSON.stringify(l.filter(x => x.id !== id)));
  }

  // ---------------------------------------------------------------- choosing scenes
  function candidates(packId) {
    const d = downloaded(), all = [], mp = minePack();
    if (mp && (!packId || packId === 'mine')) for (const s of mp.scenes) all.push({ s, pack: 'mine', local: true });
    for (const p of (index && index.packs) || []) {
      if (packId && p.id !== packId) continue;
      for (const s of p.scenes) all.push({ s, pack: p.id, local: !!d[p.id] });
    }
    const local = all.filter(x => x.local);  // prefer what is on this tablet
    return (local.length ? local : navigator.onLine === false ? [] : all).filter(x => pickVideo(x.s));
  }
  const recent = [];
  function nextScene(packId, avoid) {
    const c = candidates(packId); if (!c.length) return null;
    const fresh = c.filter(x => !recent.includes(x.s.id) && x.s.id !== avoid);
    const x = (fresh.length ? fresh : c)[Math.floor(Math.random() * (fresh.length ? fresh : c).length)];
    recent.push(x.s.id); if (recent.length > Math.max(1, Math.floor(c.length / 2))) recent.shift();
    return x;
  }

  // ---------------------------------------------------------------- the player
  function makeVideo() {
    const v = document.createElement('video');
    Object.assign(v, { muted: true, loop: true, playsInline: true, preload: 'auto' }); v.setAttribute('playsinline', '');
    return v;
  }
  async function load(st, x) {  // start a scene playing in the spare video; it fades in once it has frames
    const url = x.pack === 'mine' ? pickVideo(x.s) : absUrl(pickVideo(x.s)), src = await sourceFor(url);
    if (!src) return false;
    if (x.s.image) {  // a photo: shown with the same slow push-in and drift
      const img = new Image();
      await new Promise(ok => { img.onload = img.onerror = ok; img.src = src; });
      if (!img.naturalWidth) return false;
      st.incoming = { v: img, x, since: st.t, a: 0 };
      return true;
    }
    const v = st.spare; v.src = src; v.currentTime = 0;
    try { await v.play(); } catch (e) { return false; }
    st.incoming = { v, x, since: st.t, a: 0 };
    return true;
  }
  const grain = (() => {
    const c = document.createElement('canvas'); c.width = c.height = 160; const g = c.getContext('2d'), im = g.createImageData(160, 160);
    for (let i = 0; i < im.data.length; i += 4) { const v = 128 + (Math.random() - 0.5) * 255; im.data[i] = im.data[i + 1] = im.data[i + 2] = v; im.data[i + 3] = 255; }
    g.putImageData(im, 0, 0); return c;
  })();
  function cover(env, v, alpha, t, seed) {  // fill the screen, with a slow push-in and drift
    const { ctx, w, h } = env, vw = v.videoWidth || v.naturalWidth, vh = v.videoHeight || v.naturalHeight; if (!vw) return;
    const z = Math.max(w / vw, h / vh) * (1.04 + 0.02 * Math.sin(t * 0.05 + seed));
    const dw = vw * z, dh = vh * z, x = (w - dw) / 2 + Math.sin(t * 0.031 + seed) * (dw - w) * 0.4, y = (h - dh) / 2 + Math.cos(t * 0.027 + seed) * (dh - h) * 0.4;
    ctx.globalAlpha = alpha; ctx.drawImage(v, x, y, dw, dh); ctx.globalAlpha = 1;
  }
  function hint(env, text) {
    const { ctx, w, h, t } = env, g = ctx.createLinearGradient(0, 0, w, h);
    g.addColorStop(0, `hsl(${(t * 4) % 360},35%,12%)`); g.addColorStop(1, `hsl(${(t * 4 + 60) % 360},35%,6%)`);
    ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
    ctx.fillStyle = 'rgba(255,255,255,.75)'; ctx.font = `${Math.round(Math.min(w, h) * 0.035)}px system-ui,sans-serif`; ctx.textAlign = 'center';
    ctx.fillText(text, w / 2, h / 2); ctx.textAlign = 'start';
  }
  function plugin(id, name) {
    const packId = id === 'scapes' ? null : id.slice(7);
    V.register({ id, name, author: 'Shantyman',
      init(env) {
        const st = env.state; st.t = 0; st.a = makeVideo(); st.b = makeVideo(); st.spare = st.a; st.cur = null; st.np = null; st.lastSwitch = -1e9;
        loadIndex().then(() => { st.ready = true; });
      },
      destroy(env) { const st = env.state; for (const v of [st.a, st.b]) { try { v.pause(); v.removeAttribute('src'); v.load(); } catch (e) {} } },
      frame(env) {
        const { ctx, w, h, t, dt, music } = env, st = env.state; st.t = t;
        if (!st.ready) return hint(env, 'Loading scenes…');
        // When to change scene: on a new track (not before 20 s on screen), or after a while anyway;
        // quiet music keeps a scene longer.
        const npKey = env.np ? (env.np.title || '') + '|' + (env.np.artist || '') : '';
        const dwell = t - st.lastSwitch, maxDwell = 80 + (1 - Math.min(1, music.energy * 2)) * 120;
        const want = !st.cur || (npKey !== st.np && dwell > 20) || dwell > maxDwell;
        if (want && !st.loading && !st.incoming) {
          const x = nextScene(packId, st.cur && st.cur.x.s.id);
          if (!x) return hint(env, base() || location.protocol === 'https:' ? 'No scenes yet: add them in Settings › Scenes' : 'No scenes yet');
          st.loading = true; st.np = npKey; st.lastSwitch = t;
          load(st, x).finally(() => { st.loading = false; });
        }
        ctx.fillStyle = '#000'; ctx.fillRect(0, 0, w, h);
        if (st.cur) cover(env, st.cur.v, 1, t, st.cur.seed);
        if (st.incoming && (st.incoming.v.readyState >= 2 || st.incoming.v.naturalWidth)) {  // cross-fade over ~3 s
          const inc = st.incoming; inc.seed = inc.seed ?? Math.random() * TAU; inc.a = Math.min(1, inc.a + dt / 3);
          cover(env, inc.v, inc.a * inc.a * (3 - 2 * inc.a), t, inc.seed);
          if (inc.a >= 1) {
            const wasVideo = st.cur && st.cur.v.pause;
            if (wasVideo) st.cur.v.pause();
            if (inc.v.play) st.spare = wasVideo ? st.cur.v : (inc.v === st.a ? st.b : st.a);  // the video not showing is the next one's
            st.cur = inc; st.incoming = null;
          }
        }
        // the music on the picture: warmth and lift with the level, a soft bloom on the beat
        if (music.beat) st.bloom = 1;
        st.bloom = Math.max(0, (st.bloom || 0) - dt * 2.5);
        const lift = Math.min(0.35, music.level * 0.35 + st.bloom * 0.12);
        if (lift > 0.01) {
          const g = ctx.createRadialGradient(w / 2, h * 0.6, 0, w / 2, h * 0.6, Math.max(w, h) * 0.7);
          g.addColorStop(0, `rgba(255,200,140,${lift})`); g.addColorStop(1, 'rgba(255,170,110,0)');
          ctx.globalCompositeOperation = 'soft-light'; ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
          if (st.bloom > 0.05) { ctx.globalCompositeOperation = 'lighter'; ctx.globalAlpha = st.bloom * 0.06; ctx.fillStyle = '#ffe8c8'; ctx.fillRect(0, 0, w, h); ctx.globalAlpha = 1; }
          ctx.globalCompositeOperation = 'source-over';
        }
        const vg = ctx.createRadialGradient(w / 2, h * 0.48, Math.min(w, h) * 0.32, w / 2, h / 2, Math.max(w, h) * 0.78);
        vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, 'rgba(0,0,0,.5)'); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
        const pat = ctx.createPattern(grain, 'repeat'); if (pat.setTransform) pat.setTransform(new DOMMatrix().translate(Math.random() * 160, Math.random() * 160));
        ctx.globalCompositeOperation = 'overlay'; ctx.globalAlpha = 0.05; ctx.fillStyle = pat; ctx.fillRect(0, 0, w, h); ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
        if (st.cur && st.cur.x.s.credit && t - st.lastSwitch < 8) {  // the credit, briefly, bottom right
          ctx.font = `${Math.round(Math.max(11, h * 0.016))}px system-ui,sans-serif`; ctx.textAlign = 'right';
          ctx.fillStyle = `rgba(255,255,255,${0.55 * Math.min(1, (8 - (t - st.lastSwitch)) / 2)})`;
          ctx.fillText([st.cur.x.s.title, st.cur.x.s.credit].filter(Boolean).join(' · '), w - h * 0.03, h - h * 0.03); ctx.textAlign = 'start';
        }
      } });
  }
  for (const [id, name] of PACKS) plugin(id, name);

  // ---------------------------------------------------------------- settings (Display settings › Scenes)
  const fmt = n => n > 1e9 ? (n / 1e9).toFixed(1) + ' GB' : Math.round(n / 1e6) + ' MB';
  async function renderSettings(el) {
    if (!el) return;
    const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
    const ml = mine(), mineSize = ml.reduce((a, m) => a + (m.size || 0), 0);
    el.innerHTML = `<div class="scMineBox"><h4 style="margin-top:4px">My scenes</h4>
      <div class="note" style="margin-top:0">Your own videos and photos, kept on this screen only. They play like any scene (Scenes: My own, or mixed in with all of them).</div>
      ${ml.map(m => `<div class="it"><span>${esc(m.title)}<small>${m.kind === 'image' ? 'Photo' : 'Video'} · ${fmt(m.size || 0)}</small></span><button data-mrm="${esc(m.id)}">Remove</button></div>`).join('')}
      <div class="it"><span>Add from this device<small>${ml.length ? ml.length + ' added, ' + fmt(mineSize) : 'Videos (MP4, WebM) or photos; short loops look best'}</small></span><button id="scMineAdd"${canStore() ? '' : ' disabled title="Needs the secure address"'}>Add…</button></div>
      <input type="file" id="scMineFile" accept="video/*,image/*" multiple hidden></div>
      <h4>Scene library</h4>
      <div class="it"><span>Library address<small>Where scene packs come from: ours, or your own made with the scenes tool and hosted anywhere (a NAS too)</small></span><input class="txt" id="scBase" placeholder="https://scapes.shantyman.app/" value="${esc(base())}"></div><div id="scList" class="note">Looking for scenes…</div>`;
    el.querySelectorAll('[data-mrm]').forEach(b => b.onclick = () => removeMine(b.dataset.mrm).then(() => renderSettings(el)));
    const fi = el.querySelector('#scMineFile');
    el.querySelector('#scMineAdd').onclick = () => fi.click();
    fi.onchange = () => { const files = [...fi.files]; if (!files.length) return;
      const b = el.querySelector('#scMineAdd'); b.disabled = true; b.textContent = 'Adding…';
      addMine(files, (n, t) => { b.textContent = `Adding ${n}/${t}…`; }).then(() => renderSettings(el), err => { b.disabled = false; b.textContent = 'Add…'; alertNote(b, err.message); }); };
    el.querySelector('#scBase').onchange = e => { store('base', e.target.value.trim() || null); loadIndex(true).then(() => renderSettings(el)); };
    await loadIndex();
    const list = el.querySelector('#scList'), d = downloaded();
    if (!index) { list.textContent = base() ? 'Couldn\u2019t reach the scene library.' : 'Set the library address to get scene packs.'; return; }
    let used = '';
    try { const e = navigator.storage && await navigator.storage.estimate(); if (e) used = `Using ${fmt(e.usage || 0)} of ${fmt(e.quota || 0)} on this screen.`; } catch (e) {}
    list.className = '';
    list.innerHTML = index.packs.map(p => {
      const n = p.scenes.length, size = p.scenes.reduce((a, s) => a + ((s.bytes || {})[String(Object.keys(s.videos || {}).map(Number).sort((a, b) => a - b).find(k => k >= need()) || '')] || 0), 0);
      const st = progress[p.id] != null ? `${Math.round(progress[p.id] * 100)}%` : d[p.id] ? 'On this screen' : (size ? '≈ ' + fmt(size) : `${n} scenes`);
      return `<div class="it"><span>${esc(p.name)}<small>${n} scene${n === 1 ? '' : 's'} · ${st}</small></span>${d[p.id] ? `<button data-rm="${esc(p.id)}">Remove</button>` : `<button data-dl="${esc(p.id)}"${canStore() ? '' : ' disabled title="Needs the secure address"'}>Download</button>`}</div>`;
    }).join('') + `<div class="note">${used} Downloaded scenes play without the internet; others stream when online.${canStore() ? '' : ' Downloads need this display opened on the radio’s secure address.'}</div>`;
    list.querySelectorAll('[data-dl]').forEach(b => b.onclick = () => { b.disabled = true; download(b.dataset.dl, () => { const s = b.parentElement.querySelector('small'); if (s && progress[b.dataset.dl] != null) s.textContent = `Downloading ${Math.round(progress[b.dataset.dl] * 100)}%`; }).then(() => renderSettings(el), err => { b.disabled = false; alertNote(b, err.message); }); });
    list.querySelectorAll('[data-rm]').forEach(b => b.onclick = () => remove(b.dataset.rm).then(() => renderSettings(el)));
  }
  function alertNote(b, msg) { const s = b.parentElement.querySelector('small'); if (s) s.textContent = msg; }

  window.ShantymanScapes = { loadIndex, download, remove, downloaded, renderSettings, base, setBase: b => store('base', b || null), addMine, removeMine, mine };
})();
