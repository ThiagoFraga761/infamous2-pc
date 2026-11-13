# Upscalers temporais (mod `upscale`)

Mod opcional que dá ao port o que um upscaler temporal moderno precisa e que o
PS3 nunca produziu — vetores de movimento por pixel, profundidade e jitter
sub-pixel na projeção — e entrega isso ao **AMD FSR 2.2** (incluído, MIT), ao
**NVIDIA DLSS** e ao **Intel XeSS** (só com o SDK do próprio jogador, nunca no
repositório). Fica fora do port base (docs/MODS.md): sem o mod, ou com ele
desligado, o renderer desenha exatamente o que desenhava.

Estado em 13/11/2026 — o que está **medido** e o que é **código** vai marcado.

| Peça | Estado |
|---|---|
| Vetores de movimento + jitter (shader real, câmera sintética) | **medido** offline na RX 9070 XT: erro máx. 0,019 px, médio 0,002 px (`mods/upscale/tests/run_mv_test.sh`) |
| Vetores no jogo: direção | **medido**: no giro de câmera (stick todo à direita) o campo é coerente em toda a tela (`mv1`, horizontal, ~23 px/quadro) e o erro de reprojeção pelos vetores é 30% menor que pelos vetores invertidos (0,042 × 0,060 de luma) |
| Vetores no jogo: pareamento quadro↔câmera | **medido, resolvido**: com a câmera tirada das matrizes dos próprios draws (abaixo), num giro rápido (~24 px/quadro, 100% dos pixels em movimento) o erro de luma pelos vetores fica em 0,034–0,046 contra 0,044–0,054 sem vetor (16–23% menor em todas as 16 janelas de 120 quadros) e 0,068–0,078 com os vetores invertidos. Com a câmera do `CView` empatava (0,042 × 0,040) |
| HUD fora do histórico | **medido**: o primeiro draw do HUD (o medidor de energia) escreve a profundidade da cena sem testar; com a regra corrigida o snapshot é tirado e o log diz `HUD laid over` |
| FSR 2.2 no jogo | **medido**: roda (2294×961 → 2560×1600, Qualidade), sem erro de Vulkan; parado, a imagem fica no nível da nativa (`docs/screenshots/upscalers/`); em movimento depende do pareamento acima |
| FSR 2.2 (SDK + passes geradas + shims) | **medido** offline na GPU: 34,36 dB contra 26,13 dB do bilinear (640×360 → 1280×720, 48 quadros com jitter); com o sinal do jitter invertido, 25,43 dB — a convenção do mod é a certa (`tests/run_fsr2_test.sh`) |
| DLSS | compila com os headers do NGX (`-DUPS_HAVE_DLSS`); não roda nesta máquina (AMD): a sonda diz “not an NVIDIA GPU” |
| XeSS | compila com os headers do XeSS SDK (`-DUPS_HAVE_XESS`); a Intel só distribui `libxess.dll` (Windows): no Linux a sonda diz que a biblioteca não existe |
| FSR 3.1 / FSR 4 | não implementado (ver “Próximos passos”) |

## Ligar

`user/settings.ini`:

```ini
[mods]
upscale = 1

[mod.upscale]
method = fsr2          ; fsr2, dlss, xess
quality = quality      ; native (1x), quality (1.5x), balanced (1.7x), performance (2x), ultra_performance (3x)
sharpness = 50         ; 0..100 (RCAS do FSR 2 / sharpness do DLSS)
mv_debug = 0           ; 0 off, 1 vetores, 2 erro de reprojeção, 3 profundidade, 4 máscara do HUD
jitter = 1             ; 0 tira o jitter (A/B)
```

Ou na aba **Mods** do launcher / menu (F1), bloco “Upscaler temporal (mod)”.
Vale na próxima vez que o jogo abre. O build precisa de
`-DINFAMOUS_MOD_UPSCALE=ON` (desligado por padrão; Vulkan apenas — no macOS/Metal
o mod não entra).

A qualidade escolhe a **resolução de render**: altura da janela ÷ fator, via
`PS3RECOMP_RES_SCALE_Y` (eixo fracionário do `rsx_res_axis.h`, múltiplo de
1/1280). Exemplo: monitor 1440p, Qualidade → o jogo desenha 960 linhas e o FSR 2
reconstrói 1440. O ultrawide (`RT_ASPECT`) continua valendo: X segue Y × aspecto.
Se `PS3RECOMP_RES_SCALE_X/_Y` já estiverem no ambiente, o preset não mexe.

