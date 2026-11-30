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
        p.vy += h * 0.25 * env.dt; p.vx *= 0.985; p.vy *= 0.985;
        p.x += p.vx * env.dt; p.y += p.vy * env.dt; p.life -= env.dt * 0.6;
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
})();
