# remoteplay — Plano de Implementação

> Jogar na Smart TV (navegador) os jogos do PC, com **latência mínima** e **60 fps**,
> usando **sempre a GPU** para capturar e comprimir o vídeo.

---

## 1. Objetivo e requisitos

| # | Requisito | Prioridade |
|---|---|---|
| R1 | Latência total (PC → TV → controle → PC) o menor possível. Meta: **< 40 ms** com cabo | **Máxima** |
| R2 | 60 fps estáveis em 1080p | **Máxima** |
| R3 | Captura e codificação **100% na GPU**, sem cópia do frame para a CPU (zero-copy). Sem encoder por software | **Máxima** |
| R4 | Na TV, basta abrir uma página no navegador. Nada a instalar | Alta |
| R5 | Controle Bluetooth conectado na TV vira um **controle Xbox** no PC | Alta |
| R6 | Áudio do PC tocando na TV | Alta |
| R7 | No PC, só um `remoteplay.exe` | Alta |
| R8 | **Sempre HTTPS**, com certificado autoassinado gerado pelo próprio `.exe` | Alta |
| R9 | Só quem tem o PIN pode controlar o PC (segurança na rede local) | Alta |

**Ambiente alvo inicial:** Windows 11 + **NVIDIA RTX 5060** (NVENC 9ª geração) → **Samsung Smart TV** (navegador Tizen, baseado em Chromium).

---

## 2. Decisões de arquitetura

| Tema | Decisão | Motivo |
|---|---|---|
| Linguagem | **C11** no núcleo. Só o que exigir C++ fica em módulo isolado (AMF e libdatachannel, ambas mais tarde) | Controle total de memória e threads. As APIs de captura e encode são C/COM |
| Build | **CMake + Ninja + MSYS2 MinGW-w64 (gcc)**, linkagem estática (`build.cmd`). O CMake também aceita MSVC | Gera um `.exe` único, sem DLLs extras |
| Captura | **DXGI Desktop Duplication** | O de menor latência. É o que o Sunshine usa |
| Conversão/escala | **D3D11 Video Processor** (BGRA → NV12 + redimensionar na GPU) | Zero-copy, roda na GPU |
| Encoder | **NVENC** (NVIDIA Video Codec SDK), carregado dinamicamente de `nvEncodeAPI64.dll` | É a GPU-alvo. Não depende de nada na hora de linkar |
| Codec | **H.264** primeiro. HEVC/AV1 a avaliar na Fase 5 | Decodificação garantida em qualquer TV Samsung |
| Servidor | **mongoose** (C, arquivo único) com **mbedTLS** | HTTPS + WSS na mesma porta, embutido no exe |
| Certificado | Gerado pelo `.exe` com **mbedTLS** (ECDSA P-256) | Atende o R8 |
| Transporte | **WSS binário + WebCodecs** (principal). **WebRTC** (libdatachannel) como modo alternativo futuro | Com HTTPS o WebCodecs fica liberado: o frame chega e vai direto para o decoder, sem jitter buffer |
| Áudio | **WASAPI loopback → Opus** (libopus), frames de 10 ms | Padrão de baixa latência |
| Controle virtual | **ViGEmBus + ViGEmClient** (Xbox 360). Acompanhar o libvirtualhid como substituto | Os jogos reconhecem nativamente |
| Página da TV | HTML + JS puro, sem framework, **embutida no exe** | Leve e sem dependências |

### Por que o WebCodecs é o principal
- **WebRTC:** tem um jitter buffer interno que segura frames para "suavizar", e só podemos mandar *dicas* (`jitterBufferTarget`) para reduzi-lo.
- **WebCodecs:** o frame chega pelo WSS, vai para o `VideoDecoder` e é desenhado no canvas na hora. **Controle total da latência.**
- **Risco do TCP:** num Wi-Fi ruim, um pacote perdido trava tudo o que vem depois (head-of-line blocking). Com cabo ou Wi-Fi 5 GHz bom, isso é desprezível. Se for problema, a Fase 7 traz o WebRTC (UDP) como "Modo Wi-Fi".

