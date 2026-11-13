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
| VIDEO 1 | host -> amigo | id do quadro, índice, nº de fragmentos, bytes do quadro, hora da captura (us), grupo FEC, quando saiu (10 us após a captura: atraso de ida), payload |
| PARITY 2 | host -> amigo | XOR dos fragmentos do grupo (preenchidos com zero) |
| NACK 3 | amigo -> host | id + lista de índices (0xFFFF = quadro inteiro); host reenvia dos últimos 8 quadros |
| KEYREQ 4 | amigo -> host | IDR no próximo quadro; repetido a cada 100 ms até chegar |
| REPORT 5 | amigo -> host, a cada 100 ms | perda (5 s), kbps recebidos, quadros, hora da captura do último decodificado e há quanto tempo; desde o REPORT anterior: datagramas esperados / chegados de primeira, bytes, fila (atraso de ida acima do mínimo de 10 s), o intervalo, eco da hora de envio do datagrama mais novo + há quanto tempo chegou (RTT) |
| HELLO 6 | amigo -> host | a cada 1 s até o vídeo chegar: abre o NAT do lado do amigo |
| AUDIO 7 | host -> amigo | o som ([REMOTE_AUDIO.md](REMOTE_AUDIO.md)) |

Com a chave da sessão (`cv_set_key`, [REMOTE_SESSION.md](REMOTE_SESSION.md)) todo datagrama
amigo -> host termina em 16 bytes de HMAC; o host descarta o que vem de outro IP ou sem selo
(antes, um KEYREQ de qualquer um forçava IDR e um NACK de qualquer um fazia o host reenviar
quadros inteiros para o amigo: BUG_HUNT M5), e só segue a porta nova do amigo (NAT) com selo.
O amigo só aceita vídeo e som do IP do host.

O cliente responde sempre para o endereço de onde o vídeo veio; o host passa a mandar para o
endereço de onde o amigo responde (mesmo IP, porta que o NAT escolheu). IPv4 e IPv6 (socket
dual-stack).

## Taxa adaptativa (`cv_abr`)

O preset é o teto; a taxa do encoder segue a rede. O cliente manda um REPORT a cada 100 ms; o
host junta 250 ms (ou 30 datagramas) e decide (`cv_abr_update`, máquina de estados pura):

| Leitura da janela | Ação |
|---|---|
| perda > 15%, fila > 100 ms, RTT +150 ms sobre o mínimo, ou 1 s sem REPORT | corte: ×0,7 e no máximo 80% do que chegou; segura 6 s |
| perda > 5%, fila > 40 ms ou RTT +60 ms | desce: ×0,87 (com fila: no máximo 85% do que chegou); segura 4 s |
| perda < 2%, fila < 15 ms, RTT +30 ms | depois do "segura", sobe 6% (mín. 100 kbps) por segundo até o teto |
| entre os dois | fica |

- Cortes a menos de 300 ms (+ RTT) um do outro não somam: o anterior tem de chegar à fila.
- **Perda sem fila** (rajada no Wi-Fi, como a do Ally) não se cura baixando a taxa: num episódio
  de cortes (< 3 s entre eles) só com perda, a taxa não passa da metade de onde o episódio
  começou. Com fila ou sem REPORT, desce até o piso (teto/8, mín. 500 kbps).
- Encoder: `libx264`, `h264_nvenc` e `h264_qsv` mudam a taxa ao vivo (o wrapper do FFmpeg
  reconfigura); os outros (`h264_vaapi`, AMF, MF, VideoToolbox) abrem de novo na taxa nova, com o
  mesmo dispositivo VAAPI (um IDR): só para um passo ≥ 15%, e no máximo um a cada 400 ms
  descendo / 3 s subindo. VBV de 2 quadros sempre: um IDR nunca passa de ~2 quadros da taxa.
- `PS3RECOMP_COOP_VABR=0` fixa a taxa no preset.
- No painel: "Vídeo 6,2 Mb/s (taxa adaptativa 6,4 de 10,0 Mb/s)" (o amigo vê pelo STATE); ao
  lado do ícone, o ping e a taxa alvo ("12 ms  6,4 Mb/s").

