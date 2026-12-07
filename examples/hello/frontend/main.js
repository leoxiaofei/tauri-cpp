// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Frontend for the HelloTauri example.
const api = window.__TAURI__;

const el = (id) => document.getElementById(id);
const show = (id, value) => {
  el(id).textContent = typeof value === 'string' ? value : JSON.stringify(value, null, 2);
};

el('greet').addEventListener('click', async () => {
  try {
    const reply = await api.invoke('greet', { name: el('name').value });
    show('command-output', reply);
  } catch (error) {
    show('command-output', 'error: ' + error);
  }
});

el('add').addEventListener('click', async () => {
  const sum = await api.invoke('add_numbers', { a: 20, b: 22 });
  show('command-output', 'add_numbers returned ' + sum);
});

el('square').addEventListener('click', async () => {
  const square = await api.invoke('slow_square', { value: 9 });
  show('command-output', 'slow_square returned ' + square);
});

el('bump').addEventListener('click', async () => {
  const value = await api.invoke('bump_counter', {});
  el('counter').textContent = String(value);
});

el('emit').addEventListener('click', async () => {
  await api.emit('frontend-ping', { from: 'webview', at: Date.now() });
  show('event-output', 'frontend-ping emitted; waiting for backend-ping…');
});

api.listen('backend-ping', (event) => {
  show('event-output', event.payload);
});

api.listen('app-ready', (event) => {
  show('event-output', 'app-ready: ' + event.payload);
});

el('title').addEventListener('click', async () => {
  const win = api.window.getCurrent();
  await win.setTitle('Hello, Tauri C++ — renamed');
  show('window-output', await win.title());
});

el('size').addEventListener('click', async () => {
  const win = api.window.getCurrent();
  await win.setSize({ width: 1100, height: 760 });
  show('window-output', await win.innerSize());
});

el('info').addEventListener('click', async () => {
  show('window-output', await api.invoke('window_info', {}));
});

(async () => {
  const [name, version] = await Promise.all([api.app.name(), api.app.version()]);
  el('app-info').textContent = `${name} ${version} — commands, events, state and window IPC are live`;
})();