---

## 3. Visão geral do sistema

```
┌──────────────────────────────── remoteplay.exe (PC) ────────────────────────────────┐
│                                                                                     │
│  [Thread VÍDEO — MMCSS "Capture", prioridade alta]                                  │
│   DXGI AcquireNextFrame ─► CopyResource (GPU) ─► VideoProcessorBlt BGRA→NV12+escala │
│        ─► NVENC EncodePicture (textura registrada) ─► bitstream H.264 (Annex B)     │
│                                                          │                          │
│  [Thread ÁUDIO — MMCSS "Pro Audio"]                      │                          │
│   WASAPI loopback ─► resample 48k ─► Opus 10 ms ───────┐ │                          │
│                                                        ▼ ▼                          │
│  [Thread REDE — mongoose event loop]          fila de envio (sem bloquear)          │
│   HTTPS: página embutida │ WSS /stream: vídeo+áudio ─────────────────────────────►  │──► TV
│                          │ WSS /stream: input, ping, controle ◄─────────────────────│◄── TV
│                                     │                                               │
│  [Input — direto no callback]       ▼                                               │
│   ViGEmClient x360_update  •  (futuro) SendInput teclado/mouse                      │
│                                                                                     │
│  [Thread UI] ícone na bandeja, janela com QR + PIN, configurações                   │
└─────────────────────────────────────────────────────────────────────────────────────┘

┌──────────────────────────── Navegador da TV (HTTPS) ────────────────────────────────┐
│  main thread: UI, PIN, Gamepad API (poll a cada frame) ─► envia input pelo Worker   │
│  Worker: WebSocket ─► VideoDecoder (optimizeForLatency) ─► OffscreenCanvas (draw)   │
│                    └► AudioDecoder (opus) ─► AudioWorklet (buffer ~20–40 ms)        │
└─────────────────────────────────────────────────────────────────────────────────────┘
```

---

## 4. Estrutura de pastas

```
remoteplay/
├─ CMakeLists.txt
├─ docs/
│  └─ PLANO.md
├─ third_party/                 (vendorizado / submódulos)
│  ├─ mongoose/                 mongoose.c/.h
│  ├─ mbedtls/
│  ├─ opus/
│  ├─ vigemclient/              ViGEmClient (C)
│  ├─ nvenc/                    nvEncodeAPI.h (headers do Video Codec SDK)
│  └─ libdatachannel/           (Fase 7)
├─ src/
│  ├─ main.c                    entrada, ciclo de vida, flags do processo
│  ├─ core/
│  │  ├─ log.c/.h               log em arquivo + console (debug)
│  │  ├─ clock.c/.h             QueryPerformanceCounter, µs, timer de alta resolução
│  │  ├─ stats.c/.h             tempos por etapa (p50/p99)
│  │  ├─ ring.c/.h              fila lock-free SPSC para pacotes
│  │  └─ config.c/.h            config.ini em %LOCALAPPDATA%\remoteplay
│  ├─ capture/
│  │  └─ dxgi_dup.c/.h          Desktop Duplication + recriação ao perder acesso
│  ├─ gpu/
│  │  ├─ d3d11.c/.h             device, prioridade da GPU
│  │  └─ convert.c/.h           D3D11 Video Processor (BGRA→NV12, escala)
│  ├─ encode/
│  │  ├─ encoder.h              interface genérica (init/encode/reconfig/force_idr)
│  │  ├─ nvenc.c                implementação NVIDIA
│  │  ├─ amf.cpp                (Fase 7) AMD
│  │  └─ qsv.c                  (Fase 7) Intel oneVPL
│  ├─ audio/
│  │  ├─ wasapi_loopback.c/.h
│  │  └─ opus_enc.c/.h
│  ├─ net/
│  │  ├─ server.c/.h            mongoose: HTTPS, rotas, WSS
│  │  ├─ cert.c/.h              geração/carregamento do certificado (mbedTLS)
│  │  ├─ protocol.h             formato binário das mensagens
│  │  ├─ session.c/.h           pareamento por PIN, token, sessão única
│  │  ├─ qos.c/.h               DSCP/WMM via qWAVE
│  │  └─ webrtc.c/.h            (Fase 7) libdatachannel
│  ├─ input/
│  │  ├─ input.c/.h             recebe e despacha pacotes de input
│  │  ├─ vigem_pad.c/.h         até 4 controles Xbox 360 virtuais + rumble
│  │  └─ kbm.c/.h               (Fase 7) teclado/mouse via SendInput
│  ├─ ui/
│  │  ├─ tray.c/.h              ícone na bandeja + menu
│  │  ├─ window.c/.h            janela com URL, QR code e PIN
│  │  └─ qrcodegen.c/.h         (lib de QR em C, domínio público/MIT)
│  └─ res/
│     ├─ remoteplay.rc          ícone, manifest (DPI per-monitor v2), arquivos web
│     └─ app.manifest
├─ web/                         embutido no exe em tempo de build
│  ├─ index.html
│  ├─ css/app.css
│  └─ js/
│     ├─ main.js                UI, PIN, tela cheia, start
│     ├─ stream.worker.js       WebSocket + VideoDecoder + OffscreenCanvas + AudioDecoder
│     ├─ audio.worklet.js       buffer de áudio de baixa latência
│     ├─ gamepad.js             polling e serialização
│     ├─ stats.js               overlay de latência/fps/bitrate
│     └─ probe.js               página de diagnóstico (Fase 0)
└─ tools/
   └─ embed_web.cmake           converte web/ em array C ou recurso
```

