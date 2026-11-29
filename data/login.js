// Sign-in and profiles for the HTTPS front end, shared by the app and the now-playing display.
//
//   await PhilcoAuth.check()   → {signedIn, account, role, profiles:[{id,name,color}], active:[ids]}
//                                or {legacy:true} when the page isn't served over HTTPS (the older
//                                password-prompt way on port 80 keeps working).
//   PhilcoAuth.openMenu()      → the profiles sheet: pick one or several, add, rename, sign out.
//   PhilcoAuth.onChange(fn)    → called with the new "me" after profiles change.
// An account can own several profiles; a screen can have more than one picked at once (their
// favorites merge; display settings come from the first picked).
(function () {
  'use strict';
  let me = null, listeners = [], root = null, demo = false;
  const $ = (s, el = document) => el.querySelector(s);
  const esc = s => String(s == null ? '' : s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  // Demo: a pretend radio in the browser, so the sign-in, first-run and profile screens can be tried.
  // Any name and password work; signing out comes back to the sign-in screen.
  const DKEY = 'philcoDemoAuth';
  const dget = () => { try { return JSON.parse(localStorage.getItem(DKEY) || '{}'); } catch (e) { return {}; } };
  const dset = o => { try { localStorage.setItem(DKEY, JSON.stringify(o)); } catch (e) {} };
  function demoMe(name) {
    const d = dget();
    d.state = 'in'; d.account = name || d.account || 'Demo';
    if (!d.profiles) d.profiles = [{ id: 'p1', name: d.account, color: '#e8a33c' }, { id: 'p2', name: 'Kids', color: '#6fa8ff' }];
    if (!d.active) d.active = ['p1'];
    dset(d);
    return { signedIn: true, account: d.account, role: 'admin', profiles: d.profiles, active: d.active, fav: {} };
  }
  function demoApi(path, body) {
    const d = dget();
    if (path === '/api/login' || path === '/api/first-account') {
      if (!body.name) throw new Error('Type a name.');
      if ((body.password || '').length < 6) throw new Error('Passwords need at least 6 characters (any will do in the demo).');
      if (path === '/api/first-account') { delete d.profiles; delete d.active; dset(d); }
      return demoMe(body.name);
    }
    if (path === '/api/logout') { d.state = 'out'; dset(d); return {}; }
    if (path === '/api/profiles') {
      const ps = d.profiles || [];
      if (body.action === 'add') { if (ps.length >= 8) throw new Error('8 profiles at most.'); ps.push({ id: 'p' + Date.now(), name: body.name, color: ['#7fc98f', '#d98cc4', '#e6d36a', '#8fd0e0'][ps.length % 4] }); }
      else if (body.action === 'rename') { const p = ps.find(x => x.id === body.id); if (p) p.name = body.name; }
      else if (body.action === 'remove') { if (ps.length < 2) throw new Error('An account keeps at least one profile.'); d.profiles = ps.filter(x => x.id !== body.id); d.active = (d.active || []).filter(x => x !== body.id); if (!d.active.length) d.active = [d.profiles[0].id]; }
      else if (body.action === 'active') d.active = body.ids;
      dset(d);
      return demoMe();
    }
    return demoMe();
  }

  async function api(path, body, method) {
    if (demo && /^\/api\/(login|first-account|logout|profiles|me)$/.test(path)) {
      await new Promise(res => setTimeout(res, 250));
      return demoApi(path, body || {});
    }
    const r = await fetch(path, { method: method || (body ? 'POST' : 'GET'), headers: body ? { 'Content-Type': 'application/json' } : {},
      body: body ? JSON.stringify(body) : undefined, credentials: 'same-origin' });
    let j = {};
    try { j = await r.json(); } catch (e) {}
    if (!r.ok) { const e = new Error(j.error || 'Something went wrong.'); e.status = r.status; e.data = j; throw e; }
    return j;
  }

  function build() {
    const css = document.createElement('style');
    css.textContent = `
#pauth { position: fixed; inset: 0; z-index: 60; display: none; align-items: center; justify-content: center; padding: 4vmin;
  background: radial-gradient(ellipse at 30% 20%, #2b1a0f 0%, #0d0805 75%); font-family: -apple-system, "Segoe UI", Roboto, sans-serif; color: var(--cream, #f2e6c9); }
#pauth.open { display: flex; }
#pauth.sheet { background: #000b; }
#pauth .pa-box { width: min(100%, 420px); background: var(--walnut, #2a1a10); border: 1px solid var(--line, #4a3322); border-radius: 18px; padding: 26px 24px; box-shadow: 0 10px 40px #000c; }
#pauth h2 { margin: 0 0 4px; font: italic 600 28px Georgia, serif; color: var(--amber, #e8a33c); }
#pauth p { margin: 0 0 16px; color: var(--dim, #a8987a); font-size: 14px; line-height: 1.45; }
#pauth label { display: block; font-size: 13px; color: var(--dim, #a8987a); margin: 12px 0 4px; }
#pauth input[type=text], #pauth input[type=password] { box-sizing: border-box; width: 100%; height: 44px; padding: 0 14px; border-radius: 12px; border: 1px solid var(--line, #4a3322);
  background: #00000040; color: inherit; font-size: 16px; margin: 0; }
#pauth button { appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px; height: 42px; padding: 0 18px;
  font: inherit; font-size: 15px; cursor: pointer; margin: 0; width: auto; }
#pauth button.pa-main { width: 100%; margin-top: 18px; background: var(--amber, #e8a33c); border-color: var(--amber, #e8a33c); color: #241509; font-weight: 600; }
#pauth .pa-err { color: #ff8a73; font-size: 14px; min-height: 20px; margin-top: 10px; }
#pauth .pa-prof { display: flex; align-items: center; gap: 12px; padding: 10px 12px; border: 1px solid var(--line, #4a3322); border-radius: 12px; margin-top: 8px; cursor: pointer; }
#pauth .pa-prof.on { border-color: var(--amber, #e8a33c); box-shadow: 0 0 0 1px var(--amber, #e8a33c) inset; }
#pauth .pa-dot { width: 34px; height: 34px; border-radius: 50%; display: flex; align-items: center; justify-content: center; font-weight: 700; color: #241509; flex: 0 0 34px; }
#pauth .pa-prof span { flex: 1; } #pauth .pa-prof .pa-tick { font-size: 18px; color: var(--amber, #e8a33c); }
#pauth .pa-prof button { height: 30px; padding: 0 10px; font-size: 13px; }
#pauth .pa-row { display: flex; gap: 8px; margin-top: 12px; } #pauth .pa-row input { flex: 1; }
#pauth .pa-foot { display: flex; justify-content: space-between; gap: 8px; margin-top: 20px; }
#pauth .pa-note { font-size: 12px; color: var(--dim, #a8987a); margin-top: 10px; }`;
    document.head.appendChild(css);
    root = document.createElement('div');
    root.id = 'pauth';
    document.body.appendChild(root);
    root.addEventListener('pointerdown', e => e.stopPropagation());
    root.addEventListener('click', e => { e.stopPropagation(); if (root.classList.contains('sheet') && e.target === root) close(); });
  }
  function close() { root.classList.remove('open', 'sheet'); }

  // ---------------------------------------------------------------- sign in / first account
  function loginForm(setup) {
    return new Promise(resolve => {
      if (!root) build();
      root.className = 'open';
      root.innerHTML = `<form class="pa-box" autocomplete="on">
        <h2>Philco</h2>
        <p>${setup ? 'Welcome! Make the first account — it runs the radio (settings, accounts, guests). You can add more people later.' : 'Sign in to use the radio.'}</p>
        <label>Name</label><input type="text" name="username" autocomplete="username" autocapitalize="off" required>
        <label>Password</label><input type="password" name="password" autocomplete="${setup ? 'new-password' : 'current-password'}" required>
        ${setup ? '<label>Password again</label><input type="password" name="password2" autocomplete="new-password" required>' : ''}
        <button class="pa-main" type="submit">${setup ? 'Create account' : 'Sign in'}</button>
        <div class="pa-err"></div>
        ${setup ? '' : '<div class="pa-note">Guests: scan the QR code on the radio\'s display instead.</div>'}
        ${demo ? `<div class="pa-note">Demo: any name and a password of 6+ characters. <a href="#" class="pa-flip" style="color:var(--amber,#e8a33c)">${setup ? 'Show the sign-in screen' : 'Show the first-run screen'}</a></div>` : ''}
      </form>`;
      const f = $('form', root);
      setTimeout(() => f.username.focus(), 50);
      const flip = $('.pa-flip', root);
      if (flip) flip.onclick = e => { e.preventDefault(); const d = dget(); d.state = setup ? 'out' : 'new'; dset(d); loginForm(!setup).then(resolve); };
      f.onsubmit = async e => {
        e.preventDefault();
        const err = $('.pa-err', root);
        if (setup && f.password.value !== f.password2.value) { err.textContent = 'The passwords don\'t match.'; return; }
        try {
          me = await api(setup ? '/api/first-account' : '/api/login', { name: f.username.value.trim(), password: f.password.value });
          close(); resolve(me);
        } catch (x) { err.textContent = x.message; }
      };
    });
  }

  let checking = null;   // the page and its All controls panel both ask; one sign-in serves both
  function check() { return checking || (checking = doCheck()); }
  async function doCheck() {
    if (demo) {
      const st = dget().state;
      me = st === 'out' || st === 'new' ? await loginForm(st === 'new') : demoMe();
    } else {
      if (location.protocol !== 'https:') return { legacy: true };
      try { me = await api('/api/me'); }
      catch (e) {
        if (e.status === 404) return { legacy: true };
        me = await loginForm(e.data && e.data.setup);
      }
    }
    // More than one profile and nothing picked on this screen yet → ask once.
    let picked = null; try { picked = localStorage.getItem('philcoPicked.' + me.account); } catch (e) {}
    if (!me.guest && me.profiles && me.profiles.length > 1 && !picked) await pickProfiles(true);
    return me;
  }

  // ---------------------------------------------------------------- profiles sheet
  function pickProfiles(first) {
    return new Promise(resolve => {
      if (!root) build();
      let sel = (me.active || []).slice();
      const draw = () => {
        root.className = first ? 'open' : 'open sheet';
        root.innerHTML = `<div class="pa-box">
          <h2>${first ? 'Who\'s listening?' : esc(me.account)}</h2>
          <p>Pick one or more profiles for this screen. Favorites from all of them show up; display settings come from the first one picked.</p>
          <div class="pa-list">${me.profiles.map(p => `<div class="pa-prof ${sel.includes(p.id) ? 'on' : ''}" data-id="${p.id}">
            <div class="pa-dot" style="background:${esc(p.color)}">${esc(p.name.slice(0, 1).toUpperCase())}</div><span>${esc(p.name)}${sel[0] === p.id && sel.length > 1 ? ' <small style="color:var(--dim,#a8987a)">· settings</small>' : ''}</span>
            ${first ? '' : `<button data-ren="${p.id}" title="Rename">✎</button>${me.profiles.length > 1 ? `<button data-del="${p.id}" title="Remove">✕</button>` : ''}`}
            <div class="pa-tick">${sel.includes(p.id) ? '✓' : ''}</div></div>`).join('')}</div>
          ${first ? '' : '<div class="pa-row"><input type="text" class="pa-new" placeholder="New profile name"><button data-add>Add</button></div>'}
          <button class="pa-main" data-ok>${first ? 'Continue' : 'Done'}</button>
          <div class="pa-err"></div>
          ${first ? '' : `<div class="pa-foot"><span class="pa-note">Signed in as ${esc(me.account)} (${esc(me.role)})</span><button data-out>Sign out</button></div>`}
        </div>`;
        root.querySelectorAll('.pa-prof').forEach(el => el.onclick = e => {
          if (e.target.closest('button')) return;
          const id = el.dataset.id;
          sel = sel.includes(id) ? sel.filter(x => x !== id) : sel.concat(id);
          draw();
        });
        root.querySelectorAll('[data-ren]').forEach(b => b.onclick = async () => {
          const p = me.profiles.find(x => x.id === b.dataset.ren);
          const name = prompt('New name for ' + p.name, p.name);  // a plain text box is fine here
          if (!name) return;
          try { me = await api('/api/profiles', { action: 'rename', id: p.id, name, color: p.color }); draw(); notify(); } catch (x) { $('.pa-err', root).textContent = x.message; }
        });
        root.querySelectorAll('[data-del]').forEach(b => b.onclick = async () => {
          if (b.dataset.armed !== '1') { b.dataset.armed = '1'; b.textContent = 'Sure?'; return; }
          try { me = await api('/api/profiles', { action: 'remove', id: b.dataset.del }); sel = sel.filter(x => x !== b.dataset.del); draw(); notify(); } catch (x) { $('.pa-err', root).textContent = x.message; }
        });
        const add = $('[data-add]', root);
        if (add) add.onclick = async () => {
          const n = $('.pa-new', root).value.trim(); if (!n) return;
          try { me = await api('/api/profiles', { action: 'add', name: n }); draw(); notify(); } catch (x) { $('.pa-err', root).textContent = x.message; }
        };
        const out = $('[data-out]', root);
        if (out) out.onclick = async () => { try { await api('/api/logout', {}); } catch (x) {} if (demo) try { localStorage.removeItem('philcoPicked.' + me.account); } catch (x) {} location.reload(); };
        $('[data-ok]', root).onclick = async () => {
          if (!sel.length) { $('.pa-err', root).textContent = 'Pick at least one profile.'; return; }
          try {
            me = await api('/api/profiles', { action: 'active', ids: sel });
            try { localStorage.setItem('philcoPicked.' + me.account, '1'); } catch (e) {}
            close(); notify(); resolve(me);
          } catch (x) { $('.pa-err', root).textContent = x.message; }
        };
      };
      draw();
    });
  }

  function notify() { listeners.forEach(fn => { try { fn(me); } catch (e) {} }); }
  // Short label for a header chip: "Ryan" or "Ryan + Kids".
  function label() {
    if (!me || me.legacy || me.guest || !me.profiles) return '';
    const names = (me.active || []).map(id => (me.profiles.find(p => p.id === id) || {}).name).filter(Boolean);
    return names.length > 2 ? names[0] + ' + ' + (names.length - 1) : names.join(' + ');
  }

  window.PhilcoAuth = {
    init(o) { demo = !!(o && o.demo); },
    check, me: () => me, label,
    openMenu() { if (me && !me.legacy && !me.guest) pickProfiles(false); },
    onChange(fn) { listeners.push(fn); },
    api,
  };
})();
