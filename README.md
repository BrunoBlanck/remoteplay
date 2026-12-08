# remoteplay

Jogue na Smart TV (pelo navegador) os jogos do PC, com latência mínima e
codificação 100% na GPU. Plano completo em [docs/PLANO.md](docs/PLANO.md).

**Status: Fase 0.** Servidor HTTPS com certificado autoassinado + página de
diagnóstico do navegador da TV.

## Compilar

Pré-requisitos: [MSYS2](https://www.msys2.org/) com o toolchain MinGW-w64
(`pacman -S mingw-w64-x86_64-toolchain mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja`).

```bat
build.cmd
```

Gera `build\remoteplay.exe` (exe único, sem DLLs extras).

## Rodar e testar na TV

1. No PC: `build\remoteplay.exe`. A janela mostra o endereço, ex.
   `https://192.168.2.15:8443`.
2. Na 1ª execução o Windows pergunta sobre o firewall: permita em **redes
   privadas**. A rede do PC precisa estar como "Particular/Privada".
3. Na TV Samsung: conecte o controle Bluetooth (Configurações → Conexão →
   Gerenciador de dispositivos externos) e abra o **navegador (Internet)**.
4. Digite o endereço. Aparece o aviso de "conexão não particular":
   **Avançado → Continuar para 192.168.x.x (não seguro)**. Isso é normal, porque o
   certificado foi gerado pelo seu PC.
5. A página roda os testes sozinha (~25 s). **Aperte botões do controle**
   com a página aberta.
6. O resultado aparece na TV **e** na janela do remoteplay no PC, e é salvo em
   `%LOCALAPPDATA%\remoteplay\probe-*.json`.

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

## Estrutura

```
src/main.c            entrada, linha de comando, banner
src/core/             log, utilitários de arquivo (UTF-8)
src/net/netinfo.c     IPs locais (GetAdaptersAddresses)
src/net/cert.c        certificado ECDSA P-256 autoassinado (mbedTLS)
src/net/server.c      HTTPS + WSS (mongoose): página, /api/info, /api/report, /ws
web/                  página da TV (embutida no exe no build)
tools/embed_web.cmake converte web/ em C
third_party/          mongoose 7.24, mbedTLS 3.6.8
```

## Licenças de terceiros

- mongoose: GPLv2 (ou licença comercial da Cesanta)
- mbedTLS: Apache-2.0