---

## 5. Protocolo (WSS, binário)

Um único WebSocket em `wss://<ip>:8443/stream`, aberto depois do pareamento.

### Cabeçalho (servidor → TV), little-endian, 16 bytes
| Campo | Tipo | Descrição |
|---|---|---|
| type | u8 | 1 = vídeo, 2 = áudio, 3 = rumble, 4 = pong |
| flags | u8 | bit0 = keyframe (IDR) |
| reserved | u16 | — |
| seq | u32 | sequência por tipo (detecta perdas e saltos) |
| ts_capture_us | u64 | instante da captura no relógio do PC (µs) |
| payload | … | H.264 Annex B / pacote Opus / dados |

### TV → servidor
| type | Conteúdo |
|---|---|
| 0x10 GAMEPAD | `pad_id u8, seq u16, buttons u16, lt u8, rt u8, lx i16, ly i16, rx i16, ry i16` (16 bytes) |
| 0x11 PING | `t_client_us f64` (para sincronizar os relógios e medir o RTT) |
| 0x12 REQUEST_IDR | pede keyframe (decoder resetou ou houve erro) |
| 0x13 STATS | fps decodificado, tempo de decode, fila do decoder (para o bitrate adaptativo) |
| texto JSON | `hello` (resolução da TV, codecs suportados), `config` (bitrate, fps) |

### Regras
- O input é enviado **quando muda** e também a cada 100 ms (heartbeat).
- Se o servidor ficar **500 ms sem input**, ele zera o controle virtual (segurança: o personagem não "anda sozinho").
- O servidor manda um **IDR** ao conectar, ao receber REQUEST_IDR e ao mudar a resolução.

---

## 6. Detalhes técnicos por módulo

### 6.1 Processo (main.c)
- `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` (também no manifest): sem isso, a captura sai com o tamanho errado.
- `SetPriorityClass(HIGH_PRIORITY_CLASS)`.
- Desligar o power throttling: `SetProcessInformation(ProcessPowerThrottling)`.
- Timers com `CreateWaitableTimerExW(..., CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)`.
- Instância única (mutex nomeado).

