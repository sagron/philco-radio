// The homepage jukebox: plays Shantyman's own visualizers (vis-plugins.js, the same code the
// display runs) on the jukebox screen, with a made-up beat per mood, and pulses the backlight.
(function () {
  'use strict';
  const reg = [];
  window.SHANTYMAN_PLATES = [];  // no photo plates here
  window.ShantymanVis = { register: p => reg.push(p), plugin: id => reg.find(p => p.id === id) };

  const MOODS = {
    dinner:   { bpm: 84,  level: 0.45, hue: 30,  fx: () => 'fireplace' },
    party:    { bpm: 124, level: 0.85, hue: null, fx: () => 'tunnel' },
    bedtime:  { bpm: 64,  level: 0.3,  hue: 232, fx: () => 'ripples' },
    holidays: { bpm: 100, level: 0.6,  hue: 0,   fx: holiday },
  };
  // The holiday in season (as the radio picks it); Christmas and Hanukkah take turns when both are on.
  function holiday(t) {
    const d = new Date(), md = (d.getMonth() + 1) * 100 + d.getDate();
    if (md >= 1227 || md <= 102) return 'fireworks';
    if (md >= 207 && md <= 215) return 'hearts';
    if (md >= 310 && md <= 318) return 'shamrocks';
    if (md >= 628 && md <= 705) return 'fireworks-usa';
    if (md >= 1001 && md <= 1101) return 'pumpkins';
    if (md >= 1115 && md <= 1124) return 'leaves';
    return Math.floor(t / 20) % 2 && md >= 1201 && md <= 1226 ? 'menorah' : 'xmas-tree';
  }

  let canvas, ctx, env, cur = null, curId = '', mood = 'dinner', last = 0, raf = 0, visible = true;
  const still = matchMedia('(prefers-reduced-motion: reduce)');
  const music = { present: true, active: true, level: 0, bass: 0, mid: 0, treble: 0, bands: new Array(8).fill(0), raw: new Array(8).fill(0), beat: false, beats: 0, energy: 0.3 };
  let beatAt = 0, n = 0;
  function fakeMusic(t, dt) {  // a kick on every beat, hats on the off-beats, a wandering melody in the middle
    const m = MOODS[mood], spb = 60 / m.bpm, ph = (t % spb) / spb;
    music.beat = false;
    if (t - beatAt >= spb) { beatAt = t - (t % spb); music.beat = true; music.beats++; }
    const kick = Math.exp(-ph * 6), hat = Math.exp(-(((ph + 0.5) % 1)) * 9), L = m.level;
    for (let i = 0; i < 8; i++) {
      const mel = 0.5 + 0.5 * Math.sin(t * (0.9 + i * 0.37) + i * 1.7) * Math.sin(t * 0.23 + i);
      const v = L * (i < 2 ? 0.35 + kick * 0.65 : i > 5 ? 0.2 + hat * 0.6 : 0.25 + mel * 0.55);
      music.raw[i] = v;
      music.bands[i] += (v - music.bands[i]) * Math.min(1, dt * (v > music.bands[i] ? 14 : 5));
    }
    music.bass = (music.bands[0] + music.bands[1]) / 2; music.mid = (music.bands[3] + music.bands[4]) / 2; music.treble = (music.bands[6] + music.bands[7]) / 2;
    music.level = music.bands.reduce((a, b) => a + b, 0) / 8; music.energy += (music.level - music.energy) * Math.min(1, dt * 0.8);
    return kick;
  }
  function fit() {
    const r = canvas.getBoundingClientRect(), dpr = Math.min(2, devicePixelRatio || 1);
    canvas.width = Math.max(1, Math.round(r.width * dpr)); canvas.height = Math.max(1, Math.round(r.height * dpr));
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (env) { env.w = r.width; env.h = r.height; env.dpr = dpr; if (cur && cur.resize) cur.resize(env); }
  }
  function use(id) {
    const p = reg.find(x => x.id === id); if (!p || id === curId) return;
    if (cur && cur.destroy) try { cur.destroy(env); } catch (e) {}
    cur = p; curId = id;
    const r = canvas.getBoundingClientRect();
    env = { canvas, ctx, w: r.width, h: r.height, dpr: Math.min(2, devicePixelRatio || 1), t: env ? env.t : 0, dt: 0, music, hue: 30,
            np: { title: 'Harbour Lights', artist: 'The Night Watch' }, state: {} };
    ctx.setTransform(env.dpr, 0, 0, env.dpr, 0, 0);
    try { p.init && p.init(env); } catch (e) { console.warn(e); }
  }
  function frame(now) {
    raf = 0;
    const dt = Math.min(0.05, last ? (now - last) / 1000 : 0.016); last = now;
    env.t += dt; env.dt = dt;
    const H = MOODS[mood].hue; env.hue = H == null ? (env.hue + dt * 40) % 360 : H;  // the effects' colour follows the mood
    const kick = fakeMusic(env.t, dt);
    use(MOODS[mood].fx(env.t));
    ctx.save(); try { cur.frame(env); } catch (e) { console.warn(e); } ctx.restore();
    ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
    document.documentElement.style.setProperty('--pulse', (0.55 + kick * 0.45 * MOODS[mood].level).toFixed(3));
    if (!still.matches && visible) raf = requestAnimationFrame(frame);
  }
  function go() { if (!raf) { last = 0; raf = requestAnimationFrame(frame); } }

  addEventListener('DOMContentLoaded', () => {
    canvas = document.getElementById('jukescreen'); if (!canvas || !reg.length) return;
    ctx = canvas.getContext('2d');
    use(MOODS[mood].fx(0)); fit();
    for (const r of document.querySelectorAll('input[name=mood]')) r.addEventListener('change', () => { mood = r.id.slice(2); if (still.matches) { for (let i = 0; i < 40; i++) frame(performance.now() + i * 16); } });
    new ResizeObserver(fit).observe(canvas);
    new IntersectionObserver(es => { visible = es[0].isIntersecting; if (visible) go(); }).observe(canvas);
    if (still.matches) { for (let i = 0; i < 60; i++) frame(performance.now() + i * 16); } else go();
  });
})();
