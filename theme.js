// Loaded in <head> without defer, so a saved theme applies before the first paint.
(() => {
  const root = document.documentElement, system = matchMedia('(prefers-color-scheme: dark)'), KEY = 'pk-theme';
  const saved = () => { try { return localStorage.getItem(KEY); } catch { return null; } };
  const isDark = () => (root.dataset.theme || (system.matches ? 'dark' : 'light')) === 'dark';
  function apply() {
    const theme = saved();
    if (theme === 'light' || theme === 'dark') root.dataset.theme = theme; else delete root.dataset.theme;
    show();
  }
  function show() {
    document.querySelector('meta[name=theme-color]').content = getComputedStyle(root).backgroundColor;
    document.querySelectorAll('.theme').forEach(b => b.setAttribute('aria-pressed', isDark()));
    dispatchEvent(new Event('themechange'));
  }
  apply();
  system.addEventListener('change', show);
  addEventListener('storage', e => { if (e.key === KEY || e.key === null) apply(); });
  addEventListener('DOMContentLoaded', () => {
    show();
    document.querySelectorAll('.theme').forEach(b => b.addEventListener('click', () => {
      const theme = isDark() ? 'light' : 'dark';
      root.dataset.theme = theme;
      // Choosing what the system already uses goes back to following it.
      try { if ((theme === 'dark') === system.matches) localStorage.removeItem(KEY); else localStorage.setItem(KEY, theme); } catch { /* storage blocked: lasts for this page only */ }
      show();
    }));
  });
})();