### Variáveis (o que o settings exporta; o ambiente ganha)

| Variável | Efeito |
|---|---|
| `PS3RECOMP_MOD_UPSCALE=1` | instala os hooks do renderer (sem isso, nada do mod roda) |
| `PS3RECOMP_TU=fsr2\|dlss\|xess\|none` | upscaler; `none` só faz sentido com o debug |
| `PS3RECOMP_TU_QUALITY=<preset>\|<fator>\|custom` | fator saída/render (`custom`: não mexe na escala) |
| `PS3RECOMP_TU_OUTPUT_H=<linhas>` | altura da janela para o preset (o settings preenche) |
| `PS3RECOMP_TU_SHARPNESS=0..1` | nitidez |
| `PS3RECOMP_VK_MV_DEBUG=0..4` | visão de depuração (abaixo) |
| `PS3RECOMP_TU_JITTER=0` | sem jitter |
| `PS3RECOMP_TU_JITTER_SIGN=-1` | inverte o y do jitter entregue ao upscaler (diagnóstico) |
| `PS3RECOMP_TU_CAM_LAG=0..2` | usa a câmera de n flips antes (diagnóstico da sincronia) |
| `PS3RECOMP_TU_LOG=1` | uma linha a cada 600 quadros: profundidade da cena, draws com jitter, câmera |
| `PS3RECOMP_TU_FSR2_CHECK=1` | `FFX_FSR2_ENABLE_DEBUG_CHECKING` |
| `PS3RECOMP_TU_XESS_LIB=<arquivo>` | caminho da `libxess` |

## Como funciona

### 1. A câmera de cada quadro

O jogo não tem vetores de movimento; eles saem de **reprojeção**: cada pixel,
com a sua profundidade, vira um ponto do mundo pela câmera deste quadro e volta
para a tela pela câmera do quadro anterior. Só o movimento da câmera entra
(objetos que se mexem sozinhos ficam com o vetor da câmera — ver Limitações).

A câmera é o `CView` padrão (`[0xA32EB8]`, vtable `0x8F0FD0`,
docs/coop/SPLIT_SCREEN.md): `+0x70/+0x80/+0x90` são os eixos da vista no mundo e
`+0xA0` o olho — o mesmo referencial que `func_004415E0` usa para projetar
(`work/port/ppu_native.cpp`) — e `+0xF0` a projeção 4×4 que o `SetFov` monta a
partir de `+0x2A8/+0x2AC`. O layout da projeção (vetor-linha ou vetor-coluna,
qual eixo é a profundidade) é **detectado** pela posição do termo `w = ±prof.`
(`upscale_math.h ups_proj_column`), e o log diz o que achou na primeira vez
(`[upscale] camera: ...`).

**Eixos (medido).** O referencial do `CView` guarda os eixos como
(frente, esquerda, cima) com o mundo em z para cima (em cm): no jogo, com a
câmera orbitando o Cole, a linha 0 aponta do olho para o centro da órbita e a
linha 2 é (0, 0, 1). A projeção em `+0xF0` (vetor-linha, `w = z`, z de D3D com
near 20) recebe (direita, cima, frente); então a vista é montada como
x = −linha 1, y = linha 2, z = linha 0 (`PS3RECOMP_TU_VIEW_AXES=-1,2,0`, o
padrão). O log da primeira câmera confere `P x = 1/tan_x` e `P y = 1/tan_y`.

**Sincronia.** A câmera é lida na thread do jogo quando ele pede o flip
(`_cellGcmSetFlipCommand`), num anel de 8. O índice do anel vai junto com o flip
pelo FIFO: os bits 3, 6 e 7 do marcador `0xFEAD01xx` (`cellGcmSys.c`), que são
zero sem o mod. Quando o drain chega naquele flip, sabe exatamente com que
câmera o quadro foi desenhado, por mais atrasado que esteja. `PS3RECOMP_TU_CAM_LAG`
existe para conferir ao vivo se o jogo atualiza a câmera antes ou depois do
flip (o log do modo 2 compara). **Medido:** a câmera do `CView` muda em
quadros irregulares (o log `camera moved` mostra `11.1..11.1...` a ~100 fps) —
o jogo move a câmera no seu tick, e vários flips mostram a mesma; nem `CAM_LAG=1`
(flip anterior), nem `PS3RECOMP_TU_CAM_TICKS=1` (câmera distinta anterior), nem
ler no `CView::SetFov` (`PS3RECOMP_TU_CAM_AT=setfov`: não roda todo quadro para a
vista padrão, o retrato fica velho) fizeram o erro pelo vetor cair abaixo do
“sem vetor”. O próximo passo é tirar a câmera do próprio quadro: a WVP que os
vertex programs da cena recebem nas constantes (o engine já as tem no draw), o
que sincroniza por construção.