### 6.2 Captura (dxgi_dup.c)
- `IDXGIOutput1::DuplicateOutput` no monitor principal (seleção de monitor fica para a Fase 7).
- Loop: `AcquireNextFrame(timeout ≈ 1 frame)`
  - **Frame novo:** `CopyResource` para uma textura do pool, depois `ReleaseFrame` **imediatamente**.
  - **Timeout (tela parada):** não codifica nada. A TV continua mostrando o último frame e economizamos banda. A cada 1 s manda um frame repetido, para manter o decoder "vivo".
  - **`DXGI_ERROR_ACCESS_LOST`** (troca de resolução, jogo em tela cheia, UAC): recria a duplicação e força um IDR.
- **Ritmo:** se o monitor for de 144 Hz, limitamos a **60 fps** pelo relógio (descartando frames intermediários antes do encode).
- **Cursor:** a Desktop Duplication não desenha o mouse. Em jogos ele normalmente fica escondido. A composição do cursor fica para a Fase 7.

### 6.3 Conversão (convert.c)
- `ID3D11VideoProcessor`: entrada BGRA na resolução do monitor, saída **NV12 na resolução do stream** (padrão 1920×1080).
- Espaço de cor BT.709, faixa limitada, sinalizado no VUI do H.264.
- Pool de **3 texturas NV12** registradas no NVENC.

### 6.4 Encoder NVENC (nvenc.c)
- `LoadLibrary("nvEncodeAPI64.dll")` → `NvEncodeAPICreateInstance`. Verificar a versão do driver e mostrar um erro claro se não houver NVIDIA (R3: **não existe fallback por software**).
- Sessão D3D11 (`NV_ENC_DEVICE_TYPE_DIRECTX`), texturas via `nvEncRegisterResource` e `nvEncMapInputResource`.
- **Configuração de baixa latência:**

| Parâmetro | Valor |
|---|---|
| codec | H.264, perfil High, nível 4.2 |
| tuningInfo | `NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY` |
| preset | **P1** (padrão), ajustável até P4 |
| rateControl | **CBR** |
| bitrate | 30 Mbps padrão (faixa de 10–60) |
| vbvBufferSize | `bitrate / fps` (≈ 1 frame) |
| B-frames (frameIntervalP) | **1** (nenhum B-frame) |
| gopLength / idrPeriod | **infinito** (IDR só sob demanda) |
| lookahead | desligado |
| repeatSPSPPS | ligado (o decoder se recupera em qualquer IDR) |
| refs | 1–2 |
| intra-refresh | opção a testar na Fase 5 |

- **Pedido de IDR:** `NV_ENC_PIC_FLAG_FORCEIDR`.
- **Bitrate em tempo real:** `nvEncReconfigureEncoder`, sem reiniciar a sessão.
- **Modo:** síncrono no início (mais simples de medir). O modo assíncrono com evento de conclusão será avaliado na Fase 5.
- **Medição:** tempo do `EncodePicture` até o `LockBitstream` em todo frame (vai para o stats).

### 6.5 Áudio
- **WASAPI loopback** no dispositivo de saída padrão, modo compartilhado, buffer de 10 ms, evento.
- Converte float32 → int16 e reamostra para 48 kHz se necessário.
- **Opus:** aplicação `OPUS_APPLICATION_RESTRICTED_LOWDELAY`, frames de 10 ms, 128 kbps, estéreo.
- O timestamp de cada pacote serve para sincronizar áudio e vídeo (o áudio é tocado "o quanto antes", com um buffer pequeno).

### 6.6 Servidor e certificado
- **Porta 8443 (HTTPS + WSS).** A porta 8080 HTTP só redireciona para a HTTPS, por conveniência (a TV pode abrir `http://IP:8080`).
- **Certificado gerado no 1º uso pelo mbedTLS:**
  - chave **ECDSA P-256**, válido por 10 anos;
  - **SAN** com todos os IPv4 locais, o nome do PC e `<nome>.local`;
  - salvo em `%LOCALAPPDATA%\remoteplay\cert.pem` / `key.pem`;
  - **é regenerado** se o IP do PC mudar e não estiver no SAN.
