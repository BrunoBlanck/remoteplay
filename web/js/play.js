// remoteplay - player da TV.
// WebSocket seguro -> frames H.264 (Annex B) -> WebCodecs VideoDecoder -> canvas.
// Mensagem binaria do PC: u8 tipo | u8 flags (bit0 = keyframe) | u16 | u32 seq | u64 ts_captura_us | H.264
'use strict';

const $ = (s) => document.querySelector(s);
const canvas = $('#screen');
const ctx = canvas.getContext('2d', { alpha: false, desynchronized: true });
const hud = $('#hud');

let ws = null;
let decoder = null;
let configured = false;
let waitKey = true;
let useHwPref = true;
let playing = false;
let lastSeq = -1;

// Sincronia de relogio com o PC (estilo NTP, pelo menor RTT).
const clockSamples = [];
let clockOffset = null; // us_pc - us_tv
let rttMs = 0;

const st = { frames: 0, bytes: 0, lat: [], arr: [], drops: 0, t0: performance.now() };

function nowUs() { return performance.now() * 1000; }

function msg(text, isErr) {
  const m = $('#msg');
  m.textContent = text;
  m.className = isErr ? 'err' : '';
}

let toastTimer = 0;
function toast(text, ms) {
  const t = $('#toast');
  t.textContent = text;
  t.style.display = 'block';
  clearTimeout(toastTimer);
  if (ms) toastTimer = setTimeout(() => { t.style.display = 'none'; }, ms);
}
function hideToast() { $('#toast').style.display = 'none'; }

function send(obj) {
  if (ws && ws.readyState === 1) ws.send(JSON.stringify(obj));
}

// --------------------------------------------------------------- decoder ---
function codecFromSps(b) {
  for (let i = 0; i + 4 < b.length; i++) {
    if (b[i] === 0 && b[i + 1] === 0 && b[i + 2] === 1 && (b[i + 3] & 0x1f) === 7) {
      const h = (x) => x.toString(16).padStart(2, '0');
      return 'avc1.' + h(b[i + 4]) + h(b[i + 5]) + h(b[i + 6]);
    }
  }
  return null;
}

function newDecoder() {
  if (decoder && decoder.state !== 'closed') {
    try { decoder.close(); } catch (e) { /* ja fechado */ }
  }
  configured = false;
  waitKey = true;
  decoder = new VideoDecoder({
    output: onFrame,
    error: (e) => {
      console.warn('decoder', e);
      if (useHwPref) useHwPref = false; // tenta de novo sem exigir hardware
      newDecoder();
      send({ t: 'idr' });
    },
  });
}

function onFrame(frame) {
  if (canvas.width !== frame.displayWidth || canvas.height !== frame.displayHeight) {
    canvas.width = frame.displayWidth;
    canvas.height = frame.displayHeight;
  }
  ctx.drawImage(frame, 0, 0);
  if (clockOffset !== null) st.lat.push((nowUs() + clockOffset - frame.timestamp) / 1000);
  frame.close();
  st.frames++;
}

function onVideo(buf) {
  const dv = new DataView(buf);
  const key = (dv.getUint8(1) & 1) === 1;
  const seq = dv.getUint32(4, true);
  const ts = dv.getUint32(12, true) * 4294967296 + dv.getUint32(8, true);
  const data = new Uint8Array(buf, 16);
  st.bytes += buf.byteLength;
  if (clockOffset !== null) st.arr.push((nowUs() + clockOffset - ts) / 1000);
  if (lastSeq >= 0 && seq !== lastSeq + 1) st.drops += Math.max(0, seq - lastSeq - 1);
  lastSeq = seq;

  if (!decoder || decoder.state === 'closed') newDecoder();
  if (!configured) {
    if (!key) return;
    const cfg = { codec: codecFromSps(data) || 'avc1.64002a', optimizeForLatency: true };
    if (useHwPref) cfg.hardwareAcceleration = 'prefer-hardware';
    try {
      decoder.configure(cfg);
    } catch (e) {
      toast('Esta TV não decodifica ' + cfg.codec + ': ' + e.message);
      return;
    }
    configured = true;
  }
  if (waitKey && !key) return;
  waitKey = false;

  // Decoder ficou para tras: descarta a fila e recomeca num keyframe (nunca acumula atraso).
  if (decoder.decodeQueueSize > 3) {
    newDecoder();
    send({ t: 'idr' });
    return;
  }
  decoder.decode(new EncodedVideoChunk({ type: key ? 'key' : 'delta', timestamp: ts, data }));
}

