# Desempenho do co-op: split local, host online e cliente (12/11/2026, noite)

Fontes: sessão ao vivo `work/runs/play-20261112-224213.log` (= `/tmp/coop_host_live.log`, host
com o amigo no Ally, preset "Alta" 1080p 25 Mbit/s, `h264_vaapi`), [SPLIT_PERF.md](SPLIT_PERF.md)
para o split local, e medições offline nesta máquina (9800X3D + 9070 XT) **com o jogo rodando ao
mesmo tempo** (os números absolutos têm essa carga por baixo; as comparações foram feitas lado a
lado, na mesma condição). Nada foi medido no Ally: ninguém tocou no `rogally`.

Legenda: **[medido]** = linha de log ou benchmark citado; **[código]** = leitura do fonte.

## 1. Onde o tempo vai

### Host: a segunda view não custa vazão, só divide

| Trecho do log ao vivo | fps total (`[rsx fps]`) | por jogador (`split: frames/5s`) |
|---|---|---|
| sem transmissão (só P1), linhas 2708..2878 | 99,6 .. 125,9 | — |
| transmitindo (P1/P2 alternados), linhas 2899..3588 e 3695..3879 | 100,8 .. 117,6 | 235..294 por 5 s = 47..59 fps cada |

[medido] Com o stream de pé a vazão total fica na mesma faixa de sem stream; `frametime` p50
8,6..9,5 ms, e **nenhuma** linha `[vk hitch]` entre as linhas 2899 e 3588 (antes, 121 hitches nas
linhas 2000..2774, carregamento). O encoder ficou "busy" em 1 quadro na sessão inteira
(`host: stopped (1 frames the encoder was too busy for ...)`).

Ou seja: a renderização da view do P2, a captura, a leitura de volta e o encode **não** aparecem
no tempo de quadro. A queda para metade do fps por jogador é a alternância em si: cada quadro do
jogo (thread principal + SPUs, ver SPLIT_PERF.md: main a ~100%) gera uma view só. Nada no
renderer é feito duas vezes por quadro:

- [código] `rsx_vulkan_backend.c:4947-4974` (`vk_eng_present`): quadro tag 1 em modo HIDDEN não
  passa pela cadeia de present (SMAA/FSR/swapchain): `windowed = !hide && ...` e
  `vk_present_tail(windowed || hide)`. Só o blit de redução + cópia para o anel.
- [código] `vk_cap_record` (`:4847-4916`): um blit (2 se a redução passa de 2:1), cópia para o anel
  de readback **dentro do lote do quadro**, entregue em `vk_set_complete -> vk_rb_deliver`
  (`:1197-1205`, `:7276-7281`) quando o lote completa; nenhuma espera. O anel é `cached = 1`
  (`:1369`).
- [código] split local (`vk_split_compose`, `:3166-3237`): 1 blit da metade + 1 blit da imagem
  inteira por present, GPU; a cadeia de pós roda sobre a metade daquele quadro só.
- Sombras/iluminação/SSAO/jobs de SPU dependem da câmera: cada view precisa dos seus. O que
  sobra para subir o fps por jogador está na política de alternância do `coop.c` (ex.: P2 em
  1 de cada 3 quadros quando o amigo aceita menos fps), não no renderer. Não mexi (dono: outro
  agente).

### Host: o caminho do vídeo, por etapa

[medido] loopback 1080p, 25 Mbit/s, `h264_vaapi`, linha nova `host/10s` (abaixo), build de
teste em `-O2`:

```
host/10s: 584 frames 1920x1080 (4 slices), convert 5.06 + upload 0.60 + encode 3.57 ms (worst 12.8),
send 3.09 ms, capture->encoder 0.6 ms; capture copy 0.50 ms (worst 2.3, renderer thread)
```

- RGBA->NV12 na CPU: 5,0 ms em `-O2`, mas o jogo compila em Release `-O3`
  (`build-vk/CMakeCache.txt: CMAKE_C_FLAGS_RELEASE=-O3`), onde o mesmo laço vetoriza:
  **0,68..0,85 ms** por quadro 1080p [medido, `bench` isolado]. Na thread do encoder, fora do
  caminho do quadro.
- Cópia do quadro capturado (`cv_host_submit_rgba`): **0,45..0,50 ms** a 1080p (8,3 MB) na thread
  do backend, a cada quadro do P2 [medido]. É o único custo do vídeo no caminho do renderer;
  ~0,25 ms por quadro na média.