- **Na TV:** no primeiro acesso aparece o aviso de "conexão não segura" → *Avançado → Continuar*. Por isso a dica é **reservar o IP do PC no roteador (DHCP fixo)**: assim o certificado e o favorito da TV não mudam.
- Socket WSS com `TCP_NODELAY`.
- **Pacotes de vídeo:** se a fila de envio passar de ~2 frames, o servidor **pula a captura dos próximos frames** (nunca descarta um P-frame já codificado, porque isso quebraria a referência) e **reduz o bitrate**.

### 6.7 Segurança (session.c)
- Ao abrir, o `.exe` mostra um **PIN de 4 dígitos** na janela/bandeja.
- A TV digita o PIN uma vez e recebe um **token** (aleatório, 128 bits), salvo no `localStorage` dela.
- Tokens válidos ficam em `config.ini`, e o menu da bandeja tem a opção "Revogar dispositivos".
- **Uma sessão ativa por vez.** Uma nova conexão derruba a anterior (útil para recarregar a página).

### 6.8 Controle (input)
- **Na TV:** `navigator.getGamepads()` lido a cada `requestAnimationFrame`, convertido do *standard mapping* para o layout XUSB:

| Gamepad API (standard) | Xbox 360 |
|---|---|
| buttons 0/1/2/3 | A/B/X/Y |
| 4/5 | LB/RB |
| 6/7 (analógicos) | LT/RT (0–255) |
| 8/9 | Back/Start |
| 10/11 | L3/R3 |
| 12–15 | D-pad |
| 16 | Guide |
| axes 0–3 | LX, LY (invertido), RX, RY (invertido) → int16 |

- **No PC:** ao receber o pacote, chama `vigem_target_x360_update` **na hora**, sem fila.
- Até **4 controles** (um alvo ViGEm por `pad_id`, criado sob demanda).
- **Rumble:** o callback de notificação do ViGEm manda um pacote tipo 3 para a TV, que chama `gamepad.vibrationActuator.playEffect("dual-rumble")` se a TV suportar.
- Ao iniciar, o programa verifica se o **ViGEmBus está instalado**. Se não estiver, mostra a mensagem com o link do instalador.

### 6.9 Página da TV
- **index.html:**
  - tela inicial com o status;
  - campo de PIN navegável pelo controle ou pelo controle remoto;
  - botão "Iniciar", porque o gesto do usuário é exigido para tela cheia e para o áudio.
- **stream.worker.js:**
  - `new WebSocket(...)` com `binaryType = "arraybuffer"`;
  - `VideoDecoder({ codec: "avc1.64002A", optimizeForLatency: true, hardwareAcceleration: "prefer-hardware" })`;
  - no callback `output`, desenha **na hora** no `OffscreenCanvas` e depois `frame.close()`;
  - se `decodeQueueSize > 2`, pede IDR e faz `reset()` (o decoder ficou para trás);
  - em caso de erro do decoder: `reset` + REQUEST_IDR.
- **Áudio:** `AudioDecoder({codec:"opus"})` → `AudioWorklet` com ring buffer (alvo de 30 ms, descarta o excesso se passar de 80 ms).
- **Overlay de stats** (combinação de botões, ex.: Select+Start+LB+RB): fps, bitrate, latência de rede, tempo de decode, latência estimada total.
- Tela cheia via `requestFullscreen()`. Esconde o cursor.

### 6.10 Ícone na bandeja e janela (ui)
- **Menu:** Status • Mostrar QR/PIN • Qualidade (720p/1080p/1440p, 30/60 fps, bitrate) • Abrir pasta de logs • Revogar dispositivos • Iniciar com o Windows • Sair.
- **Janela:** URL `https://192.168.x.x:8443`, QR code dessa URL e o PIN.

---

## 7. Medição de latência (ferramenta essencial)

