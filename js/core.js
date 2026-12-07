// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Core IPC/event bridge injected into every webview before page load.
// This is the C++ counterpart of Tauri's `core.js` + `ipc-protocol.js`.
;(function () {
  'use strict'

  if (window.__TAURI_INTERNALS__ && window.__TAURI_INTERNALS__.__ready__) {
    return
  }

  const bridge = window.chrome && window.chrome.webview
  const internals = window.__TAURI_INTERNALS__ || {}

  // ---- callback registry -------------------------------------------------
  const callbacks = new Map()
  let nextCallbackId = 1

  function transformCallback(callback, once) {
    const identifier = nextCallbackId++
    callbacks.set(identifier, { callback, once: !!once })
    return identifier
  }

  function unregisterCallback(identifier) {
    callbacks.delete(identifier)
  }

  function runCallback(identifier, data) {
    const entry = callbacks.get(identifier)
    if (!entry) return
    if (entry.once) callbacks.delete(identifier)
    try {
      entry.callback(data)
    } catch (error) {
      console.error('[tauri] callback failed', error)
    }
  }

  // ---- invoke ------------------------------------------------------------
  function invoke(command, payload, options) {
    return new Promise((resolve, reject) => {
      if (!bridge) {
        reject(new Error('window.chrome.webview is not available'))
        return
      }
      const callbackId = transformCallback(resolve, true)
      const errorId = transformCallback(reject, true)
      try {
        bridge.postMessage(
          JSON.stringify({
            cmd: command,
            callbackId,
            errorId,
            payload: payload === undefined || payload === null ? {} : payload
          })
        )
      } catch (error) {
        unregisterCallback(callbackId)
        unregisterCallback(errorId)
        reject(error)
      }
    })
  }

  // ---- message dispatch (C++ -> JS) --------------------------------------
  const eventListeners = Object.create(null)

  function dispatchMessage(message) {
    if (!message || typeof message !== 'object') return
    switch (message.type) {
      case 'response':
        runCallback(message.id, message.data)
        break
      case 'event': {
        const listeners = eventListeners[message.event]
        if (!listeners) return
        for (const id of message.ids) {
          const handler = listeners[id]
          if (!handler) continue
          try {
            handler({ event: message.event, id, payload: message.payload })
          } catch (error) {
            console.error('[tauri] event handler failed', error)
          }
        }
        break
      }
      default:
        break
    }
  }

  if (bridge) {
    bridge.addEventListener('message', (event) => dispatchMessage(event.data))
  }

  function registerEventListener(event, id, handler) {
    const listeners = eventListeners[event] || (eventListeners[event] = Object.create(null))
    listeners[id] = handler
  }

  function unregisterEventListener(event, id) {
    const listeners = eventListeners[event]
    if (listeners) delete listeners[id]
  }

  // ---- public internals --------------------------------------------------
  internals.invoke = invoke
  internals.transformCallback = transformCallback
  internals.unregisterCallback = unregisterCallback
  internals.runCallback = runCallback
  internals.registerEventListener = registerEventListener
  internals.unregisterEventListener = unregisterEventListener
  internals.metadata = internals.metadata || {
    currentWindow: { label: '' },
    currentWebview: { label: '' }
  }
  internals.__ready__ = true

  Object.defineProperty(window, '__TAURI_INTERNALS__', {
    value: internals,
    configurable: false,
    writable: false
  })
})()