- NV12 na GPU (compute no backend) tiraria a conversão (0,85 ms, thread do encoder) e cortaria a
  cópia e o readback para 3,1 MB (0,5 -> ~0,2 ms na thread do backend; 456 -> 171 MB/s de
  leitura). Como nada disso aparece no tempo de quadro, **não fiz**: um shader + pipeline novos
  no backend sem poder testar ao vivo, para ganho que o log não enxerga.

### Cliente (o Ally): era aqui que estava o desperdício

[código, antes] `coop_video.c`:
1. o `h264_vaapi` do host mandava **1 slice por quadro**, e o decoder do cliente usa threads por
   slice (`FF_THREAD_SLICE`, 4 threads): com 1 slice, decodifica em **uma** thread;
2. depois do decode, YUV->RGBA escalar na CPU (`yuv420_to_rgba`, que não vetoriza nem em `-O3`);
3. upload de textura RGBA de 8,3 MB por quadro no SDL;
4. o laço do JOIN dormia `SDL_Delay(4)` quando não havia quadro novo (0..4 ms a mais por quadro).
5. decodificação em hardware só com `PS3RECOMP_COOP_VDEC=hw`.

[medido] nesta máquina (o Ally tem CPU mais fraca e limitada por TDP; os ganhos lá devem ser
iguais ou maiores, mas **não foi medido lá**):

| Medida (1080p, 25 Mbit/s) | Antes | Depois |
|---|---|---|
| decode software, `ffmpeg -threads 4 -thread_type slice`, 300 quadros com ruído | 1 slice: 5,9 ms/quadro | 4 slices: 2,4 ms/quadro |
| loopback 1080p, decode software (`dec`) | 1 slice: 6,85 ms | 4 slices: 2,48 ms |
| loopback 1080p, captura->RGBA pronto, p50 | 1 slice + sw: 26,2 ms | 4 slices + sw: 21,7 ms; 4 slices + VAAPI: **17,4 ms** |
| NV12->RGBA na CPU, 1080p (`-O3`) | 5,9..6,4 ms | 0 (a GPU converte no SDL) |
| SDL upload+draw, 1080p (renderer opengl) | RGBA 0,80 ms | NV12 0,51 ms |
| loopback 720p 6 Mbit/s, decode sw | 1 slice: 2,20 ms, p50 9,7 ms | 4 slices: 1,13 ms, p50 8,7 ms |

(O p50 do loopback inclui o encode da build de teste em `-O2`, ~12 ms a 1080p; no jogo é ~5 ms.)

## 2. O que mudou

Tudo em `work/port/coop_video.c`, mais `coop_remote.h` (1 declaração) e `coop_join.cpp` (1 linha).
O fork do toolkit não foi alterado (`make_patch.sh --check`: "patch is current").

1. **4 slices no `h264_vaapi`** (`PS3RECOMP_COOP_VSLICES`, padrão 4; 1 desliga). Se o driver
   recusar, abre com 1 e lembra (log `did not open with 4 slices: one slice`). Testado: VCN da
   9070 XT aceita (`trace_headers`: 120 slice headers em 30 quadros). Bônus: um datagrama
   perdido estraga 1/4 do quadro em vez de tudo até o FEC/NACK.
2. **Bug achado no caminho: `AV_CODEC_FLAG2_FAST` removido do decoder.** Com threads por slice
   ele pula o deblocking entre slices e a referência deriva da do encoder: com 4 slices o PSNR
   caiu de 37,8 para 32,4 dB e o teste falhou [medido]; `ffmpeg -threads 4 -thread_type slice
   -flags2 fast` muda o MD5 do decode, sem `fast` é idêntico ao de 1 thread [medido]. Com 1 slice
   (antes) não fazia diferença, por isso nunca apareceu.
3. **Decode em hardware por padrão no cliente, com fallback**: tenta VAAPI (Linux) / D3D11VA
   (Windows) / VideoToolbox (macOS). Cai em software se (a) o dispositivo não abre, (b) o FFmpeg não
   consegue montar o hwaccel para o stream (`get_format` é chamado de novo sem ele; log `the GPU
   decoder did not take the stream`), ou (c) 3 falhas seguidas no envio de pacotes / download do
   quadro (log `... failed 3 times (...): software decoder`, pede IDR). `PS3RECOMP_COOP_VDEC=sw`
   força software.
