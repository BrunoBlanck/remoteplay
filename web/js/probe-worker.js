// Verifica o que existe dentro de um Web Worker (onde o player final vai rodar).
self.postMessage({
  VideoDecoder: typeof VideoDecoder !== 'undefined',
  AudioDecoder: typeof AudioDecoder !== 'undefined',
  OffscreenCanvas: typeof OffscreenCanvas !== 'undefined',
  WebSocket: typeof WebSocket !== 'undefined',
  webgl2: (function () {
    try { return !!new OffscreenCanvas(4, 4).getContext('webgl2'); } catch (e) { return false; }
  })()
});
