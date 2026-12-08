// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Ergonomically shaped JS API, the counterpart of `@tauri-apps/api`.
// Injected after core.js.
;(function () {
  'use strict'

  const internals = window.__TAURI_INTERNALS__
  if (!internals) {
    console.error('[tauri] core.js must be loaded before api.js')
    return
  }

  const invoke = internals.invoke

  function currentLabel() {
    return (internals.metadata.currentWindow && internals.metadata.currentWindow.label) || ''
  }

  // ---- events ------------------------------------------------------------
  function listen(event, handler, options) {
    return new Promise((resolve, reject) => {
      const target = (options && options.target) || { kind: 'Any' }
      const handlerId = internals.transformCallback((data) => handler(data), false)
      internals.registerEventListener(event, handlerId, handler)
      invoke('plugin:event|listen', { event, target, handler: handlerId }).then(
        () => resolve(() => {
          internals.unregisterEventListener(event, handlerId)
          internals.unregisterCallback(handlerId)
          return invoke('plugin:event|unlisten', { event, eventId: handlerId })
        }),
        (error) => {
          internals.unregisterEventListener(event, handlerId)
          internals.unregisterCallback(handlerId)
          reject(error)
        }
      )
    })
  }

  function once(event, handler, options) {
    let unlisten = null
    let fired = false
    const promise = listen(
      event,
      (data) => {
        if (fired) return
        fired = true
        if (unlisten) unlisten()
        handler(data)
      },
      options
    ).then((dispose) => {
      unlisten = dispose
      if (fired) return undefined
      return dispose
    })
    return promise
  }

  function emit(event, payload) {
    return invoke('plugin:event|emit', { event, payload: payload === undefined ? null : payload })
  }

  function emitTo(target, event, payload) {
    return invoke('plugin:event|emit_to', {
      event,
      target,
      payload: payload === undefined ? null : payload
    })
  }

  // ---- window ------------------------------------------------------------
  function createWindowHandle(label) {
    const call = (cmd, args) => invoke('plugin:window|' + cmd, Object.assign({ label }, args || {}))

    const handle = {
      label,
      setTitle: (value) => call('set_title', { value }),
      setMenu: (items) => invoke('plugin:menu|set_window_menu', { label, items }),
      removeMenu: () => invoke('plugin:menu|remove_window_menu', { label }),
      hasMenu: () => call('has_menu'),
      title: () => call('title'),
      close: () => call('close'),
      destroy: () => call('destroy'),
      show: () => call('show'),
      hide: () => call('hide'),
      setFocus: () => call('set_focus'),
      center: () => call('center'),
      setSize: (size) => call('set_size', size),
      innerSize: () => call('inner_size'),
      setPosition: (position) => call('set_position', position),
      outerPosition: () => call('outer_position'),
      setResizable: (value) => call('set_resizable', { value }),
      isResizable: () => call('is_resizable'),
      setDecorations: (value) => call('set_decorations', { value }),
      setAlwaysOnTop: (value) => call('set_always_on_top', { value }),
      setFullscreen: (value) => call('set_fullscreen', { value }),
      isFullscreen: () => call('is_fullscreen'),
      maximize: () => call('maximize'),
      unmaximize: () => call('unmaximize'),
      isMaximized: () => call('is_maximized'),
      minimize: () => call('minimize'),
      unminimize: () => call('unminimize'),
      isMinimized: () => call('is_minimized'),
      setVisible: (value) => call('set_visible', { value }),
      isVisible: () => call('is_visible'),
      scaleFactor: () => call('scale_factor'),
      setTheme: (value) => call('set_theme', { value }),
      theme: () => call('theme'),
      startDragging: () => call('start_dragging'),
      emit: (event, payload) => emitTo({ kind: 'Window', label }, event, payload),
      listen: (event, handler) =>
        listen(event, handler, { target: { kind: 'Window', label } }),
      once: (event, handler) => once(event, handler, { target: { kind: 'Window', label } })
    }
    return handle
  }

  function getCurrentWindow() {
    return createWindowHandle(currentLabel())
  }

  function getAllWindows() {
    return invoke('plugin:window|all').then((labels) => labels.map(createWindowHandle))
  }

  // ---- webview -----------------------------------------------------------
  function getCurrentWebview() {
    const label = currentLabel()
    const call = (cmd, args) => invoke('plugin:webview|' + cmd, Object.assign({ label }, args || {}))
    return {
      label,
      eval: (script) => call('eval', { script }),
      url: () => call('url'),
      openDevTools: () => call('open_devtools'),
      closeDevTools: () => call('close_devtools'),
      setZoom: (scale) => call('set_zoom', { scale })
    }
  }

  // ---- fs ---------------------------------------------------------------
  const fs = {
    readTextFile: (path, options) =>
      invoke('plugin:fs|read_text_file', { path, baseDir: (options && options.baseDir) || null }),
    writeTextFile: (path, contents, options) =>
      invoke('plugin:fs|write_text_file', { path, contents, baseDir: (options && options.baseDir) || null }),
    readBinaryFile: (path, options) =>
      invoke('plugin:fs|read_binary_file', { path, baseDir: (options && options.baseDir) || null }),
    writeBinaryFile: (path, contents, options) =>
      invoke('plugin:fs|write_binary_file', { path, contents, baseDir: (options && options.baseDir) || null }),
    exists: (path, options) =>
      invoke('plugin:fs|exists', { path, baseDir: (options && options.baseDir) || null }),
    mkdir: (path, options) =>
      invoke('plugin:fs|mkdir', {
        path,
        baseDir: (options && options.baseDir) || null,
        recursive: !(options && options.recursive === false)
      }),
    remove: (path, options) =>
      invoke('plugin:fs|remove', {
        path,
        baseDir: (options && options.baseDir) || null,
        recursive: !!(options && options.recursive)
      }),
    readDir: (path, options) =>
      invoke('plugin:fs|read_dir', { path, baseDir: (options && options.baseDir) || null }),
    rename: (from, to, options) =>
      invoke('plugin:fs|rename', { from, to, baseDir: (options && options.baseDir) || null }),
    copy: (from, to, options) =>
      invoke('plugin:fs|copy', { from, to, baseDir: (options && options.baseDir) || null }),
    metadata: (path, options) =>
      invoke('plugin:fs|metadata', { path, baseDir: (options && options.baseDir) || null }),
    canonicalize: (path, options) =>
      invoke('plugin:fs|canonicalize', { path, baseDir: (options && options.baseDir) || null })
  }

  // ---- dialog / clipboard / shell ---------------------------------------
  const dialog = {
    open: (options) => invoke('plugin:dialog|open', options || {}),
    save: (options) => invoke('plugin:dialog|save', options || {}),
    message: (title, message, kind) =>
      invoke('plugin:dialog|message', { title, message, kind: kind || 'info' })
  }

  const clipboard = {
    readText: () => invoke('plugin:clipboard|read_text'),
    writeText: (text) => invoke('plugin:clipboard|write_text', { text }),
    hasText: () => invoke('plugin:clipboard|has_text')
  }

  const shell = {
    open: (path) => invoke('plugin:shell|open', { path })
  }

  // ---- menu -------------------------------------------------------------
  const menu = {
    click: (id, label) => invoke('plugin:menu|click', label === undefined ? { id } : { id, label })
  }

  // ---- updater ----------------------------------------------------------
  const updater = {
    check: () => invoke('plugin:updater|check'),
    downloadAndInstall: () => invoke('plugin:updater|download_and_install'),
    currentVersion: () => invoke('plugin:updater|version')
  }

  // ---- app / path --------------------------------------------------------
  const app = {
    version: () => invoke('plugin:app|version'),
    name: () => invoke('plugin:app|name'),
    identifier: () => invoke('plugin:app|identifier'),
    tauriVersion: () => invoke('plugin:app|tauri_version'),
    exit: (code) => invoke('plugin:app|exit', { code: code === undefined ? 0 : code }),
    restart: () => invoke('plugin:app|restart')
  }

  function resolvePath(path, directory) {
    return invoke('plugin:path|resolve', { path, directory: directory || null })
  }

  const path = {
    appConfigDir: () => resolvePath('', 'AppConfig'),
    appDataDir: () => resolvePath('', 'AppData'),
    appLocalDataDir: () => resolvePath('', 'AppLocalData'),
    appCacheDir: () => resolvePath('', 'AppCache'),
    appLogDir: () => resolvePath('', 'AppLog'),
    resourceDir: () => resolvePath('', 'Resource'),
    homeDir: () => resolvePath('', 'Home'),
    tempDir: () => resolvePath('', 'Temp'),
    desktopDir: () => resolvePath('', 'Desktop'),
    documentDir: () => resolvePath('', 'Document'),
    resolve: resolvePath
  }

  const api = {
    invoke,
    listen,
    once,
    emit,
    emitTo,
    app,
    path,
    fs,
    dialog,
    clipboard,
    shell,
    menu,
    updater,
    window: { getCurrent: getCurrentWindow, getAll: getAllWindows },
    webview: { getCurrent: getCurrentWebview }
  }

  Object.defineProperty(window, '__TAURI__', {
    value: api,
    configurable: false,
    writable: false
  })
})()






