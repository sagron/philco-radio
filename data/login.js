// Sign-in and profiles for the HTTPS front end, shared by the app and the now-playing display.
//
//   await ShantymanAuth.check()   → {signedIn, account, role, profiles:[{id,name,color}], active:[ids]}
//                                or {legacy:true} when the page isn't served over HTTPS (the older
//                                password-prompt way on port 80 keeps working).
//   ShantymanAuth.openMenu()      → "Who's listening?": switch profile, manage, sign out.
//   ShantymanAuth.onChange(fn)    → called with the new "me" after profiles change.
//   await ShantymanAuth.signIn()  → signin.html: the sign-in form, then "Who's listening?" as a page
//                                of its own; the radio's page then opens without asking again.
//   ShantymanAuth.reveal()        → show the page (hidden until check() is done, or for a guest).
// Like Netflix: an account signs in once per device and owns several profiles; each time the page
// opens it asks "Who's listening?", and the name chip switches profile. One profile per screen:
// sharing moods and looks covers listening together.
(function () {
  'use strict';
  let me = null, listeners = [], root = null, demo = false;
  const $ = (s, el = document) => el.querySelector(s);
  const esc = s => String(s == null ? '' : s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

  // Demo: a pretend radio in the browser, so the sign-in, first-run and profile screens can be tried.
  // Any name and password work; signing out comes back to the sign-in screen.
  const DKEY = 'shantymanDemoAuth';
  const dget = () => { try { return JSON.parse(localStorage.getItem(DKEY) || '{}'); } catch (e) { return {}; } };
  const dset = o => { try { localStorage.setItem(DKEY, JSON.stringify(o)); } catch (e) {} };
  function demoMe(name) {
    const d = dget();
    d.state = 'in'; d.account = name || d.account || 'Demo';
    // The admin's own profile is the PIN-locked one (Demo PIN 1234), so the demo starts at "Who's listening?".
    if (!d.profiles) d.profiles = [{ id: 'p1', name: d.account, color: '#e8a33c', pin: true, pinCode: '1234' }, { id: 'p2', name: 'Kids', color: '#6fa8ff', type: 'limited', maxVol: 50 }];
    if (!d.typeV1) { d.typeV1 = 1; for (const p of d.profiles) { if (p.kid || /^kids?$/i.test(p.name)) { p.type = 'limited'; p.maxVol = p.maxVol || 50; } delete p.kid; } }
    if (!d.pinV2) {  // demos saved before: the PIN moves from Kids to the admin's profile
      d.pinV2 = 1;
      for (const p of d.profiles) { const mainP = p.id === 'p1'; p.pin = mainP; p.pinCode = mainP ? '1234' : ''; }
      d.active = [];
    }
    if (!d.active) d.active = [];
    dset(d);
    const cur = d.profiles.find(p => p.id === (d.active || [])[0]);  // a screen acts as its profile's type
    return { signedIn: true, account: d.account, accountRole: 'admin', role: (cur && cur.type) || 'admin', profiles: d.profiles.map(p => ({ ...p, type: p.type || 'admin' })), active: d.active, fav: {} };
  }
  function demoApi(path, body) {
    const d = dget();
    if (path === '/api/login' || path === '/api/first-account' || path === '/api/recover') {
      if (!body.name) throw new Error('Type a name.');
      if ((body.password || '').length < 6) throw new Error('Passwords need at least 6 characters (any will do in the demo).');
      if (path === '/api/first-account') { delete d.profiles; delete d.active; dset(d); }
      return demoMe(body.name);
    }
    if (path === '/api/logout') { d.state = 'out'; dset(d); return {}; }
    if (path === '/api/profiles') {
      const ps = d.profiles || [], curP = ps.find(p => p.id === (d.active || [])[0]);
      if (curP && curP.type === 'limited' && body.action !== 'active') throw new Error('A limited profile can\'t do that.');
      if (body.action === 'type') { const p = ps.find(x => x.id === body.id); if (p) { p.type = body.type; p.maxVol = body.maxVol; } dset(d); return demoMe(); }
      if (body.action === 'add') { if (ps.length >= 8) throw new Error('8 profiles at most.'); ps.push({ id: 'p' + Date.now(), name: body.name, color: body.color || ['#7fc98f', '#d98cc4', '#e6d36a', '#8fd0e0'][ps.length % 4] }); }
      else if (body.action === 'rename') { const p = ps.find(x => x.id === body.id); if (p) { p.name = body.name; if (body.color) p.color = body.color; } }
      else if (body.action === 'remove') { if (ps.length < 2) throw new Error('An account keeps at least one profile.'); d.profiles = ps.filter(x => x.id !== body.id); d.active = (d.active || []).filter(x => x !== body.id); if (!d.active.length) d.active = [d.profiles[0].id]; }
      else if (body.action === 'active') {
        for (const id of body.ids) {  // demo PINs: whatever was set (the admin's profile starts with 1234)
          const p = ps.find(x => x.id === id);
          if (p && p.pin && !(d.active || []).includes(id) && (body.pins || {})[id] !== (p.pinCode || '1234')) throw new Error((body.pins || {})[id] ? 'That PIN isn\'t right. (Demo: 1234)' : 'Enter the PIN for ' + p.name + '.');
        }
        d.active = body.ids.slice(0, 1);  // one profile per screen
      } else if (body.action === 'pin') {
        const p = ps.find(x => x.id === body.id);
        if (p) { p.pin = !!body.pin; p.pinCode = body.pin || ''; }
      }
      dset(d);
      return demoMe();
    }
    return demoMe();
  }

  async function api(path, body, method) {
    if (demo && /^\/api\/(login|first-account|recover|logout|profiles|me)$/.test(path)) {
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
#pauth input[type=text], #pauth input[type=password], #pauth select { box-sizing: border-box; width: 100%; height: 44px; padding: 0 14px; border-radius: 12px; border: 1px solid var(--line, #4a3322);
  background: #00000040; color: inherit; font-size: 16px; margin: 0; }
#pauth button { appearance: none; border: 1px solid var(--line, #4a3322); background: #00000030; color: inherit; border-radius: 99px; height: 42px; padding: 0 18px;
  font: inherit; font-size: 15px; cursor: pointer; margin: 0; width: auto; }
#pauth button.pa-main { width: 100%; margin-top: 18px; background: var(--amber, #e8a33c); border-color: var(--amber, #e8a33c); color: #241509; font-weight: 600; }
#pauth .pa-err { color: #ff8a73; font-size: 14px; min-height: 20px; margin-top: 10px; }
#pauth .pa-box.pa-wide { width: min(100%, 640px); text-align: center; }
#pauth .pa-wide h2 { font-size: 32px; }
#pauth .pa-grid { display: flex; flex-wrap: wrap; justify-content: center; gap: 18px; margin: 18px 0 6px; }
#pauth .pa-tile { width: 112px; height: auto; border-radius: 0; margin: 0; display: flex; flex-direction: column; align-items: center; gap: 8px; cursor: pointer; position: relative;
  background: none; border: 0; color: inherit; padding: 0; font: inherit;
  /* a tap goes in: phones don't select the name or offer to copy it */
  user-select: none; -webkit-user-select: none; -webkit-touch-callout: none; -webkit-tap-highlight-color: transparent; touch-action: manipulation; }
#pauth .pa-tile .pa-av { width: 96px; height: 96px; border-radius: 22px; display: flex; align-items: center; justify-content: center;
  font: 700 42px Georgia, serif; color: #241509; border: 3px solid transparent; transition: transform .12s, border-color .12s; }
#pauth .pa-tile:hover .pa-av, #pauth .pa-tile:focus-visible .pa-av { transform: scale(1.05); border-color: var(--cream, #f2e6c9); }
#pauth .pa-tile.cur .pa-av { border-color: var(--amber, #e8a33c); }
#pauth .pa-tile.sel .pa-av { border-color: var(--amber, #e8a33c); }
#pauth .pa-tile .pa-nm { font-size: 15px; max-width: 112px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; color: var(--dim, #a8987a); }
#pauth .pa-tile.cur .pa-nm, #pauth .pa-tile.sel .pa-nm { color: var(--cream, #f2e6c9); }
#pauth .pa-tile .pa-badge { position: absolute; top: -6px; right: 2px; width: 28px; height: 28px; border-radius: 50%; background: var(--amber, #e8a33c);
  color: #241509; display: flex; align-items: center; justify-content: center; font-weight: 700; font-size: 16px; }
#pauth .pa-tile .pa-edit { position: absolute; inset: 0 8px auto; height: 96px; border-radius: 22px; background: #0008; display: flex; align-items: center; justify-content: center; font-size: 28px; color: #fff; }
#pauth .pa-tile.pa-addt .pa-av { background: none; border: 2px dashed var(--line, #4a3322); color: var(--dim, #a8987a); font: 300 48px system-ui, sans-serif; }
#pauth .pa-links { display: flex; flex-wrap: wrap; justify-content: center; gap: 10px; margin-top: 14px; }
#pauth .pa-count { font-size: 13px; color: var(--dim, #a8987a); margin-top: 12px; min-height: 18px; }
#pauth .pa-x { position: absolute; top: 14px; right: 14px; }
#pauth .pa-box { position: relative; max-height: calc(100vh - 8vmin); max-height: calc(100dvh - 8vmin); overflow-y: auto; box-sizing: border-box; }  /* phones on their side: it scrolls */
#pauth .pa-ed { text-align: left; }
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
  // mode: false = sign in, true = first account, 'recover' = set an admin password (the board's
  // BOOT button was held, so someone is at the radio).
  function loginForm(mode) {
    const setup = mode === true, recover = mode === 'recover', fresh = setup || recover;
    return new Promise(resolve => {
      if (!root) build();
      root.className = 'open';
      const intro = setup ? 'Welcome! Make the first account — it runs the radio (settings, accounts, guests). You can add more people later.'
        : recover ? 'Recovery: set a new admin password. Use an admin\'s name to reset theirs, or a new name to make a new admin. That account is signed out everywhere else.'
        : 'Sign in to use the radio.';
      const modes = [[false, 'sign-in'], [true, 'first-run'], ['recover', 'recovery']].filter(m => m[0] !== mode);
      root.innerHTML = `<form class="pa-box" autocomplete="on">
        <h2>${recover ? 'Recovery' : 'Shantyman'}</h2>
        <p>${intro}</p>
        <label>Name</label><input type="text" name="username" autocomplete="username" autocapitalize="off" required>
        <label>${recover ? 'New password' : 'Password'}</label><input type="password" name="password" autocomplete="${fresh ? 'new-password' : 'current-password'}" required>
        ${fresh ? '<label>Password again</label><input type="password" name="password2" autocomplete="new-password" required>' : ''}
        <button class="pa-main" type="submit">${setup ? 'Create account' : recover ? 'Set password and sign in' : 'Sign in'}</button>
        <div class="pa-err"></div>
        ${fresh ? '' : '<div class="pa-note">Guests: scan the QR code on the radio\'s display instead.<br>Forgot the admin password? Hold the BOOT button on the radio\'s board for 10 seconds (within 2 minutes of switching it on), then reload this page.</div>'}
        ${demo ? `<div class="pa-note">Demo: any name and a password of 6+ characters. Show the ${modes.map(m => `<a href="#" class="pa-flip" data-m="${m[1]}" style="color:var(--amber,#e8a33c)">${m[1]}</a>`).join(' or ')} screen.</div>` : ''}
      </form>`;
      const f = $('form', root);
      setTimeout(() => f.username.focus(), 50);
      root.querySelectorAll('.pa-flip').forEach(a => a.onclick = e => {
        e.preventDefault();
        const m = a.dataset.m === 'first-run' ? true : a.dataset.m === 'recovery' ? 'recover' : false;
        const d = dget(); d.state = m === true ? 'new' : m === 'recover' ? 'recover' : 'out'; dset(d);
        loginForm(m).then(resolve);
      });
      f.onsubmit = async e => {
        e.preventDefault();
        const err = $('.pa-err', root);
        if (fresh && f.password.value !== f.password2.value) { err.textContent = 'The passwords don\'t match.'; return; }
        try {
          me = await api(setup ? '/api/first-account' : recover ? '/api/recover' : '/api/login', { name: f.username.value.trim(), password: f.password.value });
          close(); resolve(me);
        } catch (x) { err.textContent = x.message; }
      };
    });
  }

  let checking = null;   // the page and its All controls panel both ask; one sign-in serves both
  // The page is hidden until this is done (html.pa-wait, set in the page's head): then shown.
  const reveal = () => document.documentElement.classList.remove('pa-wait');
  function check() { return checking || (checking = doCheck().finally(reveal)); }
  // This tab has asked "Who's listening?" for this account: reloading it (or going on from the
  // sign-in page to the radio) doesn't ask again. Closing the tab, signing out or another account does.
  const ASKED = 'shantymanAsked';
  async function doCheck() {
    if (demo) {
      const st = dget().state;
      me = st === 'out' || st === 'new' || st === 'recover' ? await loginForm(st === 'recover' ? 'recover' : st === 'new') : demoMe();
    } else {
      if (location.protocol !== 'https:') return { legacy: true };
      let out = null;
      try { me = await api('/api/me'); if (me.signedIn === false) out = me; }
      catch (e) {
        if (e.status === 404) return { legacy: true };
        out = e.data || {};  // older radios answer 401
      }
      if (out) me = await loginForm(out.recover ? 'recover' : !!out.setup);
    }
    // More than one profile → "Who's listening?" when the page is first opened (like Netflix);
    // switching later is a tap on the name chip.
    let asked = false;
    try { asked = !!me.account && sessionStorage.getItem(ASKED) === me.account; } catch (e) {}
    if (!me.guest && me.profiles && me.profiles.length > 1 && !asked) {
      await pickProfiles(true);
      try { if (me.account) sessionStorage.setItem(ASKED, me.account); } catch (e) {}
    }
    return me;
  }

  // ---------------------------------------------------------------- profiles sheet
  // Netflix-style: the account signs in once on a device; then "Who's listening?" shows the
  // account's profiles as tiles. Tap one to go in; tap the name chip later to switch.
  // At start-up a screen nobody touches carries on as its last profile after a few seconds,
  // so a wall display comes back by itself after a power cut.
  const lastKey = () => 'shantymanLast.' + (me && me.account);
  function pickProfiles(first) {
    return new Promise(resolve => {
      if (!root) build();
      let mode = 'pick', sel = (me.active || []).slice(), timer = 0, left = 0, editing = null;
      const stopTimer = () => { clearInterval(timer); timer = 0; const c = $('.pa-count', root); if (c) c.textContent = ''; };
      // A PIN-protected profile this screen doesn't have yet asks for its PIN first.
      const askPin = p => new Promise(ok => {
        root.innerHTML = `<div class="pa-box"><h2>${esc(p.name)}</h2><p>Enter the PIN for this profile.${demo ? ' (Demo PIN: 1234)' : ''}</p>
          <input type="password" class="pa-pin" inputmode="numeric" autocomplete="off" maxlength="8" placeholder="PIN" style="font-size:24px;letter-spacing:.3em;text-align:center">
          <div class="pa-err"></div><div class="pa-row" style="margin-top:14px"><button class="pa-main" data-pin-ok style="margin:0;flex:1">OK</button><button data-pin-no>Cancel</button></div></div>`;
        const inp = $('.pa-pin', root);
        const go = () => ok(inp.value.trim());
        $('[data-pin-ok]', root).onclick = go;
        $('[data-pin-no]', root).onclick = () => ok(null);
        inp.onkeydown = e => { if (e.key === 'Enter') { e.preventDefault(); go(); } };
        setTimeout(() => inp.focus(), 30);
      });
      const done = async ids => {
        stopTimer();
        const pins = {};
        for (const id of ids) {
          const p = (me.profiles || []).find(x => x.id === id);
          if (!p || !p.pin || (me.active || []).includes(id)) continue;
          const pin = await askPin(p);
          if (pin === null) return draw();
          pins[id] = pin;
        }
        try {
          me = await api('/api/profiles', { action: 'active', ids, pins });
          try { localStorage.setItem(lastKey(), JSON.stringify(ids)); } catch (e) {}
          close(); notify(); resolve(me);
        } catch (x) { draw(); $('.pa-err', root).textContent = x.message; }
      };
      const av = p => `<div class="pa-av" style="background:${esc(p.color)}">${esc((p.name || '?').slice(0, 1).toUpperCase())}</div>`;
      const draw = () => {
        root.className = first ? 'open' : 'open sheet';
        const ps = me.profiles || [];
        const tiles = ps.map(p => {
          const cls = !first && mode === 'pick' && (me.active || []).includes(p.id) ? 'cur' : '';
          return `<button class="pa-tile ${cls}" data-id="${p.id}" title="${esc(p.name)}">${av(p)}<span class="pa-nm">${esc(p.name)}${p.pin ? ' 🔒' : ''}</span>
            ${mode === 'manage' ? '<span class="pa-edit">✎</span>' : ''}</button>`;
        }).join('') + (mode === 'manage' && ps.length < 8 ? `<button class="pa-tile pa-addt" data-add><div class="pa-av">+</div><span class="pa-nm">Add profile</span></button>` : '');
        const title = mode === 'manage' ? 'Manage profiles' : 'Who\'s listening?';
        const sub = mode === 'manage' ? 'Tap a profile to rename or remove it.' : '';
        root.innerHTML = `<div class="pa-box pa-wide">
          ${first ? '' : '<button class="pa-x" data-close title="Close">✕</button>'}
          <h2>${title}</h2>${sub ? `<p>${sub}</p>` : ''}
          ${editing ? editForm() : `<div class="pa-grid">${tiles}</div>`}
          <div class="pa-err"></div>
          ${editing ? '' : mode === 'pick' ? `<div class="pa-links">${me.role === 'limited' ? '' : '<button data-manage>Manage profiles</button>'}</div>
            <div class="pa-count"></div>
            <div class="pa-foot"><span class="pa-note">Signed in as ${esc(me.account)}${me.role === 'admin' ? ' (admin)' : ''}</span><button data-out>Sign out</button></div>`
          : `<button class="pa-main" data-done>Done</button>`}
        </div>`;
        wire();
      };
      const editForm = () => {
        const p = editing === 'new' ? { name: '', color: '#7fc98f' } : me.profiles.find(x => x.id === editing);
        return `<div class="pa-ed">
          <label>Name</label><input type="text" class="pa-name" maxlength="32" value="${esc(p.name)}" placeholder="Profile name">
          <label>Colour</label><div class="pa-row" style="margin-top:4px">${['#e8a33c', '#6fa8ff', '#7fc98f', '#d98cc4', '#e6d36a', '#8fd0e0', '#e07a5f', '#b8a1e3'].map(c =>
            `<button class="pa-col" data-col="${c}" style="width:36px;height:36px;padding:0;border-radius:50%;background:${c};${c === p.color ? 'outline:3px solid var(--cream,#f2e6c9);outline-offset:2px' : ''}"></button>`).join('')}</div>
          ${editing === 'new' ? '' : `<label style="margin-top:14px">PIN ${p.pin ? '(set)' : '(optional)'}</label>
          <p style="margin:2px 0 6px;font-size:13px;opacity:.8">A PIN is asked for when someone picks this profile on a new screen, or links Alexa or Google to it.</p>
          ${p.pin && me.role !== 'admin' ? '<input type="password" class="pa-pincur" inputmode="numeric" autocomplete="off" maxlength="8" placeholder="Current PIN">' : ''}
          <input type="password" class="pa-pinnew" inputmode="numeric" autocomplete="off" maxlength="8" placeholder="${p.pin ? 'New PIN (4–8 digits)' : '4–8 digits'}" style="margin-top:6px">
          <div class="pa-row" style="margin-top:6px"><button data-pin-set>${p.pin ? 'Change PIN' : 'Set PIN'}</button>${p.pin ? '<button data-pin-clear>Remove PIN</button>' : ''}</div>`}
          ${editing !== 'new' && me.role !== 'limited' ? `<label style="margin-top:14px">Profile type</label>
          <select class="pa-type">${typeChoices().map(([v, n]) => `<option value="${v}"${v === (p.type || acctRole()) ? ' selected' : ''}>${n}</option>`).join('')}</select>
          <p style="margin:2px 0 6px;font-size:13px;opacity:.8">Limited: play, pick moods and looks, keep favourites, and turn it up only so far. Nothing else changes, and the app opens as the simple remote.</p>
          <div class="pa-volrow"${(p.type || acctRole()) === 'limited' ? '' : ' hidden'}><label>Loudest it can go</label><select class="pa-maxvol">${[20, 30, 40, 50, 60, 70, 80, 100].map(v => `<option${v === (p.maxVol || 60) ? ' selected' : ''}>${v}</option>`).join('')}</select></div>` : ''}
          <div class="pa-row" style="margin-top:18px"><button class="pa-main" data-save style="margin:0;flex:1">Save</button>
            ${editing !== 'new' && me.profiles.length > 1 ? '<button data-del>Remove</button>' : ''}<button data-cancel>Cancel</button></div>
        </div>`;
      };
      // Profile types up to the account's own role.
      const acctRole = () => me.accountRole || 'admin';
      const typeChoices = () => [['admin', 'Admin'], ['member', 'Member'], ['limited', 'Limited']].filter(([v]) => acctRole() === 'admin' || v !== 'admin');
      let col = null;
      const wire = () => {
        const ty = $('.pa-type', root); if (ty) ty.onchange = () => { $('.pa-volrow', root).hidden = ty.value !== 'limited'; };
        root.querySelectorAll('.pa-tile[data-id]').forEach(b => b.onclick = () => {
          stopTimer();
          const id = b.dataset.id;
          if (mode === 'pick') return done([id]);
          if (mode === 'manage') { editing = id; col = null; draw(); setTimeout(() => { const n = $('.pa-name', root); if (n) n.focus(); }, 30); }
        });
        const on = (q, f) => { const el = $(q, root); if (el) el.onclick = e => { e.preventDefault(); stopTimer(); f(el); }; };
        on('[data-add]', () => { editing = 'new'; col = null; draw(); setTimeout(() => $('.pa-name', root).focus(), 30); });
        on('[data-manage]', () => { mode = 'manage'; draw(); });
        on('[data-close]', () => { close(); resolve(me); });
        on('[data-out]', async () => { try { await api('/api/logout', {}); } catch (x) {} try { localStorage.removeItem(lastKey()); sessionStorage.removeItem(ASKED); } catch (x) {} location.reload(); });
        on('[data-done]', () => {
          mode = 'pick'; draw();
        });
        root.querySelectorAll('[data-col]').forEach(b => b.onclick = e => { e.preventDefault(); col = b.dataset.col;
          root.querySelectorAll('[data-col]').forEach(x => x.style.outline = x === b ? '3px solid var(--cream,#f2e6c9)' : ''); b.style.outlineOffset = '2px'; });
        on('[data-cancel]', () => { editing = null; draw(); });
        on('[data-save]', async () => {
          const name = $('.pa-name', root).value.trim();
          if (!name) { $('.pa-err', root).textContent = 'Give it a name.'; return; }
          try {
            if (editing === 'new') me = await api('/api/profiles', { action: 'add', name, color: col || undefined });
            else {
              const p = me.profiles.find(x => x.id === editing); me = await api('/api/profiles', { action: 'rename', id: editing, name, color: col || p.color });
              const type = $('.pa-type', root), vol = $('.pa-maxvol', root);
              if (type && (type.value !== (p.type || acctRole()) || +vol.value !== (p.maxVol || 60))) me = await api('/api/profiles', { action: 'type', id: editing, type: type.value, maxVol: +vol.value });
            }
            editing = null; draw(); notify();
          } catch (x) { $('.pa-err', root).textContent = x.message; }
        });
        const setPin = async pin => {
          const cur = $('.pa-pincur', root);
          try {
            me = await api('/api/profiles', { action: 'pin', id: editing, pin, current: cur ? cur.value.trim() : '' });
            draw(); $('.pa-err', root).textContent = pin ? 'PIN saved.' : 'PIN removed.';
          } catch (x) { $('.pa-err', root).textContent = x.message; }
        };
        on('[data-pin-set]', () => {
          const pin = ($('.pa-pinnew', root).value || '').trim();
          if (!/^\d{4,8}$/.test(pin)) { $('.pa-err', root).textContent = 'A PIN is 4 to 8 digits.'; return; }
          setPin(pin);
        });
        on('[data-pin-clear]', () => setPin(''));
        on('[data-del]', async b => {
          if (b.dataset.armed !== '1') { b.dataset.armed = '1'; b.textContent = 'Remove — sure?'; return; }
          try { me = await api('/api/profiles', { action: 'remove', id: editing }); editing = null; draw(); notify(); } catch (x) { $('.pa-err', root).textContent = x.message; }
        });
        const nm = $('.pa-name', root);
        if (nm) nm.onkeydown = e => { if (e.key === 'Enter') { e.preventDefault(); $('[data-save]', root).click(); } };
      };
      draw();
      // Start-up only: carry on as the last profile(s) if nobody picks within 10 s.
      if (first) {
        let last = null; try { last = JSON.parse(localStorage.getItem(lastKey()) || 'null'); } catch (e) {}
        const ids = (last || []).filter(id => me.profiles.some(p => p.id === id && (!p.pin || (me.active || []).includes(id))));  // a PIN profile doesn't carry on by itself
        if (ids.length) {
          const names = ids.map(id => me.profiles.find(p => p.id === id).name).join(' + ');
          left = 10;
          const tick = () => { const c = $('.pa-count', root); if (!c) return stopTimer(); if (left <= 0) return done(ids); c.textContent = `Carrying on as ${names} in ${left} s`; left--; };
          tick(); timer = setInterval(tick, 1000);
          root.addEventListener('pointerdown', stopTimer, { once: true });
        }
      }
    });
  }

  function notify() { listeners.forEach(fn => { try { fn(me); } catch (e) {} }); }
  // Short label for a header chip: "Ryan" or "Ryan + Kids".
  function label() {
    if (!me || me.legacy || me.guest || !me.profiles) return '';
    const names = (me.active || []).map(id => (me.profiles.find(p => p.id === id) || {}).name).filter(Boolean);
    return names.length > 2 ? names[0] + ' + ' + (names.length - 1) : names.join(' + ');
  }

  // The radio moved to a new address (a new DHCP lease)? After 30 s without it, ask Find my radio
  // (the voice service) where this radio, by its id, is now; if it's on the same home connection at
  // another address, go there. Only when the page was opened by number (a .local name follows the
  // radio by itself), and only to a different number, so a restart or a power cut just waits.
  // The new address is a new site to the browser: it asks to sign in again there.
  const findBack = (() => {
    let id = '', service = '', downSince = 0, timer = null, busy = false;
    const isIp = h => /^\d{1,3}(\.\d{1,3}){3}$/.test(h);
    async function check() {
      if (!downSince || busy || !id || !/^https:\/\//.test(service) || !isIp(location.hostname) || Date.now() - downSince < 30000) return;
      busy = true;
      try {
        const j = await (await fetch(service.replace(/\/+$/, '') + '/find/where?id=' + encodeURIComponent(id), { cache: 'no-store' })).json();
        if (j.ip && isIp(j.ip) && j.ip !== location.hostname) location.href = 'https://' + (j.name || j.ip) + location.pathname + location.search;
      } catch (e) {}
      busy = false;
    }
    return {
      up(s) {  // each state message: the radio is here; remember who it is
        downSince = 0;
        if (s && s.radioId) id = s.radioId;
        if (s && s.cloud && s.cloud.service) service = s.cloud.service;
      },
      down() {  // the connection dropped
        if (!downSince) downSince = Date.now();
        if (!timer) timer = setInterval(check, 15000);
      },
    };
  })();

  window.ShantymanAuth = {
    findBack,
    init(o) { demo = !!(o && o.demo); },
    check, me: () => me, label,
    signIn() { return check(); },
    reveal,
    openMenu() { if (me && !me.legacy && !me.guest) pickProfiles(false); },
    onChange(fn) { listeners.push(fn); },
    api,
  };
})();
