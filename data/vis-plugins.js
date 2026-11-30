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

  // ---------------------------------------------------------------- Fireplace
  V.register({ id: 'fireplace', name: 'Fireplace', author: 'Shantyman',
    init(env) { env.state.sparks = []; },
    frame(env) {
      const { ctx, w, h, music, t } = env, s = env.state, base = h * 0.82, cx = w / 2, fw = Math.min(w * 0.7, h * 1.1);
      ctx.fillStyle = '#140804'; ctx.fillRect(0, 0, w, h);
      const glow = ctx.createRadialGradient(cx, base, 10, cx, base, fw * 0.9);
      glow.addColorStop(0, `rgba(255,120,30,${0.35 + music.bass * 0.25})`); glow.addColorStop(1, 'rgba(255,80,0,0)');
      ctx.fillStyle = glow; ctx.fillRect(0, 0, w, h);
      // logs
      ctx.fillStyle = '#3a1d0c';
      ctx.save(); ctx.translate(cx, base + 10); ctx.rotate(0.12); ctx.fillRect(-fw * 0.42, -14, fw * 0.84, 28); ctx.restore();
      ctx.save(); ctx.translate(cx, base + 14); ctx.rotate(-0.15); ctx.fillRect(-fw * 0.4, -12, fw * 0.8, 24); ctx.restore();
      ctx.globalCompositeOperation = 'lighter';
      const n = 14;
      for (let i = 0; i < n; i++) {
        const x = cx - fw * 0.36 + (i / (n - 1)) * fw * 0.72, k = 0.5 + 0.5 * Math.sin(t * (3 + i % 4) + i * 1.7) * Math.sin(t * 1.3 + i);
        const hgt = fw * (0.22 + 0.18 * Math.sin((i / (n - 1)) * Math.PI)) * (1 + music.level * 0.4);
        flame(ctx, x, base, fw * 0.06, hgt, k);
      }
      if (Math.random() < 0.25 + music.bass * 0.5) s.sparks.push({ x: cx + rnd(-fw * 0.3, fw * 0.3), y: base - fw * 0.1, vx: rnd(-20, 20), vy: rnd(-140, -60), life: 1 });
      for (const p of s.sparks) { p.x += p.vx * env.dt; p.y += p.vy * env.dt; p.life -= env.dt * 0.7; ctx.fillStyle = `rgba(255,${150 + 80 * p.life},60,${Math.max(0, p.life)})`; ctx.fillRect(p.x, p.y, 2, 2); }
      s.sparks = s.sparks.filter(p => p.life > 0);
      ctx.globalCompositeOperation = 'source-over';
    } });

  // ---------------------------------------------------------------- Christmas tree (twinkling lights, snow)
  V.register({ id: 'xmas-tree', name: 'Christmas Tree', author: 'Shantyman',
    init(env) {
      const lights = [];
      for (let i = 0; i < 70; i++) { const y = Math.random(), x = (Math.random() - 0.5) * y; lights.push({ x, y, hue: [0, 120, 45, 210, 300][i % 5], ph: Math.random() * TAU }); }
      env.state.lights = lights;
    },
    frame(env) {
      const { ctx, w, h, music, t } = env, cx = w / 2, top = h * 0.12, bot = h * 0.86, tw = (bot - top) * 0.72;
      const sky = ctx.createLinearGradient(0, 0, 0, h); sky.addColorStop(0, '#071328'); sky.addColorStop(1, '#122440');
      ctx.fillStyle = sky; ctx.fillRect(0, 0, w, h);
      ctx.fillStyle = '#e8eef7'; ctx.fillRect(0, bot, w, h - bot);  // snowy ground
      // tree: three stacked triangles and a trunk
      ctx.fillStyle = '#4a2a14'; ctx.fillRect(cx - tw * 0.05, bot - (bot - top) * 0.08, tw * 0.1, (bot - top) * 0.1);
      ctx.fillStyle = '#0f5a2a';
      for (let k = 0; k < 3; k++) {
        const y0 = top + (bot - top) * k * 0.25, y1 = top + (bot - top) * (0.45 + k * 0.22), half = tw * (0.25 + k * 0.13);
        ctx.beginPath(); ctx.moveTo(cx, y0); ctx.lineTo(cx + half, y1); ctx.lineTo(cx - half, y1); ctx.closePath(); ctx.fill();
      }
      // star
      ctx.save(); ctx.translate(cx, top); ctx.fillStyle = '#ffd75a'; ctx.shadowColor = '#ffd75a'; ctx.shadowBlur = 20 + music.level * 30;
      ctx.beginPath(); for (let i = 0; i < 10; i++) { const a = (i / 10) * TAU - Math.PI / 2, r = i % 2 ? 9 : 22; ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r); } ctx.fill(); ctx.restore();
      // lights
      for (const L of env.state.lights) {
        const y = top + (bot - top) * (0.08 + L.y * 0.8), x = cx + L.x * tw * 0.9, on = 0.5 + 0.5 * Math.sin(t * 2.2 + L.ph + (music.beat ? 2 : 0));
        ctx.fillStyle = `hsla(${L.hue},95%,${55 + on * 20}%,${0.4 + on * 0.6})`; ctx.shadowColor = ctx.fillStyle; ctx.shadowBlur = 10 * on;
        ctx.beginPath(); ctx.arc(x, y, 3.5, 0, TAU); ctx.fill();
      }
      ctx.shadowBlur = 0;
      // snow
      ctx.fillStyle = 'rgba(255,255,255,.85)';
      for (const f of drift(env, 120, (e, any) => ({ x: Math.random() * e.w, y: any ? Math.random() * e.h : -10, vy: rnd(20, 60), r: rnd(1, 3), ph: Math.random() * TAU }),
        (e, f) => { f.y += f.vy * e.dt; f.x += Math.sin(e.t + f.ph) * 15 * e.dt; })) { ctx.beginPath(); ctx.arc(f.x, f.y, f.r, 0, TAU); ctx.fill(); }
    } });

  // ---------------------------------------------------------------- Menorah (Hanukkah)
  V.register({ id: 'menorah', name: 'Menorah', author: 'Shantyman',
    frame(env) {
      const { ctx, w, h, music, t } = env, cx = w / 2, base = h * 0.8, span = Math.min(w * 0.8, h * 1.2), step = span / 8;
      const bg = ctx.createRadialGradient(cx, h * 0.45, 10, cx, h * 0.45, Math.max(w, h) * 0.7);
      bg.addColorStop(0, '#16315f'); bg.addColorStop(1, '#060d1e'); ctx.fillStyle = bg; ctx.fillRect(0, 0, w, h);
      ctx.strokeStyle = '#d9b44a'; ctx.lineWidth = Math.max(3, span * 0.012); ctx.lineCap = 'round';
      const armTop = base - span * 0.32;
      ctx.beginPath(); ctx.moveTo(cx, armTop); ctx.lineTo(cx, base); ctx.stroke();                   // stem
      ctx.beginPath(); ctx.moveTo(cx - span * 0.12, base); ctx.lineTo(cx + span * 0.12, base); ctx.stroke();  // foot
      for (let i = 1; i <= 4; i++) {  // the arms, as arcs
        ctx.beginPath(); ctx.arc(cx, armTop, i * step, 0, Math.PI); ctx.stroke();
      }
      for (let i = -4; i <= 4; i++) {
        const x = cx + i * step, shamash = i === 0, top = shamash ? armTop - span * 0.06 : armTop;
        ctx.fillStyle = '#eaf2ff'; ctx.fillRect(x - span * 0.012, top - span * 0.1, span * 0.024, span * 0.1);  // candle
        ctx.globalCompositeOperation = 'lighter';
        flame(ctx, x, top - span * 0.1, span * 0.018, span * 0.07, 0.5 + 0.5 * Math.sin(t * 5 + i * 1.3) * (0.6 + music.level * 0.4));
        ctx.globalCompositeOperation = 'source-over';
      }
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
})();
