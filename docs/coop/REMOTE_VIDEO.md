# Co-op online: o vídeo do P2 (host -> amigo)

O amigo roda o mesmo executável em modo JOIN, sem bootar o jogo: recebe a visão do P2 como
vídeo H.264 e manda o controle de volta (a sessão, `coop_session.c`). Este documento é a metade
do vídeo: `work/port/coop_video.{c,h}`, a captura no backend Vulkan do fork
(`libs/video/rsx_capture.h`, `rsx_vulkan_backend.c`, `cellGcmSys.c`) e o teste de loopback.
Contrato com a sessão: `work/port/coop_remote.h` (as funções `cv_*`).

## Caminho de um quadro

```
jogo (coop.c)            quadros alternados: par = P1, ímpar = P2 (tag do flip 0/1)
backend Vulkan           tag 1: blit de redução na GPU (2 passos se > 2:1) -> imagem RGBA8
                         <= 1280x720 -> cópia para o anel de readback DENTRO do lote do quadro
                         -> entregue quando o lote completa (vk_rb_deliver, ~1 quadro depois);
                         nenhuma espera de fila, nenhum vkQueueWaitIdle
cv_host_submit_rgba      cópia (~0,3 ms) e acorda a thread do encoder; se ele está ocupado, o
                         quadro anterior é descartado (o mais novo vence)
encoder                  RGBA -> NV12/I420 (BT.601 limitado) -> H.264 (libavcodec)
pacotes                  AU cortada em datagramas <= 1200 B (24 de cabeçalho + 1176), uma
                         paridade XOR a cada 8 (FEC), rajadas de 16 com 1 ms entre elas
UDP                      host porta local CR_DEFAULT_PORT+1 (47101) -> porta de vídeo do amigo
cliente                  remonta, FEC, NACK, espera no máximo 1 quadro pelo buraco (jitter),
                         senão pula, descarta até um IDR e pede IDR -> decodificador (thread
                         própria) -> RGBA em buffer triplo -> cv_client_take_rgba /
                         cv_present_frame (janela SDL2)
```

### Modos da captura (`rsx_capture.h`)

| Situação no host | Modo | O que a tela do host mostra |
|---|---|---|
| `PS3RECOMP_COOP_SPLIT=1` (tela dividida local ligada) | `RSX_CAPTURE_SHOWN` | as duas metades, como antes; os quadros tag 1 também vão para o encoder (no formato da metade, ex. 3440x720 -> 1280x268) |
| sem split, `PS3RECOMP_COOP_REMOTE=host` | `RSX_CAPTURE_HIDDEN` | só P1, tela inteira, a fps/2; os quadros do P2 vão só para o encoder |

`PS3RECOMP_COOP_REMOTE=host` liga a view 2 (`VIEW2`) e registra o driver de render do `coop.c`;
a alternância só acontece enquanto `cv_host_alternate()` diz que há transmissão (sessão com o
amigo de pé). Sem transmissão o P1 volta a ter todo quadro (`[coop] remote: stream down`).

## Protocolo (little-endian, `coop_video.h`)

| Tipo | Sentido | Conteúdo |
|---|---|---|
| VIDEO 1 | host -> amigo | id do quadro, índice, nº de fragmentos, bytes do quadro, hora da captura (us), grupo FEC, payload |
| PARITY 2 | host -> amigo | XOR dos fragmentos do grupo (preenchidos com zero) |
| NACK 3 | amigo -> host | id + lista de índices (0xFFFF = quadro inteiro); host reenvia dos últimos 8 quadros |
| KEYREQ 4 | amigo -> host | IDR no próximo quadro; repetido a cada 100 ms até chegar |
| REPORT 5 | amigo -> host | perda (5 s), kbps recebidos, quadros, hora da captura do último decodificado e há quanto tempo |
| HELLO 6 | amigo -> host | a cada 1 s até o vídeo chegar: abre o NAT do lado do amigo |

O cliente responde sempre para o endereço de onde o vídeo veio; o host passa a mandar para o
endereço de onde o amigo responde (mesmo IP, porta que o NAT escolheu). IPv4 e IPv6 (socket
dual-stack).

## Encoder e decoder

Ordem tentada (o primeiro que abre fica): Linux `h264_vaapi`, `h264_nvenc`, `h264_qsv`; Windows
`h264_nvenc`, `h264_amf`, `h264_qsv`, `h264_mf`; macOS `h264_videotoolbox`; depois `libx264`
(ultrafast, zerolatency, fatias de ~1100 B) e `libopenh264`. Sempre sem quadros B, 1 referência,
CBR (VBV de 2 quadros), GOP longo (10 s) e IDR quando o amigo pede. O tamanho do quadro mudou ->
encoder reaberto.

Decoder: `h264` do libavcodec, threads por fatia (threads por quadro atrasariam), software por
padrão; `PS3RECOMP_COOP_VDEC=hw` tenta VAAPI / D3D11VA / VideoToolbox.

## Variáveis

