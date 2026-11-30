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
  function paintFirebox(env) {
    const { w, h } = env, s = env.state, c = offscreen(w, h), g = c.getContext('2d');
    const box = s.box = { x: w * 0.14, y: h * 0.16, w: w * 0.72, h: h * 0.66 }, floor = box.y + box.h;
    g.fillStyle = '#0d0705'; g.fillRect(0, 0, w, h);
    // surround: stone mantel
    const st = g.createLinearGradient(0, 0, 0, h); st.addColorStop(0, '#2b2420'); st.addColorStop(1, '#171210');
    g.fillStyle = st; g.fillRect(box.x - w * 0.08, box.y - h * 0.1, box.w + w * 0.16, box.h + h * 0.1);
    g.fillStyle = '#3a312b'; g.fillRect(box.x - w * 0.1, box.y - h * 0.13, box.w + w * 0.2, h * 0.035);
    // firebox: soot-dark bricks, rows in perspective-free courses
    g.save(); g.beginPath(); g.rect(box.x, box.y, box.w, box.h); g.clip();
    g.fillStyle = '#120a07'; g.fillRect(box.x, box.y, box.w, box.h);
    const bh = Math.max(10, box.h / 11), bw = bh * 2.4;
    for (let row = 0; row * bh < box.h; row++) for (let col = -1; col * bw < box.w + bw; col++) {
      const x = box.x + col * bw + (row % 2 ? bw / 2 : 0), y = box.y + row * bh, v = 22 + Math.random() * 14;
      g.fillStyle = `rgb(${v + 14},${v * 0.55},${v * 0.4})`; g.fillRect(x + 1.5, y + 1.5, bw - 3, bh - 3);
    }
    const soot = g.createLinearGradient(0, box.y, 0, floor); soot.addColorStop(0, 'rgba(0,0,0,.85)'); soot.addColorStop(0.7, 'rgba(0,0,0,.35)'); soot.addColorStop(1, 'rgba(0,0,0,.6)');
    g.fillStyle = soot; g.fillRect(box.x, box.y, box.w, box.h);
    g.restore();
    // hearth
    const hf = g.createLinearGradient(0, floor, 0, h); hf.addColorStop(0, '#2a221d'); hf.addColorStop(1, '#0e0b09');
    g.fillStyle = hf; g.fillRect(box.x - w * 0.12, floor, box.w + w * 0.24, h - floor);
    s.bg = c;
    // logs: bark with grain and a charred, glowing underside (drawn on their own layer)
    const L = offscreen(w, h), lg = L.getContext('2d'), cx = w / 2, ly = floor - box.h * 0.08;
    const log = (x, y, len, r, ang) => {
      lg.save(); lg.translate(x, y); lg.rotate(ang);
      const bark = lg.createLinearGradient(0, -r, 0, r); bark.addColorStop(0, '#5a3b22'); bark.addColorStop(0.45, '#3a2414'); bark.addColorStop(1, '#120a05');
      lg.fillStyle = bark; lg.beginPath(); lg.roundRect(-len / 2, -r, len, r * 2, r); lg.fill();
      lg.strokeStyle = 'rgba(0,0,0,.35)'; lg.lineWidth = 1;
      for (let i = 0; i < 18; i++) { const yy = -r + Math.random() * r * 2; lg.beginPath(); lg.moveTo(-len / 2 + r, yy); lg.bezierCurveTo(-len / 6, yy + rnd(-3, 3), len / 6, yy + rnd(-3, 3), len / 2 - r, yy); lg.stroke(); }
      const end = lg.createRadialGradient(len / 2 - r * 0.2, 0, 1, len / 2 - r * 0.2, 0, r);  // cut end with rings
      end.addColorStop(0, '#b98a5a'); end.addColorStop(0.7, '#7a5332'); end.addColorStop(1, '#2a180b');
      lg.fillStyle = end; lg.beginPath(); lg.ellipse(len / 2 - r * 0.2, 0, r * 0.45, r * 0.95, 0, 0, TAU); lg.fill();
      lg.restore();
    };
    log(cx - box.w * 0.05, ly, box.w * 0.62, box.h * 0.06, 0.07);
    log(cx + box.w * 0.06, ly + box.h * 0.02, box.w * 0.58, box.h * 0.055, -0.1);
    log(cx, ly - box.h * 0.07, box.w * 0.5, box.h * 0.05, 0.02);
    s.logs = L;
    // fire grid over the logs
    s.gw = 140; s.gh = 110; s.cool = null; s.heat = new Uint8Array(s.gw * s.gh); s.img = new ImageData(s.gw, s.gh); s.fc = offscreen(s.gw, s.gh);
    s.fire = { x: box.x + box.w * 0.08, y: box.y + box.h * 0.02, w: box.w * 0.84, h: box.h * 0.86 };
    s.cracks = Array.from({ length: 26 }, () => ({ x: cx + rnd(-box.w * 0.28, box.w * 0.28), y: ly + rnd(-box.h * 0.1, box.h * 0.05), l: rnd(4, 14), ph: Math.random() * TAU }));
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
      pts.push({ x: f.x + f.w * (0.12 + u * 0.76), y: f.y + f.h * rnd(0.86, 0.94), heat: 0.4 + 0.6 * Math.sin(u * Math.PI), band, ph: Math.random() * TAU });
    }
    s.fuel = pts;
  }
  V.register({ id: 'fireplace', name: 'Fireplace', author: 'Shantyman',
    init(env) { const s = env.state; s.sparks = []; s.p = []; s.smoke = []; paintFirebox(env); fuelPoints(s); },
    resize(env) { paintFirebox(env); fuelPoints(env.state); env.state.p = []; },
    frame(env) {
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
      ctx.drawImage(s.bg, 0, 0, w, h);
      const gl = ctx.createRadialGradient(w / 2, b.y + b.h * 0.75, 10, w / 2, b.y + b.h * 0.75, Math.max(w, h) * 0.75);
      gl.addColorStop(0, `rgba(255,130,40,${0.4 * lit})`); gl.addColorStop(0.5, `rgba(200,70,20,${0.1 * lit})`); gl.addColorStop(1, 'rgba(0,0,0,0)');
      ctx.globalCompositeOperation = 'lighter'; ctx.fillStyle = gl; ctx.fillRect(0, 0, w, h);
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
        const tint = Math.min(4, Math.floor(Math.pow(a, 0.7 + (p.hot || 0) * 0.8) * 5.2)), r = p.r * (1 - a * 0.6) / Q, al = (a < 0.08 ? a / 0.08 : 1 - Math.pow(a, 1.6)) * (0.2 + a * 0.12);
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
      ctx.drawImage(s.logs, 0, 0, w, h);
      ctx.globalCompositeOperation = 'lighter';
      for (const c of s.cracks) {  // embers glowing in the bark
        const k = 0.5 + 0.5 * Math.sin(t * 1.7 + c.ph);
        ctx.strokeStyle = `rgba(255,${80 + k * 90},20,${0.3 + k * 0.5})`; ctx.lineWidth = 2;
        ctx.beginPath(); ctx.moveTo(c.x, c.y); ctx.lineTo(c.x + c.l, c.y); ctx.stroke();
      }
      ctx.save(); ctx.beginPath(); ctx.rect(b.x, b.y, b.w, s.fuel[0].y - b.y + 6 * scale); ctx.clip();  // flames licking up in front of the top log
      drawFlames(0.5, 1);
      ctx.restore();
      for (let k = music.beat ? 6 : 0; k > 0; k--) s.sparks.push({ x: f.x + f.w * rnd(0.35, 0.65), y: s.fuel[0].y - f.h * 0.15, vx: rnd(-40, 40), vy: rnd(-220, -110), life: 1 });  // a beat cracks the fire
      if (Math.random() < 0.04 + music.bass * 0.2) s.sparks.push({ x: f.x + f.w * rnd(0.3, 0.7), y: s.fuel[0].y - f.h * 0.2, vx: rnd(-20, 20), vy: rnd(-140, -60), life: 1 });
      ctx.globalAlpha = 1;
      for (const p of s.sparks) { p.vx += rnd(-40, 40) * dt; p.x += p.vx * dt; p.y += p.vy * dt; p.life -= dt * 0.7; ctx.fillStyle = `rgba(255,${170 + 60 * p.life},90,${Math.max(0, p.life)})`; ctx.fillRect(p.x, p.y, 1.6, 1.6); }
      s.sparks = s.sparks.filter(p => p.life > 0 && p.y > b.y);
      ctx.globalCompositeOperation = 'source-over';
      const vg = ctx.createRadialGradient(w / 2, h / 2, Math.min(w, h) * 0.35, w / 2, h / 2, Math.max(w, h) * 0.75);
      vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, 'rgba(0,0,0,.55)'); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
    } });

  // ---------------------------------------------------------------- Christmas tree (realistic)
  // A fir painted once from thousands of needle strokes in layered greens (back branches darker),
  // with shaded glass ornaments, presents and a warm room; only the lights and the star move.
  function paintTree(env) {
    const { w, h } = env, s = env.state, c = offscreen(w, h), g = c.getContext('2d');
    const room = g.createRadialGradient(w * 0.5, h * 0.45, 10, w * 0.5, h * 0.5, Math.max(w, h) * 0.8);
    room.addColorStop(0, '#2a1a10'); room.addColorStop(1, '#0a0605'); g.fillStyle = room; g.fillRect(0, 0, w, h);
    for (let i = 0; i < 40; i++) {  // soft out-of-focus lights far behind
      const x = Math.random() * w, y = Math.random() * h * 0.7, r = rnd(10, 40), b = g.createRadialGradient(x, y, 0, x, y, r);
      b.addColorStop(0, `rgba(255,${170 + Math.random() * 60},90,.10)`); b.addColorStop(1, 'rgba(255,180,90,0)'); g.fillStyle = b; g.fillRect(x - r, y - r, r * 2, r * 2);
    }
    const floor = h * 0.9; g.fillStyle = '#1a0f09'; g.fillRect(0, floor, w, h - floor);
    const cx = w / 2, top = h * 0.1, bot = h * 0.86, H = bot - top, half = Math.min(w * 0.3, H * 0.42);
    s.tree = { cx, top, bot, H, half };
    g.fillStyle = '#3b2213'; g.fillRect(cx - half * 0.06, bot - H * 0.04, half * 0.12, H * 0.08);  // trunk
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
    // glass ornaments
    const cols = [['#c81d25', '#5a0a0f'], ['#d4a52c', '#6b4a0b'], ['#c9ced6', '#5b616b'], ['#1f4fa8', '#0b1c45']];
    for (let i = 0; i < 26; i++) {
      const k = rnd(0.15, 0.95), y = top + H * k, x = cx + (Math.random() - 0.5) * half * 1.7 * k, r = rnd(5, 10) * (0.7 + k * 0.5), [c1, c2] = cols[i % 4];
      const o = g.createRadialGradient(x - r * 0.35, y - r * 0.35, r * 0.1, x, y, r); o.addColorStop(0, '#fff'); o.addColorStop(0.18, c1); o.addColorStop(1, c2);
      g.fillStyle = o; g.beginPath(); g.arc(x, y, r, 0, TAU); g.fill();
      g.fillStyle = '#b8a26a'; g.fillRect(x - r * 0.18, y - r * 1.15, r * 0.36, r * 0.25);
    }
    // presents under the tree
    const gift = (x, gw, gh, c1, rib) => {
      const gy = floor - gh, gg = g.createLinearGradient(x, gy, x + gw, gy + gh); gg.addColorStop(0, c1); gg.addColorStop(1, '#000');
      g.fillStyle = gg; g.fillRect(x, gy, gw, gh); g.fillStyle = rib; g.fillRect(x + gw * 0.45, gy, gw * 0.1, gh); g.fillRect(x, gy + gh * 0.4, gw, gh * 0.12);
    };
    gift(cx - half * 0.9, half * 0.45, H * 0.09, '#7a1420', '#d8b65a'); gift(cx + half * 0.35, half * 0.5, H * 0.11, '#14415a', '#e8e3d6'); gift(cx - half * 0.3, half * 0.35, H * 0.07, '#2c5a22', '#c81d25');
    s.bg = c;
    // light positions on the front of the tree, in loose spirals
    s.lights = [];
    for (let i = 0; i < 110; i++) {
      const k = Math.pow(Math.random(), 0.8), y = top + H * (0.06 + k * 0.86), spread = half * (0.08 + k * 0.95);
      s.lights.push({ x: cx + (Math.random() - 0.5) * 2 * spread * 0.9, y, ph: Math.random() * TAU, sp: rnd(0.4, 1.1), warm: Math.random() < 0.7,
        band: Math.min(7, Math.floor((1 - k) * 8)), hk: k });  // bass at the bottom, treble at the top
    }
  }
  V.register({ id: 'xmas-tree', name: 'Christmas Tree', author: 'Shantyman',
    init(env) { paintTree(env); env.state.waves = []; env.state.sparkles = []; },
    resize(env) { paintTree(env); },
    frame(env) {
      const { ctx, w, h, music, t, dt } = env, s = env.state, T = s.tree;
      ctx.drawImage(s.bg, 0, 0, w, h);
      ctx.globalCompositeOperation = 'lighter';
      // The music drives the lights: each one follows the band for its height (bass low, treble high),
      // and every beat sends a wave of sparkle running up the tree.
      if (music.beat) (s.waves = s.waves || []).push(0);
      s.waves = (s.waves || []).map(y => y + dt * 1.6).filter(y => y < 1.3);
      if (!s.sparkles) s.sparkles = [];
      for (const L of s.lights) {  // each light: a small hot core and a soft glow
        const band = music.bands[L.band] || 0, wave = s.waves.reduce((m, y) => Math.max(m, 1 - Math.abs((1 - L.hk) - y) * 6), 0);
        const k = 0.35 + 0.2 * Math.sin(t * L.sp + L.ph) + band * 0.9 + Math.max(0, wave) * 0.8;
        if (wave > 0.6 && Math.random() < 0.15) s.sparkles.push({ x: L.x, y: L.y, life: 1 });
        const col = L.warm ? '255,190,110' : ['255,70,60', '80,170,255', '90,255,140'][(L.ph * 10 | 0) % 3];
        const r = 14 * k, gl = ctx.createRadialGradient(L.x, L.y, 0, L.x, L.y, r);
        gl.addColorStop(0, `rgba(${col},${0.55 * k})`); gl.addColorStop(1, `rgba(${col},0)`);
        ctx.fillStyle = gl; ctx.fillRect(L.x - r, L.y - r, r * 2, r * 2);
        ctx.fillStyle = `rgba(255,250,235,${0.8 * k})`; ctx.beginPath(); ctx.arc(L.x, L.y, 1.6, 0, TAU); ctx.fill();
      }
      for (const p of s.sparkles) {  // little star glints where the wave passed
        p.life -= dt * 1.8; const r = 9 * p.life;
        ctx.strokeStyle = `rgba(255,255,240,${Math.max(0, p.life)})`; ctx.lineWidth = 1.2;
        ctx.beginPath(); ctx.moveTo(p.x - r, p.y); ctx.lineTo(p.x + r, p.y); ctx.moveTo(p.x, p.y - r); ctx.lineTo(p.x, p.y + r); ctx.stroke();
      }
      s.sparkles = s.sparkles.filter(p => p.life > 0);
      // star on top: swells with the music
      const sk = 0.6 + 0.15 * Math.sin(t * 1.3) + music.level * 0.9 + (s.waves.length ? 0.2 : 0), sg = ctx.createRadialGradient(T.cx, T.top, 0, T.cx, T.top, 60 * sk);
      sg.addColorStop(0, 'rgba(255,230,150,.9)'); sg.addColorStop(1, 'rgba(255,200,90,0)'); ctx.fillStyle = sg; ctx.fillRect(T.cx - 70, T.top - 70, 140, 140);
      ctx.globalCompositeOperation = 'source-over';
      ctx.save(); ctx.translate(T.cx, T.top); const st = ctx.createLinearGradient(-18, -18, 18, 18); st.addColorStop(0, '#fff3c0'); st.addColorStop(0.5, '#e8b83a'); st.addColorStop(1, '#8a6414');
      ctx.fillStyle = st; ctx.beginPath(); for (let i = 0; i < 10; i++) { const a = (i / 10) * TAU - Math.PI / 2, r = i % 2 ? 8 : 20; ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r); } ctx.fill(); ctx.restore();
      const vg = ctx.createRadialGradient(w / 2, h / 2, Math.min(w, h) * 0.35, w / 2, h / 2, Math.max(w, h) * 0.75);
      vg.addColorStop(0, 'rgba(0,0,0,0)'); vg.addColorStop(1, 'rgba(0,0,0,.5)'); ctx.fillStyle = vg; ctx.fillRect(0, 0, w, h);
    } });

  // ---------------------------------------------------------------- Menorah (realistic)
  // A polished brass menorah with wax candles; the right number lit for the night of Hanukkah
  // (all eight outside it), shamash in the middle. Flames sway with a little noise and light the metal.
  const HANUKKAH_FIRST_EVE = { 2025: [12, 14], 2026: [12, 4], 2027: [12, 24], 2028: [12, 12], 2029: [12, 1], 2030: [12, 20], 2031: [12, 9], 2032: [11, 27] };
  function hanukkahNight(now = new Date()) {
    for (const y of [now.getFullYear(), now.getFullYear() - 1]) {
      const e = HANUKKAH_FIRST_EVE[y]; if (!e) continue;
      const start = new Date(y, e[0] - 1, e[1], 17), n = Math.floor((now - start) / 864e5) + 1;
      if (n >= 1 && n <= 8) return n;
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
      ctx.drawImage(s.bg, 0, 0, w, h);
      // candles burn right to left from the shamash's view: tonight's are the rightmost n
      const order = [4, 3, 2, 1, -1, -2, -3, -4], lit = s.candles.filter(c => c.shamash || order.indexOf(c.i) < s.night);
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
