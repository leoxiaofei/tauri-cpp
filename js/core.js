// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Core IPC/event bridge injected into every webview before page load.
// Supports the three native transports used by the backends:
//   * WebView2  -> window.chrome.webview.postMessage
//   * WKWebView -> window.webkit.messageHandlers.tauri.postMessage
//   * WebKitGTK -> window.webkit.messageHandlers.tauri.postMessage
// Host -> page delivery is either the WebView2 "message" event or
// `__TAURI_INTERNALS__.receiveJson(<json string>)` evaluated by the host.
;(function () {
  'use strict'

  if (window.__TAURI_INTERNALS__ && window.__TAURI_INTERNALS__.__ready__) {
    return
  }

  const webview2 = window.chrome && window.chrome.webview
  const webkit =
    window.webkit &&
    window.webkit.messageHandlers &&
    window.webkit.messageHandlers.tauri

  function postRaw(payload) {
    // IPC belongs to the top-level app document only.
    if (window.top !== window) {
      throw new Error('IPC is only available from the top frame')
    }
    if (webview2 && typeof webview2.postMessage === 'function') {
      webview2.postMessage(payload)
      return
    }
    if (webkit && typeof webkit.postMessage === 'function') {
      webkit.postMessage(payload)
      return
    }
    throw new Error('no IPC transport is available')
  }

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
      const callbackId = transformCallback(resolve, true)
      const errorId = transformCallback(reject, true)
      try {
        postRaw(
          JSON.stringify({
            cmd: command,
            callbackId,
            errorId,
            invokeKey: internals.invokeKey || '',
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

  // ---- message dispatch (host -> JS) -------------------------------------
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

  if (webview2) {
    webview2.addEventListener('message', (event) => dispatchMessage(event.data))
  }

  function receive(value) {
    if (typeof value === 'string') {
      try {
        dispatchMessage(JSON.parse(value))
      } catch (error) {
        console.error('[tauri] invalid message', error)
      }
      return
    }
    dispatchMessage(value)
  }

  function receiveJson(text) {
    receive(text)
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
  internals.receive = receive
  internals.receiveJson = receiveJson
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