### 2. Jitter

Cada draw que testa ou escreve a profundidade **da cena** (o zeta com mais draws
3D no quadro anterior, no tamanho da tela) recebe um deslocamento sub-pixel na
translação NDC que todo vertex program traduzido aplica no fim
(`rsx_draw_engine.c`, `xf[4..5]`; `host clip = guest clip × xf[0..2] + w × xf[4..6]`).
Isso é exatamente um jitter de projeção, sem tocar em shader nenhum. Sequência
Halton(2,3) com o número de fases do FSR 2 para o fator (`8 × fator²`).
HUD, passes de pós-processo e o composite não usam aquele zeta naquele tamanho,
então ficam sem jitter. O jitter só existe enquanto o upscaler está de fato
rodando: um quadro que cai no caminho normal (menu, vídeo, split screen) zera o
jitter do seguinte.

### 1b. A câmera dos próprios draws (padrão)

A leitura do `CView` no flip não fica em sincronia: a câmera muda no tick do
jogo e o quadro mostrado nem sempre é o da câmera lida. Por isso a
reprojeção agora sai **dos draws do quadro**: para cada draw da cena que
escreve profundidade (até 64 por quadro), o vertex program dele roda na CPU
(`rsx_vp_eval.h`, via `rsx_ups_draw.eval_pos`) para quatro posições
unitárias — o resultado é a matriz objeto→clip (WVP) que a GPU usou neste
quadro. Um quinto ponto confere que o programa é linear na posição (fora
skinning). Para um objeto parado, `WVP_anterior × WVP_atual⁻¹` é exatamente o
movimento da câmera, mesmo com renderização relativa à câmera (a translação
do objeto se cancela). Os draws que existem nos dois quadros (chave: programa,
vertex array 0, index array, contagem) dão um candidato cada; os que se mexem
sozinhos (Cole, carros) discordam, e o candidato mais próximo de todos os
outros (medoide, em 5 pontos de teste) é a câmera. Não depende de memória do
jogo nem de tempo: é o dado do próprio quadro. Do `CView` só sai a projeção,
para converter a profundidade (`PS3RECOMP_TU_CAM_SRC=cview` volta ao método
antigo).

### 3. Vetores e profundidade (`shaders/upscale_mv.comp`)

No present chain, antes do blit para a janela: a profundidade da cena e o quadro
são copiados para imagens do mod (as do backend ficam intactas, em `GENERAL`).
Por pixel: desfaz o viewport (com o jitter deste quadro) → NDC do jogo →
`reproj = VP_anterior × VP_atual⁻¹` (montado em double na CPU) → posição no quadro
anterior pelo viewport sem jitter. O vetor é anterior − atual, em UV, sem jitter
(o que o FSR 2 espera sem `JITTER_CANCELLATION`). A profundidade é reescrita no
formato D3D `f(z−n)/(z(f−n))` com o near/far da própria projeção, então o FSR 2
recebe profundidade “padrão” não invertida, qualquer que seja a convenção do jogo.

### 4. O HUD

O upscaler roda no quadro final, que já tem o HUD. Para o HUD não entrar no
histórico (rastro e tremido nos números), o mod pede uma cópia do display buffer
**antes do primeiro draw de HUD** — o primeiro draw plano no display buffer,
depois da cena, que não lê nenhum render target (o composite e o pós lêem). O
upscaler recebe essa cópia (a cena sem HUD); `upscale_hud.comp` compara
“antes” e “depois” e, onde mudou, põe o quadro apresentado (bilinear) por cima
do resultado. `mv_debug = 4` mostra a máscara.

### 5. O upscaler (`upscale_backend.h`)

Interface única: cor (render, LDR, com jitter), profundidade R32F, vetores RG16F,
saída do tamanho do retângulo da janela; tudo gravado no command buffer da
janela; entradas terminam em `SHADER_READ_ONLY_OPTIMAL`, saída em `GENERAL`.

