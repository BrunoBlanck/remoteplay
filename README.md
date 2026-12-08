# remoteplay

Jogue na Smart TV (pelo navegador) os jogos do PC, com latência mínima e
codificação 100% na GPU. Plano completo em [docs/PLANO.md](docs/PLANO.md).

**Status: Fase 0 pronta, Fase 1 em teste.** Servidor HTTPS com certificado
autoassinado + página de diagnóstico da TV; captura da tela + encode NVENC
gravando em arquivo.

## Compilar

Pré-requisitos: [MSYS2](https://www.msys2.org/) com o toolchain MinGW-w64
(`pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja`).

```bat
build.cmd
```

Gera `build\remoteplay.exe` (exe único, sem DLLs extras).

## Rodar e testar na TV

1. No PC: `build\remoteplay.exe`. Abre o **painel** com o endereço (ex.
   `https://192.168.2.15:8443`), o botão de copiar, o **teto de FPS** e o
   passo a passo para a TV. Fechar o painel encerra o remoteplay; abrir o exe
   de novo só traz o painel para a frente.
2. Na 1ª execução o Windows pergunta sobre o firewall: permita em **redes
   privadas**. A rede do PC precisa estar como "Particular/Privada".
3. Na TV Samsung: conecte o controle Bluetooth (Configurações → Conexão →
   Gerenciador de dispositivos externos) e abra o **navegador (Internet)**.
4. Digite o endereço. Aparece o aviso de "conexão não particular":
   **Avançado → Continuar para 192.168.x.x (não seguro)**. Isso é normal, porque o
   certificado foi gerado pelo seu PC.
5. A página roda os testes sozinha (~25 s). **Aperte botões do controle**
   com a página aberta.
6. O resultado aparece na TV e é salvo em
   `%LOCALAPPDATA%\remoteplay\probe-*.json` (e no `remoteplay.log`).

Dica: reserve o IP do PC no roteador (DHCP fixo). Se o IP mudar, o
certificado é regerado e a TV volta a mostrar o aviso uma vez.

### Opções

| Opção | Descrição |
|---|---|
| `--port N` | Porta HTTPS (padrão 8443) |
| `--http-port N` | Porta HTTP que só redireciona para o HTTPS (padrão 8080, `0` desliga) |
| `--regen-cert` | Força um certificado novo |
| `--web-dir web` | Serve a pasta `web/` do disco (editar a página sem recompilar) |
| `--verbose` | Log detalhado |
| `--no-ui` | Sem painel: só o servidor, com log no console |
| `--panel-snapshot ARQ.png` | Salva uma imagem do painel sem abrir a janela |

### Teto de FPS

Escolhido no painel (30 / 45 / 60 / 90 / 120) e salvo em
`%LOCALAPPDATA%\remoteplay\config.ini`. O vídeo nunca passa desse valor: menos
FPS = menos encoder e menos rede. O `--encode-test` também usa esse teto quando
`--fps` não é passado.

## Teste de captura + encode (Fase 1)

```bat
build\remoteplay.exe --encode-test 30 --out teste.h264
```

Captura a tela (DXGI) → converte para NV12 na GPU → codifica H.264 no NVENC e
grava `teste.h264` (toca no VLC ou com `ffplay -f h264 teste.h264`). A cada 5 s
o log mostra fps, Mbps e p50/p99 de cada etapa (conversão, encode,
captura→bitstream). Rode um jogo ou vídeo em tela cheia para medir 60 fps: com a
tela parada só saem os frames que mudaram (mais 1 por segundo).

Opções: `--res 1280x720`, `--fps 60`, `--bitrate 30000` (kbps),
`--preset 1..7`, `--monitor N`, `--synthetic` (padrão de teste gerado na GPU,
sem capturar a tela).

Para conferir se nenhum frame foi perdido: rode `build\rp-pattern.exe 20`
(janela de teste que mostra o número de cada frame) junto com o
`--encode-test`, ou use `--synthetic`. Depois:

```bat
python tools\check_frames.py teste.h264
```

**Uso da GPU:** o Gerenciador de Tarefas mostra ~90% em "3D" na NVIDIA durante o
encode. É o tempo em que o driver espera o NVENC, não trabalho de verdade: uma
carga pesada de GPU rodou na mesma velocidade com e sem o remoteplay (64,1 ×
64,3 it/s). O encoder de vídeo (NVENC) é um circuito separado e ficou em ~16% em
1080p60.

**Notebook híbrido (Optimus):** se a tela estiver ligada na GPU integrada, o
exe grava para si mesmo a preferência "economia de energia" (a mesma de
Configurações → Vídeo → Gráficos) e reinicia: a captura e a conversão rodam na
Intel/AMD integrada, o frame NV12 passa para a NVIDIA pela RAM (+~5 ms) e o
encode continua no NVENC. Num PC desktop com o monitor na NVIDIA o caminho é
100% GPU.

## Estrutura

```
src/main.c            entrada, linha de comando, banner
src/core/             log, utilitários de arquivo (UTF-8)
src/net/netinfo.c     IPs locais (GetAdaptersAddresses)
src/net/cert.c        certificado ECDSA P-256 autoassinado (mbedTLS)
src/net/server.c      HTTPS + WSS (mongoose): página, /api/info, /api/report, /ws
src/capture/          DXGI Desktop Duplication
src/gpu/              device D3D11, conversão BGRA→NV12 (Video Processor),
                      cópia entre GPUs e relançamento (notebook híbrido)
src/encode/           interface de encoder + NVENC (nvEncodeAPI64.dll do driver)
src/video/            thread de vídeo: captura → conversão → encode, ritmo e stats
src/ui/panel.c        painel (Direct2D): endereço, teto de FPS, passo a passo
src/core/config.c     config.ini (teto de FPS)
tools/pattern.c       rp-pattern.exe: padrão de teste numerado
tools/check_frames.py confere frames pulados/repetidos num .h264
web/                  página da TV (embutida no exe no build)
tools/embed_web.cmake converte web/ em C
third_party/          mongoose 7.24, mbedTLS 3.6.8, headers NVENC 12.2
```

## Licenças de terceiros

- mongoose: GPLv2 (ou licença comercial da Cesanta)
- mbedTLS: Apache-2.0
- nvEncodeAPI.h (NVIDIA, via FFmpeg nv-codec-headers): MIT
