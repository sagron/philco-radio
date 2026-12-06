// Built-in full-screen visualizations. Each is a plug-in registered with ShantymanVis (see vis.js for
// the API); copy one into vis-custom.js as a starting point for your own.
(function () {
  'use strict';
  const V = window.ShantymanVis;
  if (!V) return;
  const TAU = Math.PI * 2;
  const lerp = (a, b, k) => a + (b - a) * k;
  // 8 bands -> n smooth values (cosine interpolation), optionally mirrored.
  function spread(bands, n) {
    const out = new Array(n);
    for (let i = 0; i < n; i++) {
      const x = (i / (n - 1)) * 7, i0 = Math.floor(x), i1 = Math.min(7, i0 + 1), f = (1 - Math.cos((x - i0) * Math.PI)) / 2;
      out[i] = lerp(bands[i0], bands[i1], f);
    }
    return out;
  }
  const fade = (env, a, color = '0,0,0') => { env.ctx.fillStyle = `rgba(${color},${a})`; env.ctx.fillRect(0, 0, env.w, env.h); };
  // A copy of the canvas for feedback effects.
  function snapshot(env) {
    const s = env.state;
    if (!s.snap || s.snap.width !== env.canvas.width || s.snap.height !== env.canvas.height) {
      s.snap = document.createElement('canvas'); s.snap.width = env.canvas.width; s.snap.height = env.canvas.height; s.sctx = s.snap.getContext('2d');
    }
    s.sctx.clearRect(0, 0, s.snap.width, s.snap.height);
    s.sctx.drawImage(env.canvas, 0, 0);
    return s.snap;
  }

  // ---------------------------------------------------------------- Spectrum
  V.register({ id: 'spectrum', name: 'Spectrum', author: 'Shantyman',
    init(env) { env.state.peaks = new Array(64).fill(0); },
    frame(env) {
      const { ctx, w, h, music } = env, n = 64, v = spread(music.bands, n / 2), s = env.state;
      fade(env, 0.35);
      const bw = w / n, base = h * 0.62;
      const g = ctx.createLinearGradient(0, base - h * 0.55, 0, base);
      g.addColorStop(0, '#fff3c4'); g.addColorStop(0.4, '#ffcf7a'); g.addColorStop(1, '#b8571c');
      for (let i = 0; i < n; i++) {
        const k = i < n / 2 ? n / 2 - 1 - i : i - n / 2, val = Math.min(1, v[k] * (0.6 + music.level * 0.6)), bh = val * h * 0.55;
        s.peaks[i] = Math.max(bh, s.peaks[i] - h * 0.4 * env.dt);
        const x = i * bw + bw * 0.12, ww = bw * 0.76;
        ctx.fillStyle = g; ctx.fillRect(x, base - bh, ww, bh);
        ctx.fillStyle = 'rgba(255,207,122,.18)'; ctx.fillRect(x, base + 4, ww, bh * 0.45);  // reflection
        ctx.fillStyle = '#fff3c4'; ctx.fillRect(x, base - s.peaks[i] - 5, ww, 3);
      }
      if (music.beat) { ctx.fillStyle = 'rgba(255,207,122,.06)'; ctx.fillRect(0, 0, w, h); }
    } });

  // ---------------------------------------------------------------- Milkdrop-style feedback
  V.register({ id: 'drop', name: 'Liquid Drop', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music, t, hue } = env, s = env.state;
      const snap = snapshot(env);
      ctx.save();
      ctx.globalAlpha = 0.94;
      ctx.translate(w / 2, h / 2);
      ctx.rotate(0.004 + music.bass * 0.02 * Math.sin(t * 0.3));
      const z = 1.012 + music.level * 0.03;
      ctx.scale(z, z);
      ctx.drawImage(snap, -w / 2, -h / 2, w, h);
      ctx.restore();
      fade(env, 0.03);
      // A wobbling ring drawn from the spectrum.
      const r0 = Math.min(w, h) * (0.12 + music.bass * 0.12), pts = 120, v = spread(music.bands, 16);
      ctx.beginPath();
      for (let i = 0; i <= pts; i++) {
        const a = (i / pts) * TAU, k = v[Math.floor(((i % pts) / pts) * 16)], r = r0 * (1 + k * 0.9 * Math.sin(a * 3 + t * 2));
        const x = w / 2 + Math.cos(a + t * 0.4) * r, y = h / 2 + Math.sin(a + t * 0.4) * r;
        i ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
      }
      ctx.strokeStyle = `hsl(${hue},90%,${55 + music.level * 25}%)`; ctx.lineWidth = 2 + music.level * 4;
      ctx.shadowColor = ctx.strokeStyle; ctx.shadowBlur = 20; ctx.stroke(); ctx.shadowBlur = 0;
      if (music.beat) {
        s.flash = 1;
      }
      if (s.flash > 0) {
        ctx.fillStyle = `hsla(${(hue + 180) % 360},90%,60%,${s.flash * 0.5})`;
        ctx.beginPath(); ctx.arc(w / 2, h / 2, r0 * 0.4 * (2 - s.flash), 0, TAU); ctx.fill();
        s.flash -= env.dt * 3;
      }
    } });

  // ---------------------------------------------------------------- Starfield
  V.register({ id: 'stars', name: 'Warp Drive', author: 'Shantyman',
    init(env) { env.state.stars = Array.from({ length: 500 }, () => ({ x: (Math.random() - 0.5) * 2, y: (Math.random() - 0.5) * 2, z: Math.random() })); },
    frame(env) {
      const { ctx, w, h, music, hue } = env, s = env.state;
      fade(env, 0.4);
      const speed = 0.15 + music.level * 1.6 + (music.beat ? 1.5 : 0);
      const cx = w / 2, cy = h / 2, f = Math.max(w, h) * 0.6;
      for (const st of s.stars) {
        const pz = st.z;
        st.z -= speed * env.dt * 0.5;
        if (st.z <= 0.01) { st.x = (Math.random() - 0.5) * 2; st.y = (Math.random() - 0.5) * 2; st.z = 1; continue; }
        const x = cx + (st.x / st.z) * f, y = cy + (st.y / st.z) * f, px = cx + (st.x / pz) * f, py = cy + (st.y / pz) * f;
        const b = 1 - st.z;
        ctx.strokeStyle = `hsla(${(hue + st.x * 60) % 360},70%,${60 + b * 35}%,${b})`;
        ctx.lineWidth = b * 3; ctx.beginPath(); ctx.moveTo(px, py); ctx.lineTo(x, y); ctx.stroke();
      }
    } });

  // ---------------------------------------------------------------- Fireworks
  V.register({ id: 'fireworks', name: 'Fireworks', author: 'Shantyman',
    init(env) { env.state.p = []; env.state.next = 0; },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state;
      fade(env, 0.18);
      if (music.beat || t > s.next) {
        s.next = t + 1.2 + Math.random();
        const x = w * (0.15 + Math.random() * 0.7), y = h * (0.15 + Math.random() * 0.45), hue = Math.random() * 360, n = 60 + music.level * 120;
        for (let i = 0; i < n; i++) {
          const a = Math.random() * TAU, sp = (0.3 + Math.random()) * Math.min(w, h) * (0.25 + music.bass * 0.4);
          s.p.push({ x, y, vx: Math.cos(a) * sp, vy: Math.sin(a) * sp, life: 1, hue: hue + Math.random() * 30 });
        }
      }
      ctx.globalCompositeOperation = 'lighter';
      for (const p of s.p) {
        p.vy += h * 0.25 * env.dt * (p.slow ? 0.06 : 1); p.vx *= 0.985; p.vy *= 0.985;  // the year hangs in the air
        p.x += p.vx * env.dt; p.y += p.vy * env.dt; p.life -= env.dt * (p.slow ? 0.45 : 0.6);
        ctx.fillStyle = `hsla(${p.hue},90%,65%,${Math.max(0, p.life)})`;
        ctx.fillRect(p.x, p.y, 2.5, 2.5);
      }
      ctx.globalCompositeOperation = 'source-over';
      s.p = s.p.filter(p => p.life > 0);
    } });

  // ---------------------------------------------------------------- Sunburst (radial spectrum)
  V.register({ id: 'sunburst', name: 'Sunburst', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music, t, hue } = env, n = 96, v = spread(music.bands, n / 2);
      fade(env, 0.25);
      const cx = w / 2, cy = h / 2, r0 = Math.min(w, h) * (0.14 + music.bass * 0.05);
      ctx.save(); ctx.translate(cx, cy); ctx.rotate(t * 0.15);
      for (let i = 0; i < n; i++) {
        const k = i < n / 2 ? i : n - 1 - i, len = v[k] * Math.min(w, h) * 0.38, a = (i / n) * TAU;
        ctx.strokeStyle = `hsl(${(hue + i * 3) % 360},85%,${50 + v[k] * 30}%)`;
        ctx.lineWidth = (TAU * r0) / n * 0.7;
        ctx.beginPath(); ctx.moveTo(Math.cos(a) * r0, Math.sin(a) * r0); ctx.lineTo(Math.cos(a) * (r0 + len), Math.sin(a) * (r0 + len)); ctx.stroke();
      }
      ctx.restore();
      const g = ctx.createRadialGradient(cx, cy, 0, cx, cy, r0);
      g.addColorStop(0, `hsla(${hue},90%,75%,${0.5 + music.level * 0.5})`); g.addColorStop(1, 'rgba(0,0,0,0)');
      ctx.fillStyle = g; ctx.beginPath(); ctx.arc(cx, cy, r0, 0, TAU); ctx.fill();
    } });

  // ---------------------------------------------------------------- Plasma
  V.register({ id: 'plasma', name: 'Plasma', author: 'Shantyman',
    init(env) { const c = document.createElement('canvas'); c.width = 96; c.height = 54; env.state.c = c; env.state.cx = c.getContext('2d'); env.state.img = env.state.cx.createImageData(96, 54); env.state.p = 0; },
    frame(env) {
      const { ctx, w, h, music } = env, s = env.state, W = 96, H = 54, d = s.img.data;
      s.p += env.dt * (0.6 + music.level * 2.5);
      const p = s.p, hueShift = env.hue / 360 * TAU + music.bass * 2;
      for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
        const v = Math.sin(x * 0.11 + p) + Math.sin((y * 0.13 - p) * 1.3) + Math.sin((x + y) * 0.07 + p * 0.7) + Math.sin(Math.hypot(x - W / 2, y - H / 2) * 0.17 - p * 1.6);
        const a = v * 0.8 + hueShift, i = (y * W + x) * 4;
        d[i] = 128 + 127 * Math.sin(a); d[i + 1] = 128 + 127 * Math.sin(a + 2.1); d[i + 2] = 128 + 127 * Math.sin(a + 4.2); d[i + 3] = 255;
      }
      s.cx.putImageData(s.img, 0, 0);
      ctx.imageSmoothingEnabled = true; ctx.drawImage(s.c, 0, 0, w, h);
      if (music.beat) fade(env, 0.15, '255,255,255');
    } });

  // ---------------------------------------------------------------- Twin VU meters
  V.register({ id: 'vu', name: 'Studio VU', author: 'Shantyman',
    init(env) { env.state.l = 0; env.state.r = 0; },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state;
      ctx.fillStyle = '#120a05'; ctx.fillRect(0, 0, w, h);
      const lv = Math.min(1, music.level * 1.1 + music.bands[1] * 0.2), rv = Math.min(1, music.level * 1.1 + music.bands[5] * 0.2 + 0.02 * Math.sin(t * 9));
      s.l += (lv - s.l) * Math.min(1, env.dt * 8); s.r += (rv - s.r) * Math.min(1, env.dt * 8);
      const mw = Math.min(w * 0.44, h * 0.8 * 1.5), mh = mw / 1.5;
      [[w / 2 - mw - w * 0.02, s.l, 'LEFT'], [w / 2 + w * 0.02, s.r, 'RIGHT']].forEach(([x, val, nm]) => {
        const y = (h - mh) / 2;
        ctx.fillStyle = '#e9d9ad'; ctx.strokeStyle = '#3b2617'; ctx.lineWidth = mw * 0.03;
        ctx.beginPath(); ctx.roundRect ? ctx.roundRect(x, y, mw, mh, mw * 0.04) : ctx.rect(x, y, mw, mh); ctx.fill(); ctx.stroke();
        const g = ctx.createRadialGradient(x + mw / 2, y + mh * 0.9, 0, x + mw / 2, y + mh * 0.9, mw * 0.7);
        g.addColorStop(0, 'rgba(255,190,90,.35)'); g.addColorStop(1, 'rgba(255,190,90,0)'); ctx.fillStyle = g; ctx.fillRect(x, y, mw, mh);
        const cx = x + mw / 2, cy = y + mh * 0.95, R = mh * 0.75, a0 = -Math.PI * 0.78, a1 = -Math.PI * 0.22;
        for (let i = 0; i <= 10; i++) {
          const a = lerp(a0, a1, i / 10);
          ctx.strokeStyle = i >= 8 ? '#b3261e' : '#2a1a10'; ctx.lineWidth = i % 5 ? 1.5 : 3;
          ctx.beginPath(); ctx.moveTo(cx + Math.cos(a) * R * 0.88, cy + Math.sin(a) * R * 0.88); ctx.lineTo(cx + Math.cos(a) * R, cy + Math.sin(a) * R); ctx.stroke();
        }
        ctx.strokeStyle = '#b3261e'; ctx.lineWidth = 4; ctx.beginPath(); ctx.arc(cx, cy, R, lerp(a0, a1, 0.8), a1); ctx.stroke();
        ctx.fillStyle = '#2a1a10'; ctx.font = `${mh * 0.09}px Georgia`; ctx.textAlign = 'center';
        ctx.fillText('VU', cx, y + mh * 0.55); ctx.font = `${mh * 0.06}px sans-serif`; ctx.fillText(nm, cx, y + mh * 0.68);
        const a = lerp(a0, a1, val);
        ctx.strokeStyle = '#1a0f08'; ctx.lineWidth = 2.5; ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(cx + Math.cos(a) * R * 1.02, cy + Math.sin(a) * R * 1.02); ctx.stroke();
        ctx.fillStyle = '#1a0f08'; ctx.beginPath(); ctx.arc(cx, cy, mh * 0.05, 0, TAU); ctx.fill();
      });
    } });

  // ---------------------------------------------------------------- Magic eye tuning tube
  V.register({ id: 'eye', name: 'Magic Eye', author: 'Shantyman',
    init(env) { env.state.v = 0; },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state;
      ctx.fillStyle = '#050403'; ctx.fillRect(0, 0, w, h);
      s.v += (Math.min(1, music.level * 1.2 + music.bass * 0.3) - s.v) * Math.min(1, env.dt * 10);
      const cx = w / 2, cy = h / 2, R = Math.min(w, h) * 0.36;
      // glass + glow
      const glow = ctx.createRadialGradient(cx, cy, R * 0.2, cx, cy, R * 1.5);
      glow.addColorStop(0, 'rgba(80,255,140,.18)'); glow.addColorStop(1, 'rgba(0,0,0,0)'); ctx.fillStyle = glow; ctx.fillRect(0, 0, w, h);
      const shadow = (1 - s.v) * Math.PI * 0.45 + 0.04;  // the dark wedge closes as the signal grows
      const flick = 0.92 + 0.08 * Math.sin(t * 50);
      const g = ctx.createRadialGradient(cx, cy, R * 0.15, cx, cy, R);
      g.addColorStop(0, `rgba(170,255,190,${flick})`); g.addColorStop(0.5, `rgba(60,230,120,${0.9 * flick})`); g.addColorStop(1, 'rgba(10,90,40,.9)');
      ctx.fillStyle = g;
      ctx.beginPath(); ctx.moveTo(cx, cy); ctx.arc(cx, cy, R, -Math.PI / 2 + shadow, -Math.PI / 2 - shadow + TAU); ctx.closePath(); ctx.fill();
      ctx.fillStyle = '#0b1a10'; ctx.beginPath(); ctx.arc(cx, cy, R * 0.18, 0, TAU); ctx.fill();  // the cap
      ctx.strokeStyle = 'rgba(160,200,170,.25)'; ctx.lineWidth = R * 0.04; ctx.beginPath(); ctx.arc(cx, cy, R * 1.04, 0, TAU); ctx.stroke();
      ctx.fillStyle = 'rgba(255,255,255,.06)'; ctx.beginPath(); ctx.ellipse(cx - R * 0.3, cy - R * 0.45, R * 0.35, R * 0.15, -0.5, 0, TAU); ctx.fill();
    } });

  // ---------------------------------------------------------------- Ripples
  V.register({ id: 'ripples', name: 'Ripples', author: 'Shantyman',
    init(env) { env.state.r = []; env.state.next = 0; },
    frame(env) {
      const { ctx, w, h, music, t, hue } = env, s = env.state;
      fade(env, 0.12, '8,5,3');
      if (music.beat || t > s.next) {
        s.next = t + 0.9;
        s.r.push({ x: w * (0.2 + Math.random() * 0.6), y: h * (0.2 + Math.random() * 0.6), r: 0, a: 0.6 + music.level * 0.4, hue: hue + Math.random() * 40 });
      }
      for (const q of s.r) {
        q.r += Math.min(w, h) * (0.18 + music.level * 0.3) * env.dt; q.a -= env.dt * 0.35;
        for (let k = 0; k < 3; k++) {
          ctx.strokeStyle = `hsla(${q.hue},80%,65%,${Math.max(0, q.a - k * 0.15)})`; ctx.lineWidth = 2;
          ctx.beginPath(); ctx.arc(q.x, q.y, Math.max(0, q.r - k * 18), 0, TAU); ctx.stroke();
        }
      }
      s.r = s.r.filter(q => q.a > 0);
    } });

  // ---------------------------------------------------------------- Album art pulse
  V.register({ id: 'artpulse', name: 'Cover Glow', author: 'Shantyman',
    init(env) { env.state.img = new Image(); env.state.src = ''; env.state.ok = false; },
    frame(env) {
      const { ctx, w, h, music, np, hue, t } = env, s = env.state;
      if ((np.art || '') !== s.src) { s.src = np.art || ''; s.ok = false; if (s.src) { s.img = new Image(); s.img.crossOrigin = 'anonymous'; s.img.onload = () => { s.ok = true; }; s.img.src = s.src; } }
      const size = Math.min(w, h) * (0.5 + music.bass * 0.08);
      if (s.ok) {
        ctx.save(); ctx.filter = 'blur(40px) brightness(.5) saturate(1.4)'; ctx.drawImage(s.img, -w * 0.1, -h * 0.1, w * 1.2, h * 1.2); ctx.restore();
        ctx.save(); ctx.shadowColor = `hsla(${hue},90%,60%,.8)`; ctx.shadowBlur = 40 + music.level * 80;
        ctx.drawImage(s.img, (w - size) / 2, (h - size) / 2 - h * 0.05, size, size); ctx.restore();
      } else {
        const g = ctx.createLinearGradient(0, 0, w, h);
        g.addColorStop(0, `hsl(${hue},55%,${12 + music.level * 10}%)`); g.addColorStop(1, `hsl(${(hue + 60) % 360},55%,8%)`);
        ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
        ctx.save(); ctx.translate(w / 2, h / 2 - h * 0.05); ctx.rotate(t * (0.5 + music.level));  // a spinning record
        ctx.fillStyle = '#111'; ctx.beginPath(); ctx.arc(0, 0, size / 2, 0, TAU); ctx.fill();
        ctx.strokeStyle = 'rgba(255,255,255,.06)'; for (let r = size * 0.2; r < size / 2; r += 6) { ctx.beginPath(); ctx.arc(0, 0, r, 0, TAU); ctx.stroke(); }
        ctx.fillStyle = `hsl(${hue},70%,50%)`; ctx.beginPath(); ctx.arc(0, 0, size * 0.16, 0, TAU); ctx.fill();
        ctx.fillStyle = 'rgba(255,255,255,.25)'; ctx.fillRect(size * 0.05, -2, size * 0.08, 4);
        ctx.restore();
      }
    } });

  // ---------------------------------------------------------------- Lava lamp (metaballs)
  V.register({ id: 'lava', name: 'Lava Lamp', author: 'Shantyman',
    init(env) {
      const c = document.createElement('canvas'); c.width = 80; c.height = 60;
      env.state.c = c; env.state.cx = c.getContext('2d'); env.state.img = env.state.cx.createImageData(80, 60);
      env.state.b = Array.from({ length: 6 }, (_, i) => ({ x: 10 + i * 12, y: 30, vy: (Math.random() - 0.5) * 8, r: 5 + Math.random() * 4 }));
    },
    frame(env) {
      const { ctx, w, h, music, hue } = env, s = env.state, W = 80, H = 60, d = s.img.data;
      for (const b of s.b) {
        b.y += b.vy * env.dt * (1 + music.level * 3); if (b.y < 8 || b.y > H - 8) b.vy *= -1;
        b.x += Math.sin(env.t * 0.3 + b.r) * env.dt * 3;
      }
      const pulse = 1 + music.bass * 0.5;
      const [r1, g1, b1] = hsl(hue / 360, 0.9, 0.55), [r2, g2, b2] = hsl(((hue + 40) % 360) / 360, 0.8, 0.07);
      for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
        let f = 0;
        for (const b of s.b) { const dx = x - b.x, dy = y - b.y; f += (b.r * b.r * pulse) / (dx * dx + dy * dy + 1); }
        const i = (y * W + x) * 4, k = Math.min(1, Math.max(0, (f - 0.9) * 2));
        d[i] = lerp(r2, r1, k); d[i + 1] = lerp(g2, g1, k); d[i + 2] = lerp(b2, b1, k); d[i + 3] = 255;
      }
      s.cx.putImageData(s.img, 0, 0); ctx.imageSmoothingEnabled = true; ctx.drawImage(s.c, 0, 0, w, h);
    } });
  function hsl(h, s, l) {
    const f = n => { const k = (n + h * 12) % 12, a = s * Math.min(l, 1 - l); return 255 * (l - a * Math.max(-1, Math.min(k - 3, 9 - k, 1))); };
    return [f(0), f(8), f(4)];
  }

  // ---------------------------------------------------------------- Lissajous scope
  V.register({ id: 'scope', name: 'Oscilloscope', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music, t } = env, b = music.bands;
      fade(env, 0.12, '0,8,4');
      ctx.strokeStyle = 'rgba(80,255,140,.06)'; ctx.lineWidth = 1;
      for (let i = 1; i < 10; i++) { ctx.beginPath(); ctx.moveTo((w * i) / 10, 0); ctx.lineTo((w * i) / 10, h); ctx.stroke(); ctx.beginPath(); ctx.moveTo(0, (h * i) / 10); ctx.lineTo(w, (h * i) / 10); ctx.stroke(); }
      const A = Math.min(w, h) * 0.42;
      ctx.beginPath();
      for (let i = 0; i <= 600; i++) {
        const u = t * 0.7 + i * 0.012;
        const x = Math.sin(u * 3 + b[0] * 2) * (0.4 + b[1]) + Math.sin(u * 7) * b[4] * 0.6 + Math.sin(u * 13) * b[6] * 0.3;
        const y = Math.cos(u * 2 + b[2]) * (0.4 + b[0]) + Math.cos(u * 5) * b[3] * 0.6 + Math.cos(u * 11) * b[7] * 0.3;
        const px = w / 2 + x * A * 0.8, py = h / 2 + y * A * 0.8;
        i ? ctx.lineTo(px, py) : ctx.moveTo(px, py);
      }
      ctx.strokeStyle = `rgba(120,255,170,${0.6 + music.level * 0.4})`; ctx.lineWidth = 1.5 + music.level * 2;
      ctx.shadowColor = '#5f8'; ctx.shadowBlur = 12; ctx.stroke(); ctx.shadowBlur = 0;
    } });

  // ---------------------------------------------------------------- Neon tunnel
  V.register({ id: 'tunnel', name: 'Neon Tunnel', author: 'Shantyman',
    init(env) { env.state.z = 0; },
    frame(env) {
      const { ctx, w, h, music, t, hue } = env, s = env.state;
      ctx.fillStyle = '#05020a'; ctx.fillRect(0, 0, w, h);
      s.z += env.dt * (0.6 + music.level * 2.5 + (music.beat ? 2 : 0));
      const cx = w / 2 + Math.sin(t * 0.5) * w * 0.06, cy = h / 2 + Math.cos(t * 0.4) * h * 0.06, n = 18;
      for (let i = n; i >= 1; i--) {
        const d = i - (s.z % 1), sc = 1 / (d * 0.18), size = Math.min(w, h) * 0.12 * sc;
        if (size > Math.max(w, h) * 2) continue;
        const k = Math.floor(s.z) + i, band = music.bands[k % 8];
        ctx.save(); ctx.translate(cx, cy); ctx.rotate(k * 0.12 + t * 0.1);
        ctx.strokeStyle = `hsla(${(hue + k * 15) % 360},90%,${50 + band * 30}%,${Math.min(1, 1.6 - d / n)})`;
        ctx.lineWidth = 1 + sc * 1.5 + band * 6; ctx.shadowColor = ctx.strokeStyle; ctx.shadowBlur = 15;
        ctx.beginPath();
        const sides = 6;
        for (let j = 0; j <= sides; j++) { const a = (j / sides) * TAU, r = size * (1 + band * 0.25); j ? ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r) : ctx.moveTo(Math.cos(a) * r, Math.sin(a) * r); }
        ctx.stroke(); ctx.restore();
      }
    } });
  // ================================================================ Seasonal scenes (the moods pick these)
  // Gentle, picture-like effects for the holiday moods; music adds a little life when it's there.
  const rnd = (a, b) => a + Math.random() * (b - a);
  // Things drifting across the screen (snow, leaves, hearts, clover): {x, y, vx, vy, r, a, va, k}.
  function drift(env, n, make, move) {
    const s = env.state;
    if (!s.items) s.items = Array.from({ length: n }, () => make(env, true));
    for (const it of s.items) {
      move(env, it);
      if (it.y > env.h + 40 || it.y < -60 || it.x < -60 || it.x > env.w + 60) Object.assign(it, make(env, false));
    }
    return s.items;
  }
  function heart(ctx, r) {
    ctx.beginPath(); ctx.moveTo(0, r * 0.35);
    ctx.bezierCurveTo(-r * 1.1, -r * 0.45, -r * 0.35, -r * 1.15, 0, -r * 0.45);
    ctx.bezierCurveTo(r * 0.35, -r * 1.15, r * 1.1, -r * 0.45, 0, r * 0.35); ctx.fill();
  }
  function clover(ctx, r, four) {
    const leaves = four ? 4 : 3;
    for (let i = 0; i < leaves; i++) { ctx.save(); ctx.rotate((i / leaves) * TAU - Math.PI / 2); ctx.translate(0, -r * 0.55); heart(ctx, r * 0.62); ctx.restore(); }
    ctx.fillRect(-r * 0.06, 0, r * 0.12, r * 1.1);
  }
  function leaf(ctx, r) {  // a simple maple-ish leaf
    ctx.beginPath();
    for (let i = 0; i <= 10; i++) { const a = (i / 10) * TAU - Math.PI / 2, k = i % 2 ? 0.45 : 1; ctx.lineTo(Math.cos(a) * r * k, Math.sin(a) * r * k); }
    ctx.closePath(); ctx.fill(); ctx.fillRect(-r * 0.05, 0, r * 0.1, r * 1.2);
  }
  function flame(ctx, x, y, w, hgt, k, inner) {  // a teardrop flame, k 0..1 flicker
    const hh = hgt * (0.85 + k * 0.3), g = ctx.createRadialGradient(x, y - hh * 0.3, 1, x, y - hh * 0.3, hh);
    g.addColorStop(0, inner || 'rgba(255,250,220,1)'); g.addColorStop(0.35, 'rgba(255,190,60,.95)'); g.addColorStop(1, 'rgba(255,70,0,0)');
    ctx.fillStyle = g; ctx.beginPath(); ctx.moveTo(x, y - hh);
    ctx.quadraticCurveTo(x + w, y - hh * 0.35, x, y); ctx.quadraticCurveTo(x - w, y - hh * 0.35, x, y - hh); ctx.fill();
  }

  // ---------------------------------------------------------------- Fireplace (realistic)
  // The flames are a heat simulation on a small grid (fuel at the bottom, heat rising, cooling and
  // swaying), coloured through a blackbody-like palette and scaled up smoothly; the firebox, logs
  // and hearth are painted once and lit by the fire's own flicker.
  const offscreen = (w, h) => { const c = document.createElement('canvas'); c.width = Math.max(1, w | 0); c.height = Math.max(1, h | 0); return c; };
  const firePalette = (() => {
    const p = new Uint8ClampedArray(256 * 4);
    for (let i = 0; i < 256; i++) {
      const t = i / 255;
      const r = Math.min(255, t * 3.2 * 255), g = Math.min(255, Math.max(0, (t - 0.28) * 2.1 * 255)), b = Math.min(255, Math.max(0, (t - 0.72) * 3.4 * 255));
      p.set([r, g, b, t < 0.12 ? 0 : Math.min(255, Math.pow((t - 0.12) / 0.88, 0.7) * 320)], i * 4);
    }
    return p;
  })();
  // ---------------------------------------------------------------- Textures for the realistic scenes
  // Value noise and fractal noise, used once when a scene is painted (stone, wood grain, bark, ash),
  // so nothing here runs per frame.
  function noise2(seed) {
    const p = new Uint8Array(512), r = (() => { let a = seed * 9301 + 49297; return () => ((a = (a * 9301 + 49297) % 233280) / 233280); })();
    const perm = Array.from({ length: 256 }, (_, i) => i).sort(() => r() - 0.5);
    for (let i = 0; i < 512; i++) p[i] = perm[i & 255];
    const val = new Float32Array(256).map(() => r());
    const sm = t => t * t * (3 - 2 * t);
    return (x, y) => {
      const xi = Math.floor(x), yi = Math.floor(y), xf = sm(x - xi), yf = sm(y - yi), X = xi & 255, Y = yi & 255;
      const a = val[p[p[X] + Y]], b = val[p[p[X + 1] + Y]], c = val[p[p[X] + Y + 1]], d = val[p[p[X + 1] + Y + 1]];
      return a + (b - a) * xf + (c - a) * yf + (a - b - c + d) * xf * yf;
    };
  }
  const N1 = noise2(7), N2 = noise2(13);
  const fbm = (n, x, y, oct = 4) => { let v = 0, amp = 0.5, f = 1; for (let i = 0; i < oct; i++) { v += amp * n(x * f, y * f); f *= 2; amp *= 0.5; } return v; };
  // A canvas filled pixel by pixel: fn(x, y) → [r, g, b, a?]; drawn at 1/q size and scaled up.
  function texture(w, h, q, fn) {
    const W = Math.max(1, Math.ceil(w / q)), H = Math.max(1, Math.ceil(h / q)), c = offscreen(W, H), g = c.getContext('2d'), img = g.createImageData(W, H), d = img.data;
    for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) { const v = fn(x * q, y * q), i = (y * W + x) * 4; d[i] = v[0]; d[i + 1] = v[1]; d[i + 2] = v[2]; d[i + 3] = v.length > 3 ? v[3] : 255; }
    g.putImageData(img, 0, 0); return c;
  }
  const clamp01 = v => v < 0 ? 0 : v > 1 ? 1 : v;
  // Wood grain (boards, mantel): stretched noise rings in warm browns.
  const woodColor = (x, y, s = 1, base = [92, 58, 34]) => {
    const g = fbm(N1, x * 0.004 * s, y * 0.06 * s, 4), ring = 0.5 + 0.5 * Math.sin((y * 0.08 * s + g * 14) * 1.3), k = 0.72 + ring * 0.22 + (fbm(N2, x * 0.05, y * 0.05, 2) - 0.5) * 0.1;
    return [base[0] * k, base[1] * k, base[2] * k];
  };

  // ---------------------------------------------------------------- Photo plates (optional)
  // A scene can sit on a real photograph (or a short looping video) with the live, music-driven light
  // drawn on top. Each plate is a small JSON file naming the picture and where its lights are:
  //   { "image": "fireplace.jpg" | "video": "fireplace.mp4", "credit": "...", "license": "CC0",
  //     "focus": [u,v], "ambient": 0.45, "firebox": [x,y,w,h], "fuel": 0.85, "lights": "auto" | [[u,v],...],
  //     "images": { "1920": "fireplace-1080.jpg", "3840": "fireplace-4k.jpg" } (or "videos"; the smallest sharp one is used),
  //     "lightsIn": [x,y,w,h], "star": [u,v], "window": [x,y,w,h], "wicks": [[u,v] x9], "shamash": 4, "flame": 0.05 }
  // (all positions are fractions of the picture). Plates are looked for first beside the page (an app
  // that bundles them on the display device), then on the radio; with none, the painted scene is used.
  const PLATE_BASES = (window.SHANTYMAN_PLATES || ['plates/', 'vis/plates/']).slice();
  try { const sb = localStorage.getItem('shantymanScapes.base') || window.SHANTYMAN_SCAPES || 'https://scapes.shantyman.app/'; if (sb && !window.SHANTYMAN_PLATES) PLATE_BASES.push(sb.replace(/\/?$/, '/') + 'plates/'); } catch (e) {}  // plates hosted with the scene packs
  const PLATES = {}, platesOff = /[?&]plates=0/.test(location.search);
  function plate(id) {
    if (platesOff) return null;
    let p = PLATES[id];
    if (!p) {
      p = PLATES[id] = { ready: false };
      (async () => {
        for (const base of PLATE_BASES) {
          let meta;
          try { const r = await fetch(base + id + '.json', { cache: 'force-cache' }); if (!r.ok) continue; meta = await r.json(); } catch (e) { continue; }
          // pick the smallest version that is still sharp on this screen (device pixels, with room for the drift)
          const need = Math.max(innerWidth, innerHeight) * Math.min(2, devicePixelRatio || 1) * 1.1;
          const pick = set => { const ks = Object.keys(set || {}).map(Number).sort((a, b) => a - b); return ks.length ? set[ks.find(k => k >= need) || ks[ks.length - 1]] : null; };
          if (meta.videos) meta.video = pick(meta.videos) || meta.video;
          if (meta.images) meta.image = pick(meta.images) || meta.image;
          const ok = await new Promise(done => {
            if (meta.video) {
              const v = document.createElement('video');
              Object.assign(v, { muted: true, loop: true, playsInline: true, autoplay: true, preload: 'auto' });
              v.oncanplay = () => { v.play().catch(() => {}); done(v); }; v.onerror = () => done(null); v.src = base + meta.video;
            } else {
              const img = new Image(); img.decoding = 'async';
              img.onload = () => done(img); img.onerror = () => done(null); img.src = base + (meta.image || id + '.jpg');
            }
          });
          if (ok) {
            p.src = p.img = ok; p.meta = meta; p.iw = ok.videoWidth || ok.naturalWidth; p.ih = ok.videoHeight || ok.naturalHeight;
            if (!meta.video) await fitPlate(p);
            p.ready = true; return;
          }
        }
      })();
    }
    return p.ready ? p : null;
  }
  // A 4K photo drawn every frame is slow on a tablet: keep a copy resized (high quality, once) to
  // what this screen actually shows, and redo it if the screen size changes.
  async function fitPlate(p) {
    const dpr = Math.min(2, devicePixelRatio || 1), z = Math.max(innerWidth / p.iw, innerHeight / p.ih) * dpr * 1.1;
    p.fitFor = innerWidth + 'x' + innerHeight;
    if (z >= 1 || !window.createImageBitmap) { p.img = p.src; return; }
    try { p.img = await createImageBitmap(p.src, { resizeWidth: Math.round(p.iw * z), resizeHeight: Math.round(p.ih * z), resizeQuality: 'high' }); }
    catch (e) { p.img = p.src; }
  }
  addEventListener('resize', () => { for (const p of Object.values(PLATES)) if (p.ready && !p.meta.video && p.fitFor !== innerWidth + 'x' + innerHeight) fitPlate(p); });
  // Cover the screen with the plate, with a slow camera drift (a gentle push-in and sway), and map
  // plate coordinates to the screen.
  function plateView(env, p) {
    const { w, h, t } = env, m = p.meta, drift = m.drift === false ? 0 : (m.drift ?? 1);
    const z = Math.max(w / p.iw, h / p.ih) * (1.05 + 0.03 * drift * Math.sin(t * 0.045));
    const dw = p.iw * z, dh = p.ih * z, f = m.focus || [0.5, 0.5];
    let ox = w / 2 - f[0] * dw + Math.sin(t * 0.037) * drift * w * 0.012, oy = h / 2 - f[1] * dh + Math.cos(t * 0.029) * drift * h * 0.01;
    ox = Math.min(0, Math.max(w - dw, ox)); oy = Math.min(0, Math.max(h - dh, oy));
    return { x: ox, y: oy, w: dw, h: dh, at: (u, v) => [ox + u * dw, oy + v * dh], rect: r => r && { x: ox + r[0] * dw, y: oy + r[1] * dh, w: r[2] * dw, h: r[3] * dh } };
  }
  // The room is dark except where the scene's lights reach: a darkness layer (made small, so it's
  // cheap, then enlarged, so it's soft) with holes cut where each light is, sized by the music.
  function lightPlate(env, p, view, lights, ambient, tint) {
    const { ctx, w, h } = env, s = env.state, q = 4, mw = Math.ceil(w / q), mh = Math.ceil(h / q);
    ctx.drawImage(p.img, view.x, view.y, view.w, view.h);
    if (!s.dark || s.dark.width !== mw || s.dark.height !== mh) s.dark = offscreen(mw, mh);
    const m = s.dark.getContext('2d');
    m.globalCompositeOperation = 'source-over'; m.clearRect(0, 0, mw, mh);
    m.fillStyle = `rgba(4,3,2,${1 - ambient})`; m.fillRect(0, 0, mw, mh);
    m.globalCompositeOperation = 'destination-out';
    for (const L of lights) {
      const g = m.createRadialGradient(L.x / q, L.y / q, 0, L.x / q, L.y / q, L.r / q);
      g.addColorStop(0, `rgba(0,0,0,${Math.min(1, L.k)})`); g.addColorStop(0.45, `rgba(0,0,0,${Math.min(1, L.k) * 0.45})`); g.addColorStop(1, 'rgba(0,0,0,0)');
      m.fillStyle = g; m.fillRect((L.x - L.r) / q, (L.y - L.r) / q, (L.r * 2) / q, (L.r * 2) / q);
    }
    ctx.drawImage(s.dark, 0, 0, w, h);
    if (tint) {  // the light's colour on the room
      ctx.globalCompositeOperation = 'soft-light';
      for (const L of lights) {
        const g = ctx.createRadialGradient(L.x, L.y, 0, L.x, L.y, L.r);
        g.addColorStop(0, `rgba(${tint},${0.5 * Math.min(1, L.k)})`); g.addColorStop(1, `rgba(${tint},0)`);
        ctx.fillStyle = g; ctx.fillRect(L.x - L.r, L.y - L.r, L.r * 2, L.r * 2);
      }
      ctx.globalCompositeOperation = 'source-over';
    }
  }
  // Find the little lights in a photo of a lit tree or garland (bright local peaks), so a plain
  // photo can be made to twinkle without marking every bulb by hand.
  function findLights(p) {
    if (p.found) return p.found;
    const m = p.meta, W = 260, H = Math.max(1, Math.round(W * p.ih / p.iw)), c = offscreen(W, H), g = c.getContext('2d', { willReadFrequently: true });
    g.drawImage(p.img, 0, 0, W, H);
    const d = g.getImageData(0, 0, W, H).data, lum = new Float32Array(W * H);
    for (let i = 0; i < W * H; i++) lum[i] = d[i * 4] * 0.3 + d[i * 4 + 1] * 0.55 + d[i * 4 + 2] * 0.15;
    const R = m.lightsIn || [0, 0, 1, 1], sorted = Float32Array.from(lum).sort(), thr = Math.max(150, sorted[Math.floor(sorted.length * 0.985)]);
    let pts = [];
    for (let y = 2; y < H - 2; y++) for (let x = 2; x < W - 2; x++) {
      const u = x / W, v = y / H, l = lum[y * W + x];
      if (l < thr || u < R[0] || v < R[1] || u > R[0] + R[2] || v > R[1] + R[3]) continue;
      let peak = true;
      for (let dy = -2; dy <= 2 && peak; dy++) for (let dx = -2; dx <= 2; dx++) if ((dx || dy) && lum[(y + dy) * W + x + dx] > l) { peak = false; break; }
      if (peak) { const i = (y * W + x) * 4; pts.push({ u, v, l, c: [d[i], d[i + 1], d[i + 2]] }); }
    }
    pts.sort((a, b) => b.l - a.l);
    const keep = [];
    for (const q of pts) { if (keep.length >= (m.maxLights || 180)) break; if (keep.every(k => Math.hypot((k.u - q.u) * W, (k.v - q.v) * H) > 3.5)) keep.push(q); }
    return p.found = keep.map((q, i) => ({ ...q, ph: Math.random() * TAU, sp: rnd(0.8, 2.4) }));
  }
  function plateLights(p) {
    const L = p.meta.lights;
    if (L === 'auto') return findLights(p);
    if (!Array.isArray(L)) return [];
    return p.list || (p.list = L.map(([u, v, col]) => ({ u, v, c: col || [255, 200, 120], ph: Math.random() * TAU, sp: rnd(0.8, 2.4) })));
  }
  // Twinkle a plate's lights with the music: each light follows the band for its height (bass low,
  // treble high); a beat makes a scattering of them flash.
  function twinkle(env, view, pts) {
    const { ctx, music, t, dt } = env;
    if (music.beat) for (const L of pts) if (Math.random() < 0.14) L.flare = 1;
    ctx.globalCompositeOperation = 'lighter';
    const base = Math.max(6, view.h * 0.012);
    for (const L of pts) {
      const band = music.bands[Math.min(7, Math.floor((1 - L.v) * 8))] || 0;
      L.flare = Math.max(0, (L.flare || 0) - dt * 2.6);
      const k = 0.25 + 0.2 * Math.sin(t * L.sp + L.ph) + band * 0.9 + L.flare * 0.8, [x, y] = view.at(L.u, L.v), r = base * (0.8 + k), col = L.c.map(v => Math.min(255, v + 40)).join(',');
      const g = ctx.createRadialGradient(x, y, 0, x, y, r);
      g.addColorStop(0, `rgba(255,252,240,${Math.min(1, 0.7 * k)})`); g.addColorStop(0.25, `rgba(${col},${0.5 * k})`); g.addColorStop(1, `rgba(${col},0)`);
      ctx.fillStyle = g; ctx.fillRect(x - r, y - r, r * 2, r * 2);
    }
    ctx.globalCompositeOperation = 'source-over';
  }
  // The film look: a soft vignette and fine moving grain.
  const grainTile = (() => {
    const c = offscreen(160, 160), g = c.getContext('2d'), im = g.createImageData(160, 160);
    for (let i = 0; i < im.data.length; i += 4) { const v = 128 + (Math.random() - 0.5) * 255; im.data[i] = im.data[i + 1] = im.data[i + 2] = v; im.data[i + 3] = 255; }
    g.putImageData(im, 0, 0); return c;
  })();
  function filmLook(env, vignette = 0.6, grain = 0.07) {
    const { ctx, w, h } = env;
    const vg = ctx.createRadialGradient(w / 2, h * 0.48, Math.min(w, h) * 0.3, w / 2, h / 2, Math.max(w, h) * 0.78);
    vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, `rgba(0,0,0,${vignette})`); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
    if (grain > 0) {
      const pat = ctx.createPattern(grainTile, 'repeat');
      if (pat.setTransform) pat.setTransform(new DOMMatrix().translate(Math.random() * 160, Math.random() * 160));
      ctx.globalCompositeOperation = 'overlay'; ctx.globalAlpha = grain; ctx.fillStyle = pat; ctx.fillRect(0, 0, w, h);
      ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
    }
  }

  // ---------------------------------------------------------------- Christmas mantel
  // Knitted stockings on brass hooks either side of the opening, and a fir garland swagged along the
  // mantel with pine cones, berries and warm bulbs (the bulbs are lit live, with the music).
  function stocking(g, x, y, W, L, main, acc, seed) {
    const N = noise2(40 + seed), tw = Math.ceil(W * 2), th = Math.ceil(L + 2), cuff = L * 0.2;
    const knit = texture(tw, th, 1, (u, v) => {   // rows of little knit Vs, a patterned band, a little fuzz
      const row = Math.floor(v / 3), st = Math.abs((((u / 3) + (row % 2) * 0.5) % 1) - 0.5) * 2;
      const f = (0.8 + 0.2 * Math.sin(((v % 3) / 3) * Math.PI) * (1 - st * 0.5)) * (0.92 + (N(u * 0.3, v * 0.3) - 0.5) * 0.14);
      const b0 = L * 0.34, b1 = L * 0.46, band = v > b0 && v < b1, edge = Math.abs(v - b0) < 1.4 || Math.abs(v - b1) < 1.4;
      const du = (u % 10) - 5, dv = ((v - b0) % 10) - 5, motif = band && Math.abs(du) + Math.abs(dv) < 3.2;
      const c = edge || motif ? acc : main;
      return [c[0] * f, c[1] * f, c[2] * f];
    });
    const path = () => {  // leg, heel, foot, toe pointing left
      g.beginPath(); g.moveTo(0, 0); g.lineTo(W, 0); g.lineTo(W, L * 0.7);
      g.bezierCurveTo(W, L * 0.97, W * 0.72, L, W * 0.32, L); g.lineTo(-W * 0.42, L);
      g.bezierCurveTo(-W * 0.8, L, -W * 0.82, L * 0.73, -W * 0.42, L * 0.71); g.lineTo(0, L * 0.66); g.closePath();
    };
    g.save(); g.translate(x, y);
    g.save(); g.translate(W * 0.1, L * 0.035); path(); try { g.filter = 'blur(5px)'; } catch (e) {} g.fillStyle = 'rgba(0,0,0,.45)'; g.fill(); g.restore();
    path(); g.save(); g.clip();
    g.drawImage(knit, -W, 0);
    const round = g.createLinearGradient(-W * 0.8, 0, W, 0);  // a soft, filled sock: dark at the edges
    round.addColorStop(0, 'rgba(0,0,0,.5)'); round.addColorStop(0.45, 'rgba(255,240,220,.1)'); round.addColorStop(0.7, 'rgba(0,0,0,0)'); round.addColorStop(1, 'rgba(0,0,0,.45)');
    g.fillStyle = round; g.fillRect(-W, 0, W * 2, L);
    const fold = g.createLinearGradient(0, cuff, 0, L);  // a little shadow under the cuff, warmth from the fire low down
    fold.addColorStop(0, 'rgba(0,0,0,.45)'); fold.addColorStop(0.12, 'rgba(0,0,0,0)'); fold.addColorStop(0.85, 'rgba(255,120,40,0)'); fold.addColorStop(1, 'rgba(255,120,40,.18)');
    g.fillStyle = fold; g.fillRect(-W, 0, W * 2, L);
    g.restore();
    const fur = texture(Math.ceil(W * 1.2), Math.ceil(cuff), 1, (u, v) => { const k = 0.82 + (N(u * 0.5 + 9, v * 0.5) - 0.5) * 0.35 - (v / cuff) * 0.12; return [240 * k, 234 * k, 222 * k]; });
    g.save(); g.beginPath(); g.roundRect(-W * 0.1, -cuff * 0.05, W * 1.2, cuff, cuff * 0.35); g.clip();
    g.drawImage(fur, -W * 0.1, -cuff * 0.05);
    const fs = g.createLinearGradient(0, 0, 0, cuff); fs.addColorStop(0, 'rgba(255,255,255,.15)'); fs.addColorStop(1, 'rgba(0,0,0,.35)'); g.fillStyle = fs; g.fillRect(-W * 0.1, 0, W * 1.2, cuff);
    g.restore();
    g.strokeStyle = '#c9a24a'; g.lineWidth = Math.max(2, W * 0.06); g.lineCap = 'round';  // brass hook and the loop
    g.beginPath(); g.moveTo(W * 0.5, -L * 0.02); g.lineTo(W * 0.5, -L * 0.07); g.stroke();
    g.restore();
  }
  function paintMantelDecor(env, g, M) {
    const { w, h } = env, s = env.state, { mx, my, mw, mh, sx, box } = M, sideW = box.x - sx;
    const kinds = [[[150, 22, 26], [236, 230, 218]], [[30, 86, 50], [196, 30, 34]], [[236, 228, 214], [160, 24, 28]], [[168, 24, 30], [30, 90, 52]]];
    const sW = sideW * 0.3, sL = Math.min(h * 0.26, box.y + box.h * 0.5 - (my + mh));
    [sx + sideW * 0.36, sx + sideW * 0.8, box.x + box.w + sideW * 0.36, box.x + box.w + sideW * 0.8]
      .forEach((x0, i) => stocking(g, x0 - sW / 2, my + mh + sL * 0.06, sW, sL, kinds[i][0], kinds[i][1], i));
    // garland: thousands of fir needles along a run on the mantel top and swags hanging off the front
    const swags = 5, thick = h * 0.022, sc = h / 700, line = [], run = [];
    for (let i = 0; i <= 300; i++) {
      const u = i / 300, x = mx + mw * (0.02 + u * 0.96), seg = (u * swags) % 1;
      run.push([x, my - thick * 0.2, u]); line.push([x, my + mh * 0.35 + Math.sin(seg * Math.PI) * h * 0.05, u]);
    }
    g.lineCap = 'round';
    for (const [pts, depth] of [[run, 0.75], [line, 1]]) for (let pass = 0; pass < 3; pass++) for (const [x, y] of pts) for (let k = 0; k < 3; k++) {
      const shade = (0.45 + pass * 0.25 + Math.random() * 0.2) * depth, a = Math.random() * TAU, len = rnd(5, 11) * sc, ox = rnd(-thick, thick) * 0.8, oy = rnd(-thick, thick) * 0.6;
      g.strokeStyle = `rgb(${(18 + Math.random() * 18) * shade},${(52 + Math.random() * 40) * shade},${(30 + Math.random() * 16) * shade})`; g.lineWidth = Math.max(1, 1.3 * sc);
      g.beginPath(); g.moveTo(x + ox, y + oy); g.lineTo(x + ox + Math.cos(a) * len, y + oy + Math.sin(a) * len); g.stroke();
    }
    for (let k = 0; k <= swags; k++) {  // at each swag point: two pine cones and a cluster of berries
      const x = mx + mw * (0.02 + (k / swags) * 0.96), y = my + mh * 0.35;
      for (const [dx, ang] of [[-thick * 0.6, -0.5], [thick * 0.5, 0.4]]) {
        g.save(); g.translate(x + dx, y + thick * 0.6); g.rotate(ang);
        const cl = thick * 1.3, cw2 = thick * 0.6, cg = g.createLinearGradient(-cw2, 0, cw2, 0); cg.addColorStop(0, '#2a1708'); cg.addColorStop(0.5, '#7a4a22'); cg.addColorStop(1, '#2a1708');
        g.fillStyle = cg; g.beginPath(); g.ellipse(0, 0, cw2, cl, 0, 0, TAU); g.fill();
        g.strokeStyle = 'rgba(20,10,4,.8)'; g.lineWidth = 1;
        for (let r = -cl * 0.8; r < cl; r += cl * 0.25) { g.beginPath(); g.moveTo(-cw2 * 0.9, r); g.quadraticCurveTo(0, r + cl * 0.15, cw2 * 0.9, r); g.stroke(); }
        g.restore();
      }
      for (let b = 0; b < 6; b++) {
        const bx = x + rnd(-thick, thick) * 0.6, by = y - thick * 0.3 + rnd(-thick, thick) * 0.4, br = thick * rnd(0.22, 0.3), bg = g.createRadialGradient(bx - br * 0.3, by - br * 0.3, 0, bx, by, br);
        bg.addColorStop(0, '#ff8a80'); bg.addColorStop(0.35, '#c4161c'); bg.addColorStop(1, '#4a0508'); g.fillStyle = bg; g.beginPath(); g.arc(bx, by, br, 0, TAU); g.fill();
      }
    }
    s.bulbs = [];
    for (const [pts, every] of [[line, 7], [run, 9]]) for (let i = 3; i < pts.length; i += every) {
      const [x, y, u] = pts[i], bx = x + rnd(-thick, thick) * 0.5, by = y + rnd(-thick, thick) * 0.4;
      g.fillStyle = '#1c2a1c'; g.fillRect(bx - 1.5 * sc, by - 4 * sc, 3 * sc, 3 * sc);  // socket
      s.bulbs.push({ x: bx, y: by, u, band: Math.min(7, Math.floor(Math.abs(u - 0.5) * 16)), r: 2.4 * sc, ph: Math.random() * TAU, sp: rnd(0.7, 2) });
    }
  }
  function stepWaves(env) {
    const s = env.state;
    if (env.music.beat) (s.waves = s.waves || []).push(0);
    s.waves = (s.waves || []).map(y => y + env.dt * 1.5).filter(y => y < 1.3);
    return s.waves;
  }
  function mantelLights(env) {  // the garland bulbs: each follows a band; a beat runs a wave along the mantel
    const { ctx, music, t } = env, s = env.state, waves = stepWaves(env);
    ctx.globalCompositeOperation = 'lighter';
    for (const B of s.bulbs) {
      const band = music.bands[B.band] || 0, wave = waves.reduce((m0, x) => Math.max(m0, 1 - Math.abs(B.u - x) * 7), 0);
      const k = 0.4 + 0.15 * Math.sin(t * B.sp + B.ph) + band * 0.8 + Math.max(0, wave) * 0.7, r = B.r * (3 + k * 4);
      const gl = ctx.createRadialGradient(B.x, B.y, 0, B.x, B.y, r);
      gl.addColorStop(0, `rgba(255,236,190,${Math.min(1, 0.9 * k)})`); gl.addColorStop(0.3, `rgba(255,170,80,${0.45 * k})`); gl.addColorStop(1, 'rgba(255,140,50,0)');
      ctx.fillStyle = gl; ctx.fillRect(B.x - r, B.y - r, r * 2, r * 2);
    }
    ctx.globalCompositeOperation = 'source-over';
  }

  // ---------------------------------------------------------------- Fireplace scene (realistic)
  // Stacked stone surround, a wooden mantel beam, sooty firebrick, an iron grate, an ash bed with
  // coals, and real-looking logs: bark with ridges, charred where the fire touches them, cut ends
  // with growth rings, and ember cracks that glow (animated separately).
  function paintFirebox(env) {
    const { w, h } = env, s = env.state, c = offscreen(w, h), g = c.getContext('2d');
    const box = s.box = { x: w * 0.2, y: h * 0.24, w: w * 0.6, h: h * 0.6 }, floor = box.y + box.h;
    // wall behind
    g.drawImage(texture(w, h, 4, (x, y) => { const v = 0.55 + fbm(N2, x * 0.01, y * 0.01, 3) * 0.3; return [46 * v, 34 * v, 28 * v]; }), 0, 0, w, h);
    // stone surround: irregular courses of stones, each its own colour, with texture and bevels
    const sx = box.x - w * 0.12, sy = box.y - h * 0.12, sw = box.w + w * 0.24, shh = floor - sy;
    const grain = texture(sw, shh, 2, (x, y) => { const v = 0.7 + (fbm(N1, x * 0.03, y * 0.03, 5) - 0.5) * 0.6 + (N2(x * 0.4, y * 0.4) - 0.5) * 0.12; return [255 * v, 255 * v, 255 * v]; });
    g.fillStyle = '#1b1714'; g.fillRect(sx, sy, sw, shh);  // mortar
    let yy = sy;
    while (yy < floor - 4) {
      const rowH = Math.min(floor - yy, rnd(0.07, 0.11) * h);
      let xx = sx;
      while (xx < sx + sw - 4) {
        const sWid = Math.min(sx + sw - xx, rowH * rnd(1.1, 2.4)), gap = Math.max(2, h * 0.005);
        {  // (the firebox is painted over the opening afterwards)
          const tone = rnd(0.75, 1.15), hue = [[118, 108, 96], [104, 96, 88], [128, 112, 92], [96, 90, 84]][Math.floor(Math.random() * 4)];
          g.save(); g.beginPath(); g.roundRect(xx + gap, yy + gap, sWid - gap * 2, rowH - gap * 2, rowH * 0.18); g.clip();
          g.fillStyle = `rgb(${hue[0] * tone},${hue[1] * tone},${hue[2] * tone})`; g.fillRect(xx, yy, sWid, rowH);
          g.globalCompositeOperation = 'multiply'; g.drawImage(grain, sx, sy, sw, shh); g.globalCompositeOperation = 'source-over';
          const bev = g.createLinearGradient(xx, yy, xx + sWid * 0.3, yy + rowH);  // light from above-left, shadow below-right
          bev.addColorStop(0, 'rgba(255,240,220,.18)'); bev.addColorStop(0.5, 'rgba(0,0,0,0)'); bev.addColorStop(1, 'rgba(0,0,0,.35)');
          g.fillStyle = bev; g.fillRect(xx, yy, sWid, rowH); g.restore();
        }
        xx += sWid;
      }
      yy += rowH;
    }
    // mantel beam: wood grain, rounded front edge, shadow under it
    const mx = sx - w * 0.03, my = sy - h * 0.06, mw = sw + w * 0.06, mh = h * 0.07;
    g.fillStyle = 'rgba(0,0,0,.5)'; g.fillRect(mx + 6, my + mh, mw - 12, h * 0.02);
    g.drawImage(texture(mw, mh, 2, (x, y) => woodColor(x, y, 1, [104, 66, 38])), mx, my, mw, mh);
    const me = g.createLinearGradient(0, my, 0, my + mh); me.addColorStop(0, 'rgba(255,230,200,.2)'); me.addColorStop(0.15, 'rgba(0,0,0,0)'); me.addColorStop(0.85, 'rgba(0,0,0,.15)'); me.addColorStop(1, 'rgba(0,0,0,.55)');
    g.fillStyle = me; g.fillRect(mx, my, mw, mh);
    // firebox: firebrick, soot, darker toward the back top
    g.save(); g.beginPath(); g.rect(box.x, box.y, box.w, box.h); g.clip();
    const bh = Math.max(9, box.h / 12), bw = bh * 2.6;
    const brickTex = texture(box.w, box.h, 2, (x, y) => { const v = 0.75 + (fbm(N2, x * 0.05, y * 0.05, 4) - 0.5) * 0.5; return [255 * v, 255 * v, 255 * v]; });
    g.fillStyle = '#140c09'; g.fillRect(box.x, box.y, box.w, box.h);
    for (let row = 0; row * bh < box.h; row++) for (let col = -1; col * bw < box.w + bw; col++) {
      const x = box.x + col * bw + (row % 2 ? bw / 2 : 0), y = box.y + row * bh, v = rnd(0.8, 1.2);
      g.fillStyle = `rgb(${86 * v},${44 * v},${30 * v})`; g.fillRect(x + 1.5, y + 1.5, bw - 3, bh - 3);
    }
    g.globalCompositeOperation = 'multiply'; g.drawImage(brickTex, box.x, box.y, box.w, box.h); g.globalCompositeOperation = 'source-over';
    const soot = g.createLinearGradient(0, box.y, 0, floor); soot.addColorStop(0, 'rgba(0,0,0,.92)'); soot.addColorStop(0.55, 'rgba(0,0,0,.5)'); soot.addColorStop(1, 'rgba(0,0,0,.65)');
    g.fillStyle = soot; g.fillRect(box.x, box.y, box.w, box.h);
    const sides = g.createLinearGradient(box.x, 0, box.x + box.w, 0); sides.addColorStop(0, 'rgba(0,0,0,.6)'); sides.addColorStop(0.2, 'rgba(0,0,0,0)'); sides.addColorStop(0.8, 'rgba(0,0,0,0)'); sides.addColorStop(1, 'rgba(0,0,0,.6)');
    g.fillStyle = sides; g.fillRect(box.x, box.y, box.w, box.h);
    // ash bed
    const ashY = floor - box.h * 0.06;
    g.drawImage(texture(box.w, box.h * 0.08, 2, (x, y) => { const v = 0.35 + fbm(N1, x * 0.08, y * 0.3, 4) * 0.5; return [120 * v, 112 * v, 104 * v]; }), box.x, ashY, box.w, box.h * 0.08);
    g.restore();
    // hearth slab
    const hy = floor, hh = h - floor;
    g.drawImage(texture(sw + w * 0.08, hh, 2, (x, y) => { const v = 0.55 + (fbm(N2, x * 0.02, y * 0.05, 5) - 0.5) * 0.4; return [92 * v, 86 * v, 80 * v]; }), sx - w * 0.04, hy, sw + w * 0.08, hh);
    const he = g.createLinearGradient(0, hy, 0, hy + hh); he.addColorStop(0, 'rgba(255,240,220,.18)'); he.addColorStop(0.08, 'rgba(0,0,0,0)'); he.addColorStop(1, 'rgba(0,0,0,.6)');
    g.fillStyle = he; g.fillRect(sx - w * 0.04, hy, sw + w * 0.08, hh);
    if (s.xmas) paintMantelDecor(env, g, { mx, my, mw, mh, sx, box });
    s.bg = c;

    // logs, on their own layer, with an ember-crack glow layer beside them
    const L = offscreen(w, h), lg = L.getContext('2d'), E = offscreen(w, h), eg = E.getContext('2d'), cx = w / 2, ly = ashY - box.h * 0.03;
    // iron grate behind the logs
    lg.strokeStyle = '#111'; lg.lineWidth = Math.max(3, box.h * 0.012); lg.lineCap = 'round';
    for (let i = 0; i < 7; i++) { const gx = cx - box.w * 0.3 + i * box.w * 0.1; lg.beginPath(); lg.moveTo(gx, ly - box.h * 0.02); lg.lineTo(gx, ly + box.h * 0.05); lg.stroke(); }
    lg.beginPath(); lg.moveTo(cx - box.w * 0.32, ly + box.h * 0.04); lg.lineTo(cx + box.w * 0.32, ly + box.h * 0.04); lg.stroke();
    const log = (x, y, len, r, ang, seed, split) => {
      const tw = Math.ceil(len), th = Math.ceil(r * 2), N = noise2(seed);
      const bark = texture(tw, th, 1, (u, v0) => {
        const v = (v0 / th) * 2 - 1, round = Math.sqrt(Math.max(0, 1 - v * v));            // cylinder shading
        const ridge = Math.abs(Math.sin((v * 9 + fbm(N, u * 0.012, v * 3, 3) * 3) * Math.PI)); // bark ridges along the log
        const fine = fbm(N, u * 0.08, v * 12, 3);
        let col = split && v < -0.1 ? woodColor(u, v * 40, 1.4, [150, 112, 74]) : [78 - ridge * 30, 52 - ridge * 22, 34 - ridge * 15];
        const charred = clamp01((v + 0.15) * 1.6 + (fine - 0.5) * 1.2 - (split ? 0.6 : 0));  // underside, toward the fire, burnt black
        col = col.map((c0, i) => c0 * (1 - charred) + [22, 17, 14][i] * charred);
        const light = 0.35 + round * 0.65 + (v < -0.75 ? (-0.75 - v) * 1.2 : 0);             // rim light on the top from the flames
        return [col[0] * light * (1 + (fine - 0.5) * 0.3), col[1] * light, col[2] * light];
      });
      const embers = texture(tw, th, 1, (u, v0) => {  // glowing cracks in the charred part
        const v = (v0 / th) * 2 - 1, crack = Math.abs(N(u * 0.05, v * 1.6) - 0.5), patch = fbm(N, u * 0.02 + 3, v * 2, 3);
        const glow = v > 0.25 && patch > 0.52 ? clamp01(1 - crack / 0.012) * clamp01((v - 0.25) * 2.5) * clamp01((patch - 0.52) * 8) : 0;
        return [255, 70 + glow * 70, 15, glow * 200];
      });
      for (const [ctx2, img] of [[lg, bark], [eg, embers]]) {
        ctx2.save(); ctx2.translate(x, y); ctx2.rotate(ang);
        ctx2.beginPath(); ctx2.roundRect(-len / 2, -r, len, r * 2, r * 0.9); ctx2.clip();
        ctx2.drawImage(img, -len / 2, -r, len, r * 2); ctx2.restore();
      }
      // cut end: growth rings, bark edge
      lg.save(); lg.translate(x, y); lg.rotate(ang); lg.translate(len / 2 - r * 0.25, 0);
      const ringC = texture(r * 2, r * 2, 1, (px, py) => {
        const dx = (px - r) / r, dy = (py - r) / r, d = Math.sqrt(dx * dx + dy * dy) + (N(px * 0.2, py * 0.2) - 0.5) * 0.08;
        if (d > 1) return [0, 0, 0, 0];
        if (d > 0.88) return [48, 32, 20];
        const ring = 0.5 + 0.5 * Math.sin(d * 38), k = 0.78 + ring * 0.18, char = clamp01((d - 0.6) * 2);
        return [(186 * k) * (1 - char * 0.6), (142 * k) * (1 - char * 0.65), (96 * k) * (1 - char * 0.7)];
      });
      lg.scale(0.5, 1); lg.drawImage(ringC, -r, -r, r * 2, r * 2); lg.restore();
      // contact shadow on the ash
      const sh = lg.createRadialGradient(x, y + r * 0.9, 1, x, y + r * 0.9, len * 0.5); sh.addColorStop(0, 'rgba(0,0,0,.45)'); sh.addColorStop(1, 'rgba(0,0,0,0)');
      lg.save(); lg.globalCompositeOperation = 'destination-over'; lg.fillStyle = sh; lg.fillRect(x - len / 2, y, len, r * 1.4); lg.restore();
    };
    log(cx - box.w * 0.06, ly, box.w * 0.62, box.h * 0.065, 0.06, 3, false);
    log(cx + box.w * 0.07, ly + box.h * 0.025, box.w * 0.58, box.h * 0.06, -0.09, 5, true);
    log(cx - box.w * 0.01, ly - box.h * 0.075, box.w * 0.5, box.h * 0.055, 0.03, 9, false);
    s.logs = L; s.ember = E;
    s.coals = Array.from({ length: 60 }, () => ({ x: cx + rnd(-box.w * 0.34, box.w * 0.34), y: ashY + rnd(0, box.h * 0.05), r: rnd(1.5, 4), ph: Math.random() * TAU }));
    s.fire = { x: box.x + box.w * 0.08, y: box.y + box.h * 0.02, w: box.w * 0.84, h: box.h * 0.86 };
    s.cracks = [];
  }
  // Hugo Elias's flame model: heat rises and averages; a smooth, scrolling "cooling map" takes heat
  // away unevenly, which is what tears the fire into flickering tongues.
  function coolingMap(W, H) {
    let m = new Float32Array(W * H).map(() => Math.random());
    for (let pass = 0; pass < 4; pass++) {
      const n = new Float32Array(W * H);
      for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
        const at = (xx, yy) => m[((yy + H) % H) * W + ((xx + W) % W)];
        n[y * W + x] = (at(x, y) * 2 + at(x - 1, y) + at(x + 1, y) + at(x, y - 1) + at(x, y + 1)) / 6;
      }
      m = n;
    }
    let lo = 1, hi = 0; for (const v of m) { lo = Math.min(lo, v); hi = Math.max(hi, v); }
    return m.map(v => Math.pow((v - lo) / (hi - lo || 1), 2.2) * 9);
  }
  function stepFire(s, fuel, wind) {
    const W = s.gw, H = s.gh, a = s.heat;
    if (!s.cool) { s.cool = coolingMap(W, H); s.off = 0; }
    s.off = (s.off + 1) % H;
    for (let x = 0; x < W; x++) {  // fuel bed over the logs: hottest in the middle, in ragged clumps
      const u = x / (W - 1), edge = u < 0.16 || u > 0.84 ? 0 : Math.sin(((u - 0.16) / 0.68) * Math.PI);
      for (const row of [H - 1, H - 2]) a[row * W + x] = Math.random() < 0.92 * edge ? Math.min(255, (200 + Math.random() * 55) * fuel * (0.55 + edge * 0.45)) : a[row * W + x] * 0.3;
    }
    for (let y = 0; y < H - 2; y++) {
      const cy = ((y + s.off) % H) * W;
      for (let x = 1; x < W - 1; x++) {
        const sx = Math.min(W - 2, Math.max(1, x + wind));
        const v = (a[(y + 1) * W + sx - 1] + a[(y + 1) * W + sx] + a[(y + 1) * W + sx + 1] + a[(y + 2) * W + sx]) / 4 - s.cool[cy + x];
        a[y * W + x] = v > 0 ? v : 0;
      }
    }
    const d = s.img.data;
    let sum = 0;
    for (let i = 0; i < W * H; i++) { const v = a[i] | 0; sum += v; d.set(firePalette.subarray(v * 4, v * 4 + 4), i * 4); }
    s.fc.getContext('2d').putImageData(s.img, 0, 0);
    return sum / (W * H * 255);
  }
  // Flame particles: soft glowing puffs born on the logs, rising and twisting in turbulent air,
  // shrinking as they cool from white-hot through yellow and orange to dull red. Drawn additively,
  // thousands of them blend into flame tongues, the way film and game fire is made.
  const FLAME_TINTS = [[255, 246, 214], [255, 214, 120], [255, 160, 52], [240, 96, 22], [170, 40, 12]];
  const flameSprites = FLAME_TINTS.map(([r, g, b]) => {
    const c = offscreen(64, 64), x = c.getContext('2d'), gr = x.createRadialGradient(32, 32, 0, 32, 32, 32);
    gr.addColorStop(0, `rgba(${r},${g},${b},1)`); gr.addColorStop(0.35, `rgba(${r},${g},${b},.55)`); gr.addColorStop(1, `rgba(${r},${g},${b},0)`);
    x.fillStyle = gr; x.fillRect(0, 0, 64, 64); return c;
  });
  function fuelPoints(s) {  // where flames come up: along the tops of the logs, a few hot spots
    const f = s.fire, pts = [];
    for (let i = 0; i < 14; i++) {
      const u = (i + 0.5) / 14, band = Math.min(7, Math.floor(Math.abs(u - 0.5) * 2 * 8));  // bass in the middle, treble at the ends
      pts.push({ u: 0.12 + u * 0.76, vv: rnd(0.86, 0.94), heat: 0.4 + 0.6 * Math.sin(u * Math.PI), band, ph: Math.random() * TAU });
    }
    s.fuel = pts; placeFuel(s);
  }
  function placeFuel(s) { const f = s.fire; for (const q of s.fuel) { q.x = f.x + f.w * q.u; q.y = f.y + f.h * q.vv; } }
  // Two of them: the everyday fireplace, and one dressed for Christmas. Either sits on a photo plate
  // when there is one (plates/fireplace.json, plates/fireplace-xmas.json).
  function fireplace(id, name, xmas) { V.register({ id, name, author: 'Shantyman',
    init(env) { const s = env.state; s.xmas = xmas; s.plateId = id; s.sparks = []; s.p = []; s.smoke = []; paintFirebox(env); fuelPoints(s); },
    resize(env) { paintFirebox(env); fuelPoints(env.state); env.state.p = []; },
    frame(env) {
      const s0 = env.state, P = plate(s0.plateId), view = P && plateView(env, P);
      if (P) {  // the opening and the log tops come from the plate (they drift with the camera)
        const fb = view.rect(P.meta.firebox || [0.3, 0.45, 0.4, 0.4]);
        s0.box = fb; s0.fire = { x: fb.x + fb.w * 0.04, y: fb.y, w: fb.w * 0.92, h: fb.h * (P.meta.fuel ?? 0.85) }; placeFuel(s0);
      }
      const { ctx, w, h, music, t, dt } = env, s = env.state, f = s.fire, b = s.box, scale = f.w / 700;
      // emit: each hot spot breathes on its own, more with the music's bass
      // The music drives it: each hot spot follows one frequency band (bass in the middle, treble at
      // the ends), so louder means more, taller, hotter flame there; a beat throws up a flare.
      if (music.beat) s.flare = 1;
      s.flare = Math.max(0, (s.flare || 0) - dt * 2.2);
      for (const q of s.fuel) {
        const breathe = 0.75 + 0.25 * Math.sin(t * (1.3 + q.ph * 0.2) + q.ph);
        const band = music.bands[q.band] || 0, drive = 0.25 + band * 1.5 + music.level * 0.5 + s.flare * 0.8;
        const n = q.heat * breathe * drive * 120 * dt;
        const lift = 0.7 + band * 0.9 + s.flare * 0.6;  // taller flames when that band is loud
        for (let k = 0; k < n; k++) s.p.push({ x: q.x + rnd(-14, 14) * scale, y: q.y + rnd(-4, 4) * scale, vx: rnd(-12, 12) * scale, vy: -rnd(120, 210) * scale * (0.6 + q.heat * 0.4) * lift,
          life: 0, max: rnd(0.55, 1.05) * (0.6 + q.heat * 0.5) * (0.8 + band * 0.5), r: rnd(11, 22) * scale * (0.7 + q.heat * 0.5) * (0.85 + band * 0.4), hot: music.treble, ph: Math.random() * TAU });
      }
      if (s.p.length > 1400) s.p.splice(0, s.p.length - 1400);
      const lit = Math.min(1.4, 0.6 + s.p.length / 1400 + Math.sin(t * 9) * 0.04);
      if (P) {  // the photo, dark except where the firelight reaches; the opening dimmed so the live flames lead
        lightPlate(env, P, view, [{ x: b.x + b.w / 2, y: b.y + b.h * 0.7, r: Math.max(w, h) * (0.5 + 0.3 * lit), k: 0.5 + 0.45 * lit }], P.meta.ambient ?? 0.4, '255,140,60');
        ctx.fillStyle = `rgba(0,0,0,${P.meta.boxDark ?? 0.35})`; ctx.fillRect(b.x, b.y, b.w, b.h);
        ctx.globalCompositeOperation = 'lighter';
      } else {
        ctx.drawImage(s.bg, 0, 0, w, h);
        const gl = ctx.createRadialGradient(w / 2, b.y + b.h * 0.75, 10, w / 2, b.y + b.h * 0.75, Math.max(w, h) * 0.75);
        gl.addColorStop(0, `rgba(255,130,40,${0.4 * lit})`); gl.addColorStop(0.5, `rgba(200,70,20,${0.1 * lit})`); gl.addColorStop(1, 'rgba(0,0,0,0)');
        ctx.globalCompositeOperation = 'lighter'; ctx.fillStyle = gl; ctx.fillRect(0, 0, w, h);
      }
      // flames: move, then draw oldest (red, outer) first and hottest (white, core) last
      // the flames go onto a small layer (a third of the size) once per frame; enlarging it softens them,
      // and only that one picture gets blurred for the glow, which keeps it cheap on a wall tablet
      const Q = 3;
      if (!s.fl || s.fl.width !== Math.ceil(b.w / Q) || s.fl.height !== Math.ceil(b.h / Q)) s.fl = offscreen(Math.ceil(b.w / Q), Math.ceil(b.h / Q));
      const fx = s.fl.getContext('2d');
      fx.globalCompositeOperation = 'source-over'; fx.globalAlpha = 1; fx.clearRect(0, 0, s.fl.width, s.fl.height);
      fx.globalCompositeOperation = 'lighter';
      for (const p of s.p) {
        const a = p.life / p.max; if (a >= 1) continue;
        const tint = Math.min(4, Math.floor(Math.pow(a, 0.7 + (p.hot || 0) * 0.8) * 5.2)), r = p.r * (1 - a * 0.6) / Q, al = (a < 0.12 ? a / 0.12 : 1 - Math.pow(a, 1.6)) * (0.13 + a * 0.16);
        fx.globalAlpha = Math.max(0, al); fx.drawImage(flameSprites[tint], (p.x - b.x) / Q - r, (p.y - b.y) / Q - r * 1.25, r * 2, r * 2.5);
      }
      const drawFlames = (alpha, grow, clipH) => {
        const hh = clipH || b.h, ww = b.w * grow, xx = b.x - (ww - b.w) / 2;
        ctx.globalAlpha = alpha;
        ctx.drawImage(s.fl, 0, 0, s.fl.width, s.fl.height * (hh / b.h), xx, b.y - (hh * grow - hh), ww, hh * grow);
      };
      for (const p of s.p) {
        p.life += dt;
        const turb = Math.sin(p.y * 0.018 / scale + t * 3.1 + p.ph) * Math.cos(p.x * 0.011 / scale - t * 1.7);
        p.vx += (turb * 260 * scale - p.vx * 1.6 + ((f.x + f.w / 2) - p.x) * 0.9) * dt;  // swirl, drag, and a pull to the middle (the draft)
        p.vy -= 60 * scale * dt;                                                          // buoyancy
        p.x += p.vx * dt; p.y += p.vy * dt;
      }
      s.p = s.p.filter(p => p.life < p.max);
      ctx.save(); ctx.beginPath(); ctx.rect(b.x, b.y, b.w, b.h); ctx.clip();
      try { ctx.filter = 'blur(14px)'; } catch (e) {}
      drawFlames(0.45, 1.08);                // glow around the flames
      try { ctx.filter = 'none'; } catch (e) {}
      drawFlames(1, 1);                      // the flames themselves (enlarged, so soft-edged)
      ctx.restore();
      ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
      if (!P) {  // painted logs, coals and embers (a photo has its own)
      ctx.globalCompositeOperation = 'lighter';
      for (const c of s.coals || []) {  // coals in the ash
        const k = 0.5 + 0.5 * Math.sin(t * 0.9 + c.ph) * (0.7 + music.bass * 0.6), gr = ctx.createRadialGradient(c.x, c.y, 0, c.x, c.y, c.r * 3);
        gr.addColorStop(0, `rgba(255,${120 + k * 80},40,${0.5 + k * 0.5})`); gr.addColorStop(1, 'rgba(255,60,0,0)'); ctx.fillStyle = gr; ctx.fillRect(c.x - c.r * 3, c.y - c.r * 3, c.r * 6, c.r * 6);
      }
      ctx.globalCompositeOperation = 'source-over';
      ctx.drawImage(s.logs, 0, 0, w, h);
      ctx.globalCompositeOperation = 'lighter';
      if (s.ember) {  // the cracks in the charred bark breathe with the fire, and with the music
        ctx.globalAlpha = Math.min(0.85, 0.35 + 0.2 * Math.sin(t * 1.3) + music.level * 0.3 + (s.flare || 0) * 0.2); ctx.drawImage(s.ember, 0, 0, w, h); ctx.globalAlpha = 1;
      }
      ctx.save(); ctx.beginPath(); ctx.rect(b.x, b.y, b.w, s.fuel[0].y - b.y + 6 * scale); ctx.clip();  // flames licking up in front of the top log
      drawFlames(0.5, 1);
      ctx.restore();
      }
      for (let k = music.beat ? 6 : 0; k > 0; k--) s.sparks.push({ x: f.x + f.w * rnd(0.35, 0.65), y: s.fuel[0].y - f.h * 0.15, vx: rnd(-40, 40), vy: rnd(-220, -110), life: 1 });  // a beat cracks the fire
      if (Math.random() < 0.04 + music.bass * 0.2) s.sparks.push({ x: f.x + f.w * rnd(0.3, 0.7), y: s.fuel[0].y - f.h * 0.2, vx: rnd(-20, 20), vy: rnd(-140, -60), life: 1 });
      ctx.globalAlpha = 1;
      for (const p of s.sparks) { p.vx += rnd(-40, 40) * dt; p.x += p.vx * dt; p.y += p.vy * dt; p.life -= dt * 0.7; ctx.fillStyle = `rgba(255,${170 + 60 * p.life},90,${Math.max(0, p.life)})`; ctx.fillRect(p.x, p.y, 1.6, 1.6); }
      s.sparks = s.sparks.filter(p => p.life > 0 && p.y > b.y);
      ctx.globalCompositeOperation = 'source-over';
      if (P) {
        const pts = plateLights(P); if (pts.length) twinkle(env, view, pts);
        filmLook(env);
      } else {
        if (s.xmas && s.bulbs) mantelLights(env);
        const vg = ctx.createRadialGradient(w / 2, h / 2, Math.min(w, h) * 0.35, w / 2, h / 2, Math.max(w, h) * 0.75);
        vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, 'rgba(0,0,0,.55)'); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
      }
    } }); }
  fireplace('fireplace', 'Fireplace', false);
  fireplace('fireplace-xmas', 'Christmas Fireplace', true);

  // ---------------------------------------------------------------- Christmas tree (realistic)
  // A fir painted once from thousands of needle strokes in layered greens (back branches darker),
  // with shaded glass ornaments, presents and a warm room; only the lights and the star move.
  function paintTree(env) {
    const { w, h } = env, s = env.state, c = offscreen(w, h), g = c.getContext('2d');
    const floorY = h * 0.88;
    g.drawImage(texture(w, floorY, 3, (x, y) => { const v = 0.8 + (fbm(N2, x * 0.006, y * 0.006, 4) - 0.5) * 0.25; return [74 * v, 52 * v, 40 * v]; }), 0, 0, w, floorY);  // plaster
    const lamp = g.createRadialGradient(w * 0.5, h * 0.4, 10, w * 0.5, h * 0.45, Math.max(w, h) * 0.75);
    lamp.addColorStop(0, 'rgba(255,190,120,.18)'); lamp.addColorStop(0.6, 'rgba(0,0,0,.35)'); lamp.addColorStop(1, 'rgba(0,0,0,.8)'); g.fillStyle = lamp; g.fillRect(0, 0, w, floorY);
    g.drawImage(texture(w, h - floorY, 2, (x, y) => {  // floorboards with grain, a seam every so often
      const board = Math.floor(x / (w * 0.16) + Math.floor(y / 30) * 0.5), seam = (x % (w * 0.16)) < 2 ? 0.55 : 1, c0 = woodColor(x + board * 400, y * 3, 1.2, [96, 62, 38]);
      return [c0[0] * seam, c0[1] * seam, c0[2] * seam];
    }), 0, floorY, w, h - floorY);
    const fl = g.createLinearGradient(0, floorY, 0, h); fl.addColorStop(0, 'rgba(0,0,0,.55)'); fl.addColorStop(0.3, 'rgba(0,0,0,.15)'); fl.addColorStop(1, 'rgba(0,0,0,.5)'); g.fillStyle = fl; g.fillRect(0, floorY, w, h - floorY);
    g.fillStyle = '#2a1c14'; g.fillRect(0, floorY - h * 0.03, w, h * 0.03); g.fillStyle = 'rgba(255,220,180,.08)'; g.fillRect(0, floorY - h * 0.03, w, 2);  // baseboard
    for (let i = 0; i < 40; i++) {  // soft out-of-focus lights far behind
      const x = Math.random() * w, y = Math.random() * h * 0.7, r = rnd(10, 40), b = g.createRadialGradient(x, y, 0, x, y, r);
      b.addColorStop(0, `rgba(255,${170 + Math.random() * 60},90,.10)`); b.addColorStop(1, 'rgba(255,180,90,0)'); g.fillStyle = b; g.fillRect(x - r, y - r, r * 2, r * 2);
    }
    { // a window onto the snowy night, top left (Santa sometimes flies past it)
      const W0 = s.win = { x: w * 0.05, y: h * 0.1, w: Math.min(w * 0.2, h * 0.34), h: Math.min(w * 0.2, h * 0.34) * 1.3 };
      const sky = g.createLinearGradient(0, W0.y, 0, W0.y + W0.h); sky.addColorStop(0, '#0b1a38'); sky.addColorStop(1, '#2a3f66');
      g.fillStyle = sky; g.fillRect(W0.x, W0.y, W0.w, W0.h);
      for (let i = 0; i < 25; i++) { g.fillStyle = `rgba(255,255,255,${rnd(0.3, 0.9)})`; g.fillRect(W0.x + Math.random() * W0.w, W0.y + Math.random() * W0.h * 0.6, 1.2, 1.2); }
      const mx = W0.x + W0.w * 0.72, my = W0.y + W0.h * 0.22, mr = W0.w * 0.1, moon = g.createRadialGradient(mx, my, 0, mx, my, mr * 3);
      moon.addColorStop(0, 'rgba(255,250,230,1)'); moon.addColorStop(0.33, 'rgba(255,250,230,.95)'); moon.addColorStop(0.36, 'rgba(255,250,230,.15)'); moon.addColorStop(1, 'rgba(255,250,230,0)');
      g.fillStyle = moon; g.fillRect(mx - mr * 3, my - mr * 3, mr * 6, mr * 6);
      g.fillStyle = '#dfe6f2'; g.beginPath(); g.moveTo(W0.x, W0.y + W0.h); g.quadraticCurveTo(W0.x + W0.w * 0.4, W0.y + W0.h * 0.82, W0.x + W0.w, W0.y + W0.h * 0.9); g.lineTo(W0.x + W0.w, W0.y + W0.h); g.fill();  // snowy hill
      g.strokeStyle = '#3a2516'; g.lineWidth = Math.max(4, W0.w * 0.05); g.strokeRect(W0.x, W0.y, W0.w, W0.h);
      g.lineWidth = Math.max(2, W0.w * 0.025); g.beginPath(); g.moveTo(W0.x + W0.w / 2, W0.y); g.lineTo(W0.x + W0.w / 2, W0.y + W0.h); g.moveTo(W0.x, W0.y + W0.h / 2); g.lineTo(W0.x + W0.w, W0.y + W0.h / 2); g.stroke();
      g.fillStyle = 'rgba(0,0,0,.35)'; g.fillRect(W0.x - 6, W0.y + W0.h + 2, W0.w + 12, 8);
    }
    const floor = h * 0.93;
    const cx = w / 2, top = h * 0.1, bot = h * 0.86, H = bot - top, half = Math.min(w * 0.3, H * 0.42);
    s.tree = { cx, top, bot, H, half };
    { // velvet tree skirt with folds, then the trunk
      const ky = bot + H * 0.04, kr = half * 1.05, sk = g.createRadialGradient(cx, ky - kr * 0.1, kr * 0.1, cx, ky, kr);
      sk.addColorStop(0, '#5a0d14'); sk.addColorStop(0.8, '#8c1520'); sk.addColorStop(1, '#3a070c');
      g.fillStyle = sk; g.beginPath(); g.ellipse(cx, ky, kr, kr * 0.16, 0, 0, TAU); g.fill();
      for (let i = 0; i < 14; i++) { const a = (i / 14) * Math.PI, fx = cx + Math.cos(a) * kr * 0.95; g.strokeStyle = 'rgba(0,0,0,.25)'; g.lineWidth = 3; g.beginPath(); g.moveTo(cx + Math.cos(a) * kr * 0.3, ky); g.lineTo(fx, ky + Math.sin(a) * kr * 0.15); g.stroke(); }
      g.fillStyle = '#efe8dc'; g.beginPath(); g.ellipse(cx, ky + kr * 0.16 - 3, kr * 0.97, 4, 0, 0, Math.PI); g.fill();  // fur trim
    }
    const bark = g.createLinearGradient(cx - half * 0.06, 0, cx + half * 0.06, 0); bark.addColorStop(0, '#1e120a'); bark.addColorStop(0.5, '#4a2c18'); bark.addColorStop(1, '#1e120a');
    g.fillStyle = bark; g.fillRect(cx - half * 0.06, bot - H * 0.04, half * 0.12, H * 0.08);  // trunk
    // branches in tiers, back (dark) to front (light)
    for (const layer of [0, 1, 2]) {
      const tiers = 26;
      for (let i = 0; i < tiers; i++) {
        const k = (i + Math.random() * 0.6) / tiers, y = top + H * (0.04 + k * 0.9), reach = half * (0.08 + k * 0.95) * rnd(0.85, 1.05);
        const sprays = 3 + Math.round(k * 5);
        for (let j = 0; j < sprays; j++) {
          const side = j % 2 ? 1 : -1, len = reach * rnd(0.55, 1), droop = len * rnd(0.12, 0.3), sy = y + rnd(-4, 4);
          const n = Math.round(len / 1.8);
          for (let q = 0; q < n; q++) {  // needles along the branch, swept outward and down
            const u = q / n, bx = cx + side * len * u, by = sy + droop * u * u;
            const L = rnd(5, 11) * (1 - u * 0.4), light = [16, 24, 32][layer] + Math.random() * 12 + (side < 0 ? -3 : 3);
            g.strokeStyle = `hsl(${rnd(128, 148)},${rnd(35, 55)}%,${light * (0.75 + 0.25 * (1 - k))}%)`; g.lineWidth = 1.1;
            for (const a of [-0.9, 0.9]) { const ang = Math.atan2(droop * 2 * u, side * len) + a * rnd(0.5, 1); g.beginPath(); g.moveTo(bx, by); g.lineTo(bx + Math.cos(ang) * L * side, by + Math.abs(Math.sin(ang)) * L * 0.8 + 1); g.stroke(); }
          }
        }
      }
    }
    // shading: darker toward the edges and bottom, so it reads as round
    const sh = g.createRadialGradient(cx - half * 0.2, top + H * 0.45, half * 0.1, cx, top + H * 0.55, half * 1.3);
    sh.addColorStop(0, 'rgba(0,0,0,0)'); sh.addColorStop(1, 'rgba(0,0,0,.45)');
    g.save(); g.globalCompositeOperation = 'source-atop'; g.fillStyle = sh; g.fillRect(0, 0, w, h); g.restore();
    // gold tinsel garland: swags across the tree, made of short glinting strands
    for (let sw = 0; sw < 5; sw++) {
      const k0 = 0.2 + sw * 0.16, y0 = top + H * k0, reach = half * (0.15 + k0 * 0.9), sag = H * 0.05;
      for (let u = 0; u <= 1; u += 0.004) {
        const x = cx - reach + reach * 2 * u, y = y0 + Math.sin(u * Math.PI) * sag + (u - 0.5) * H * 0.06;
        for (let j = 0; j < 3; j++) {
          const a = rnd(0, TAU), l = rnd(2, 6), b = rnd(0.5, 1);
          g.strokeStyle = `rgba(${230 * b + 25},${190 * b + 20},${90 * b},${rnd(0.5, 0.95)})`; g.lineWidth = 1;
          g.beginPath(); g.moveTo(x, y); g.lineTo(x + Math.cos(a) * l, y + Math.sin(a) * l + 2); g.stroke();
        }
      }
    }
    // glass ornaments: shaded spheres with a soft window reflection, a dark rim and a metal cap
    const cols = [['#d0202a', '#4a070c'], ['#e0b034', '#5b3d08'], ['#cfd4dc', '#4c525c'], ['#2558b8', '#0a1a40'], ['#2e8a46', '#0a2a14']];
    for (let i = 0; i < 30; i++) {
      const k = rnd(0.15, 0.95), y = top + H * k, x = cx + (Math.random() - 0.5) * half * 1.6 * k, r = rnd(6, 11) * (0.7 + k * 0.5), [c1, c2] = cols[i % cols.length];
      g.fillStyle = 'rgba(0,0,0,.35)'; g.beginPath(); g.ellipse(x + r * 0.3, y + r * 0.6, r * 0.9, r * 0.5, 0, 0, TAU); g.fill();  // shadow on the needles
      const o = g.createRadialGradient(x - r * 0.3, y - r * 0.35, r * 0.05, x, y, r);
      o.addColorStop(0, c1); o.addColorStop(0.7, c1); o.addColorStop(1, c2); g.fillStyle = o; g.beginPath(); g.arc(x, y, r, 0, TAU); g.fill();
      g.fillStyle = 'rgba(255,255,255,.75)'; g.beginPath(); g.ellipse(x - r * 0.38, y - r * 0.4, r * 0.18, r * 0.12, -0.6, 0, TAU); g.fill();  // highlight
      g.fillStyle = 'rgba(255,220,170,.25)'; g.beginPath(); g.ellipse(x + r * 0.35, y + r * 0.4, r * 0.25, r * 0.12, 0.5, 0, TAU); g.fill();  // warm bounce light
      const cap = g.createLinearGradient(x - r * 0.25, 0, x + r * 0.25, 0); cap.addColorStop(0, '#6b5a2c'); cap.addColorStop(0.5, '#f0dc94'); cap.addColorStop(1, '#6b5a2c');
      g.fillStyle = cap; g.fillRect(x - r * 0.22, y - r * 1.12, r * 0.44, r * 0.26);
    }
    // presents: boxes in three-quarter view, patterned wrapping paper lit from the tree, ribbons and bows
    const paper = (kind, c1, c2) => {
      const t0 = offscreen(24, 24), pg = t0.getContext('2d'); pg.fillStyle = c1; pg.fillRect(0, 0, 24, 24); pg.fillStyle = c2;
      if (kind === 'stripes') for (let i = -24; i < 48; i += 8) { pg.beginPath(); pg.moveTo(i, 0); pg.lineTo(i + 4, 0); pg.lineTo(i + 28, 24); pg.lineTo(i + 24, 24); pg.fill(); }
      else if (kind === 'dots') for (const [dx, dy] of [[6, 6], [18, 18]]) { pg.beginPath(); pg.arc(dx, dy, 2.6, 0, TAU); pg.fill(); }
      else { pg.globalAlpha = 0.5; pg.fillRect(0, 9, 24, 6); pg.fillRect(9, 0, 6, 24); }
      return g.createPattern(t0, 'repeat');
    };
    const present = (x, bw, bh, bd, pat, rib) => {
      const y = floor, dx = bd * 0.7, dy = bd * 0.45;
      const sh = g.createRadialGradient(x + bw / 2 + dx / 2, y + 2, 2, x + bw / 2 + dx / 2, y + 2, bw * 0.9); sh.addColorStop(0, 'rgba(0,0,0,.55)'); sh.addColorStop(1, 'rgba(0,0,0,0)');
      g.fillStyle = sh; g.fillRect(x - bw * 0.3, y - bw * 0.2, bw * 1.8, bw * 0.5);
      const face = (pts, shade) => {
        g.beginPath(); g.moveTo(pts[0][0], pts[0][1]); for (const p of pts.slice(1)) g.lineTo(p[0], p[1]); g.closePath();
        g.fillStyle = pat; g.fill(); g.fillStyle = shade; g.fill();
      };
      const front = [[x, y - bh], [x + bw, y - bh], [x + bw, y], [x, y]], side = [[x + bw, y - bh], [x + bw + dx, y - bh - dy], [x + bw + dx, y - dy], [x + bw, y]], topF = [[x, y - bh], [x + dx, y - bh - dy], [x + bw + dx, y - bh - dy], [x + bw, y - bh]];
      const fg = g.createLinearGradient(x, y - bh, x, y); fg.addColorStop(0, 'rgba(255,230,190,.12)'); fg.addColorStop(1, 'rgba(0,0,0,.35)');
      face(front, fg); face(side, 'rgba(0,0,0,.45)'); face(topF, 'rgba(255,235,200,.2)');
      // ribbon: down the front and side, across the top both ways
      const rw = Math.min(bw, bd) * 0.12, rg = (x0, y0, x1, y1) => { const r0 = g.createLinearGradient(x0, y0, x1, y1); r0.addColorStop(0, rib); r0.addColorStop(0.5, '#fff8'); r0.addColorStop(1, rib); return r0; };
      g.fillStyle = rib; g.fillRect(x + bw / 2 - rw / 2, y - bh, rw, bh);
      g.fillStyle = 'rgba(0,0,0,.35)'; g.beginPath(); g.moveTo(x + bw, y - bh * 0.5 - rw / 2); g.lineTo(x + bw + dx, y - bh * 0.5 - rw / 2 - dy); g.lineTo(x + bw + dx, y - bh * 0.5 + rw / 2 - dy); g.lineTo(x + bw, y - bh * 0.5 + rw / 2); g.closePath();
      g.save(); g.fillStyle = rib; g.fill(); g.fillStyle = 'rgba(0,0,0,.35)'; g.fill(); g.restore();
      g.fillStyle = rib; g.fillRect(x, y - bh * 0.5 - rw / 2, bw, rw);
      g.beginPath(); g.moveTo(x + bw / 2 - rw / 2, y - bh); g.lineTo(x + bw / 2 - rw / 2 + dx, y - bh - dy); g.lineTo(x + bw / 2 + rw / 2 + dx, y - bh - dy); g.lineTo(x + bw / 2 + rw / 2, y - bh); g.closePath(); g.fill();
      g.beginPath(); g.moveTo(x, y - bh - 0); g.moveTo(x + dx / 2 - rw * 0.3, y - bh - dy / 2); g.lineTo(x + bw + dx / 2 - rw * 0.3, y - bh - dy / 2); g.lineTo(x + bw + dx / 2 + rw * 0.3, y - bh - dy / 2 + rw * 0.3); g.lineTo(x + dx / 2 + rw * 0.3, y - bh - dy / 2 + rw * 0.3); g.closePath(); g.fill();
      // bow: two loops and tails, shaded
      const bx = x + bw / 2 + dx / 2, by = y - bh - dy / 2, L0 = Math.min(bw, bd) * 0.32;
      for (const sd of [-1, 1]) {
        g.fillStyle = rg(bx, by - L0, bx + sd * L0, by); g.beginPath(); g.moveTo(bx, by);
        g.bezierCurveTo(bx + sd * L0 * 1.3, by - L0 * 1.1, bx + sd * L0 * 1.5, by - L0 * 0.1, bx, by); g.fill();
        g.strokeStyle = 'rgba(0,0,0,.3)'; g.lineWidth = 1; g.stroke();
        g.fillStyle = rib; g.beginPath(); g.moveTo(bx, by); g.lineTo(bx + sd * L0 * 0.7, by + L0 * 0.6); g.lineTo(bx + sd * L0 * 0.45, by + L0 * 0.65); g.closePath(); g.fill();
      }
      g.fillStyle = rib; g.beginPath(); g.arc(bx, by, rw * 0.7, 0, TAU); g.fill();
    };
    present(cx - half * 1.05, half * 0.5, H * 0.1, half * 0.3, paper('stripes', '#8e1520', '#e9dcc0'), '#d9b44a');
    present(cx + half * 0.3, half * 0.55, H * 0.13, half * 0.32, paper('dots', '#163f5c', '#e8e3d6'), '#c9ced6');
    present(cx - half * 0.35, half * 0.4, H * 0.075, half * 0.26, paper('plaid', '#25502a', '#c81d25'), '#c81d25');
    s.bg = c;
    // light positions on the front of the tree, in loose spirals
    s.lights = [];
    for (let i = 0; i < 110; i++) {
      const k = Math.pow(Math.random(), 0.8), y = top + H * (0.06 + k * 0.86), spread = half * (0.08 + k * 0.95);
      s.lights.push({ x: cx + (Math.random() - 0.5) * 2 * spread * 0.9, y, ph: Math.random() * TAU, sp: rnd(0.4, 1.1), warm: Math.random() < 0.7,
        band: Math.min(7, Math.floor((1 - k) * 8)), hk: k });  // bass at the bottom, treble at the top
    }
  }
  function treePlate(env, P) {  // a photo of a lit tree: dark room, its own bulbs twinkling with the music
    const { ctx, w, h, music, t } = env, s = env.state, view = plateView(env, P), m = P.meta, c = view.rect(m.lightsIn || [0.25, 0.1, 0.5, 0.8]);
    lightPlate(env, P, view, [{ x: c.x + c.w / 2, y: c.y + c.h * 0.6, r: Math.max(w, h) * (0.45 + music.level * 0.3), k: 0.5 + music.level * 0.45 }], m.ambient ?? 0.45, '255,190,120');
    twinkle(env, view, plateLights(P));
    if (m.star) {
      const [x, y] = view.at(m.star[0], m.star[1]), sk = 0.6 + 0.15 * Math.sin(t * 1.3) + music.level * 0.9, r = view.h * 0.08 * sk, g = ctx.createRadialGradient(x, y, 0, x, y, r);
      g.addColorStop(0, 'rgba(255,235,170,.85)'); g.addColorStop(1, 'rgba(255,200,90,0)');
      ctx.globalCompositeOperation = 'lighter'; ctx.fillStyle = g; ctx.fillRect(x - r, y - r, r * 2, r * 2); ctx.globalCompositeOperation = 'source-over';
    }
    s.win = view.rect(m.window) || null;  // the sky Santa crosses, if the photo has a window
    filmLook(env);
  }
  V.register({ id: 'xmas-tree', name: 'Christmas Tree', author: 'Shantyman',
    init(env) { paintTree(env); env.state.waves = []; env.state.sparkles = []; },
    resize(env) { paintTree(env); },
    frame(env) {
      const P0 = plate('xmas-tree'); if (P0) return treePlate(env, P0);
      const { ctx, w, h, music, t, dt } = env, s = env.state, T = s.tree;
      ctx.drawImage(s.bg, 0, 0, w, h);
      ctx.globalCompositeOperation = 'lighter';
      // The music drives the lights: each one follows the band for its height (bass low, treble high),
      // and every beat makes a scattering of lights all over the tree flash and glint.
      const sc = Math.min(1, Math.max(0.4, Math.min(w, h) / 700));  // light size follows the screen (small screens: smaller glows)
      if (!s.sparkles) s.sparkles = [];
      if (music.beat) { s.starKick = 1; for (const L of s.lights) if (Math.random() < 0.14) L.flare = 1; }
      s.starKick = Math.max(0, (s.starKick || 0) - dt * 2);
      for (const L of s.lights) {  // each light: a small hot core and a soft glow
        L.flare = Math.max(0, (L.flare || 0) - dt * 2.6);
        const band = music.bands[L.band] || 0;
        const k = 0.35 + 0.2 * Math.sin(t * L.sp + L.ph) + band * 0.9 + L.flare * 0.8;
        if (L.flare > 0.9 && Math.random() < 0.35) s.sparkles.push({ x: L.x, y: L.y, life: 1 });
        const col = L.warm ? '255,190,110' : ['255,70,60', '80,170,255', '90,255,140'][(L.ph * 10 | 0) % 3];
        const r = 14 * k * sc, gl = ctx.createRadialGradient(L.x, L.y, 0, L.x, L.y, r);
        gl.addColorStop(0, `rgba(${col},${0.55 * k})`); gl.addColorStop(1, `rgba(${col},0)`);
        ctx.fillStyle = gl; ctx.fillRect(L.x - r, L.y - r, r * 2, r * 2);
        ctx.fillStyle = `rgba(255,250,235,${0.8 * k})`; ctx.beginPath(); ctx.arc(L.x, L.y, 1.6 * Math.max(0.6, sc), 0, TAU); ctx.fill();
      }
      for (const p of s.sparkles) {  // little star glints where the wave passed
        p.life -= dt * 1.8; const r = 9 * p.life * sc;
        ctx.strokeStyle = `rgba(255,255,240,${Math.max(0, p.life)})`; ctx.lineWidth = 1.2;
        ctx.beginPath(); ctx.moveTo(p.x - r, p.y); ctx.lineTo(p.x + r, p.y); ctx.moveTo(p.x, p.y - r); ctx.lineTo(p.x, p.y + r); ctx.stroke();
      }
      s.sparkles = s.sparkles.filter(p => p.life > 0);
      // star on top: swells with the music
      const sk = 0.6 + 0.15 * Math.sin(t * 1.3) + music.level * 0.9 + s.starKick * 0.2, sg = ctx.createRadialGradient(T.cx, T.top, 0, T.cx, T.top, 60 * sk * sc);
      sg.addColorStop(0, 'rgba(255,230,150,.9)'); sg.addColorStop(1, 'rgba(255,200,90,0)'); ctx.fillStyle = sg; const sr = 62 * sk * sc; ctx.fillRect(T.cx - sr, T.top - sr, sr * 2, sr * 2);
      ctx.globalCompositeOperation = 'source-over';
      ctx.save(); ctx.translate(T.cx, T.top); const st = ctx.createLinearGradient(-18, -18, 18, 18); st.addColorStop(0, '#fff3c0'); st.addColorStop(0.5, '#e8b83a'); st.addColorStop(1, '#8a6414');
      ctx.fillStyle = st; ctx.beginPath(); for (let i = 0; i < 10; i++) { const a = (i / 10) * TAU - Math.PI / 2, r = i % 2 ? 8 : 20; ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r); } ctx.fill(); ctx.restore();
      const vg = ctx.createRadialGradient(w / 2, h / 2, Math.min(w, h) * 0.35, w / 2, h / 2, Math.max(w, h) * 0.75);
      vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, 'rgba(0,0,0,.5)'); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
    } });

  // ---------------------------------------------------------------- Menorah (realistic)
  // A polished brass menorah with wax candles; the right number lit for the night of Hanukkah
  // (all eight outside it), shamash in the middle. Flames sway with a little noise and light the metal.
  const HANUKKAH_FIRST_EVE = { 2025: [12, 14], 2026: [12, 4], 2027: [12, 24], 2028: [12, 12], 2029: [12, 1], 2030: [12, 20], 2031: [12, 9], 2032: [11, 27],
  2033: [12, 16], 2034: [12, 6], 2035: [12, 25], 2036: [12, 13], 2037: [12, 2], 2038: [12, 21], 2039: [12, 11], 2040: [11, 29],
  2041: [12, 17], 2042: [12, 7], 2043: [12, 26], 2044: [12, 14] };  // hebcal.com
  // Candles lit tonight: the first is lit at nightfall on the eve (taken as 5 pm); the count goes up
  // by one each evening to eight. In the weeks before, only the shamash is lit (waiting); after the
  // eighth night, and in years past the table, all eight.
  function hanukkahNight(now = new Date()) {
    for (const y of [now.getFullYear(), now.getFullYear() - 1]) {
      const e = HANUKKAH_FIRST_EVE[y]; if (!e) continue;
      const start = new Date(y, e[0] - 1, e[1], 17), n = Math.floor((now - start) / 864e5) + 1;
      if (n >= 1 && n <= 8) return n;
      if (n < 1 && n > -40) return 0;   // Hanukkah hasn't begun yet
      if (n > 8 && n < 40) return 8;    // just over
    }
    return 8;
  }
  function paintMenorah(env) {
    const { w, h } = env, s = env.state, c = offscreen(w, h), g = c.getContext('2d');
    const bg = g.createRadialGradient(w / 2, h * 0.4, 10, w / 2, h * 0.5, Math.max(w, h) * 0.8);
    bg.addColorStop(0, '#141a2c'); bg.addColorStop(1, '#04060c'); g.fillStyle = bg; g.fillRect(0, 0, w, h);
    const table = h * 0.86; const tg = g.createLinearGradient(0, table, 0, h); tg.addColorStop(0, '#2a1c12'); tg.addColorStop(1, '#0b0705');
    g.fillStyle = tg; g.fillRect(0, table, w, h - table);
    const cx = w / 2, span = Math.min(w * 0.82, h * 1.25), step = span / 8, arm = table - span * 0.36;
    const brass = (x0, x1) => { const b = g.createLinearGradient(x0, 0, x1, 0); b.addColorStop(0, '#5c3e12'); b.addColorStop(0.3, '#f2d27a'); b.addColorStop(0.5, '#b8862c'); b.addColorStop(0.75, '#ffe9a8'); b.addColorStop(1, '#5c3e12'); return b; };
    const lw = Math.max(4, span * 0.016);
    g.lineCap = 'round';
    const drop = (table - span * 0.08) - arm;  // the outer arm meets the stem just above the base
    for (let i = 1; i <= 4; i++) {  // arms: half-ellipses up from the stem, metal shaded across their width
      const rx = i * step, ry = drop * (0.25 + 0.75 * i / 4);
      g.strokeStyle = brass(cx - rx, cx + rx); g.lineWidth = lw; g.beginPath(); g.ellipse(cx, arm, rx, ry, 0, 0, Math.PI); g.stroke();
      g.strokeStyle = 'rgba(255,240,200,.35)'; g.lineWidth = lw * 0.25; g.beginPath(); g.ellipse(cx, arm, rx - lw * 0.2, ry - lw * 0.2, 0, 0.15, Math.PI - 0.15); g.stroke();
    }
    g.strokeStyle = brass(cx - lw, cx + lw); g.lineWidth = lw * 1.4; g.beginPath(); g.moveTo(cx, arm - span * 0.06); g.lineTo(cx, table - span * 0.05); g.stroke();
    g.fillStyle = brass(cx - span * 0.13, cx + span * 0.13);  // base
    g.beginPath(); g.moveTo(cx - span * 0.05, table - span * 0.06); g.lineTo(cx + span * 0.05, table - span * 0.06); g.lineTo(cx + span * 0.13, table); g.lineTo(cx - span * 0.13, table); g.closePath(); g.fill();
    // cups and candles
    const wax = '#efe6d2';  // ivory, the same for every candle
    s.candles = [];
    for (let i = -4; i <= 4; i++) {
      const x = cx + i * step, shamash = i === 0, cupY = shamash ? arm - span * 0.06 : arm, cw = span * 0.03, ch = span * 0.12;
      g.fillStyle = brass(x - cw, x + cw); g.beginPath(); g.ellipse(x, cupY, cw * 1.1, cw * 0.45, 0, 0, TAU); g.fill();
      const wg = g.createLinearGradient(x - cw / 2, 0, x + cw / 2, 0); wg.addColorStop(0, 'rgba(0,0,0,.35)'); wg.addColorStop(0.35, 'rgba(255,255,255,.25)'); wg.addColorStop(1, 'rgba(0,0,0,.4)');
      g.fillStyle = wax; g.fillRect(x - cw / 2, cupY - ch, cw, ch); g.fillStyle = wg; g.fillRect(x - cw / 2, cupY - ch, cw, ch);
      g.fillStyle = 'rgba(255,255,255,.5)'; g.beginPath(); g.ellipse(x, cupY - ch, cw / 2, cw * 0.18, 0, 0, TAU); g.fill();
      g.strokeStyle = '#1a1208'; g.lineWidth = 1.5; g.beginPath(); g.moveTo(x, cupY - ch); g.lineTo(x + 0.5, cupY - ch - span * 0.012); g.stroke();
      s.candles.push({ x, y: cupY - ch - span * 0.012, i, shamash, size: span * 0.05, ph: Math.random() * TAU });
    }
    s.bg = c; s.span = span;
  }
  V.register({ id: 'menorah', name: 'Menorah', author: 'Shantyman',
    init(env) { paintMenorah(env); env.state.night = hanukkahNight(); },
    resize(env) { paintMenorah(env); },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state;
      if (!s.nightAt || t - s.nightAt > 60) { s.nightAt = t; s.night = hanukkahNight(); }  // the count moves on at nightfall
      const P = plate('menorah'), M = P && P.meta.wicks && P, view = M && plateView(env, M);
      if (M) {  // the candles are where the photo's wicks are (left to right; the shamash marked)
        const sh = M.meta.shamash ?? 4; let n = 0;
        s.candles = M.meta.wicks.map(([u, v], idx) => {
          const [x, y] = view.at(u, v), shamash = idx === sh, i = shamash ? 0 : (n++ < 4 ? n - 5 : n - 4);
          return { x, y, i, shamash, size: (M.meta.flame || 0.05) * view.h, ph: (s.candles && s.candles[idx] && s.candles[idx].ph) || Math.random() * TAU };
        });
        s.span = view.h * 0.9;
      }
      // candles burn right to left from the shamash's view: tonight's are the rightmost n
      const order = [4, 3, 2, 1, -1, -2, -3, -4], lit = s.candles.filter(c => c.shamash || order.indexOf(c.i) < s.night);
      if (M) lightPlate(env, M, view, lit.map(c => ({ x: c.x, y: c.y - c.size * 0.4, r: s.span * 0.45, k: 0.45 + music.level * 0.3 })), M.meta.ambient ?? 0.28, '255,160,70');
      else ctx.drawImage(s.bg, 0, 0, w, h);
      ctx.globalCompositeOperation = 'lighter';
      for (const c of lit) {  // the warm light each flame throws on the metal and table
        const v = c.shamash ? music.level : music.bands[order.length - 1 - order.indexOf(c.i)] || 0, k = 0.7 + v * 0.7 + (s.jump || 0) * 0.3, r = s.span * 0.22 * k, gl = ctx.createRadialGradient(c.x, c.y - c.size * 0.4, 0, c.x, c.y - c.size * 0.4, r);
        gl.addColorStop(0, 'rgba(255,170,70,.28)'); gl.addColorStop(1, 'rgba(255,140,40,0)'); ctx.fillStyle = gl; ctx.fillRect(c.x - r, c.y - r, r * 2, r * 2);
      }
      // The music drives the flames: the eight candles are the eight bands (low on the left), the
      // shamash follows the overall level; louder = taller and brighter, a beat makes them all jump.
      if (music.beat) s.jump = 1;
      s.jump = Math.max(0, (s.jump || 0) - env.dt * 3);
      for (const c of lit) {
        const v = c.shamash ? music.level : music.bands[order.length - 1 - order.indexOf(c.i)] || 0, lift = 0.75 + v * 0.8 + s.jump * 0.25;
        const sway = Math.sin(t * 2.3 + c.ph) * (0.06 + v * 0.12) + Math.sin(t * 7.1 + c.ph * 2) * 0.05, hh = c.size * lift * (1 + 0.06 * Math.sin(t * 11 + c.ph)), ww = c.size * 0.26 * (0.9 + v * 0.3);
        ctx.save(); ctx.translate(c.x, c.y); ctx.rotate(sway);
        const body = ctx.createRadialGradient(0, -hh * 0.3, 0, 0, -hh * 0.35, hh * 0.8);
        body.addColorStop(0, 'rgba(255,255,240,1)'); body.addColorStop(0.35, 'rgba(255,214,120,.95)'); body.addColorStop(0.8, 'rgba(255,120,30,.4)'); body.addColorStop(1, 'rgba(255,80,0,0)');
        ctx.fillStyle = body; ctx.beginPath(); ctx.moveTo(0, -hh);
        ctx.bezierCurveTo(ww * 0.9, -hh * 0.55, ww, -hh * 0.1, 0, 0); ctx.bezierCurveTo(-ww, -hh * 0.1, -ww * 0.9, -hh * 0.55, 0, -hh); ctx.fill();
        const blue = ctx.createRadialGradient(0, -hh * 0.06, 0, 0, -hh * 0.06, ww * 0.7); blue.addColorStop(0, 'rgba(70,110,255,.55)'); blue.addColorStop(1, 'rgba(70,110,255,0)');
        ctx.fillStyle = blue; ctx.beginPath(); ctx.ellipse(0, -hh * 0.08, ww * 0.55, hh * 0.12, 0, 0, TAU); ctx.fill();
        ctx.restore();
      }
      ctx.globalCompositeOperation = 'source-over';
      if (M) filmLook(env);
    } });

  // ---------------------------------------------------------------- Hearts (Valentine's Day)
  V.register({ id: 'hearts', name: 'Hearts', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music } = env;
      const bg = ctx.createLinearGradient(0, 0, 0, h); bg.addColorStop(0, '#2a0614'); bg.addColorStop(1, '#5a0e2a'); ctx.fillStyle = bg; ctx.fillRect(0, 0, w, h);
      for (const it of drift(env, 40, (e, any) => ({ x: Math.random() * e.w, y: any ? Math.random() * e.h : e.h + 30, vy: rnd(-70, -25), r: rnd(8, 26), a: rnd(-0.3, 0.3), ph: Math.random() * TAU, hue: rnd(330, 360) }),
        (e, it) => { it.y += it.vy * e.dt * (1 + music.level); it.x += Math.sin(e.t * 0.8 + it.ph) * 20 * e.dt; })) {
        ctx.save(); ctx.translate(it.x, it.y); ctx.rotate(it.a); const r = it.r * (1 + (music.beat ? 0.15 : 0));
        ctx.fillStyle = `hsla(${it.hue},85%,62%,.85)`; ctx.shadowColor = ctx.fillStyle; ctx.shadowBlur = 12; heart(ctx, r); ctx.restore();
      }
    } });

  // ---------------------------------------------------------------- Shamrocks (St. Patrick's Day)
  V.register({ id: 'shamrocks', name: 'Shamrocks', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music } = env;
      const bg = ctx.createRadialGradient(w / 2, h / 2, 10, w / 2, h / 2, Math.max(w, h) * 0.7); bg.addColorStop(0, '#0f4a22'); bg.addColorStop(1, '#03170a');
      ctx.fillStyle = bg; ctx.fillRect(0, 0, w, h);
      for (const it of drift(env, 36, (e, any) => ({ x: Math.random() * e.w, y: any ? Math.random() * e.h : -30, vy: rnd(25, 60), r: rnd(10, 26), a: Math.random() * TAU, va: rnd(-1, 1), four: Math.random() < 0.08, l: rnd(35, 55) }),
        (e, it) => { it.y += it.vy * e.dt; it.a += it.va * e.dt * (1 + music.level * 2); })) {
        ctx.save(); ctx.translate(it.x, it.y); ctx.rotate(it.a); ctx.fillStyle = `hsl(${it.four ? 50 : 125},70%,${it.l}%)`; clover(ctx, it.r, it.four); ctx.restore();
      }
    } });

  // ---------------------------------------------------------------- Fireworks in red, white and blue (Fourth of July)
  V.register({ id: 'fireworks-usa', name: 'Fireworks (red, white & blue)', author: 'Shantyman',
    init(env) { env.state.p = []; env.state.next = 0; },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state, cols = ['255,60,60', '255,255,255', '80,130,255'];
      fade(env, 0.18, '4,6,20');
      if (music.beat || t > s.next) {
        s.next = t + 0.9 + Math.random();
        const x = w * rnd(0.15, 0.85), y = h * rnd(0.15, 0.55), c = cols[Math.floor(Math.random() * 3)], n = 70 + music.level * 120;
        for (let i = 0; i < n; i++) { const a = Math.random() * TAU, sp = rnd(0.3, 1.3) * Math.min(w, h) * (0.25 + music.bass * 0.4); s.p.push({ x, y, vx: Math.cos(a) * sp, vy: Math.sin(a) * sp, life: 1, c }); }
      }
      ctx.globalCompositeOperation = 'lighter';
      for (const p of s.p) {
        p.vy += h * 0.25 * env.dt; p.vx *= 0.985; p.vy *= 0.985; p.x += p.vx * env.dt; p.y += p.vy * env.dt; p.life -= env.dt * 0.6;
        ctx.fillStyle = `rgba(${p.c},${Math.max(0, p.life)})`; ctx.fillRect(p.x, p.y, 2.5, 2.5);
      }
      ctx.globalCompositeOperation = 'source-over';
      s.p = s.p.filter(p => p.life > 0);
    } });

  // ---------------------------------------------------------------- Jack-o'-lanterns (Halloween)
  V.register({ id: 'pumpkins', name: "Jack-o'-lanterns", author: 'Shantyman',
    init(env) { env.state.bats = Array.from({ length: 6 }, () => ({ x: Math.random(), y: rnd(0.1, 0.45), v: rnd(0.04, 0.1), ph: Math.random() * TAU })); },
    frame(env) {
      const { ctx, w, h, music, t } = env, ground = h * 0.84;
      const sky = ctx.createLinearGradient(0, 0, 0, h); sky.addColorStop(0, '#0b0518'); sky.addColorStop(1, '#2a0f3a'); ctx.fillStyle = sky; ctx.fillRect(0, 0, w, h);
      ctx.fillStyle = '#f3ecd0'; ctx.shadowColor = '#f3ecd0'; ctx.shadowBlur = 30; ctx.beginPath(); ctx.arc(w * 0.8, h * 0.2, Math.min(w, h) * 0.08, 0, TAU); ctx.fill(); ctx.shadowBlur = 0;  // moon
      ctx.fillStyle = '#000'; for (const b of env.state.bats) {  // bats
        b.x = (b.x + b.v * env.dt) % 1.1; const x = b.x * w, y = b.y * h + Math.sin(t * 2 + b.ph) * 10, f = Math.sin(t * 12 + b.ph) * 6;
        ctx.beginPath(); ctx.moveTo(x, y); ctx.quadraticCurveTo(x - 10, y - 8 - f, x - 20, y); ctx.quadraticCurveTo(x - 10, y - 2, x, y + 3); ctx.quadraticCurveTo(x + 10, y - 2, x + 20, y); ctx.quadraticCurveTo(x + 10, y - 8 - f, x, y); ctx.fill();
      }
      ctx.fillStyle = '#120818'; ctx.fillRect(0, ground, w, h - ground);
      const n = 3, r = Math.min(w / (n * 3), h * 0.12);
      for (let i = 0; i < n; i++) {
        const x = w * (0.25 + i * 0.25), y = ground - r * 0.8, k = 0.6 + 0.4 * Math.sin(t * 6 + i * 2) * (0.7 + music.level * 0.6);
        ctx.fillStyle = '#d8660f'; ctx.beginPath(); ctx.ellipse(x, y, r * 1.2, r, 0, 0, TAU); ctx.fill();               // pumpkin
        ctx.strokeStyle = '#9c4508'; ctx.lineWidth = 2; for (const dx of [-0.5, 0, 0.5]) { ctx.beginPath(); ctx.ellipse(x + dx * r, y, r * 0.45, r, 0, 0, TAU); ctx.stroke(); }
        ctx.fillStyle = '#3d6b1e'; ctx.fillRect(x - r * 0.08, y - r * 1.2, r * 0.16, r * 0.3);                          // stem
        ctx.fillStyle = `rgba(255,${190 + 50 * k},60,${0.7 + 0.3 * k})`; ctx.shadowColor = '#ffb03a'; ctx.shadowBlur = 25 * k;  // carved face, lit
        for (const sx of [-1, 1]) { ctx.beginPath(); ctx.moveTo(x + sx * r * 0.45, y - r * 0.4); ctx.lineTo(x + sx * r * 0.2, y - r * 0.05); ctx.lineTo(x + sx * r * 0.7, y - r * 0.05); ctx.fill(); }
        ctx.beginPath(); ctx.moveTo(x - r * 0.65, y + r * 0.25);
        for (let j = 0; j <= 6; j++) ctx.lineTo(x - r * 0.65 + j * r * 0.217, y + r * (j % 2 ? 0.25 : 0.45));
        ctx.lineTo(x + r * 0.65, y + r * 0.25); ctx.quadraticCurveTo(x, y + r * 0.75, x - r * 0.65, y + r * 0.25); ctx.fill();
        ctx.shadowBlur = 0;
      }
    } });

  // ---------------------------------------------------------------- Falling leaves (Thanksgiving, autumn)
  V.register({ id: 'leaves', name: 'Autumn Leaves', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music } = env;
      const bg = ctx.createLinearGradient(0, 0, 0, h); bg.addColorStop(0, '#2b1607'); bg.addColorStop(1, '#5a2b0c'); ctx.fillStyle = bg; ctx.fillRect(0, 0, w, h);
      for (const it of drift(env, 45, (e, any) => ({ x: Math.random() * e.w, y: any ? Math.random() * e.h : -30, vy: rnd(30, 70), r: rnd(9, 22), a: Math.random() * TAU, va: rnd(-1.5, 1.5), ph: Math.random() * TAU, hue: rnd(10, 48), l: rnd(38, 55) }),
        (e, it) => { it.y += it.vy * e.dt; it.x += Math.sin(e.t * 0.9 + it.ph) * 40 * e.dt * (1 + music.level); it.a += it.va * e.dt; })) {
        ctx.save(); ctx.translate(it.x, it.y); ctx.rotate(it.a); ctx.fillStyle = `hsl(${it.hue},80%,${it.l}%)`; leaf(ctx, it.r); ctx.restore();
      }
    } });
  // ================================================================ Surprises
  // Rare little scenes inside the seasonal effects: every few minutes, at random. Add ?eggs to the
  // display's address to see them every few seconds.
  const EGGS_FAST = /[?&]eggs\b/.test(location.search);
  function rare(env, key, minS, maxS, dur) {
    const e = (env.state.eggs = env.state.eggs || {}), f = EGGS_FAST ? 0.04 : 1;
    const q = e[key] || (e[key] = { next: env.t + rnd(minS, maxS) * f, at: -1, fired: false });
    if (q.at < 0 && env.t >= q.next) { q.at = env.t; q.fired = false; }
    if (q.at < 0) return null;
    const k = (env.t - q.at) / dur;
    if (k > 1) { q.at = -1; q.next = env.t + rnd(minS, maxS) * f; return null; }
    const first = !q.fired; q.fired = true;
    return { k, first };
  }
  function egg(id, fn) {
    const p = V.plugin && V.plugin(id); if (!p) return;
    const f = p.frame;
    p.frame = function (env) { f.call(this, env); const c = env.ctx; c.save(); try { fn(env); } catch (e) { console.warn('surprise', id, e); } c.restore(); };
  }
  const ease = k => k < 0.5 ? 2 * k * k : 1 - Math.pow(-2 * k + 2, 2) / 2;
  const inDecember = () => { const d = new Date(); return d.getMonth() === 11 && d.getDate() <= 25; };

  // Christmas tree: Santa's sleigh and reindeer across the moon in the window, Rudolph's nose glowing.
  function santa(ctx, x, y, sc, t) {
    ctx.save(); ctx.translate(x, y); ctx.scale(sc, sc); ctx.fillStyle = ctx.strokeStyle = '#070b16'; ctx.lineWidth = 1.1; ctx.lineCap = 'round';
    ctx.beginPath(); ctx.moveTo(0, 0); ctx.lineTo(18, 0); ctx.quadraticCurveTo(23, 0, 22, -6); ctx.lineTo(3, -6); ctx.quadraticCurveTo(-1, -6, 0, 0); ctx.fill();  // sleigh
    ctx.beginPath(); ctx.moveTo(-3, 3); ctx.lineTo(22, 3); ctx.quadraticCurveTo(26, 3, 25, -1); ctx.stroke();                                              // runner
    ctx.beginPath(); ctx.arc(8, -9, 3.3, 0, TAU); ctx.fill(); ctx.beginPath(); ctx.moveTo(5.5, -11); ctx.lineTo(9, -17); ctx.lineTo(11.5, -11); ctx.fill();  // Santa
    ctx.beginPath(); ctx.arc(16, -9, 4, 0, TAU); ctx.fill();                                                                                                // sack
    for (let i = 0; i < 4; i++) {
      const rx = 30 + i * 10, ry = -6 - i * 1.6 + Math.sin(t * 9 + i) * 0.8, leg = Math.sin(t * 14 + i * 1.3) * 2.2;
      ctx.beginPath(); ctx.ellipse(rx, ry, 4.2, 1.9, -0.1, 0, TAU); ctx.fill();
      ctx.beginPath(); ctx.moveTo(rx + 3, ry - 1); ctx.lineTo(rx + 5, ry - 4); ctx.stroke(); ctx.beginPath(); ctx.arc(rx + 5.6, ry - 4.6, 1.3, 0, TAU); ctx.fill();
      ctx.beginPath(); ctx.moveTo(rx + 5, ry - 5.7); ctx.lineTo(rx + 3.8, ry - 8.5); ctx.moveTo(rx + 6.2, ry - 5.7); ctx.lineTo(rx + 7.4, ry - 8.5); ctx.stroke();
      ctx.beginPath(); ctx.moveTo(rx - 2.5, ry + 1); ctx.lineTo(rx - 3.5 - leg, ry + 4.5); ctx.moveTo(rx + 2.5, ry + 1); ctx.lineTo(rx + 3.5 + leg, ry + 4.5); ctx.stroke();
    }
    ctx.beginPath(); ctx.moveTo(12, -8); ctx.lineTo(27, -6.5); ctx.stroke();  // reins
    const nx = 30 + 30 + 6.8, ny = -6 - 3 * 1.6 + Math.sin(t * 9 + 3) * 0.8 - 4.6;
    ctx.restore();
    const gx = x + nx * sc, gy = y + ny * sc, g = ctx.createRadialGradient(gx, gy, 0, gx, gy, 5 * sc);
    g.addColorStop(0, 'rgba(255,60,40,1)'); g.addColorStop(1, 'rgba(255,40,20,0)'); ctx.fillStyle = g; ctx.fillRect(gx - 5 * sc, gy - 5 * sc, 10 * sc, 10 * sc);
  }
  egg('xmas-tree', env => {
    const { ctx, t, dt } = env, s = env.state, W0 = s.win; if (!W0) return;
    ctx.beginPath(); ctx.rect(W0.x, W0.y, W0.w, W0.h); ctx.clip();
    s.wsnow = s.wsnow || Array.from({ length: 30 }, () => ({ x: Math.random(), y: Math.random(), v: rnd(0.05, 0.12) }));
    ctx.fillStyle = 'rgba(255,255,255,.8)';
    for (const f of s.wsnow) { f.y += f.v * dt; if (f.y > 1) { f.y = 0; f.x = Math.random(); } ctx.fillRect(W0.x + f.x * W0.w, W0.y + f.y * W0.h, 1.5, 1.5); }
    const e = rare(env, 'santa', 150, 420, 9);
    if (e) { const sc = W0.w / 150; santa(ctx, W0.x - 80 * sc + (W0.w + 100 * sc) * e.k, W0.y + W0.h * (0.5 - 0.28 * Math.sin(e.k * Math.PI)), sc, t); }
  });

  // Fireplace: now and then a log settles with a burst of sparks; in December, Santa's boots come
  // down the chimney, wiggle, and think better of it.
  const fireEgg = env => {
    const { ctx, t } = env, s = env.state, b = s.box, f = s.fire;
    const sh = rare(env, 'settle', 90, 240, 0.6);
    if (sh && sh.first) { s.flare = 1.6; for (let i = 0; i < 45; i++) s.sparks.push({ x: f.x + f.w * rnd(0.3, 0.7), y: s.fuel[0].y - 10, vx: rnd(-90, 90), vy: rnd(-320, -120), life: 1 }); }
    if (!inDecember()) return;
    const e = rare(env, 'boots', 360, 900, 5); if (!e) return;
    const k = e.k, down = k < 0.25 ? ease(k / 0.25) : k > 0.75 ? 1 - ease((k - 0.75) / 0.25) : 1, bw = b.w * 0.07, drop = b.h * 0.24 * down;
    ctx.beginPath(); ctx.rect(b.x, b.y, b.w, b.h); ctx.clip();
    for (const side of [-1, 1]) {
      const x = b.x + b.w / 2 + side * bw * 0.7 + Math.sin(t * 9 + side) * (k > 0.3 && k < 0.7 ? bw * 0.12 : 0), y = b.y - b.h * 0.08 + drop;
      ctx.fillStyle = '#8f1218'; ctx.fillRect(x - bw * 0.35, b.y - 10, bw * 0.7, y - b.y + 10);                     // trousers
      ctx.fillStyle = '#efeae0'; ctx.fillRect(x - bw * 0.45, y - bw * 0.25, bw * 0.9, bw * 0.3);                      // fur cuff
      ctx.fillStyle = '#111'; ctx.beginPath(); ctx.roundRect(x - bw * 0.38, y + bw * 0.05, bw * 0.76, bw * 0.75, bw * 0.12); ctx.fill();  // boot
      ctx.beginPath(); ctx.ellipse(x + side * bw * 0.25, y + bw * 0.78, bw * 0.55, bw * 0.2, 0, 0, TAU); ctx.fill();   // toe
    }
  };
  egg('fireplace', fireEgg);
  egg('fireplace-xmas', fireEgg);

  // Menorah: a dreidel spins across the table, slows, wobbles and falls on a letter.
  egg('menorah', env => {
    const { ctx, w, h, t } = env;
    const e = rare(env, 'dreidel', 200, 480, 7); if (!e) return;
    const k = e.k, table = h * 0.86, size = Math.min(w, h) * 0.09, travel = Math.min(1, k / 0.55);
    const x = w * 0.1 + w * 0.3 * (1 - Math.pow(1 - travel, 2)), spin = k < 0.7 ? 1 - k / 0.7 : 0, fall = k > 0.7 ? Math.min(1, (k - 0.7) / 0.08) : 0;
    const letters = ['נ', 'ג', 'ה', 'ש'], face = spin > 0 ? Math.floor(t * 25 * (0.2 + spin)) % 4 : 2;
    ctx.globalAlpha = k > 0.92 ? (1 - k) / 0.08 : 1;
    ctx.translate(x, table - size * 0.1); ctx.rotate(Math.sin(t * 8) * 0.25 * (1 - spin) * (1 - fall) + fall * 1.35);
    const wob = spin > 0 ? Math.abs(Math.cos(t * 30 * (0.2 + spin))) : 1;
    const body = ctx.createLinearGradient(-size / 2, 0, size / 2, 0); body.addColorStop(0, '#2a4f9a'); body.addColorStop(0.5, '#7fa8f0'); body.addColorStop(1, '#1d3a75');
    ctx.fillStyle = body; ctx.beginPath();
    ctx.moveTo(-size / 2 * wob, -size * 1.2); ctx.lineTo(size / 2 * wob, -size * 1.2); ctx.lineTo(size / 2 * wob, -size * 0.45); ctx.lineTo(0, 0); ctx.lineTo(-size / 2 * wob, -size * 0.45); ctx.closePath(); ctx.fill();
    ctx.fillStyle = '#c9a24a'; ctx.fillRect(-size * 0.07, -size * 1.55, size * 0.14, size * 0.38);  // handle
    ctx.fillStyle = '#f4e3a8'; ctx.font = `bold ${size * 0.6}px serif`; ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
    if (wob > 0.35) ctx.fillText(letters[face], 0, -size * 0.82);
  });

  // Jack-o'-lanterns: a witch on her broomstick crosses the moon; sometimes a ghost drifts by.
  egg('pumpkins', env => {
    const { ctx, w, h, t } = env;
    const wi = rare(env, 'witch', 120, 360, 6);
    if (wi) {
      const x = -w * 0.1 + w * 1.2 * wi.k, y = h * 0.2 + Math.sin(wi.k * Math.PI * 2) * h * 0.03, sc = Math.min(w, h) / 260;
      ctx.translate(x, y); ctx.scale(sc, sc); ctx.rotate(-0.12); ctx.fillStyle = ctx.strokeStyle = '#000'; ctx.lineWidth = 2;
      ctx.beginPath(); ctx.moveTo(-34, 4); ctx.lineTo(26, -2); ctx.stroke();                                         // broom handle
      ctx.beginPath(); ctx.moveTo(-34, 4); ctx.lineTo(-50, -4); ctx.lineTo(-52, 6); ctx.lineTo(-48, 14); ctx.closePath(); ctx.fill();  // bristles
      ctx.beginPath(); ctx.moveTo(-14, 2); ctx.lineTo(-4, -18); ctx.lineTo(6, 0); ctx.fill();                          // body and cloak
      ctx.beginPath(); ctx.arc(-3, -21, 4, 0, TAU); ctx.fill();                                                      // head
      ctx.beginPath(); ctx.moveTo(-11, -23); ctx.lineTo(5, -23); ctx.lineTo(-5, -40); ctx.fill();                      // hat
      ctx.beginPath(); ctx.moveTo(-14, 2); ctx.quadraticCurveTo(-24, -6 + Math.sin(t * 8) * 3, -30, -2); ctx.lineTo(-12, -6); ctx.fill();  // cloak in the wind
      return;
    }
    const gh = rare(env, 'ghost', 180, 480, 9);
    if (gh) {
      const x = w * 1.1 - w * 1.2 * gh.k, y = h * 0.55 + Math.sin(t * 1.5) * h * 0.04, r = Math.min(w, h) * 0.06;
      ctx.globalAlpha = Math.sin(gh.k * Math.PI) * 0.75; ctx.fillStyle = '#eef3ff'; ctx.shadowColor = '#cfe0ff'; ctx.shadowBlur = 25;
      ctx.beginPath(); ctx.arc(x, y, r, Math.PI, 0); ctx.lineTo(x + r, y + r * 1.4);
      for (let i = 0; i <= 6; i++) ctx.lineTo(x + r - (i / 6) * r * 2, y + r * 1.4 + (i % 2 ? -r * 0.25 : 0) + Math.sin(t * 6 + i) * r * 0.06);
      ctx.closePath(); ctx.fill(); ctx.shadowBlur = 0;
      ctx.fillStyle = '#1a1030'; ctx.beginPath(); ctx.ellipse(x - r * 0.35, y - r * 0.1, r * 0.12, r * 0.2, 0, 0, TAU); ctx.ellipse(x + r * 0.35, y - r * 0.1, r * 0.12, r * 0.2, 0, 0, TAU); ctx.fill();
      ctx.beginPath(); ctx.ellipse(x, y + r * 0.45, r * 0.15, r * 0.22, 0, 0, TAU); ctx.fill();
    }
  });

  // Fireworks: around New Year, now and then one bursts into the year in gold; on the Fourth's,
  // one bursts into a star.
  egg('fireworks', env => {
    const d = new Date(), md = (d.getMonth() + 1) * 100 + d.getDate();
    if (!(md >= 1226 || md <= 102)) return;
    const e = rare(env, 'year', 60, 180, 0.1); if (!e || !e.first) return;
    const year = String(d.getMonth() === 11 ? d.getFullYear() + 1 : d.getFullYear()), c = offscreen(220, 70), g = c.getContext('2d');
    g.fillStyle = '#fff'; g.font = 'bold 60px sans-serif'; g.textAlign = 'center'; g.textBaseline = 'middle'; g.fillText(year, 110, 38);
    const px = g.getImageData(0, 0, 220, 70).data, pts = [], sc = Math.min(env.w / 300, env.h / 140), ox = env.w / 2 - 110 * sc, oy = env.h * 0.35 - 35 * sc;
    for (let y = 0; y < 70; y += 3) for (let x = 0; x < 220; x += 3) if (px[(y * 220 + x) * 4 + 3] > 128) pts.push([ox + x * sc, oy + y * sc]);
    for (const [px2, py2] of pts) env.state.p.push({ x: px2, y: py2, vx: (Math.random() - 0.5) * 6, vy: (Math.random() - 0.5) * 6, life: 1.6, hue: 45 + Math.random() * 10, slow: true });
  });
  egg('fireworks-usa', env => {
    const e = rare(env, 'star', 50, 150, 0.1); if (!e || !e.first) return;
    const cx = env.w * rnd(0.3, 0.7), cy = env.h * rnd(0.25, 0.45), R = Math.min(env.w, env.h) * 0.22, pts = [];
    for (let i = 0; i < 10; i++) {  // a five-pointed star's outline, flying outward as it grows
      const a0 = (i / 10) * TAU - Math.PI / 2, a1 = ((i + 1) / 10) * TAU - Math.PI / 2, r0 = i % 2 ? 0.42 : 1, r1 = i % 2 ? 1 : 0.42;
      for (let j = 0; j < 14; j++) { const u = j / 14, x = Math.cos(a0) * r0 * (1 - u) + Math.cos(a1) * r1 * u, y = Math.sin(a0) * r0 * (1 - u) + Math.sin(a1) * r1 * u; pts.push([x, y]); }
    }
    for (const [x, y] of pts) env.state.p.push({ x: cx, y: cy, vx: x * R * 1.3, vy: y * R * 1.3, life: 1.3, c: '255,255,255' });
  });

  // Hearts: a big glowing heart beats in the middle for a few seconds.
  egg('hearts', env => {
    const { ctx, w, h, music } = env, e = rare(env, 'big', 90, 300, 5); if (!e) return;
    const a = Math.sin(e.k * Math.PI), r = Math.min(w, h) * (0.24 + (music.beat ? 0.03 : 0)) * (0.8 + a * 0.2);
    ctx.globalAlpha = a; ctx.translate(w / 2, h / 2); ctx.fillStyle = '#ff3b6b'; ctx.shadowColor = '#ff6b8f'; ctx.shadowBlur = 40; heart(ctx, r);
  });

  // Shamrocks: a rainbow arcs across, with gold glinting at its end.
  egg('shamrocks', env => {
    const { ctx, w, h, t } = env, e = rare(env, 'rainbow', 120, 360, 9); if (!e) return;
    const a = Math.sin(e.k * Math.PI) * 0.55, cx = w * 0.5, cy = h * 1.05, R = Math.min(w * 0.55, h * 0.95);
    ['#ff3b30', '#ff9500', '#ffcc00', '#34c759', '#0a84ff', '#5e5ce6', '#bf5af2'].forEach((c, i) => {
      ctx.globalAlpha = a; ctx.strokeStyle = c; ctx.lineWidth = R * 0.035; ctx.beginPath(); ctx.arc(cx, cy, R - i * R * 0.035, Math.PI, TAU); ctx.stroke();
    });
    const gx = cx + R * 0.85, gy = h * 0.97;
    ctx.globalAlpha = a * 1.6; ctx.fillStyle = '#1b1b1b'; ctx.beginPath(); ctx.ellipse(gx, gy, R * 0.07, R * 0.045, 0, 0, TAU); ctx.fill();  // the pot
    for (let i = 0; i < 6; i++) { const sx = gx + Math.sin(t * 3 + i * 2) * R * 0.05, sy = gy - R * 0.05 - Math.abs(Math.cos(t * 2 + i)) * R * 0.04; ctx.fillStyle = '#ffd60a'; ctx.beginPath(); ctx.arc(sx, sy, 2.5, 0, TAU); ctx.fill(); }
  });

  // Autumn leaves: a turkey struts across the bottom.
  egg('leaves', env => {
    const { ctx, w, h, t } = env, e = rare(env, 'turkey', 120, 360, 10); if (!e) return;
    const sc = Math.min(w, h) / 380, x = -60 * sc + (w + 120 * sc) * e.k, y = h * 0.93, step = Math.sin(t * 7);
    ctx.translate(x, y); ctx.scale(sc, sc);
    ['#5a2e12', '#8a4a1c', '#b8732e', '#d79b4a'].forEach((c, i) => {  // tail fan
      ctx.fillStyle = c; ctx.beginPath(); ctx.arc(-6, -30, 34 - i * 6, Math.PI * 0.9, Math.PI * 2.1); ctx.lineTo(-6, -30); ctx.fill();
    });
    ctx.fillStyle = '#3d2210'; ctx.beginPath(); ctx.ellipse(4, -24, 18, 14, 0, 0, TAU); ctx.fill();          // body
    ctx.strokeStyle = '#c98a2a'; ctx.lineWidth = 2.5;                                                        // legs
    ctx.beginPath(); ctx.moveTo(0, -12); ctx.lineTo(-3 + step * 4, 0); ctx.moveTo(8, -12); ctx.lineTo(11 - step * 4, 0); ctx.stroke();
    ctx.fillStyle = '#3d2210'; ctx.beginPath(); ctx.moveTo(14, -30); ctx.quadraticCurveTo(24, -44, 22, -52); ctx.lineTo(18, -50); ctx.quadraticCurveTo(18, -40, 10, -32); ctx.fill();  // neck
    ctx.fillStyle = '#8ab0c8'; ctx.beginPath(); ctx.arc(22, -54, 4.5, 0, TAU); ctx.fill();                   // head
    ctx.fillStyle = '#d23a2a'; ctx.beginPath(); ctx.ellipse(25, -50, 2, 4, 0.3, 0, TAU); ctx.fill();          // wattle
    ctx.fillStyle = '#e8b83a'; ctx.beginPath(); ctx.moveTo(26, -55); ctx.lineTo(30, -54); ctx.lineTo(26, -53); ctx.fill();  // beak
  });
})();