- **FSR 2.2.1** (`upscale_fsr2.cpp`): a API e o backend Vulkan da AMD
  (`third_party/fsr2`, MIT, sem edição), compilados com
  `upscale_fsr2_compat.h` forçado (o que o código assume do MSVC). Os SPIR-V das
  passes vêm de `shaders/gen_spv.sh` (glslang, Vulkan 1.0, sem wave ops), no
  lugar dos headers que o `FidelityFX_SC.exe` geraria; o backend da AMD vê um
  device de subgroup 32 sem FP16, então só pede a variante gerada. O device do
  port ganha `shaderStorageImageExtendedFormats` e
  `shaderStorageImageWriteWithoutFormat` quando o mod está ligado.
- **DLSS** (`upscale_dlss.cpp`): NGX Vulkan. Build com
  `-DINFAMOUS_UPSCALE_DLSS_SDK=<SDK com include/ e lib/>` (ou
  `INFAMOUS_UPSCALE_DLSS_LIB=<libnvsdk_ngx.a>`); em runtime, só em GPU NVIDIA
  (vendor `0x10DE`), `NVSDK_NGX_VULKAN_Init` e `SuperSampling.Available`. As
  extensões que o NGX pede entram no instance/device só quando ele está
  escolhido e existem. **Nada da NVIDIA vai para o repositório** (nem headers,
  nem modelos — o fork público do OpenNR-OptiScaler também não).
- **XeSS** (`upscale_xess.c`): API Vulkan do XeSS, biblioteca carregada em
  runtime (`libxess.dll` / `libxess.so` / `PS3RECOMP_TU_XESS_LIB`). Build com
  `-DINFAMOUS_UPSCALE_XESS_SDK=<SDK com inc/xess>`. A cadeia de features do
  XeSS (`xessVKGetRequiredDeviceFeatures`) precisaria do device criado via
  `VkPhysicalDeviceFeatures2`, que o port não usa: fica para depois.

Se o método escolhido não pode rodar, o mod cai para FSR 2 e diz por quê. Se
nada pode, o present chain normal (FSR 1/SMAA) segue.

## Visões de depuração (`PS3RECOMP_VK_MV_DEBUG`)

| Modo | Mostra |
|---|---|
| 1 | vetores: matiz = direção, brilho = tamanho (cheio em 16 px), sobre o quadro em cinza |
| 2 | erro de reprojeção (vermelho), e no log a cada 120 quadros: erro de luma pelo vetor vs. sem vetor, vetor médio em px, % de pixels em movimento |
| 3 | profundidade entregue ao upscaler |
| 4 | o resultado do upscaler com a máscara do HUD por cima |

Screenshot do que vai para a janela: `PS3RECOMP_VK_POST_SHOT=<dir>`
(`PS3RECOMP_VK_POST_SHOT_EVERY=N`), PPM.

## Testes

- `sh work/port/mods/upscale/tests/run_mv_test.sh`: o `upscale_mv.comp` real na
  GPU, alimentado pela matemática real (`upscale_math.h`), contra vetores
  calculados analiticamente para um par de câmeras sintético (giro + translação),
  com jitter, nos quatro casos (projeção vetor-linha/coluna × viewport com y para
  cima/baixo). **Medido** (RX 9070 XT, RADV): vetores até 25,3 px, erro máx.
  0,0194 px, médio 0,0021 px (quantização do RG16F); profundidade com erro máx.
  1,7e−7.
- `sh work/port/mods/upscale/tests/run_fsr2_test.sh`: o caminho FSR 2 inteiro
  (`upscale_fsr2.cpp` + SDK vendorizado + SPIR-V gerado) na GPU, sem o jogo: uma
  imagem parada com detalhe abaixo do pixel de render, desenhada a 640×360 com o
  jitter Halton do mod, reconstruída a 1280×720. **Medido**: 34,36 dB PSNR contra
  a referência (bilinear de um quadro: 26,13 dB); com o y do jitter invertido,
  25,43 dB. Recorte da saída: `work/runs/upscale_offline/fsr2_crop.png`.
- O liftless do CI compila o mod (`-DINFAMOUS_MOD_UPSCALE=ON`, Linux e Windows).

## Medições ao vivo (13/11/2026, RX 9070 XT, Fedora, monitor 2560×1600)

`work/tests/upscale_ab.sh`, save copiado, parado ~120 s e depois girando a
câmera; fps médio estável (`[rsx fps]`, CPU-bound, ±5 fps entre corridas):

