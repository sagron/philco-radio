// Full-screen visualizations for the now-playing display, Winamp style: effects are plug-ins.
//
//   ShantymanVis.register({ id: 'my-vis', name: 'My vis', author: 'me',
//     init(env) {},     // once when shown (env.ctx is a 2D canvas context; set up buffers here)
//     resize(env) {},   // the screen changed size (optional)
//     frame(env) {},    // every animation frame: draw it
//     destroy(env) {},  // when another effect takes over (optional)
//   });
//
// env: { canvas, ctx, w, h (CSS pixels; the context is already scaled), dpr, t (seconds), dt,
//        music: { present, active, level, bass, mid, treble, bands[8] (all 0..1, smoothed),
//                 raw[8] (unsmoothed), beat (true on the frame a beat lands), beats, energy },
//        np: { title, artist, album, art, source }, hue (slowly drifting 0..360), state (per effect) }
// The built-ins are in vis-plugins.js; anything in vis-custom.js (put it on the radio's file
// system) is loaded too, so you can add your own.
(function () {
  'use strict';
  const plugins = [];
  let hooks = { music: () => null, np: () => ({}), playing: () => true };
  const store = (k, v) => { try { if (v === undefined) return localStorage.getItem('shantymanVis.' + k); localStorage.setItem('shantymanVis.' + k, v); } catch (e) {} return null; };

  // ---------------------------------------------------------------- music: smoothing + beats
  const music = { present: false, active: false, level: 0, bass: 0, mid: 0, treble: 0, bands: new Array(8).fill(0),
                  raw: new Array(8).fill(0), beat: false, beats: 0, energy: 0 };
  let lastBeatCount = null, fakeT = 0;
  function updateMusic(dt) {
    const M = hooks.music();
    music.beat = false;
    let raw, level, bass, present, active;
    if (M && M.p) {
      raw = (M.f || []).map(v => v / 100); level = (M.l || 0) / 100; bass = (M.b || 0) / 100; present = true; active = !!M.a;
      if (lastBeatCount !== null && M.bt !== lastBeatCount && active) { music.beat = true; music.beats++; }
      lastBeatCount = M.bt;
    } else {
      // No music input: a slow, gentle made-up pulse so effects still move.
      fakeT += dt; const s = 0.5 + 0.5 * Math.sin(fakeT * 1.2);
      raw = Array.from({ length: 8 }, (_, i) => 0.15 + 0.1 * Math.sin(fakeT * (0.7 + i * 0.3) + i));
      level = 0.2 + 0.1 * s; bass = 0.2 * s; present = false; active = false;
    }
    const k = Math.min(1, dt * 12), kf = Math.min(1, dt * 4);  // attack faster than release
    for (let i = 0; i < 8; i++) {
      const v = raw[i] || 0; music.raw[i] = v;
      music.bands[i] += (v - music.bands[i]) * (v > music.bands[i] ? k : kf);
    }
    music.level += (level - music.level) * (level > music.level ? k : kf);
    music.bass += (bass - music.bass) * (bass > music.bass ? k : kf);
    music.mid = (music.bands[3] + music.bands[4]) / 2;
    music.treble = (music.bands[6] + music.bands[7]) / 2;
    music.energy += (music.level - music.energy) * Math.min(1, dt * 0.8);
    music.present = present; music.active = active;
  }

  // ---------------------------------------------------------------- overlay + UI
  let root, canvas, ctx, bar, info, label, running = false, mode = '', cur = null, env = null, raf = 0, lastT = 0, hue = 0;
  let cycleOn = store('cycle') !== '0', cycleSecs = +(store('cycleSecs') || 30), cycleAt = 0, saverMin = +(store('saver') || 0);
  let saverFx = store('saverFx') || 'random';            // 'random', 'last' or an effect id
  let moodFx = null;                                     // the playing mood's effect (setMoodFx)
  let off = new Set((store('off') || '').split(',').filter(Boolean));  // effects turned off in settings
  const active = () => { const a = plugins.filter(p => !off.has(p.id)); return a.length ? a : plugins; };
  let lastNpKey = '', barT = 0, infoT = 0, labelT = 0, idleSince = performance.now();

  function build() {
    const css = document.createElement('style');
    css.textContent = `
#pvis { position: fixed; inset: 0; z-index: 30; background: #000; display: none; cursor: none; }
#pvis.open { display: block; }
#pvis.ui { cursor: auto; }
#pvis canvas { position: absolute; inset: 0; width: 100%; height: 100%; display: block; }
#pvis .pv-label { position: absolute; top: 3vmin; left: 50%; transform: translateX(-50%); font: 2.4vmin -apple-system, "Segoe UI", Roboto, sans-serif;
  letter-spacing: .25em; text-transform: uppercase; color: #f2e6c9; opacity: 0; transition: opacity .6s; text-shadow: 0 0 2vmin #000; pointer-events: none; }
#pvis .pv-info { position: absolute; left: 5vmin; bottom: 5vmin; right: 5vmin; color: #f2e6c9; opacity: 0; transition: opacity 1s; pointer-events: none; text-shadow: 0 0 3vmin #000, 0 0 1vmin #000; }
#pvis .pv-info .a { font: 3vmin -apple-system, "Segoe UI", Roboto, sans-serif; opacity: .8; margin-top: .8vmin; }
#pvis .pv-info .t { font: 600 6vmin Georgia, serif; }
#pvis .pv-bar { position: absolute; left: 50%; bottom: 4vmin; transform: translateX(-50%); display: flex; gap: 1.2vmin; align-items: center; padding: 1.2vmin;
  background: #1a0f08e6; border: 1px solid #4a3322; border-radius: 99px; opacity: 0; pointer-events: none; transition: opacity .3s;
  font: 2.4vmin -apple-system, "Segoe UI", Roboto, sans-serif; color: #f2e6c9; white-space: nowrap; }
#pvis.ui .pv-bar { opacity: 1; pointer-events: auto; }
#pvis.ui .pv-info { opacity: 1; bottom: 15vmin; }
#pvis .pv-info { transition: opacity 1s, bottom .3s; }
#pvis .pv-bar button, #pvis .pv-bar select { appearance: none; border: 1px solid #4a3322; background: #2a1a10; color: inherit; border-radius: 99px; height: 7vmin; min-width: 7vmin;
  font: inherit; padding: 0 2vmin; cursor: pointer; }
#pvis .pv-bar button.on { background: #e8a33c; color: #241509; border-color: #e8a33c; }
#pvis .pv-bar .nm { min-width: 26vmin; text-align: center; }
#pvis .pv-clock { position: absolute; top: 4vmin; right: 5vmin; text-align: right; color: #f2e6c9; pointer-events: none; display: none;
  text-shadow: 0 0 3vmin #000, 0 0 1vmin #000; font: 2.6vmin -apple-system, "Segoe UI", Roboto, sans-serif; transition: transform 2s; }
#pvis .pv-clock .c { font: 300 7vmin -apple-system, "Segoe UI", Roboto, sans-serif; letter-spacing: .03em; font-variant-numeric: tabular-nums; }
#pvis .pv-clock .c small { font-size: .38em; letter-spacing: .08em; margin-left: .5em; opacity: .75; }
#pvis .pv-clock .w { font-size: 1.5em; margin-top: .4vmin; }
#pvis .pv-clock .p { opacity: .8; margin-top: .3vmin; }
#pvis.clock-demand.mode-demand .pv-clock, #pvis.clock-saver.mode-saver .pv-clock { display: block; }`;
    document.head.appendChild(css);
    root = document.createElement('div');
    root.id = 'pvis';
    root.innerHTML = `<canvas></canvas><div class="pv-label"></div>
<div class="pv-info"><div class="t"></div><div class="a"></div></div>
<div class="pv-clock"><div class="c"><span></span><small></small></div><div class="w"></div><div class="p"></div></div>
<div class="pv-bar"><button data-a="prev" title="Previous effect">‹</button><select class="nm" title="Effect"></select><button data-a="next" title="Next effect">›</button>
<button data-a="cycle" title="Change effect now and then">🔀</button><select data-a="saver" title="Screensaver"></select><button data-a="exit" title="Close">✕</button></div>`;
    document.body.appendChild(root);
    canvas = root.querySelector('canvas'); ctx = canvas.getContext('2d');
    bar = root.querySelector('.pv-bar'); info = root.querySelector('.pv-info'); label = root.querySelector('.pv-label');
    const sv = bar.querySelector('[data-a=saver]');
    sv.onchange = () => { saverMin = +sv.value; store('saver', saverMin); poke(); };
    const nm = bar.querySelector('.nm');
    nm.onchange = () => { show(plugins.findIndex(p => p.id === nm.value)); cycleAt = lastT + cycleSecs; poke(); };
    sv.innerHTML = [0, 1, 5, 10, 30, 60].map(v => `<option value="${v}">${v ? `Saver ${v} min` : 'Saver off'}</option>`).join('');
    sv.value = String(saverMin);
    bar.addEventListener('click', e => {
      e.stopPropagation();
      const a = e.target.dataset && e.target.dataset.a;
      if (a === 'prev') step(-1); else if (a === 'next') step(1);
      else if (a === 'cycle') { cycleOn = !cycleOn; store('cycle', cycleOn ? '1' : '0'); cycleAt = lastT + cycleSecs; }
      else if (a === 'exit') return stop();
      poke(); drawBar();
    });
    root.addEventListener('pointerdown', e => e.stopPropagation());
    root.addEventListener('click', e => {
      e.stopPropagation();
      if (mode === 'saver') return stop();  // a tap wakes the screen from the screensaver
      root.classList.toggle('ui'); if (root.classList.contains('ui')) poke();
    });
    // Swipe left/right for the next/previous effect.
    let x0 = null;
    root.addEventListener('touchstart', e => { x0 = e.touches[0].clientX; }, { passive: true });
    root.addEventListener('touchend', e => { if (x0 == null) return; const dx = e.changedTouches[0].clientX - x0; x0 = null; if (Math.abs(dx) > 60 && mode !== 'saver') step(dx < 0 ? 1 : -1); });
    addEventListener('keydown', e => {
      if (!running) return;
      if (e.key === 'Escape') stop(); else if (e.key === 'ArrowRight') step(1); else if (e.key === 'ArrowLeft') step(-1);
    });
    // Refit at once and again as a rotation settles (some browsers report the new size late).
    const refit = () => { if (!running) return; fit(); setTimeout(() => running && fit(), 150); setTimeout(() => running && fit(), 500); };
    addEventListener('resize', refit);
    addEventListener('orientationchange', refit);
    if (window.visualViewport) visualViewport.addEventListener('resize', refit);
  }
  function drawBar() {
    if (!bar) return;
    const nm = bar.querySelector('.nm');
    const act = active();
    if (nm.dataset.ids !== act.map(p => p.id).join()) { nm.innerHTML = act.map(p => `<option value="${p.id}">${p.name}</option>`).join(''); nm.dataset.ids = act.map(p => p.id).join(); }
    if (cur) nm.value = cur.id;
    const cb = bar.querySelector('[data-a=cycle]'); cb.classList.toggle('on', cycleOn); cb.title = `Change effect every ${cycleSecs} s`;
    bar.querySelector('[data-a=saver]').value = String(saverMin);
  }
  function poke() { barT = lastT + 5; }

  // ---------------------------------------------------------------- effects
  function fit() {
    const dpr = Math.min(2, window.devicePixelRatio || 1), w = innerWidth, h = innerHeight;
    canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (env) { env.w = w; env.h = h; env.dpr = dpr; if (cur && cur.resize) try { cur.resize(env); } catch (e) { console.warn(e); } }
  }
  function show(i) {
    if (!plugins.length) return;
    i = ((i % plugins.length) + plugins.length) % plugins.length;
    if (cur && cur.destroy) try { cur.destroy(env); } catch (e) { console.warn(e); }
    cur = plugins[i];
    store('last', cur.id);
    ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
    ctx.fillStyle = '#000'; ctx.fillRect(0, 0, canvas.width, canvas.height);
    env = { canvas, ctx, w: innerWidth, h: innerHeight, dpr: 1, t: 0, dt: 0, music, np: hooks.np() || {}, hue, state: {} };
    fit();
    try { cur.init && cur.init(env); } catch (e) { console.warn('vis init', cur.id, e); }
    label.textContent = cur.name; label.style.opacity = 1; labelT = lastT + 2.5;
    drawBar();
  }
  function step(d) {
    const a = active(), i = a.indexOf(cur);
    show(plugins.indexOf(a[((i < 0 ? 0 : i + d) % a.length + a.length) % a.length]));
    cycleAt = lastT + cycleSecs;
  }

  function loop(ts) {
    if (!running) return;
    raf = requestAnimationFrame(loop);
    const t = ts / 1000, dt = Math.min(0.1, lastT ? t - lastT : 0.016);
    lastT = t;
    updateMusic(dt);
    hue = (hue + dt * (6 + music.level * 30)) % 360;
    if (cycleOn && !moodFx && active().length > 1 && t > cycleAt) step(1);  // a mood's own effect stays put
    if (!cur) return;
    env.t += dt; env.dt = dt; env.hue = hue; env.np = hooks.np() || {};
    ctx.save();
    try { cur.frame(env); } catch (e) { console.warn('vis frame', cur.id, e); step(1); }
    ctx.restore();
    // Track info fades in for a few seconds when the song changes.
    const np = env.np, key = (np.title || '') + '|' + (np.artist || '');
    if (key !== lastNpKey) {
      lastNpKey = key;
      info.querySelector('.t').textContent = np.title || ''; info.querySelector('.a').textContent = [np.artist, np.album].filter(Boolean).join(' · ');
      if (np.title) { info.style.opacity = 1; infoT = t + 7; }
    }
    if (infoT && t > infoT) { info.style.opacity = ''; infoT = 0; }
    if (labelT && t > labelT) { label.style.opacity = 0; labelT = 0; }
    if (barT && t > barT) { root.classList.remove('ui'); barT = 0; }
  }

  function start(how) {
    if (!plugins.length) return;
    if (!root) build();
    mode = how === 'saver' ? 'saver' : 'demand';
    if (running) return;
    running = true;
    root.classList.add('open');
    root.classList.toggle('ui', mode === 'demand'); lastT = 0;
    root.classList.toggle('mode-demand', mode === 'demand'); root.classList.toggle('mode-saver', mode === 'saver');
    const last = plugins.findIndex(p => p.id === (store('last') || ''));
    const want = new URLSearchParams(location.search).get('fx');
    const wi = want ? plugins.findIndex(p => p.id === want) : -1;
    const act = active(), rand = () => plugins.indexOf(act[Math.floor(Math.random() * act.length)]);
    let first = last >= 0 && !off.has(plugins[last].id) ? last : plugins.indexOf(act[0]);
    if (mode === 'saver') first = saverFx === 'random' ? rand() : saverFx === 'last' ? first : Math.max(0, plugins.findIndex(p => p.id === saverFx));
    const mi = moodFx ? plugins.findIndex(p => p.id === moodFx) : -1;
    if (mi >= 0) first = mi;  // the mood's effect (Christmas tree, fireworks…)
    if (wi >= 0) first = wi;
    raf = requestAnimationFrame(ts => { lastT = ts / 1000; cycleAt = lastT + cycleSecs; show(first); if (mode === 'demand') poke(); loop(ts); });
    if (mode === 'demand' && root.requestFullscreen && !document.fullscreenElement) root.requestFullscreen().catch(() => {});
  }
  function stop() {
    if (!running) return;
    running = false; cancelAnimationFrame(raf);
    if (cur && cur.destroy) try { cur.destroy(env); } catch (e) {}
    cur = null;
    root.classList.remove('open', 'ui');
    if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
    idleSince = performance.now();
  }

  // Screensaver: after saverMin minutes without a touch while music plays.
  ['pointerdown', 'keydown', 'wheel'].forEach(ev => addEventListener(ev, () => { idleSince = performance.now(); }, true));
  setInterval(() => {
    if (running || !saverMin) return;
    if (!hooks.playing()) { idleSince = performance.now(); return; }  // only while something plays
    if (performance.now() - idleSince > saverMin * 60000) start('saver');
  }, 5000);

  window.ShantymanVis = {
    register(p) {
      if (!p || !p.id || typeof p.frame !== 'function') return console.warn('ShantymanVis: a plug-in needs an id and frame()');
      const i = plugins.findIndex(x => x.id === p.id);
      p.name = p.name || p.id;
      if (i >= 0) plugins[i] = p; else plugins.push(p);
      drawBar();
    },
    list: () => plugins.map(p => ({ id: p.id, name: p.name, author: p.author || '' })),
    plugin: id => plugins.find(p => p.id === id) || null,  // for add-ons that extend an effect (vis-plugins.js surprises)
    attach(h) { hooks = { ...hooks, ...h }; },
    start, stop, isOn: () => running,
    // Local time, weather and place in a corner, on three lines:
    // setClock({time: '3:42 PM', tz: 'CST', weather: '☀ 65°', place: 'Oklahoma City, OK'}, {demand, saver}).
    // The page calls it every few seconds; it drifts a little so nothing burns in on the screensaver.
    setClock(o, show) {
      if (!root) build();
      o = o || {};
      root.classList.toggle('clock-demand', !show || show.demand !== false);
      root.classList.toggle('clock-saver', !show || show.saver !== false);
      const c = root.querySelector('.pv-clock');
      c.querySelector('.c span').textContent = o.time || '';
      c.querySelector('.c small').textContent = o.tz || '';
      c.querySelector('.w').textContent = o.weather || '';
      c.querySelector('.p').textContent = o.place || '';
      const m = new Date().getMinutes();
      c.style.transform = `translate(${Math.round(Math.sin(m * 0.7) * 12)}px, ${Math.round(Math.cos(m * 1.1) * 10)}px)`;
    },
    // A mood picks an effect (holidays: Christmas tree, fireworks…): shown now if one is on screen,
    // and what the screensaver and full screen start with, without cycling away, until the mood ends.
    setMoodFx(id) {
      const i = id ? plugins.findIndex(p => p.id === id) : -1;
      moodFx = i >= 0 ? plugins[i].id : null;
      if (running && i >= 0 && cur !== plugins[i]) show(i);
    },
    moodFx: () => moodFx,
    idleMs: () => performance.now() - idleSince,
    setSaver(min) { saverMin = +min || 0; store('saver', saverMin); drawBar(); },
    saverMinutes: () => saverMin,
    // Settings (kept in this browser): { saver, saverFx, cycle, cycleSecs, off: [ids] }
    getSettings: () => ({ saver: saverMin, saverFx, cycle: cycleOn, cycleSecs, off: [...off] }),
    setSettings(o) {
      if ('saver' in o) { saverMin = +o.saver || 0; store('saver', saverMin); }
      if ('saverFx' in o) { saverFx = o.saverFx || 'random'; store('saverFx', saverFx); }
      if ('cycle' in o) { cycleOn = !!o.cycle; store('cycle', cycleOn ? '1' : '0'); }
      if ('cycleSecs' in o) { cycleSecs = Math.max(5, +o.cycleSecs || 30); store('cycleSecs', cycleSecs); }
      if ('off' in o) { off = new Set(o.off); store('off', [...off].join(',')); }
      drawBar();
    },
  };
})();