// ------------------------------------------------------------- conexao ---
function onText(m) {
  if (m.t === 'pong') {
    const now = nowUs();
    const rtt = now - m.c;
    clockSamples.push({ rtt, off: m.s - (m.c + rtt / 2) });
    if (clockSamples.length > 15) clockSamples.shift();
    let best = clockSamples[0];
    for (const s of clockSamples) if (s.rtt < best.rtt) best = s;
    clockOffset = best.off;
    rttMs = rtt / 1000;
  } else if (m.t === 'err') {
    toast(m.m);
  }
}

function connect() {
  ws = new WebSocket('wss://' + location.host + '/ws');
  ws.binaryType = 'arraybuffer';
  ws.onopen = () => {
    hideToast();
    lastSeq = -1;
    newDecoder();
    send({ t: 'video', on: 1 });
    send({ t: 'ping', c: nowUs() });
  };
  ws.onmessage = (e) => {
    if (typeof e.data === 'string') {
      try { onText(JSON.parse(e.data)); } catch (err) { /* ignora */ }
    } else if (new Uint8Array(e.data, 0, 1)[0] === 1) {
      onVideo(e.data);
    }
  };
  ws.onclose = () => {
    if (!playing) return;
    toast('Conexão com o PC perdida. Reconectando…');
    setTimeout(connect, 1000);
  };
}

setInterval(() => send({ t: 'ping', c: nowUs() }), 1000);

// ----------------------------------------------------------------- HUD ---
function pct(arr, p) {
  if (!arr.length) return 0;
  const a = arr.slice().sort((x, y) => x - y);
  return a[Math.min(a.length - 1, Math.floor(a.length * p))];
}

setInterval(() => {
  if (!playing) return;
  const secs = (performance.now() - st.t0) / 1000;
  const fps = st.frames / secs;
  const mbps = (st.bytes * 8) / secs / 1e6;
  let lat = 'sincronizando…';
  if (st.lat.length) lat = pct(st.lat, 0.5).toFixed(0) + ' ms (p95 ' + pct(st.lat, 0.95).toFixed(0) + ')';
  hud.textContent =
    fps.toFixed(0) + ' fps · ' + mbps.toFixed(1) + ' Mbps · ' + canvas.width + 'x' + canvas.height + '\n' +
    'PC → tela: ' + lat + '\n' +
    'PC → chegada: ' + (st.arr.length ? pct(st.arr, 0.5).toFixed(0) + ' ms' : '-') +
    ' · fila do decoder: ' + (decoder ? decoder.decodeQueueSize : 0) + '\n' +
    'rede (ida+volta): ' + rttMs.toFixed(0) + ' ms · perdidos: ' + st.drops +
    (useHwPref ? '' : ' · decoder sem pref. de hardware');
  st.frames = 0; st.bytes = 0; st.lat = []; st.arr = []; st.t0 = performance.now();
}, 1000);

// ------------------------------------------------------------- iniciar ---
async function start() {
  if (playing) return;
  if (!('VideoDecoder' in window)) {
    msg('Este navegador não tem WebCodecs. Abra o diagnóstico da TV para ver os detalhes.', true);
    return;
  }
  if (!window.isSecureContext) {
    msg('Abra o endereço com https:// (o vídeo só funciona em conexão segura).', true);
    return;
  }
  playing = true;
  $('#home').style.display = 'none';
  $('#player').style.display = 'block';
  try { await document.documentElement.requestFullscreen(); } catch (e) { /* a TV ja e tela cheia */ }
  try { if (navigator.wakeLock) await navigator.wakeLock.request('screen'); } catch (e) { /* opcional */ }
  toast('Conectando ao PC…');
  connect();
}

$('#start').addEventListener('click', start);
document.addEventListener('keydown', (e) => {
  if (e.key === 'Enter' || e.keyCode === 13) {
    if (!playing) start();
    else hud.classList.toggle('hidden');
    e.preventDefault();
  }
});
window.addEventListener('load', () => $('#start').focus());