Sem medir, não dá para otimizar. A medição vem em três níveis:

1. **Por etapa no PC:** captura → conversão → encode → envio, com p50/p99 a cada 5 s no log.
2. **Rede + TV:**
   - PING/PONG a cada segundo sincroniza os relógios (estilo NTP: offset = média dos menores RTTs);
   - a TV calcula `agora_no_pc_estimado − ts_capture_us` no momento em que **desenha** o frame;
   - o resultado é a latência captura→tela da TV, sem contar o painel.
3. **Glass-to-glass (real):**
   - **modo de teste:** o `.exe` desenha um quadrado que muda de cor quando chega um botão A;
   - filmar a TV e a mão no controle com o celular em câmera lenta (240 fps) e contar os frames.

**Orçamento alvo com RTX 5060 + cabo:**

| Etapa | Meta |
|---|---|
| Captura + conversão | ≤ 2 ms |
| Encode NVENC P1 1080p | ≤ 4 ms |
| Rede (cabo / Wi-Fi 5 GHz) | ≤ 2 / ≤ 8 ms |
| Decode na TV | ≤ 12 ms (a medir) |
| Exibição (modo Jogo) | ≤ 16 ms |
| **Total** | **≈ 25–40 ms** |

---

## 8. Fases de implementação

Cada fase termina com algo **testável** e com **critério de aceite**.

### Fase 0 — Fundação + diagnóstico da TV
**Entrega:**
- CMake, log, config;
- servidor mongoose+mbedTLS com certificado gerado automaticamente;
- página **probe** que mostra na TV e envia ao log do PC: `isSecureContext`, a versão do Chromium (userAgent), `VideoDecoder.isConfigSupported` para H.264 (Baseline/Main/High), HEVC e AV1, `AudioDecoder` Opus, `OffscreenCanvas` em Worker, `AudioWorklet` e **Gamepad API ao vivo** (botões e eixos na tela).

**Aceite:**
- a TV abre `https://IP:8443` depois de aceitar o aviso;
- o controle Bluetooth aparece na página;
- H.264 é suportado no WebCodecs.

**Decide:** se tudo passar, o plano segue como está. Se o WebCodecs falhar, antecipamos a Fase 7 (WebRTC).

### Fase 1 — Captura + encode local
**Entrega:** DXGI → Video Processor → NVENC → grava `teste.h264`, com estatísticas por etapa.

**Aceite:**
- o arquivo toca no VLC/ffplay;
- 1080p60 sustentado com um jogo rodando;
- encode p99 ≤ 5 ms.

### Fase 2 — Vídeo na TV
**Entrega:** protocolo WSS, Worker com VideoDecoder + OffscreenCanvas, pareamento por PIN, IDR sob demanda, sincronização de relógio e overlay de stats.

**Aceite:**
- 60 fps na TV por 30 minutos sem travar;
- latência captura→tela medida e registrada.

### Fase 3 — Controle
**Entrega:** gamepad.js → WSS → ViGEm, mapeamento completo, failsafe de 500 ms, rumble, multi-controle e verificação do ViGEmBus.

**Aceite:**
- `joy.cpl` mostra o "Controller (Xbox 360)" respondendo;
- um jogo real funciona;
- o teste glass-to-glass foi feito.

### Fase 4 — Áudio
**Entrega:** WASAPI loopback → Opus → WSS → AudioDecoder → AudioWorklet.

**Aceite:**
- som sem estalos por 30 minutos;
- dessincronia com o vídeo < 50 ms.

### Fase 5 — Otimização de latência
**Entrega:**
- bitrate adaptativo (stats da TV + fila de envio);
- descarte de frames antes do encode;
- DSCP/WMM via qWAVE;
- MMCSS nas threads;
- teste do NVENC assíncrono;
- comparação de presets P1–P4, intra-refresh e invalidação de frames de referência;
- avaliação de **HEVC/AV1** (se a TV decodificar);
- testes cabo × Wi-Fi.

