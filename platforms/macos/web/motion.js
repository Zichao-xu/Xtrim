// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Isolate the local drawing from the desktop app's privileged message bridge.
function mountDrawing(frame, name, receive) {
  if (!['register', 'accord'].includes(name)) throw Error('Unknown drawing');
  frame.setAttribute('sandbox', 'allow-scripts');
  frame.setAttribute('aria-hidden', 'true');
  frame.tabIndex = -1;
  frame.style.cssText = 'border:0;pointer-events:none;width:100%;height:100%';
  const {port1, port2} = new MessageChannel();
  let disposed = false;
  port1.onmessage = e => {
    if (!disposed && (e.data === null || Array.isArray(e.data))) receive(JSON.stringify(e.data));
  };
  frame.onload = () => {
    if (!disposed) frame.contentWindow.postMessage('drawing', '*', [port2]);
  };
  frame.src = 'assets/assets/motion/' + name + '.html';
  return state => {
    if (state !== undefined) return port1.postMessage(JSON.parse(state));
    disposed = true;
    frame.onload = null;
    port1.close();
  };
}
