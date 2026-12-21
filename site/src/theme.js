const key = 'ariamist.site.theme';
const meta = document.querySelector('meta[name="color-scheme"]');
const control = document.querySelector('#theme');
const system = matchMedia('(prefers-color-scheme: dark)');
const preview = document.querySelector('.preview');

function apply(value) {
  const mode = value === 'light' || value === 'dark' ? value : 'system';
  const dark = mode === 'dark' || (mode === 'system' && system.matches);
  meta.content = mode === 'system' ? 'light dark' : mode;
  control.value = mode;
  control.title = control.selectedOptions[0].textContent.trim();
  const file = dark ? 'workspace-dark.png' : 'workspace.png';
  preview.href = file;
  preview.querySelector('img').src = file;
}

apply(meta.content);
control.hidden = false;
control.addEventListener('change', () => {
  apply(control.value);
  try {
    if (control.value === 'system') localStorage.removeItem(key);
    else localStorage.setItem(key, control.value);
  } catch { /* Continue with the selected theme for this page. */ }
});
system.addEventListener('change', () => {
  if (control.value === 'system') apply('system');
});
window.addEventListener('storage', event => {
  if (event.key === key || event.key === null) apply(event.newValue);
});