### Ritmo dos IDRs

Numa rajada de perda o cliente perde quadros e pede IDR a cada 100 ms; cada IDR é grande e
passa pela mesma perda. Agora:
- um KEYREQ por um quadro que um IDR **já enviado** cobre (id do IDR ≥ o quadro travado, há menos
  de 150 ms + 2 RTT) é eco dele e é ignorado;
- o resto vira "pendente" e o encoder dá **no máximo um IDR a cada 200 ms**, intervalo que dobra
  (até 2 s) enquanto IDRs saem a menos de 1,5 s um do outro e volta a 200 ms depois de 5 s
  calmos (`idr_deferred` conta os segurados);
- o cliente espera um **IDR com buracos** até 150 ms (com até 6 NACKs) antes de desistir dele:
  reenviar fragmentos custa menos que outro IDR.

### Contabilidade de perda

Antes, a paridade que chega depois do último fragmento (o quadro já completo) e o fragmento que
chega depois de o FEC reconstruí-lo contavam como perdidos: ~1 em 9 datagramas a 6 Mb/s, ~1 em 3
a 750 kbps — o que, com a taxa adaptativa, desceria a taxa sozinha até o piso num loopback
limpo. Agora o slot entregue fica até ser reusado e conta o que chega atrasado.

## Encoder e decoder

Ordem tentada (o primeiro que abre fica): Linux `h264_vaapi`, `h264_nvenc`, `h264_qsv`; Windows
`h264_nvenc`, `h264_amf`, `h264_qsv`, `h264_mf`; macOS `h264_videotoolbox`; depois `libx264`
(ultrafast, zerolatency, fatias de ~1100 B) e `libopenh264`. Sempre sem quadros B, 1 referência,
CBR (VBV de 2 quadros), GOP longo (10 s) e IDR quando o amigo pede. O tamanho do quadro mudou ->
encoder reaberto.

`h264_vaapi` manda 4 fatias por quadro (`PS3RECOMP_COOP_VSLICES`): com 1 o decoder do amigo
usava uma thread só ([PERF_COOP.md](PERF_COOP.md)).

Decoder: `h264` do libavcodec, threads por fatia (threads por quadro atrasariam), sem
`FLAG2_FAST` (com fatias ele pula o deblocking entre elas e a imagem deriva). GPU primeiro
(VAAPI / D3D11VA / VideoToolbox), software se a GPU não abrir, não aceitar o stream ou falhar 3
vezes seguidas; `PS3RECOMP_COOP_VDEC=sw` força software. O quadro fica em 4:2:0 até a tela: o
presenter usa textura YUV do SDL em BT.601 (a GPU converte).

## Variáveis

| Variável | Padrão | Efeito |
|---|---|---|
| `PS3RECOMP_COOP_REMOTE=host` | — | host sem split: alterna as views enquanto transmite |
| `PS3RECOMP_COOP_VRES` | o da sessão (1280x720) | teto da resolução enviada, `LxA` |
| `PS3RECOMP_COOP_VKBPS` | o da sessão (o preset) | teto da taxa do encoder |
| `PS3RECOMP_COOP_VABR` | 1 | 0: taxa fixa no teto, sem adaptação |
| `PS3RECOMP_COOP_VFPS` | o da sessão (60) | fps de referência do controle de taxa |
| `PS3RECOMP_COOP_VENC` | — | força um encoder (`libx264`, `h264_vaapi`...), cai na ordem se não abrir |
| `PS3RECOMP_COOP_VAAPI_DEVICE` | o padrão do libva | ex. `/dev/dri/renderD128` |
| `PS3RECOMP_COOP_VFEC` | 8 | fragmentos por paridade; 0 desliga |
| `PS3RECOMP_COOP_VPACE` | 1 | 0 manda o quadro inteiro de uma vez |
| `PS3RECOMP_COOP_VGOP_S` | 10 | IDR periódico mínimo, em segundos |
| `PS3RECOMP_COOP_VJITTER_MS` | 1 intervalo de quadro (8..40) | quanto o cliente espera por um quadro incompleto |
| `PS3RECOMP_COOP_VDEC` | GPU, software de reserva | `sw`: só software no cliente |
| `PS3RECOMP_COOP_VSLICES` | 4 | fatias por quadro no `h264_vaapi` (1: uma) |
| `PS3RECOMP_COOP_VTEX=rgba` | YUV | presenter converte para RGBA na CPU (caminho antigo) |
| `PS3RECOMP_COOP_VSYNC=1` | 0 | vsync na janela do cliente (+ até 1 quadro de atraso) |
| `PS3RECOMP_COOP_VLOG=1` | — | deixa o log do FFmpeg no nível normal |

