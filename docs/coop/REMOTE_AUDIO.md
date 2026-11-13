# Co-op online: o som do jogo para o amigo

O host manda o som do jogo junto com a imagem do P2; o amigo ouve com o mesmo atraso da imagem
(diferença < 60 ms). `work/port/coop_audio.{c,h}`, a derivação da mistura no fork
(`libs/audio/audio_tap.h`, `cellAudio_set_tap` em `libs/audio/cellAudio.c`) e o teste
`work/port/tests/coop_audio_test.c`. A sessão liga e desliga junto com o vídeo
([REMOTE_SESSION.md](REMOTE_SESSION.md), [REMOTE_VIDEO.md](REMOTE_VIDEO.md)).

## Caminho

```
cellAudio (mixer)      bloco final, estéreo float 48 kHz, 256 quadros (~187/s), ANTES do
                       PS3_AUDIO_MUTE: o host pode estar mudo e o amigo ouve
audio_tap -> ring      200 ms; o tap copia e volta (nunca espera o encoder)
encoder (thread)       Opus 96 kb/s, quadros de 10 ms, CELT de baixo atraso
                       (RESTRICTED_LOWDELAY), VBR restrito
datagrama AUDIO (7)    o quadro + o quadro anterior de novo (um datagrama perdido é coberto pelo
                       seguinte), ~230 kb/s com cabeçalhos; pelo socket do VÍDEO
                       (cv_host_send_aux): nenhuma porta nova na ACL, o mesmo NAT, o mesmo selo
cliente (rx do vídeo)  reordena (espera 2x o jitter, 2..30 ms, por um buraco), cópia redundante,
                       senão concealment do Opus (até 3 quadros) -> PCM ring (1 s)
SDL (callback)         buffer de 256 quadros; o jitter buffer acerta a profundidade tocando até
                       2% mais rápido/devagar (interpolação linear, sem cliques); excesso grande
                       (> 80 ms) é jogado fora de uma vez; vazio: até 20 ms de concealment, depois
                       re-buffer
```

Formato (little-endian, dentro do formato do vídeo):
`+0 'CV' +2 7 +3 flags (1 = tem cópia) +4 seq +8 hora da captura do 1º sample (us do host)
+12 samples por canal +14 bytes do principal +16 bytes da cópia +18 0 +20 Opus principal, cópia`.

## Sincronia com a imagem

Os dois lados medem o mesmo relógio do host: a imagem dá `vt` = (agora - captura) quando o
quadro é pego para a tela (`cv_client_video_transit`, média móvel); o som dá o trânsito de cada
datagrama. O som de um instante t sai no alto-falante em t + trânsito + profundidade + device; a
imagem de t aparece em t + vt. A profundidade alvo é o maior entre o que o jitter pede
(3 x jitter + 10 ms, 20..150 ms) e o que alinha com a imagem (vt - trânsito - device, até
300 ms). A diferença (`drift_ms`, positivo = som atrasado) aparece no painel do amigo.

## Controles

No painel do amigo: **Som do jogo** (liga/desliga) e **Volume** (0..100%), gravados em
`[coop] mute` / `volume`. O host vê "Som do jogo: enviando, N kb/s".

## Variáveis

| Variável | Padrão | Efeito |
|---|---|---|
| `PS3RECOMP_COOP_ABPS` | 96000 | taxa do Opus (16000..256000) |

## Build

`pkg-config opus` (Fedora: `opus-devel`; Debian/Ubuntu: `libopus-dev`; MSYS2:
`mingw-w64-ucrt-x86_64-opus`; Homebrew: `opus`). Sem ele tudo compila, o log diz
`built without libopus` e a imagem segue muda. O `audio_tap.h` vem do fork (o patch): sem ele o
host compila sem som (`__has_include`).

## Medido (`coop_audio_test`, 12/11/2026)

Relógio virtual, 10 s por cenário, tom de 440 Hz a 0,5 (RMS esperado 0,354), device de 10 ms:

| Cenário | Pior diferença com a imagem | Buffer | Perdidos (cópia / concealment) | Underruns | RMS |
|---|---|---|---|---|---|
| limpo (5 ms) | 25 ms | 13..24 ms | 0 | 0 | 0,353 |
| jitter 0..30 ms (reordena) | 55 ms | 21..58 ms | 222 (220 / 2) | 0 | 0,353 |
| 5% de perda aleatória | 26 ms | 3..25 ms | 52 (46 / 6) | 0 | 0,353 |
| 20% por 1 s (a rajada do Ally) | 26 ms | 8..25 ms | 22 (13 / 9) | 0 | 0,353 |
| device 0,3% rápido / lento | 29 / 33 ms | 10..29 ms | 0 | 0 | 0,353 |
| imagem 150 ms atrasada | 7 ms | 119..130 ms | 0 | 0 | 0,353 |
| queda de 300 ms | 57 ms (fora da queda) | 0..50 ms | 30 | 1 | 0,352 |

Tempo real em 127.0.0.1 pelo socket do vídeo: 250/250 pacotes, 232 kb/s, buffer 18 ms, 0
underruns, RMS 0,353.

## Lacunas

- Não rodou numa partida: a derivação no `cellAudio` e o SDL do amigo só foram compilados.
- Um canal estéreo: o 5.1/7.1 do jogo já chega misturado em estéreo no `cellAudio`.
- Sem seleção de dispositivo de saída no amigo (o padrão do SDL).
