// remoteplay - Fase 0: diagnostico do navegador da TV.
// Escrito em JS "conservador" (sem ?. / ??) para rodar ate em motores antigos
// e conseguir pelo menos reportar que sao antigos demais.
'use strict';

(function () {
  var $ = function (id) { return document.getElementById(id); };
  var report = { env: {}, apis: {}, worker: {}, codecs: {}, net: {}, decode: {}, gamepad: {}, keys: [] };
  var ws = null;
  var running = false;

  // ------------------------------------------------------------ helpers ---
  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
  function fmt(n, d) { return (typeof n === 'number' && isFinite(n)) ? n.toFixed(d === undefined ? 1 : d) : '—'; }
  function yn(b) { return b ? 'SIM' : 'NÃO'; }
  function stats(arr) {
    if (!arr.length) return { n: 0 };
    var s = arr.slice().sort(function (a, b) { return a - b; });
    var sum = 0; for (var i = 0; i < s.length; i++) sum += s[i];
    var avg = sum / s.length, v = 0;
    for (i = 0; i < s.length; i++) v += (s[i] - avg) * (s[i] - avg);
    return {
      n: s.length, min: s[0], max: s[s.length - 1], avg: avg,
      p50: s[Math.floor(s.length * 0.5)], p95: s[Math.min(s.length - 1, Math.floor(s.length * 0.95))],
      std: Math.sqrt(v / s.length)
    };
  }

  // Linha numa tabela: set('t-env', 'secure', 'Contexto seguro', 'SIM', 'ok')
  function set(table, key, label, value, cls) {
    var id = table + '-' + key, tr = $(id);
    if (!tr) {
      tr = document.createElement('tr'); tr.id = id;
      tr.innerHTML = '<td></td><td class="v"></td>';
      $(table).appendChild(tr);
    }
    tr.children[0].textContent = label;
    tr.children[1].textContent = value;
    tr.children[1].className = 'v ' + (cls || 'info');
  }

  function wsSend(obj) { if (ws && ws.readyState === 1) ws.send(JSON.stringify(obj)); }
  function tvlog(m) { wsSend({ t: 'log', m: m }); }

  // ------------------------------------------------------------ ambiente ---
  function testEnv() {
    var ua = navigator.userAgent;
    var m = ua.match(/Chrome\/(\d+)/);
    var chromium = m ? parseInt(m[1], 10) : 0;
    var tizen = /Tizen/i.test(ua), webos = /Web0S|webOS/i.test(ua);
    var e = report.env;
    e.userAgent = ua;
    e.chromium = chromium;
    e.platform = tizen ? 'Tizen (Samsung)' : webos ? 'webOS (LG)' : (navigator.platform || '?');
    e.secure = !!window.isSecureContext;
    e.protocol = location.protocol;
    e.screen = screen.width + '×' + screen.height + ' @' + (window.devicePixelRatio || 1) + 'x';
    e.viewport = window.innerWidth + '×' + window.innerHeight;
    e.cores = navigator.hardwareConcurrency || 0;
    e.memory = navigator.deviceMemory || 0;

    set('t-env', 'secure', 'Contexto seguro (HTTPS)', yn(e.secure), e.secure ? 'ok' : 'bad');
    set('t-env', 'plat', 'Plataforma', e.platform, 'info');
    set('t-env', 'chromium', 'Versão do Chromium', chromium ? String(chromium) : 'desconhecida',
        chromium >= 94 ? 'ok' : chromium ? 'bad' : 'warn');
    set('t-env', 'screen', 'Tela / área da página', e.screen + '  ·  ' + e.viewport, 'info');
    set('t-env', 'hw', 'CPU (núcleos) / memória', (e.cores || '?') + ' / ' + (e.memory ? e.memory + ' GB' : '?'), 'info');
    set('t-env', 'ua', 'User-Agent', ua, 'info');
  }

  // --------------------------------------------------------------- APIs ---
  function testApis() {
    var a = report.apis;
    a.VideoDecoder = typeof window.VideoDecoder !== 'undefined';
    a.VideoEncoder = typeof window.VideoEncoder !== 'undefined';
    a.AudioDecoder = typeof window.AudioDecoder !== 'undefined';
    a.EncodedVideoChunk = typeof window.EncodedVideoChunk !== 'undefined';
    a.Worker = typeof window.Worker !== 'undefined';
    a.OffscreenCanvas = typeof window.OffscreenCanvas !== 'undefined';
    var AC = window.AudioContext || window.webkitAudioContext;
    a.AudioWorklet = !!(AC && AC.prototype && 'audioWorklet' in AC.prototype);
    a.WebSocket = typeof window.WebSocket !== 'undefined';
    a.RTCPeerConnection = typeof window.RTCPeerConnection !== 'undefined';
    a.WebTransport = typeof window.WebTransport !== 'undefined';
    a.Gamepad = typeof navigator.getGamepads === 'function';
    a.Fullscreen = !!(document.documentElement.requestFullscreen || document.documentElement.webkitRequestFullscreen);
    a.requestVideoFrameCallback = 'requestVideoFrameCallback' in HTMLVideoElement.prototype;
    a.MediaSource = typeof window.MediaSource !== 'undefined';
    try { a.WebGL2 = !!document.createElement('canvas').getContext('webgl2'); } catch (e) { a.WebGL2 = false; }

    var rows = [
      ['VideoDecoder', 'WebCodecs · VideoDecoder', true],
      ['AudioDecoder', 'WebCodecs · AudioDecoder', true],
      ['VideoEncoder', 'WebCodecs · VideoEncoder (só p/ teste)', false],
      ['Gamepad', 'Gamepad API', true],
      ['WebSocket', 'WebSocket', true],
      ['Worker', 'Web Worker', true],
      ['OffscreenCanvas', 'OffscreenCanvas', false],
      ['AudioWorklet', 'AudioWorklet', false],
      ['WebGL2', 'WebGL 2', false],
      ['Fullscreen', 'Tela cheia (Fullscreen API)', false],
      ['RTCPeerConnection', 'WebRTC (plano B)', false],
      ['WebTransport', 'WebTransport', false],
      ['MediaSource', 'Media Source Extensions', false],
      ['requestVideoFrameCallback', 'requestVideoFrameCallback', false]
    ];
    rows.forEach(function (r) {
      var v = a[r[0]];
      set('t-apis', r[0], r[1], yn(v), v ? 'ok' : (r[2] ? 'bad' : 'warn'));
    });

    if (a.Worker) {
      try {
        var w = new Worker('/js/probe-worker.js');
        w.onmessage = function (ev) {
          report.worker = ev.data;
          var d = ev.data;
          set('t-apis', 'worker', 'Dentro do Worker: VideoDecoder / OffscreenCanvas / WebSocket',
              yn(d.VideoDecoder) + ' / ' + yn(d.OffscreenCanvas) + ' / ' + yn(d.WebSocket),
              d.VideoDecoder && d.OffscreenCanvas && d.WebSocket ? 'ok' : 'warn');
          w.terminate();
        };
        w.onerror = function () { set('t-apis', 'worker', 'Dentro do Worker', 'erro ao iniciar', 'bad'); };
      } catch (e) { set('t-apis', 'worker', 'Dentro do Worker', 'erro: ' + e.message, 'bad'); }
    }
  }

  // ------------------------------------------------------------- codecs ---
  var VIDEO_CODECS = [
    ['h264_cb40', 'H.264 Constrained Baseline 4.0', 'avc1.42E028', 1920, 1080],
    ['h264_main40', 'H.264 Main 4.0', 'avc1.4D4028', 1920, 1080],
    ['h264_high42', 'H.264 High 4.2 (1080p60)', 'avc1.64002A', 1920, 1080],
    ['h264_high51', 'H.264 High 5.1 (4K)', 'avc1.640033', 3840, 2160],
    ['hevc_main', 'HEVC Main 4.1 (1080p60)', 'hvc1.1.6.L123.B0', 1920, 1080],
    ['hevc_4k', 'HEVC Main 5.1 (4K60)', 'hvc1.1.6.L153.B0', 3840, 2160],
    ['av1_1080', 'AV1 Main 4.1 (1080p60)', 'av01.0.09M.08', 1920, 1080],
    ['av1_4k', 'AV1 Main 5.1 (4K60)', 'av01.0.13M.08', 3840, 2160]
  ];

  function testCodecs() {
    if (!report.apis.VideoDecoder) {
      set('t-codecs', 'none', 'WebCodecs', 'indisponível — vídeo terá de usar WebRTC (plano B)', 'bad');
      return Promise.resolve();
    }
    var chain = Promise.resolve();
    VIDEO_CODECS.forEach(function (c) {
      chain = chain.then(function () {
        var base = { codec: c[2], codedWidth: c[3], codedHeight: c[4], optimizeForLatency: true };
        var any = VideoDecoder.isConfigSupported(base).then(function (r) { return !!r.supported; }, function () { return false; });
        var hw = VideoDecoder.isConfigSupported(Object.assign({ hardwareAcceleration: 'prefer-hardware' }, base))
          .then(function (r) { return !!r.supported; }, function () { return false; });
        return Promise.all([any, hw]).then(function (res) {
          report.codecs[c[0]] = { codec: c[2], supported: res[0], hardware: res[1] };
          var txt = res[0] ? ('SIM' + (res[1] ? ' · hardware' : ' · só software?')) : 'NÃO';
          set('t-codecs', c[0], c[1] + '  [' + c[2] + ']', txt, res[0] ? (res[1] ? 'ok' : 'warn') : (c[0].indexOf('h264') === 0 ? 'bad' : 'warn'));
        });
      });
    });
    if (report.apis.AudioDecoder) {
      chain = chain.then(function () {
        return AudioDecoder.isConfigSupported({ codec: 'opus', sampleRate: 48000, numberOfChannels: 2 })
          .then(function (r) { return !!r.supported; }, function () { return false; })
          .then(function (ok) {
            report.codecs.opus = { supported: ok };
            set('t-codecs', 'opus', 'Áudio Opus 48 kHz estéreo', yn(ok), ok ? 'ok' : 'bad');
          });
      });
    }
    return chain;
  }

  // --------------------------------------------------------------- rede ---
  function connectWs() {
    return new Promise(function (resolve) {
      var t0 = performance.now();
      try {
        ws = new WebSocket('wss://' + location.host + '/ws');
      } catch (e) {
        set('t-net', 'ws', 'Conexão WebSocket (wss)', 'erro: ' + e.message, 'bad');
        resolve(false); return;
      }
      ws.binaryType = 'arraybuffer';
      var done = false;
      ws.onopen = function () {
        done = true;
        report.net.connectMs = performance.now() - t0;
        set('t-net', 'ws', 'Conexão WebSocket (wss)', 'OK em ' + fmt(report.net.connectMs) + ' ms', 'ok');
        resolve(true);
      };
      ws.onerror = function () {
        if (!done) { set('t-net', 'ws', 'Conexão WebSocket (wss)', 'FALHOU', 'bad'); resolve(false); }
      };
      ws.onclose = function () {
        set('t-net', 'wsstate', 'Estado da conexão', 'desconectado — recarregue a página', 'bad');
      };
      ws.onmessage = onWsMessage;
    });
  }

  var wsHandlers = { text: null, binary: null };
  function onWsMessage(ev) {
    if (typeof ev.data === 'string') {
      var m; try { m = JSON.parse(ev.data); } catch (e) { return; }
      if (wsHandlers.text) wsHandlers.text(m);
    } else if (wsHandlers.binary) {
      wsHandlers.binary(ev.data);
    }
  }

  function testPing() {
    return new Promise(function (resolve) {
      var rtts = [], sent = 0, N = 30;
      wsHandlers.text = function (m) { if (m.t === 'pong') rtts.push(performance.now() - m.c); };
      var iv = setInterval(function () {
        if (sent >= N) {
          clearInterval(iv);
          setTimeout(function () {
            var s = stats(rtts);
            report.net.rtt = s;
            set('t-net', 'rtt', 'Latência ida e volta (RTT)',
                'mín ' + fmt(s.min) + ' · média ' + fmt(s.avg) + ' · p95 ' + fmt(s.p95) + ' · máx ' + fmt(s.max) + ' ms',
                s.n && s.p95 < 10 ? 'ok' : s.n && s.p95 < 30 ? 'warn' : 'bad');
            resolve();
          }, 300);
          return;
        }
        sent++;
        wsSend({ t: 'ping', c: performance.now() });
      }, 50);
    });
  }

  function testBandwidth() {
    return new Promise(function (resolve) {
      var MB = 40, bytes = 0, t0 = performance.now();
      set('t-net', 'bw', 'Banda máxima PC → TV', 'medindo (' + MB + ' MB)…', 'pending');
      var timeout = setTimeout(finish, 30000);
      wsHandlers.binary = function (buf) { bytes += buf.byteLength; };
      wsHandlers.text = function (m) { if (m.t === 'bw_done') finish(); };
      function finish() {
        clearTimeout(timeout);
        wsHandlers.binary = null; wsHandlers.text = null;
        var sec = (performance.now() - t0) / 1000;
        var mbps = bytes * 8 / sec / 1e6;
        report.net.bandwidthMbps = mbps;
        set('t-net', 'bw', 'Banda máxima PC → TV', fmt(mbps, 0) + ' Mbps (' + fmt(bytes / 1048576, 0) + ' MB em ' + fmt(sec, 2) + ' s)',
            mbps >= 80 ? 'ok' : mbps >= 40 ? 'warn' : 'bad');
        resolve();
      }
      wsSend({ t: 'bw', mb: MB });
    });
  }

  // Simula o stream real: 1 pacote a cada 16,67 ms, do tamanho de um frame de 30 Mbps.
  function testStream() {
    return new Promise(function (resolve) {
      var SIZE = 62500, SECONDS = 10;
      var arrivals = [], firstSeq = -1, lastSeq = -1, received = 0, lateGaps = 0;
      set('t-net', 'stream', 'Stream simulado 60 fps · 30 Mbps', 'rodando ' + SECONDS + ' s…', 'pending');
      wsHandlers.binary = function (buf) {
        var now = performance.now();
        var seq = new DataView(buf).getUint32(0, true);
        if (firstSeq < 0) firstSeq = seq;
        lastSeq = seq; received++;
        arrivals.push(now);
      };
      wsSend({ t: 'stream', size: SIZE });
      setTimeout(function () {
        wsSend({ t: 'stream', size: 0 });
        setTimeout(function () {
          wsHandlers.binary = null;
          var gaps = [];
          for (var i = 1; i < arrivals.length; i++) {
            var g = arrivals[i] - arrivals[i - 1];
            gaps.push(g);
            if (g > 33.4) lateGaps++;
          }
          var s = stats(gaps);
          var expected = lastSeq >= firstSeq ? (lastSeq - firstSeq + 1) : 0;
          var lost = expected - received;
          var dur = arrivals.length > 1 ? (arrivals[arrivals.length - 1] - arrivals[0]) / 1000 : 0;
          var fps = dur > 0 ? (arrivals.length - 1) / dur : 0;
          report.net.stream = { fps: fps, jitterStd: s.std, maxGap: s.max, p95Gap: s.p95, skipped: lost, lateGaps: lateGaps, frames: received };
          set('t-net', 'stream', 'Stream simulado 60 fps · 30 Mbps',
              fmt(fps, 1) + ' fps · jitter ±' + fmt(s.std) + ' ms · maior intervalo ' + fmt(s.max) + ' ms',
              fps >= 58.5 && s.max < 50 ? 'ok' : fps >= 50 ? 'warn' : 'bad');
          set('t-net', 'stream2', 'Frames pulados (rede não acompanhou) / travadas > 33 ms',
              lost + ' / ' + lateGaps, lost === 0 && lateGaps <= 2 ? 'ok' : lost < 10 ? 'warn' : 'bad');
          resolve();
        }, 400);
      }, SECONDS * 1000);
    });
  }

  // ------------------------------------------------ decodificacao real ---
  // Codifica 2 s de video 1080p na propria TV (VideoEncoder) e depois decodifica
  // no ritmo de 60 fps medindo o tempo decode() -> frame pronto.
  function drawTestFrame(ctx, i, W, H) {
    var hue = (i * 3) % 360;
    ctx.fillStyle = 'hsl(' + hue + ',60%,25%)';
    ctx.fillRect(0, 0, W, H);
    for (var k = 0; k < 24; k++) {
      ctx.fillStyle = 'hsl(' + ((hue + k * 15) % 360) + ',80%,55%)';
      var x = (Math.sin((i + k * 10) / 15) * 0.45 + 0.5) * W, y = (Math.cos((i * 1.3 + k * 7) / 20) * 0.45 + 0.5) * H;
      ctx.fillRect(x - 60, y - 60, 120, 120);
    }
    ctx.fillStyle = '#fff'; ctx.font = 'bold 96px sans-serif';
    ctx.fillText('remoteplay ' + i, 80, 160);
  }

  function testDecode() {
    var W = 1920, H = 1080, N = 120;
    if (!report.apis.VideoEncoder || !report.apis.VideoDecoder) {
      set('t-decode', 'skip', 'Teste de decodificação',
          report.apis.VideoDecoder ? 'pulado (TV sem VideoEncoder para gerar o vídeo de teste; será medido na Fase 2)' : 'impossível sem VideoDecoder',
          report.apis.VideoDecoder ? 'warn' : 'bad');
      return Promise.resolve();
    }
    var canvas = document.createElement('canvas');
    canvas.width = W; canvas.height = H;
    var ctx = canvas.getContext('2d');
    var chunks = [], decoderConfig = null, encErr = null;
    var codec = 'avc1.64002A';

    set('t-decode', 'enc', 'Gerando vídeo de teste 1080p (na TV)', 'codificando…', 'pending');
    var encoder;
    var t0 = performance.now();

    return VideoEncoder.isConfigSupported({ codec: codec, width: W, height: H, bitrate: 20e6, framerate: 60 })
      .then(function (r) {
        if (!r.supported) codec = 'avc1.42E028';
        encoder = new VideoEncoder({
          output: function (chunk, meta) {
            if (meta && meta.decoderConfig) decoderConfig = meta.decoderConfig;
            var data = new Uint8Array(chunk.byteLength);
            chunk.copyTo(data);
            chunks.push({ type: chunk.type, timestamp: chunk.timestamp, data: data });
          },
          error: function (e) { encErr = e; }
        });
        encoder.configure({ codec: codec, width: W, height: H, bitrate: 20e6, framerate: 60,
                            latencyMode: 'realtime', avc: { format: 'annexb' } });
        var i = 0;
        function step() {
          if (encErr) throw encErr;
          if (i >= N) return encoder.flush();
          if (encoder.encodeQueueSize > 3) return sleep(2).then(step);
          drawTestFrame(ctx, i, W, H);
          var vf = new VideoFrame(canvas, { timestamp: i * 16667 });
          encoder.encode(vf, { keyFrame: i === 0 });
          vf.close();
          i++;
          return (i % 10 === 0 ? sleep(0) : Promise.resolve()).then(step);
        }
        return step();
      })
      .then(function () {
        encoder.close();
        var sec = (performance.now() - t0) / 1000;
        set('t-decode', 'enc', 'Gerando vídeo de teste 1080p (na TV)', 'OK: ' + chunks.length + ' frames em ' + fmt(sec, 1) + ' s [' + codec + ']', 'info');
        return decodeRun('prefer-hardware', chunks, decoderConfig, codec, W, H)
          .then(function () { return decodeRun('prefer-software', chunks, decoderConfig, codec, W, H); });
      })
      .catch(function (e) {
        set('t-decode', 'enc', 'Gerando vídeo de teste 1080p (na TV)', 'falhou: ' + (e && e.message ? e.message : e), 'warn');
      });
  }

  function decodeRun(pref, chunks, decoderConfig, codec, W, H) {
    var key = 'dec_' + pref;
    var label = pref === 'prefer-hardware' ? 'Decoder por HARDWARE' : 'Decoder por SOFTWARE';
    set('t-decode', key, label, 'medindo…', 'pending');
    var prev = $('preview'), pctx = prev.getContext('2d');
    var sentAt = {}, lat = [], outBeforeFlush = 0, flushing = false, err = null;

    var cfg = { codec: (decoderConfig && decoderConfig.codec) || codec, codedWidth: W, codedHeight: H,
                optimizeForLatency: true, hardwareAcceleration: pref };
    if (decoderConfig && decoderConfig.description) cfg.description = decoderConfig.description;

    return VideoDecoder.isConfigSupported(cfg).then(function (r) {
      if (!r.supported) { set('t-decode', key, label, 'não suportado', 'warn'); return; }
      var dec = new VideoDecoder({
        output: function (f) {
          var t = sentAt[f.timestamp];
          if (t !== undefined) lat.push(performance.now() - t);
          if (!flushing) outBeforeFlush++;
          pctx.drawImage(f, 0, 0, prev.width, prev.height);
          f.close();
        },
        error: function (e) { err = e; }
      });
      dec.configure(cfg);
      var i = 0, start = performance.now();
      function feed() {
        if (err) throw err;
        if (i >= chunks.length) { flushing = true; return dec.flush(); }
        var c = chunks[i];
        sentAt[c.timestamp] = performance.now();
        dec.decode(new EncodedVideoChunk({ type: c.type, timestamp: c.timestamp, data: c.data }));
        i++;
        var next = start + i * 16.667 - performance.now();
        return sleep(Math.max(0, next)).then(feed);
      }
      return feed().then(function () {
        dec.close();
        var s = stats(lat);
        var held = chunks.length - outBeforeFlush;  // frames presos no decoder ate o flush
        report.decode[pref] = { avg: s.avg, p50: s.p50, p95: s.p95, max: s.max, frames: s.n, heldUntilFlush: held };
        set('t-decode', key, label,
            'média ' + fmt(s.avg) + ' · p95 ' + fmt(s.p95) + ' · máx ' + fmt(s.max) + ' ms · ' + s.n + ' frames',
            s.p95 <= 16 ? 'ok' : s.p95 <= 33 ? 'warn' : 'bad');
        set('t-decode', key + '_held', label + ': frames retidos no buffer',
            held + (held > 1 ? ' (decoder segura frames → +latência)' : ' (ótimo: sai frame a frame)'),
            held <= 1 ? 'ok' : held <= 3 ? 'warn' : 'bad');
      });
    }).catch(function (e) {
      set('t-decode', key, label, 'erro: ' + (e && e.message ? e.message : e), 'bad');
    });
  }

  // ------------------------------------------------------------ controle ---
  var BTN_NAMES = ['A', 'B', 'X', 'Y', 'LB', 'RB', 'LT', 'RT', 'Back', 'Start', 'L3', 'R3', '↑', '↓', '←', '→', 'Guide'];
  var lastMask = {}, padSeen = {}, padTs = {}, padRate = {};
  var reportTimer = null;

  function padLoop() {
    var pads = navigator.getGamepads ? navigator.getGamepads() : [];
    var html = '', any = false;
    for (var i = 0; i < pads.length; i++) {
      var p = pads[i];
      if (!p) continue;
      any = true;
      var mask = 0;
      var btns = '';
      for (var b = 0; b < p.buttons.length; b++) {
        var pressed = p.buttons[b].pressed || p.buttons[b].value > 0.5;
        if (pressed && b < 17) mask |= (1 << b);
        btns += '<span class="' + (pressed ? 'on' : '') + '">' + (BTN_NAMES[b] || ('b' + b)) +
                (p.buttons[b].value > 0 && p.buttons[b].value < 1 ? ' ' + p.buttons[b].value.toFixed(2) : '') + '</span>';
      }
      var axes = '';
      for (var a = 0; a < p.axes.length; a++) {
        axes += '<div class="axis"><label>eixo ' + a + ': ' + p.axes[a].toFixed(2) + '</label><div class="bar"><i style="left:' +
                ((p.axes[a] + 1) * 50) + '%"></i></div></div>';
      }
      // taxa de atualizacao do controle (timestamps distintos por segundo)
      var r = padRate[i] || (padRate[i] = { last: 0, count: 0, t0: performance.now(), hz: 0 });
      if (p.timestamp !== r.last) { r.last = p.timestamp; r.count++; }
      var el = performance.now() - r.t0;
      if (el >= 1000) { if (r.count > 3) r.hz = r.count * 1000 / el; r.count = 0; r.t0 = performance.now(); }

      html += '<div class="pad"><div class="name">#' + i + ' · ' + escapeHtml(p.id) + '</div>' +
              '<div class="muted">mapeamento: <b>' + (p.mapping || 'nenhum (não-padrão)') + '</b> · ' +
              p.buttons.length + ' botões · ' + p.axes.length + ' eixos · vibração: ' + (p.vibrationActuator ? 'sim' : 'não') +
              (r.hz ? ' · atualização ~' + r.hz.toFixed(0) + ' Hz (mexendo)' : '') + '</div>' +
              '<div class="btns">' + btns + '</div><div class="axes">' + axes + '</div></div>';

      if (!padSeen[i]) {
        padSeen[i] = true;
        report.gamepad['pad' + i] = { id: p.id, mapping: p.mapping, buttons: p.buttons.length, axes: p.axes.length,
                                      vibration: !!p.vibrationActuator };
        tvlog('Controle detectado: #' + i + ' "' + p.id + '" mapping=' + (p.mapping || 'nenhum'));
        clearTimeout(reportTimer);
        reportTimer = setTimeout(function () { if (!running) sendReport(); }, 1500);
        updateVerdict();
      }
      if (r.hz) report.gamepad['pad' + i].updateHz = Math.round(r.hz);
      if (lastMask[i] !== mask) {
        lastMask[i] = mask;
        wsSend({ t: 'pad', i: i, b: mask });
      }
    }
    if (any) $('pads').innerHTML = html;
    requestAnimationFrame(padLoop);
  }

  function escapeHtml(s) {
    return String(s).replace(/[&<>"]/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]; });
  }

  function setupButtons() {
    $('btn-rumble').onclick = function () {
      var pads = navigator.getGamepads ? navigator.getGamepads() : [];
      var done = false;
      for (var i = 0; i < pads.length; i++) {
        var p = pads[i];
        if (p && p.vibrationActuator && p.vibrationActuator.playEffect) {
          p.vibrationActuator.playEffect('dual-rumble', { duration: 500, strongMagnitude: 1, weakMagnitude: 1 });
          done = true;
        }
      }
      report.gamepad.rumbleTried = true;
      report.gamepad.rumbleAvailable = done;
      tvlog('Teste de vibração: ' + (done ? 'enviado' : 'nenhum controle com vibração'));
    };
    $('btn-fullscreen').onclick = function () {
      var el = document.documentElement;
      var fn = el.requestFullscreen || el.webkitRequestFullscreen;
      if (!fn) { tvlog('Fullscreen API indisponível'); return; }
      if (document.fullscreenElement || document.webkitFullscreenElement) {
        (document.exitFullscreen || document.webkitExitFullscreen).call(document);
      } else {
        Promise.resolve(fn.call(el)).then(function () { report.apis.fullscreenWorks = true; tvlog('Tela cheia: OK'); },
          function (e) { tvlog('Tela cheia falhou: ' + e.message); });
      }
    };
    $('btn-rerun').onclick = function () { runAll(); };
    $('btn-send').onclick = function () { sendReport(); };

    // Controle remoto / teclado (plano B se a Gamepad API falhar)
    window.addEventListener('keydown', function (e) {
      var s = e.key + ' (code=' + e.code + ', keyCode=' + e.keyCode + ')';
      $('lastkey').textContent = 'Última tecla/controle remoto: ' + s;
      if (report.keys.length < 40) report.keys.push(s);
    });
    window.addEventListener('gamepadconnected', function (e) { tvlog('Evento gamepadconnected: ' + e.gamepad.id); });
    window.addEventListener('gamepaddisconnected', function (e) { tvlog('Evento gamepaddisconnected: ' + e.gamepad.id); });
  }

  // ------------------------------------------------------- veredito ---
  function verdictItems() {
    var a = report.apis, c = report.codecs, n = report.net;
    var anyH264 = !!((c.h264_high42 && c.h264_high42.supported) || (c.h264_main40 && c.h264_main40.supported) || (c.h264_cb40 && c.h264_cb40.supported));
    var pads = Object.keys(report.gamepad).filter(function (k) { return k.indexOf('pad') === 0; });
    return [
      ['HTTPS (contexto seguro)', !!report.env.secure],
      ['WebCodecs H.264 1080p', anyH264],
      ['Controle visto na Gamepad API', pads.length > 0],
      ['WebSocket seguro até o PC', !!n.connectMs],
      ['Rede aguenta 60 fps @ 30 Mbps', !!(n.stream && n.stream.fps >= 58.5)],
      ['Áudio Opus (AudioDecoder)', !!(c.opus && c.opus.supported)]
    ];
  }

  function updateVerdict() {
    var items = verdictItems();
    var fails = items.filter(function (x) { return !x[1]; });
    var v = $('verdict');
    if (running) { v.className = 'verdict pending'; v.textContent = 'Testando…'; return; }
    if (!fails.length) {
      v.className = 'verdict ok';
      v.textContent = '✅ Tudo certo para a Fase 1!';
    } else {
      var critical = fails.some(function (x) { return x[0] !== 'Áudio Opus (AudioDecoder)'; });
      v.className = 'verdict ' + (critical ? 'bad' : 'warn');
      v.textContent = (critical ? '❌ ' : '⚠️ ') + 'Falta: ' + fails.map(function (x) { return x[0]; }).join(' · ');
    }
  }

  // ------------------------------------------------------------ relatorio ---
  function summaryText() {
    var e = report.env, c = report.codecs, n = report.net, d = report.decode, L = [];
    L.push('Plataforma: ' + e.platform + ' | Chromium ' + (e.chromium || '?') + ' | tela ' + e.screen + ' | página ' + e.viewport);
    L.push('HTTPS/contexto seguro: ' + yn(e.secure));
    L.push('APIs: VideoDecoder=' + yn(report.apis.VideoDecoder) + ' AudioDecoder=' + yn(report.apis.AudioDecoder) +
           ' Gamepad=' + yn(report.apis.Gamepad) + ' Worker+VideoDecoder=' + yn(report.worker.VideoDecoder) +
           ' OffscreenCanvas(worker)=' + yn(report.worker.OffscreenCanvas) + ' AudioWorklet=' + yn(report.apis.AudioWorklet) +
           ' WebRTC=' + yn(report.apis.RTCPeerConnection));
    var cl = [];
    VIDEO_CODECS.forEach(function (v) {
      var r = c[v[0]];
      if (r) cl.push(v[1] + '=' + (r.supported ? (r.hardware ? 'HW' : 'SW?') : 'não'));
    });
    if (c.opus) cl.push('Opus=' + yn(c.opus.supported));
    L.push('Codecs: ' + cl.join(' | '));
    if (n.rtt) L.push('RTT: mín ' + fmt(n.rtt.min) + ' / média ' + fmt(n.rtt.avg) + ' / p95 ' + fmt(n.rtt.p95) + ' / máx ' + fmt(n.rtt.max) + ' ms');
    if (n.bandwidthMbps) L.push('Banda PC->TV: ' + fmt(n.bandwidthMbps, 0) + ' Mbps');
    if (n.stream) L.push('Stream 60fps@30Mbps: ' + fmt(n.stream.fps) + ' fps, jitter ±' + fmt(n.stream.jitterStd) + ' ms, maior intervalo ' +
                         fmt(n.stream.maxGap) + ' ms, pulados ' + n.stream.skipped + ', travadas>33ms ' + n.stream.lateGaps);
    ['prefer-hardware', 'prefer-software'].forEach(function (k) {
      var r = d[k];
      if (r) L.push('Decode 1080p (' + k + '): média ' + fmt(r.avg) + ' / p95 ' + fmt(r.p95) + ' / máx ' + fmt(r.max) + ' ms, retidos no buffer: ' + r.heldUntilFlush);
    });
    var pads = Object.keys(report.gamepad).filter(function (k) { return k.indexOf('pad') === 0; });
    if (pads.length) pads.forEach(function (k) {
      var p = report.gamepad[k];
      L.push('Controle ' + k + ': "' + p.id + '" mapping=' + (p.mapping || 'nenhum') + ' botões=' + p.buttons + ' eixos=' + p.axes +
             ' vibração=' + yn(p.vibration) + (p.updateHz ? ' ~' + p.updateHz + ' Hz' : ''));
    });
    else L.push('Controle: NENHUM detectado (aperte um botão do controle com a página aberta)');
    if (report.keys.length) L.push('Teclas recebidas: ' + report.keys.slice(-5).join(', '));
    L.push('VEREDITO: ' + verdictItems().map(function (x) { return (x[1] ? 'OK ' : 'FALHA ') + x[0]; }).join(' | '));
    return L.join('\n');
  }

  function sendReport() {
    report.summary = summaryText();
    report.when = new Date().toISOString();
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/report');
    xhr.setRequestHeader('Content-Type', 'application/json');
    xhr.onload = function () { $('report-status').textContent = 'Relatório enviado ao PC (' + new Date().toLocaleTimeString() + '). Veja a janela do remoteplay.'; };
    xhr.onerror = function () { $('report-status').textContent = 'Falha ao enviar o relatório.'; };
    xhr.send(JSON.stringify(report));
  }

  // ------------------------------------------------------------- main ---
  function runAll() {
    if (running) return;
    running = true;
    updateVerdict();
    testEnv();
    testApis();
    var p = testCodecs()
      .then(function () { return ws && ws.readyState === 1 ? true : connectWs(); })
      .then(function (ok) {
        if (!ok) return;
        return testPing().then(testBandwidth).then(testStream);
      })
      .then(testDecode)
      .catch(function (e) { tvlog('Erro nos testes: ' + (e && e.message ? e.message : e)); })
      .then(function () {
        running = false;
        updateVerdict();
        sendReport();
      });
    return p;
  }

  window.addEventListener('error', function (e) { tvlog('Erro JS: ' + e.message + ' @' + e.lineno); });

  setupButtons();
  if (typeof Promise === 'undefined') {
    $('verdict').textContent = '❌ Navegador antigo demais (sem Promise)';
    $('verdict').className = 'verdict bad';
    return;
  }
  if (navigator.getGamepads) requestAnimationFrame(padLoop);
  else $('pads').innerHTML = '<p class="bad">Gamepad API indisponível neste navegador.</p>';
  runAll();
})();