## Medido com a taxa adaptativa (loopback, 12/11/2026, desktop, 9070 XT, preset 6000 kbps)

`run_coop_video_test.sh`, com a chave de sessão (NACK/REPORT selados):

| Fase | VAAPI (reabre) | libx264 (ao vivo) |
|---|---|---|
| limpo, 1% perda | 6000 kbps, 300/300, 37,8 dB | 6000 kbps |
| 5% perda aleatória | desce até 3000 (metade: perda sem fila), 300/300, 37,3 dB | idem |
| gargalo 3 Mb/s, fila 80 ms | ~1900 em 2,5 s, ~2100 no fim (×1,15 de FEC/cabeçalhos fica sob 3000); 240/240 quadros depois de convergir, 3 IDRs | ~2200 → 2500 (host mediu 2507 kbps: segue o alvo) |
| gargalo some | sobe devagar: +50% em 8 s | idem |
| 20% de perda por 1 s | 2 IDRs, taxa à metade, 60/60 | 0 IDRs |
| 50 KEYREQs sem selo de outro socket | 0 IDRs | 0 IDRs |

`coop_abr_test` (sem rede, relógio virtual, 100 ms por REPORT): limpo fica no teto; gargalo de
4 Mb/s sob preset de 10: abaixo do gargalo em 0,2 s, depois 2951..3723 kbps sem intervalos com
perda; 20% por 1 s: 6090, segura 2 s+, volta a 10000 em 15 s com passos ≤ 5%; 1% aleatório: não
corta; REPORTs param: corta a cada 500 ms até o piso; RTT +100 ms: desce.

## Medido antes (teste de loopback, 12/11/2026, desktop, 9070 XT, taxa fixa)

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
- Teste: `work/port/tests/run_coop_video_test.sh` (ou `ctest` no build `liftless` com FFmpeg):
  `coop_abr_test` (controlador puro), `coop_video_test` (loopback com perda, gargalo emulado
  `cv_test_set_link` e rajada), `coop_audio_test`.

## Lacunas

- Só o caminho engine do backend Vulkan captura; D3D12/Metal: `rsx_capture_supported() == 0` e o
  log do host avisa em 8 s.
- `cr_overlay_in_video()` (overlay da sessão dentro do vídeo) não é atendido: a captura é da
  superfície do jogo, antes do pós-processo do present (FXAA/SMAA/FSR) e da UI.
- Um quadro perdido de vez custa um IDR (sem intra-refresh nem referência de longo prazo).
- No split local o P2 vai no formato da metade (faixa larga); para o amigo o modo sem split é o certo.
- O fork tem mudanças não commitadas (`libs/audio/audio_tap.h`, `cellAudio_set_tap`,
  `cellPad_remote_set2`); o `ps3recomp.patch` foi regenerado do working tree
  (`scripts/make_patch.sh --worktree`). Depois do commit no fork, `make_patch.sh --check` deve dar
  "patch is current".
- `coop_video.{c,h}`, `coop_video_test.c` e `run_coop_video_test.sh` estavam fora do git (o
  `.gitignore` de `work/port/` só deixava passar o que listava): agora estão na lista, com os
  arquivos novos do co-op online.
- O ABR só viu loopback e redes simuladas; os limiares (5%/15% de perda, 40/100 ms de fila)
  ainda não foram afinados numa rede de verdade.