| Variável | Padrão | Efeito |
|---|---|---|
| `PS3RECOMP_COOP_REMOTE=host` | — | host sem split: alterna as views enquanto transmite |
| `PS3RECOMP_COOP_VRES` | o da sessão (1280x720) | teto da resolução enviada, `LxA` |
| `PS3RECOMP_COOP_VKBPS` | o da sessão (8000) | taxa alvo do encoder |
| `PS3RECOMP_COOP_VFPS` | o da sessão (60) | fps de referência do controle de taxa |
| `PS3RECOMP_COOP_VENC` | — | força um encoder (`libx264`, `h264_vaapi`...), cai na ordem se não abrir |
| `PS3RECOMP_COOP_VAAPI_DEVICE` | o padrão do libva | ex. `/dev/dri/renderD128` |
| `PS3RECOMP_COOP_VFEC` | 8 | fragmentos por paridade; 0 desliga |
| `PS3RECOMP_COOP_VPACE` | 1 | 0 manda o quadro inteiro de uma vez |
| `PS3RECOMP_COOP_VGOP_S` | 10 | IDR periódico mínimo, em segundos |
| `PS3RECOMP_COOP_VJITTER_MS` | 1 intervalo de quadro (8..40) | quanto o cliente espera por um quadro incompleto |
| `PS3RECOMP_COOP_VDEC=hw` | software | decodificação em hardware no cliente |
| `PS3RECOMP_COOP_VSYNC=1` | 0 | vsync na janela do cliente (+ até 1 quadro de atraso) |
| `PS3RECOMP_COOP_VLOG=1` | — | deixa o log do FFmpeg no nível normal |

## Medido (teste de loopback, 12/11/2026, desktop, 9070 XT)

`work/port/tests/run_coop_video_test.sh`: 1280x720 sintético a 60 fps, 6000 kbps, 127.0.0.1,
perda induzida no envio. Latência = captura -> quadro RGBA pronto no cliente (encoder + rede local
+ decoder + conversões; sem a leitura de volta da GPU, que é assíncrona, nem o present).

| Encoder | Fase | Mostrados | PSNR médio | Latência p50 / p95 | Taxa (host) | Recuperação |
|---|---|---|---|---|---|---|
| h264_vaapi | limpo | 300/300 | 37,8 dB | 7,9 / 8,4 ms | 6,5 Mbit/s | — |
| h264_vaapi | 1% perda | 300/300 | 37,9 dB | 7,9 / 8,7 ms | 7,2 Mbit/s | 32 FEC, 2 reenvios (o IDR da fase é o periódico de 10 s) |
| h264_vaapi | 5% perda | 300/300 | 37,8 dB | 7,9 / 12,0 ms | 6,9 Mbit/s | 143 FEC, 42 reenvios |
| libx264 | limpo | 300/300 | 34,9 dB | 5,3 / 6,0 ms | 6,1 Mbit/s | — |
| libx264 | 5% perda | 300/300 | 34,9 dB | 5,4 / 9,4 ms | 6,0 Mbit/s | 110 FEC, 28 reenvios |

Encode 3,9 ms (VAAPI, inclui RGBA->NV12 e upload) / 2,7 ms (x264); decode 3,6 / 2,4 ms. Primeiro
quadro VAAPI: ~570 ms (abrir o dispositivo). A taxa do host inclui FEC (+12,5%) e cabeçalhos IP/UDP.
Numa rede real somam RTT/2 e a espera de jitter só quando falta pacote.

## Como rodar

- Build: o mod com FFmpeg (`pkg-config libavcodec libavutil`; Fedora: `ffmpeg-free-devel` ou
  `ffmpeg-devel` do RPM Fusion para VAAPI/libx264). Sem FFmpeg o build segue e o log diz
  `[coop video] built without FFmpeg`.
- Host: `PS3RECOMP_COOP_REMOTE=host` (ou o split) + a sessão (`cr_host`), que chama
  `cv_host_start` quando o amigo conecta. Log: `[coop video] encoder h264_vaapi, 1280x720...`.
- Amigo: modo JOIN (sessão), que chama `cv_client_start_to`; o laço principal chama
  `cv_present_frame()` a cada iteração na thread principal e continua lendo os eventos do SDL.
- Teste: `work/port/tests/run_coop_video_test.sh` (ou `ctest` no build `liftless` com FFmpeg).

## Lacunas

- Só o caminho engine do backend Vulkan captura; D3D12/Metal: `rsx_capture_supported() == 0` e o
  log do host avisa em 8 s.
- `cr_overlay_in_video()` (overlay da sessão dentro do vídeo) não é atendido: a captura é da
  superfície do jogo, antes do pós-processo do present (FXAA/SMAA/FSR) e da UI.
- Sem adaptação de taxa: a perda reportada aparece em `cv_stats`, mas o encoder não baixa a taxa.
- Um quadro perdido de vez custa um IDR (sem intra-refresh nem referência de longo prazo).
- No split local o P2 vai no formato da metade (faixa larga); para o amigo o modo sem split é o certo.
- O áudio (Opus) não foi feito.
- `rsx_capture.h` existe só no working tree do fork: o `ps3recomp.patch` precisa ser regenerado
  depois do commit no fork (como o `cellPad_remote_set`); sem o header, `coop_video.c` compila sem
  captura (`__has_include`).
