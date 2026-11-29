# FSR 4.1 tremendo (mod `upscale`) — achados e decisões

29/11/2026, Linux, RX 9070 XT, RADV. Pedido: "a imagem treme muito com o FSR 4.1".

## O que foi medido

### 1. O FSR 4 é muito mais sensível a jitter errado que o FSR 2/3 (offline, decisivo)

`work/port/mods/upscale/tests/run_fsr2_test.sh fsr4` (novo: o teste offline agora roda o FSR 4.1.2 das DLLs
da AMD pela ponte, e mede o *shimmer* = média |quadro − quadro anterior| da saída de uma imagem parada nos
últimos 16 quadros, 0..255). 640x360 → 1280x720, 48 quadros, `FSR_TEST_SIGNS=4`:

| jitter entregue | FSR 2.2 dB / shimmer | FSR 3.1 dB / shimmer | FSR 4.1.2 dB / shimmer |
|---|---|---|---|
| como o mod entrega | 34,36 / 0,38 | 27,98 / 0,24 | 30,87 / 0,43 |
| y invertido | 25,43 / 0,43 | 23,00 / 0,41 | 24,16 / **7,21** |
| x invertido | 21,50 / 0,50 | 20,29 / 0,73 | 13,93 / **27,51** |
| x e y invertidos | 19,83 / 0,55 | 18,29 / 1,18 | 14,13 / **23,97** |

(150 quadros: FSR 4 0,44 certo, 8,6 / 31,5 / 31,5 errado.) Conclusões: a convenção de sinal do mod está
certa também para o FSR 4; e qualquer conteúdo que chega ao upscaler com um jitter diferente do informado
(sem jitter, ou com outro) o FSR 2/3 só amolece, mas o FSR 4 faz **tremer** — 17 a 70 vezes mais que eles.
Isso explica "treme no FSR 4 e não nos outros" sem bug próprio do caminho FSR 4.

### 2. Recenseamento dos draws no jogo (log `[upscale] jitter per frame`)

Mundo aberto (save de teste), por quadro: ~2300 draws na profundidade da cena, ~1860 com jitter;
deixados de fora ~340 draws com 4+ render targets e ~148 draws que testam profundidade sem escrever **e
leem um render target** (passes de tela); 0 draws "só teste" que não leem alvo. Com
`PS3RECOMP_TU_DEBUG_SHIFT=mrt` (desloca esses draws 20 px) a geometria não se mexe — mudam a iluminação e
alguns emissivos (a cruz verde da farmácia): são passes de luz que leem os alvos com jitter no próprio
pixel, então já saem com jitter. Ficam de fora, como no conserto do #3 (rostos com manchas pretas).

**O que estava errado:** os ~105 draws por quadro **no display buffer** depois da cena (o 3D
transparente que o jogo desenha direto lá, o HUD, o minimapa) nunca recebiam jitter, mas a imagem inteira
é entregue ao upscaler dizendo que tem jitter. É exatamente o caso do item 1: no FSR 4 esses pixels tremem.

### 3. No jogo, parado e girando (`work/tests/upscale_shake.sh`)

3440x1440 (DP-2), Equilibrado (2024x848), centro da tela sem HUD, diferença média em bordas entre quadros
(`edge`, 0..255) com a câmera parada: FSR 4 3,7–4,6; FSR 4 sem jitter 2,8–3,7; FSR 3 3,7–4,1; FSR 2 3,1–3,6.
A variação entre corridas (o jogo não é determinístico: pedestres, pose do Cole) é do tamanho das
diferenças, então **não reproduzi aqui um tremor forte do FSR 4 parado**; o deslocamento global entre
quadros (correlação de fase) fica < 0,03 px em todos — não há erro de pareamento jitter↔quadro (nenhum
registro descartado no anel, `frame records dropped unread 0`). Girando (~20 px/quadro), recortes
quadro a quadro: sem dobra nem tremida visível no FSR 4 nem no FSR 3; o FSR 4 fica mais nítido.

## Decisões

- **Jitter também nos draws do display buffer que não leem render target** (HUD, 3D transparente,
  minimapa), uma vez desenhada a cena (`PS3RECOMP_TU_HUD_JITTER=0` volta ao antigo para A/B). O composite,
  que lê a cena, continua sem.
- **Regra de jitter da cena explícita** (`PS3RECOMP_TU_JITTER_RULE`): 2 (padrão) = fora só MRT4 e
  passes só-teste que leem alvo; 1 = regra do #3 (fora todo draw só-teste); 0 = tudo. Hoje 2 e 1 dão o
  mesmo no mundo (não há só-teste que não leia alvo), mas transparências que aparecerem passam a ter jitter.
  Precisa do `samples_target` calculado também para draws sem escrita de profundidade (toolkit,
  `rsx_draw_engine.c`); sem esse hunk a regra 2 vira a 0 para eles.
- **Número de fases do jitter pela escala real** (maior eixo saída/render), não pelo preset: com a imagem
  esticada na janela (ultrawide num monitor 16:10, `stretch = 1`) as linhas crescem mais que o fator do preset.
- Diagnóstico: `frame records dropped unread` no log; `PS3RECOMP_TU_DEBUG_SHIFT=mrt|pass`.
- Ferramentas: `work/tests/upscale_shake.sh/.py` (métricas de estabilidade), `PS3RECOMP_VK_POST_SHOT_GATE`
  e `_FROM` no toolkit (shots só numa janela), teste offline do FSR 4.

## Em aberto

- Onde o usuário viu o tremor (Linux × Ally/Windows, parado × movimento, cutscene?) — perguntado; aqui
  não reproduziu forte. Se for no Ally: o FSR 4 lá custa 13–15 ms e o jogo cai para ~45 fps; com o
  `PS3_PROF_MAIN` do bench a tremida era do bench (docs/UPSCALERS.md).
- Toolkit sem git: os dois hunks (`rsx_draw_engine.c` samples_target, `rsx_vulkan_backend.c`
  POST_SHOT_GATE/FROM) estão só na árvore do toolkit.