**Aceite:** latência total medida dentro do orçamento da seção 7, com ganho documentado de cada ajuste.

### Fase 6 — Produto
**Entrega:**
- ícone na bandeja;
- janela com QR + PIN;
- menu de qualidade;
- opção "Iniciar com o Windows";
- regra do firewall (pedida na 1ª execução);
- recursos web embutidos;
- **um único `remoteplay.exe`**;
- README de uso (inclui reservar o IP e ativar o modo Jogo na TV).

**Aceite:** em um PC limpo (com driver NVIDIA + ViGEmBus), baixar o exe, abrir e jogar na TV.

### Fase 7 — Extensões (opcionais, por prioridade)
1. **Modo Wi-Fi com WebRTC** (libdatachannel, UDP + NACK) para redes com perda.
2. Teclado/mouse (SendInput) + composição do cursor.
3. Escolha de monitor, resolução 1440p/4K.
4. AMD (AMF) e Intel (oneVPL).
5. HDR.
6. App nativo Tizen (WASM Player), se o navegador da TV limitar a latência.

---

## 9. Dependências

| Biblioteca | Uso | Licença | Como entra |
|---|---|---|---|
| NVIDIA Video Codec SDK (headers) | NVENC | NVIDIA SDK (só os headers; a DLL vem do driver) | `third_party/nvenc` |
| mongoose | HTTPS/WSS | **GPLv2 ou comercial** ⚠️ | fonte única |
| mbedTLS | TLS + geração do certificado | Apache-2.0 | submódulo |
| libopus | Áudio | BSD | submódulo |
| ViGEmClient | Controle virtual | MIT | fonte |
| ViGEmBus (driver) | Controle virtual | BSD-3 | o usuário instala uma vez |
| qrcodegen (Nayuki) | QR code | MIT | fonte |
| libdatachannel (Fase 7) | WebRTC | MPL-2.0 | submódulo |

> ⚠️ **Licença do mongoose:** se o projeto for distribuído com código fechado, ela exige licença comercial. Para uso pessoal ou open source GPL, não há problema. A alternativa é o **civetweb** (MIT).

**Ferramentas:** Visual Studio 2022 Build Tools (MSVC + Windows SDK), CMake ≥ 3.25, Ninja, Git.

---

## 10. Riscos e mitigação

| Risco | Impacto | Mitigação |
|---|---|---|
| A TV não deixa aceitar o certificado autoassinado | Bloqueia o projeto | Testado na **Fase 0**. Plano B: certificado válido via domínio próprio + Let's Encrypt DNS-01 |
| Gamepad não aparece no navegador da TV | Sem controle | Testado na **Fase 0**. Plano B: teclas do controle remoto/teclado e, em último caso, app nativo Tizen |
| WebCodecs ausente ou lento na TV | Mais latência | Testado na **Fase 0**. Plano B: WebRTC (Fase 7) |
| Decoder da TV com buffer interno alto | +1 a 3 frames | Testar `prefer-hardware` × `prefer-software`, perfil Baseline/Main, slices |
| TCP + Wi-Fi com perda → travadinhas | Engasgos | Cabo/5 GHz, DSCP, bitrate adaptativo. Plano B: WebRTC/UDP |
| ViGEmBus aposentado (2023) | Sem atualizações | Funciona hoje (o Sunshine usa). Monitorar o libvirtualhid |
| Jogo em tela cheia exclusiva / UAC | Tela preta ou congelada | Recriar a duplicação no ACCESS_LOST. Recomendar "tela cheia sem bordas". UAC fica fora do escopo |
| Jogo rodando como administrador | SendInput bloqueado (UIPI) | O ViGEm não é afetado. Para teclado/mouse, rodar o exe como admin (opcional) |

---

## 11. Próximo passo

Começar a **Fase 0**: esqueleto do projeto + servidor HTTPS com certificado próprio + página de diagnóstico para rodar na TV Samsung.