4. **Sem conversão de cor na CPU no cliente**: o buffer triplo guarda os planos 4:2:0 como saem do
   decoder (NV12 do hw, I420 do sw); o presenter usa textura `SDL_PIXELFORMAT_NV12`/`IYUV` com
   `SDL_SetYUVConversionMode(BT601)` (ou JPEG se o stream for full range). Necessário: o modo
   automático do SDL usa BT.709 acima de 576 linhas — vermelho BT.601 sai `255 24 0` em vez de
   `254 0 0` [medido, renderers software/opengl/opengles2/vulkan]. Se o renderer não aceitar
   textura YUV, volta ao RGBA na CPU (log). `PS3RECOMP_COOP_VTEX=rgba` força o caminho antigo.
   `cv_client_take_rgba` continua igual para quem chama (converte na thread de quem pede).
   Qualidade [medido, presenter headless SDL offscreen, imagem suave]: 50,4 dB (YUV) x 48,0 dB
   (RGBA antigo). Numa imagem de teste com xadrez de croma de borda dura o YUV dá 31,8 x 49,7: é
   o upsampling bilinear do croma pela GPU nas bordas (o antigo replicava, e o xadrez estava
   alinhado em 2 px); em jogo isso é o comportamento normal de player de vídeo.
5. **Present sem sono fixo**: `cv_present_wait(ms)` (cond var acordada pelo decoder) substitui o
   `SDL_Delay(4)` do laço do JOIN; o quadro sobe assim que sai do decoder [medido no harness:
   `decoded->taken 0.01 ms`].
6. **Logs de medição** (a cada 10 s, para o teste ao vivo):
   - host: `[coop video] host/10s: N frames WxH (S slices), convert + upload + encode ms
     (worst), send ms, capture->encoder ms; capture copy ms (worst, renderer thread)`
   - cliente: `[coop video] client/10s: N decoded by <decoder> in X ms (worst), M shown (K
     replaced before), decoded->taken ms (worst), texture YUV|RGBA ms (worst)`

Testes: `coop_abr_test` ok; `coop_video_test` ok em 4 combinações (libx264+sw, VAAPI+hw,
VAAPI+sw com 4 slices, VAAPI+sw com 1 slice); harness do presenter headless (SDL offscreen) ok;
build `build-vk` (MyGameRecomp + infamous_join) sem warnings novos às 23:06. Os dois últimos
retoques (`PS3RECOMP_COOP_VTEX` e um comentário) só passaram pelo `-fsyntax-only -Werror` nas três
variantes e pelo harness: o `build-vk` não foi refeito porque havia um `MyGameRecomp` aberto.

## 3. Achado de rede (não é desempenho de CPU/GPU, não mexi)

[medido] no log ao vivo a taxa oscila 21750 <-> 25000 kbps a cada ~10 s (`rate 21750 kbps (down
loss 0% queue 41..97 ms)` seguido de `up (clean path)` x3) e o VAAPI reabre o encoder a cada passo
≥ 15% (`h264_vaapi opened again: 25000 -> 20001`, `20001 -> 23821`, `23821 -> 19104`). Cada
reabertura é um IDR (quadro grande), que por sua vez enche a fila: é provável que o ciclo se
alimente. O teto de 25 Mbit/s parece acima do que o Wi-Fi do Ally sustenta sem fila. Próximo passo
possível: com VAAPI, só subir de volta depois de um tempo maior, ou um teto ~20 Mbit/s no preset
"Alta" — decisão de quem cuida do ABR.

## 4. O que falta testar ao vivo

1. Host + Ally com esta build: no log do Ally, `client: decoder h264 (vaapi)` (ou o motivo do
   fallback) e as linhas `client/10s` — esperado `decoded by ... in` bem abaixo do que era
   (software 1 slice 1080p: ~6..10 ms estimado no Ally, não medido), `texture YUV`.
2. Cores na janela do amigo iguais às do host (o modo BT.601 do SDL). Se não: `PS3RECOMP_COOP_VTEX=rgba`.
3. No log do host, `host/10s` com `(4 slices)`, `convert` < 1 ms (build `-O3`) e `capture copy`
   ~0,5 ms; `[rsx fps]` igual ao de hoje (não deve mudar).
4. A latência que o painel mostra (captura -> decodificado + volta) deve cair alguns ms.
5. O mesmo com `PS3RECOMP_COOP_VDEC=sw` no Ally, para comparar hw x sw lá.