| Variante | Render → saída | fps |
|---|---|---|
| base (SMAA, alvo ultrawide 3440×1440 reduzido) | 3440×1440 → 2560×1600 | 100,5 |
| FSR 1 + SMAA (Qualidade) | 2294×961 → 2560×1600 | 108,3 |
| FSR 2 Qualidade | 2294×961 → 2560×1600 | 109,9 |
| FSR 2 Desempenho | 1720×720 → 2560×1600 | 132,8 |
| FSR 2 Nativo (AA) | 2560×1440 → 2560×1600 | 122,4 |
| debug 2 (vetores, sem upscaler) | 1707×961 → 2560×1600 | 98,9 |

Recorte lado a lado no mesmo quadro (7200, parado): `docs/screenshots/upscalers/`
— base × FSR 1 × FSR 2 Qualidade, e FSR 2 Nativo × Qualidade × Desempenho. O
FSR 1 serrilha e realça demais; o FSR 2 em Qualidade fica perto do nativo.

`PS3RECOMP_VK_GPUPROF=1` agora também mede as passes do mod
(`[vk-gpuprof] upscaler mod (...)`): **medido** 0,202 ms/quadro para cópias +
vetores + FSR 2 + HUD, de 1147×480 para 1280×720 (janela; máquina dividida com
outros testes, média de 300 quadros).

Em movimento (giro rápido, FSR 2 Qualidade, quadro do meio do giro):
`docs/screenshots/upscalers/motion_fsr2q_wvp_vs_cview.jpg` — à esquerda a
câmera dos draws (sem rastro: o contorno do Cole e da caçamba ficam limpos), à
direita a câmera antiga do `CView` (Cole duplicado, caçamba borrada).

## Limitações conhecidas

- **HUD e profundidade**: o HUD escreve na profundidade da cena; nos pixels
  dele o vetor é lixo, mas ali a saída é o quadro apresentado (máscara).

- **Objetos que se movem** (personagens, carros, partículas) ganham só o vetor
  da câmera: o FSR 2 recupera parte pela checagem de profundidade/cor, mas pode
  haver rastro curto. Vetores por objeto pediriam a WVP do quadro anterior de
  cada draw (`rsx_vp_eval.h` já avalia vertex programs na CPU) — próximo passo.
- O quadro que chega ao upscaler já passou pelo pós do jogo (bloom, DoF): o
  upscaler trabalha sobre ele, não sobre o HDR.
- Split screen (co-op): sem upscaler temporal (as duas vistas se alternam).
- A detecção do HUD é heurística; uma tela que desenha UI num render target e
  depois compõe aparece como cena.

## Próximos passos

1. Corrida ao vivo com o jogo fechado e uma cópia do save:
   `work/runs/upscale_ab.sh` (vetores no modo 2, A/B FSR 1+SMAA × FSR 2 em
   Qualidade/Desempenho, fps de `PS3RECOMP_FTLOG`, screenshots do present
   chain). Conferir no log: layout da projeção detectado, `CAM_LAG` 0 × 1 pelo
   erro do modo 2, sinal do jitter (imagem parada tremendo = sinal errado).
2. FSR 3.1 (SDK 1.1, mesma estrutura de backend) e FSR 4 — no Linux o FSR 4 não
   tem caminho oficial (o da AMD é o `amdxcffx64.dll` do driver Windows).
3. Vetores por objeto; máscara reativa para partículas/transparências.
4. XeSS com a cadeia de features; DLSS testado numa RTX.

## Arquivos

| Onde | O quê |
|---|---|
| `libs/video/rsx_upscale_hooks.h/.c` (fork) | a tabela de hooks; pontos em `cellGcmSys.c`, `rsx_draw_engine.c`, `rsx_vulkan_backend.c` |
| `work/port/mods/upscale/upscale_mod.c` | câmera, jitter, cena do quadro, anel drain → Vulkan, preset |
| `.../upscale_math.h` | matemática da câmera (compartilhada com o teste) |
| `.../upscale_vk.c` | lado Vulkan: cópias, passes, debug, HUD, chamada do upscaler |
| `.../upscale_fsr2.cpp`, `upscale_dlss.cpp`, `upscale_xess.c` | os três upscalers |
| `.../upscale_ui.cpp` | settings (`[mod.upscale]`) e o bloco da aba Mods |
| `.../shaders/` | `upscale_mv/debug/hud.comp`, `gen_spv.sh`, SPIR-V gerado |
| `.../third_party/fsr2/` | FidelityFX FSR 2.2.1 (MIT), versão em `VERSION` |
| `.../tests/` | `mv_test.c`, `run_mv_test.sh` |
