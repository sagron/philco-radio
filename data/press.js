// Every button shows it was pressed, and shows it's still working while the radio answers.
//   - Pressed: it dips and brightens (class "pressing"), held at least 150 ms so a quick tap on a
//     touch screen still shows.
//   - Working: if the press sent a request to the radio (fetch) that takes more than a quarter of a
//     second, the button pulses (class "working") until the answer is back.
// Included by display.html and index.html; setup.html has its own copy inline (it's served on the
// setup network, where other files need the password).
(function () {
  'use strict';
  if (window.shantymanPress) return;  // display.html and index.html can both bring it in
  window.shantymanPress = true;

  const SEL = 'button, [role="button"], summary';
  const css = document.createElement('style');
  css.textContent = `
button, [role="button"], summary { transition: scale .08s ease-out, filter .08s ease-out; }
.pressing:not(:disabled) { scale: .94; filter: brightness(1.3); }
.working { cursor: progress; animation: shantymanWorking .9s ease-in-out infinite; }
@keyframes shantymanWorking { 50% { filter: brightness(1.45); } }
@media (prefers-reduced-motion: reduce) {
  button, [role="button"], summary { transition: none; }
  .pressing:not(:disabled) { scale: none; }
  .working { animation: none; filter: brightness(1.3); }
}`;
  document.head.appendChild(css);

  document.addEventListener('pointerdown', e => {
    const b = e.target.closest && e.target.closest(SEL);
    if (!b || b.disabled) return;
    b.classList.add('pressing');
    const t0 = performance.now();
    const up = () => {
      removeEventListener('pointerup', up, true);
      removeEventListener('pointercancel', up, true);
      setTimeout(() => b.classList.remove('pressing'), Math.max(0, 150 - (performance.now() - t0)));
    };
    addEventListener('pointerup', up, true);
    addEventListener('pointercancel', up, true);
  }, true);

  // Which button a request belongs to: the one clicked just before it was sent.
  let clicked = null, clickedAt = 0;
  document.addEventListener('click', e => {
    const b = e.target.closest && e.target.closest(SEL);
    if (b) { clicked = b; clickedAt = performance.now(); }
  }, true);
  const pending = new Map();  // button -> requests still out
  const realFetch = window.fetch.bind(window);
  window.fetch = function (...args) {
    const b = clicked && performance.now() - clickedAt < 400 ? clicked : null;
    const p = realFetch(...args);
    if (!b) return p;
    pending.set(b, (pending.get(b) || 0) + 1);
    const show = setTimeout(() => { if (pending.get(b)) b.classList.add('working'); }, 250);
    const done = () => {
      const n = (pending.get(b) || 1) - 1;
      if (n > 0) { pending.set(b, n); return; }
      pending.delete(b);
      clearTimeout(show);
      b.classList.remove('working');
    };
    p.then(done, done);
    return p;
  };
})();
