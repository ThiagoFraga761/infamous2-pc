# Upscalers temporais (mod `upscale`)

Mod opcional que dá ao port o que um upscaler temporal moderno precisa e que o
PS3 nunca produziu — vetores de movimento por pixel, profundidade e jitter
sub-pixel na projeção — e entrega isso ao **AMD FSR 2.2** (incluído, MIT), ao
**NVIDIA DLSS** e ao **Intel XeSS** (só com o SDK do próprio jogador, nunca no
repositório). Fica fora do port base (docs/MODS.md): sem o mod, ou com ele
desligado, o renderer desenha exatamente o que desenhava.

Estado em 15/11/2026 (FSR 3.1 e A/B refeito) — o que está **medido** e o que é **código** vai marcado.

| Peça | Estado |
|---|---|
| Vetores de movimento + jitter (shader real, câmera sintética) | **medido** offline na RX 9070 XT: erro máx. 0,019 px, médio 0,002 px (`mods/upscale/tests/run_mv_test.sh`) |
| Vetores no jogo: direção | **medido**: no giro de câmera (stick todo à direita) o campo é coerente em toda a tela (`mv1`, horizontal, ~23 px/quadro) e o erro de reprojeção pelos vetores é 30% menor que pelos vetores invertidos (0,042 × 0,060 de luma) |
| Vetores no jogo: pareamento quadro↔câmera | **medido, resolvido**: câmera tirada das matrizes dos próprios draws (abaixo) |
| Vetores no jogo: profundidade da cena | **medido, resolvido em 13/11**: o jogo limpa a profundidade da cena antes do HUD, e o mod lia o buffer no present — só o HUD estava lá, o resto era o plano distante (vetores só de rotação). Agora o mod guarda a profundidade no clear. Num giro rápido (~20 px/quadro, 92% dos pixels em movimento) o erro de luma pelos vetores fica 51% menor que sem vetor (0,023 × 0,048, 6 janelas de 120 quadros seguidas); com a profundidade do present, 1,6–2,4% **pior** que sem vetor |
| HUD | **medido, corrigido em 13/11**: o snapshot “antes do HUD” pegava uma imagem intermediária, a máscara cobria a tela inteira e a saída do upscaler era jogada fora (ver “O HUD”). Agora o HUD passa pelo upscaler com vetor zero |
| FSR 2.2 no jogo | **medido**: roda (2294×961 → 2560×1600, Qualidade), sem erro de Vulkan; em movimento, com a profundidade guardada, sem rastro (`motion_fsr2q_depth_kept_vs_present.jpg`). As capturas anteriores a 13/11 08:00 podem mostrar o quadro apresentado em vez do FSR 2 (máscara do HUD cheia) |
| FSR 2.2 (SDK + passes geradas + shims) | **medido** offline na GPU: 34,36 dB contra 26,13 dB do bilinear (640×360 → 1280×720, 48 quadros com jitter); com o sinal do jitter invertido, 25,43 dB — a convenção do mod é a certa (`tests/run_fsr2_test.sh`) |
| DLSS | compila com os headers do NGX (`-DUPS_HAVE_DLSS`); não roda nesta máquina (AMD): a sonda diz “not an NVIDIA GPU” |
| XeSS | compila com os headers do XeSS SDK (`-DUPS_HAVE_XESS`); a Intel só distribui `libxess.dll` (Windows): no Linux a sonda diz que a biblioteca não existe |
| FSR 3.1 | **medido** offline e no jogo (ver “FSR 3.1”): SDK 1.1.4 vendorizado (MIT), método `fsr3` |
| FSR 4 | **medido no jogo** (ver “FSR 4”): 4.1.2 das DLLs do FSR SDK 2.4 (MIT), no Linux pela ponte `ffx-vk-linux`, no Windows direto; sem as DLLs, ou fora de uma GPU AMD, cai no FSR 3.1 |

## Ligar

`user/settings.ini`:

```ini
[mods]
upscale = 1

[mod.upscale]
method = fsr2          ; fsr2, fsr3, fsr4 (precisa das DLLs da AMD, abaixo; senão cai no fsr3), dlss, xess
quality = quality      ; native (1x), quality (1.5x), balanced (1.7x), performance (2x), ultra_performance (3x)
sharpness = 50         ; 0..100 (RCAS do FSR 2 / sharpness do DLSS)
mv_debug = 0           ; 0 off, 1 vetores, 2 erro de reprojeção, 3 profundidade, 4 máscara do HUD
jitter = 1             ; 0 tira o jitter (A/B)
fsr4_model = auto      ; auto (o da AMD para a placa) ou lite (FSR 4 Lite; só pela ponte do Linux)
fsr4_dir =             ; pasta com as DLLs da AMD, se não for <jogo>/fsr4
```

Ou na aba **Mods** do launcher / menu (F1), bloco “Upscaler temporal (mod)”.
Vale na próxima vez que o jogo abre. O build precisa de
`-DINFAMOUS_MOD_UPSCALE=ON` (ligado por padrão no CMake e nos dois scripts de build, Linux e
Windows; sem `[mods] upscale = 1` não custa nada em tempo de execução; Vulkan apenas — no
macOS/Metal o mod não entra).

A qualidade escolhe a **resolução de render**: altura da janela ÷ fator, via
`PS3RECOMP_RES_SCALE_Y` (eixo fracionário do `rsx_res_axis.h`, múltiplo de
1/1280). Exemplo: monitor 1440p, Qualidade → o jogo desenha 960 linhas e o FSR 2
reconstrói 1440. O ultrawide (`RT_ASPECT`) continua valendo: X segue Y × aspecto.
Se `PS3RECOMP_RES_SCALE_X/_Y` já estiverem no ambiente, o preset não mexe.

### Variáveis (o que o settings exporta; o ambiente ganha)

| Variável | Efeito |
|---|---|
| `PS3RECOMP_MOD_UPSCALE=1` | instala os hooks do renderer (sem isso, nada do mod roda) |
| `PS3RECOMP_TU=fsr2\|fsr3\|fsr4\|dlss\|xess\|none` | upscaler; `none` só faz sentido com o debug; o que não roda cai em FSR 3.1, depois FSR 2.2 |
| `PS3RECOMP_TU_REACTIVE=0` | sem máscara reativa do HUD (A/B) |
| `PS3RECOMP_FSR4_DIR=<pasta>` | onde estão `amd_fidelityfx_loader_vk.dll` e `amd_fidelityfx_upscaler_vk.dll` (padrão: `<pasta do exe>/fsr4`, depois a do exe, depois `work/build-deps/amd-fsr-sdk-2.4.0`) |
| `PS3RECOMP_FFXVK_LIB=<arquivo>` | Linux: a ponte `libffx_vk_linux.so` (padrão: ao lado do exe, depois `work/build-deps/ffx-vk-linux-src/build`) |
| `PS3RECOMP_TU_FSR4_MODEL=auto\|lite` | modelo do FSR 4: o da AMD para a placa, ou FSR 4 Lite (só Linux/ponte) |
| `PS3RECOMP_FSR4_COLOR=srgb\|linear` | como o FSR 4 trata a cor de entrada (padrão `srgb`: o quadro do jogo é LDR com gama) |
| `PS3RECOMP_FSR4_AE=1` / `_CHECK=1` | exposição automática / debug checking da AMD |
| `PS3RECOMP_FSR4_DCC_STORES_OFF=1` | RADV: `radv_disable_dcc_stores=true` só nesta execução (o Mesa lê no `vkCreateInstance`); desligado por padrão |
| `PS3RECOMP_TU_FSR3_CHECK=1` / `_FSR3_DEBUG=1` | debug checking do SDK / visão de depuração do FSR 3.1 na saída |
| `PS3RECOMP_TU_QUALITY=<preset>\|<fator>\|custom` | fator saída/render (`custom`: não mexe na escala) |
| `PS3RECOMP_TU_OUTPUT_H=<linhas>` | altura da janela para o preset (o settings preenche) |
| `PS3RECOMP_TU_SHARPNESS=0..1` | nitidez |
| `PS3RECOMP_VK_MV_DEBUG=0..4` | visão de depuração (abaixo) |
| `PS3RECOMP_TU_JITTER=0` | sem jitter |
| `PS3RECOMP_TU_JITTER_SIGN=-1` | inverte o y do jitter entregue ao upscaler (diagnóstico) |
| `PS3RECOMP_TU_CAM_LAG=0..2` | usa a câmera de n flips antes (diagnóstico da sincronia) |
| `PS3RECOMP_TU_OBJECT_MV=1` | vetores por objeto (experimental, abaixo) |
| `PS3RECOMP_TU_ZKEEP=0` | vetores pela profundidade do present em vez da guardada no clear (A/B) |
| `PS3RECOMP_TU_HUD_DEPTH=0` | o HUD anda com a cena (sem vetor zero; A/B) |
| `PS3RECOMP_TU_HUD_SNAPSHOT=1` | regra antiga do snapshot “antes do HUD” + composite (estudo) |
| `PS3RECOMP_TU_DEBUG_RAWZ=1` | `mv_debug = 3` mostra a profundidade do jogo, não a entregue |
| `PS3RECOMP_TU_CAM_SRC=wvp\|cview\|wvp_only` | de onde sai a câmera (padrão: draws do quadro) |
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

### 4. A profundidade da cena e o HUD

**A profundidade.** O jogo limpa a profundidade da cena antes de desenhar o
HUD; no present, o buffer só tem o que o HUD escreveu (o medidor de energia, os
ladrilhos do minimapa) sobre o valor do clear. O fork ganhou um hook
`depth_clear` (`rsx_upscale_hooks.h`): no clear do buffer que recebeu a maior
parte dos draws 3D do quadro (16 ou mais), o mod pede uma cópia
(`depth_snapshot` + `texture_keep`, abaixo) e os vetores saem dela. O log diz
`scene depth kept at its clear in N of 600 frames`. `PS3RECOMP_TU_ZKEEP=0`
volta ao buffer do present (A/B).

**Cópias próprias.** Os snapshots do backend são uma textura por alvo,
reenchida a cada pedido — as passes do próprio jogo que leem e escrevem o mesmo
alvo reenchem a textura antes de o mod usá-la no present. O backend ganhou
`texture_keep` (opcional; Vulkan implementa, `rsx_be_thread.c` enfileira na
ordem do stream): copia um snapshot para uma textura só do mod.

**O HUD.** Medido num quadro de mundo (125 draws no display buffer): 26 draws
planos que escrevem profundidade (o medidor) vêm **antes** — sobre uma imagem
intermediária, esverdeada —, depois as passes de composição em tela cheia, o 3D
transparente, os 81 ladrilhos do minimapa e uma última passe em tela cheia. Não
existe um ponto do stream com “a imagem final sem HUD”: o snapshot no primeiro
draw plano pegava a imagem intermediária (a máscara “antes ≠ depois” cobria a
tela inteira e o composite trocava toda a saída do upscaler pelo quadro
apresentado em bilinear), e rearmar depois de cada leitura de render target
pegava o HUD junto. Por isso o snapshot ficou **desligado**
(`PS3RECOMP_TU_HUD_SNAPSHOT=1` liga a regra antiga, para estudo) e o HUD passa
pelo upscaler: os pixels onde o buffer de profundidade do present difere do
clear são do HUD, e lá o vetor é zero (o HUD não anda com a cena). O medidor
fica nítido no giro (os raios dele são animados de qualquer jeito).
`mv_debug = 4` só mostra algo com o snapshot ligado;
`PS3RECOMP_TU_DEBUG_HUDDIFF=1|2` mostra a diferença ×8 ou o próprio snapshot.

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
| 4 | o resultado do upscaler com a máscara do HUD por cima (só com `PS3RECOMP_TU_HUD_SNAPSHOT=1`) |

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
outros testes, média de 300 quadros). **Em tela cheia a 2560×1600** (monitor
HDMI-A-1, lock de performance exclusivo, FSR 2 Qualidade 1896×1067 → 2560×1600):
**0,594 ms/quadro** (60 amostras, 0,581–0,649), jogo a 107,0 fps estável —
cópias + profundidade guardada + vetores + FSR 2, sem composite de HUD (a
versão final). Antes, com o composite do HUD: 0,614 ms em Qualidade e
0,553 ms em Desempenho (1422×800 → 2560×1600, 62 amostras).

Em movimento (giro rápido, FSR 2 Qualidade, quadro do meio do giro; captura
de antes da correção da profundidade e do HUD, ver acima):
`docs/screenshots/upscalers/motion_fsr2q_wvp_vs_cview.jpg` — à esquerda a
câmera dos draws (sem rastro: o contorno do Cole e da caçamba ficam limpos), à
direita a câmera antiga do `CView` (Cole duplicado, caçamba borrada).

### Profundidade guardada × do present (**medido**, 13/11)

Mesmo save, giro rápido (stick direito todo, 12 s), `mv_debug = 2`, janelas de
120 quadros com vetor médio acima de 0,5 px:

| Profundidade | Giro (~20 px/quadro) | Andando / parado |
|---|---|---|
| guardada no clear (padrão) | erro pelos vetores 0,0231–0,0234 × 0,0476–0,0484 sem vetor: **51% menor** | +13% a −7,5% |
| a do present | 0,0461–0,0484 × 0,0450–0,0475: 1,6–2,4% **pior** | −9% a −27% |

FSR 2 Qualidade no meio do giro, recorte do quadro apresentado:
`docs/screenshots/upscalers/motion_fsr2q_depth_kept_vs_present.jpg` — à
esquerda a profundidade guardada (Cole e a mureta limpos), à direita a do
present (rosto do Cole e a borda da mureta borrados). As corridas não são
idênticas (o jogo não é determinístico): o enquadramento muda um pouco.

### Vetores por objeto (`PS3RECOMP_TU_OBJECT_MV=1`, experimental, desligado)

Cada draw que se moveu diferente da câmera (a reprojeção da própria WVP
contra a do quadro anterior passa de 0,004 NDC nos 5 pontos de teste) tem 32
vértices passados pelo vertex program na CPU (`rsx_ups_draw.sample_clip`);
deles sai um retângulo na tela e uma faixa de profundidade, com a reprojeção
do próprio objeto. Até 16 regiões por quadro, a mais próxima primeiro; o
shader usa a primeira que contém o pixel. Instâncias da mesma malha (mesmo
buffer) são separadas pela ordem no quadro, e um salto acima de 0,25 NDC num
quadro é tratado como pareamento errado.

- **Medido no jogo, caminho padrão (sem objetos, profundidade guardada)**:
  Cole correndo com a câmera atrás, FSR 2 Qualidade 1147×480 → 1280×720,
  quadros 14400, 14700 e 14850 ampliados 1,5×:
  `docs/screenshots/upscalers/cole_running_fsr2q.jpg` — contorno, mochila e
  braços sem rastro nem duplicação; só o pé que está subindo sai borrado (o
  pixel muda de objeto entre quadros e o FSR 2 descarta o histórico ali).
- As medições de `mv2` com objetos acima foram feitas **antes** da profundidade
  guardada (com o plano distante no lugar da cena); refazer com ela é o
  próximo passo do caminho por objeto.
- **Medido offline**: `run_mv_test.sh` caso 4, um objeto com movimento próprio
  sobre 7200 pixels, vetores até 41,5 px, erro máx. 0,023 px.
- **Medido no jogo** (Cole correndo, câmera atrás, `mv2`, janelas de 120 quadros
  com movimento): com objetos, erro pelos vetores 0,8–5,8% menor que sem vetor;
  sem objetos, −1,1 a 10,6%. As corridas não são idênticas (o jogo não é
  determinístico), e a diferença fica dentro do ruído.
- **Por que não pega o Cole** (medido o sintoma, a causa é hipótese): com o
  diagnóstico (`own motion per frame` no log), quase todo draw linear do quadro
  casa com a câmera em menos de 0,001 NDC — os que “se moviam” antes da
  correção eram instâncias de uma malha pareadas trocadas — e nenhum draw é
  não linear na posição (0 skinned na GPU). A explicação mais provável: o
  skinning do Cole é feito antes (SPU), o vertex program recebe só a câmera, e
  o movimento está no conteúdo do buffer, não na matriz. A outra possibilidade
  é o draw dele cair depois dos 256 draws lidos por quadro. Vetor por objeto de
  verdade para malhas assim pediria comparar as posições do buffer entre
  quadros.

## FSR 3.1 (método `fsr3`) e FSR 4

**FSR 3.1.4** (`upscale_fsr3.cpp`): FidelityFX SDK 1.1.4 (`third_party/ffx_sdk`, MIT,
só o componente do upscaler, o backend Vulkan e os headers das passes; sem DLL,
sem binário — conferido, só fontes `.cpp/.h/.txt` e a `LICENSE.txt`). Mesmas
entradas do FSR 2 (cor com jitter, profundidade, vetores de resolução baixa
sem jitter) e a **máscara reativa do HUD**: o `upscale_mv.comp` grava 0,9 nos
pixels onde o buffer de profundidade difere do clear (os do HUD) e 0 no resto
(`PS3RECOMP_TU_REACTIVE=0` desliga; o FSR 2 recebe a mesma). Partículas e texto
sem escrita de profundidade ficam de fora: não existe sinal barato para eles no
stream. SPIR-V gerado por `shaders/gen_fsr3_spv.sh` (glslang, sem wave ops, sem
FP16). Dois ajustes por causa do GCC: `alignas` zerado no `upscale_fsr3_compat.h`
(o backend corta o array de contextos do scratch com alinhamento de 4 bytes mas o
declara `alignas(32)`: SIGSEGV em `-O2`) e o `vkGetDeviceProcAddr` do SDK passa
por um shim que esconde `VK_EXT_debug_utils`.

| Medida (RX 9070 XT, RADV 26.2.5) | FSR 2.2 | FSR 3.1 |
|---|---|---|
| Offline 640×360 → 1280×720, 48 quadros (`run_fsr2_test.sh fsr2\|fsr3`), PSNR | 34,36 dB | 28,36 dB (16 quadros: 26,39; 150 quadros: 31,38) |
| Offline, jitter y invertido | 25,43 dB | 23,12 dB |
| Bilinear de um quadro (referência) | 26,13 dB | 26,13 dB |
| GPU, 2560×1600 Qualidade (960 linhas de render), lock de performance | 0,53 ms | 3,05 ms (3 amostras; 1,47 ms em outra corrida com o jogo a 15 fps sob a camada de validação) |
| fps médio estável, mesma corrida de A/B | 94,6 | 83,0 (base 93,5; FSR 1 73,5, ruidoso) |

O FSR 3.1 reconstrói mais devagar a imagem parada do teste (acumula mais
conservador) e custa ~6× o FSR 2 aqui (passes sem wave ops/FP16). Ambos batem o
bilinear; o sinal do jitter está certo nos dois. O FSR 3.1 não é melhor que o
FSR 2.2 nesta máquina: por isso o padrão do settings continua `fsr2`.

**Validação Vulkan** (camada Khronos que vem no runtime do Steam, via
`VK_LAYER_PATH` com um manifesto apontando para ela): o teste offline do FSR 3.1
sai **sem nenhuma mensagem**; no jogo (`PS3RECOMP_TU=fsr3`, 2560×1600
Qualidade, 420 s) sobram só `VUID-vkCmdCopyImage-aspect-06662` e
`VUID-VkImageViewCreateInfo-image-04441`, de imagens criadas pelo backend do
fork (`rsx_vulkan_backend.c`, textura com usage `SAMPLED|TRANSFER_DST` usada como
origem de cópia), não do mod nem do SDK. A validação achou e corrigiu: layout
de entrada errado nas imagens do FSR 3.1 (`COMPUTE_READ` → `GENERIC_READ`,
que o backend trata como `GENERAL`), `VK_EXT_debug_utils` e o pool de
descritores do mod (storage images 4 → 6 por slot: faltavam descritores).

**A/B (15/11/2026, save fixo, 2560×1600, Qualidade)**:
`docs/screenshots/upscalers/ab4_static_base_fsr1_fsr2_fsr3.jpg` (recorte 2×,
quadros pareados pela imagem; o jogo não é determinístico, o personagem muda um
pouco de pose) e `ab4_motion_base_fsr1_fsr2_fsr3_unmatched_views.jpg` (quadro 15000,
no meio do giro rápido; **as quatro vistas não coincidem**: o tempo de carga
muda de corrida para corrida e o giro cai em lugares diferentes, então só dá
para olhar rastro/duplicação, não comparar detalhe). Sem rastro visível no
FSR 2 nem no FSR 3.1; o FSR 1 serrilha como antes.

### FSR 4

**FSR 4 4.1.2 roda** (Linux e Windows). O que mudou desde o NO-GO de 15/11:
(a) o `license.md` do FSR SDK 2.4 lista as DLLs assinadas
(`amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`) entre os arquivos
sob **MIT**, não sob a licença binária que proibia engenharia reversa; podem ser
redistribuídas com o aviso. (b) No Linux há uma ponte MIT,
[ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux), um carregador de PE
pequeno que roda essas DLLs **dentro do processo, sem Wine e sem extrair nada**, no
`VkDevice` do próprio jogo, e exporta a API do FidelityFX (`ffxCreateContext`,
`ffxQuery`, `ffxDispatch`...). As DLLs sozinhas já trazem o FSR 4 (rede INT8 completa
e o FSR 4 Lite); o `amdvkffx64.dll` do driver do Windows é opcional.

Como está ligado (`mods/upscale/upscale_fsr4.cpp`):

- **Nada da AMD fica no repositório nem no binário.** Só os cabeçalhos da API do SDK 2.4
  (`third_party/ffx_api/`, MIT, não editados). As DLLs e a ponte vão ao lado do jogo
  (ou em `work/build-deps/`, ignorado pelo git).
- **Linux:** `dlopen("libffx_vk_linux.so")` (ao lado do exe, `PS3RECOMP_FFXVK_LIB`, ou
  `work/build-deps/ffx-vk-linux-src/build`), `ffxvkLoad(<pasta das DLLs>)` e as funções
  `ffx*` por `dlsym`. **Windows:** `LoadLibrary("amd_fidelityfx_loader_vk.dll")` e
  `GetProcAddress` dos mesmos `ffx*`. Pasta das DLLs: `PS3RECOMP_FSR4_DIR`, `<jogo>/fsr4`,
  a do exe, `work/build-deps/amd-fsr-sdk-2.4.0`.
- **Versão pedida explicitamente:** `ffxQuery(GET_VERSIONS)` lista os provedores
  (aqui: `4.1.2`, `3.1.6`, `2.3.4`), o mod escolhe o 4.x mais novo, cria o contexto com
  `ffxOverrideVersion` + a descrição de versão do SDK 2.4 e confere com
  `GET_PROVIDER_VERSION` que o contexto é mesmo o 4.x. Sem 4.x (placa não AMD, DLL sem ele,
  Vulkan < 1.3) a sonda diz o motivo e o mod cai no FSR 3.1, como qualquer método que não roda.
- **Entradas iguais às do FSR 3.1:** cor no tamanho de render, profundidade 0..1 não
  invertida, vetores em UV sem o jitter, máscara reativa, jitter, delta de tempo, near/far/fov,
  reset em corte; a cor é LDR com gama (`NON_LINEAR_COLORSPACE` + `NON_LINEAR_COLOR_SRGB`).
  O contexto é recriado quando o tamanho de render muda e destruído no fim.
- **Dispositivo Vulkan:** o FSR 4 pede Vulkan 1.3 e as features 1.1/1.2/1.3 (float16/int8,
  dot product inteiro, subgroup size control...), `VK_KHR_compute_shader_derivatives` e
  `VK_AMD_device_coherent_memory` onde existem. Com o método `fsr4` e uma GPU AMD, o mod sobe a API
  da instância para 1.3 e liga isso no `vkCreateDevice` (gancho novo `pnext` em
  `rsx_ups_vk_setup`, `libs/video/rsx_upscale_hooks.h`); com outro método nada muda.
- `radv_disable_dcc_stores` **não** é global: `PS3RECOMP_FSR4_DCC_STORES_OFF=1` o define só para o
  processo, antes de criar a instância.

**Medido (Linux, RX 9070 XT, RADV / Mesa 26.2.5, 26/11/2026)**, jogo real,
save de teste, janela 3440×1440, Qualidade (2294×961 → 3440×1440), 230 s, `work/tests/upscale_ab.sh`:

| | FSR 3.1 | FSR 4.1.2 | FSR 4.1.2 Lite | FSR 4.1.2 + `DCC_STORES_OFF` |
|---|---|---|---|---|
| GPU do mod por quadro (`PS3RECOMP_VK_GPUPROF=1`, inclui vetores e HUD) | 0,62 ms | 1,14–1,17 ms | 1,19 ms | 1,01 ms |
| fps médio estável | 95,1 | 95,1 | 89,3 | 88,0 |

O quadro é limitado pela CPU (a GPU sobra), então o fps não separa os dois: o custo do
FSR 4 aparece em milissegundos de GPU (+0,5 ms sobre o FSR 3.1 no 3440×1440 de Qualidade). O
Lite não foi mais barato nesta placa (RDNA 4 já roda o modelo cheio). `DCC_STORES_OFF` tira ~0,13 ms
da GPU, mas o fps não mudou além do ruído; fica desligado por padrão.
Log do que roda: `[upscale] fsr4: provider 4.1.2 (f5a5ca1e01001002) context for 2294x961 -> 3440x1440`,
`fsr4: 4.1.2 dispatched N frames`, e nenhuma mensagem de erro do Vulkan nem da AMD em 230 s.

Imagem: `docs/screenshots/upscalers/ab5_fsr3_top_fsr4_bottom_3440x1440.jpg` (recorte 2×, o
Cole parado/andando; o jogo não é determinístico: a pose muda) e
`fsr4_full_3440x1440.jpg`. O FSR 4 tem mais detalhe no chão, nas árvores e na mochila e sem rastro
visível no personagem em movimento; o FSR 3.1 fica mais mole.

**Windows (ROG Xbox Ally X, Radeon 890M, bateria, 1080p, `bench.ps1` 720p → 1080p, 26/11/2026):**
as DLLs da AMD carregam (`dist/fsr4/`) e o FSR 4.1.2 roda. GPU do mod por quadro e fps do mundo
(PS3_PROF_MAIN=1 ligado no bench, então os fps são menores que jogando):

| | cadeia FSR 1 (mod desligado) | FSR 3.1 (Performance) | FSR 4.1.2 (Performance) |
|---|---|---|---|
| GPU do upscaler por quadro | 0,86 ms (cadeia de pós) | 4,4–4,5 ms | 13,4–14,9 ms (igual em Qualidade/Equilibrado/Performance) |
| fps do mundo, parado / correndo | 62–66 / 51–59 | 53–57 / 50–57 | 42–49 / 39–51 |

O FSR 4 custa ~3x o FSR 3.1 na 890M e perde ~10 fps. **Recomendação para handheld integrado (Ally):
deixar o mod desligado (cadeia FSR 1, o padrão da plataforma: `[mods] upscale` começa em 0)**; quem quiser
mais qualidade liga o mod na aba Mods e usa `fsr3` (4,4 ms), `fsr4` só se aguentar ~45 fps. Não há regra
por GPU no código: o padrão já é "mod desligado" em toda plataforma.

**FSR 4 Lite no Windows não dá para escolher.** A DLL da AMD decide o modelo pela família da GPU que o
kernel informa (`D3DKMTQueryAdapterInfo`); na 890M a resposta real já traz a família zerada nos
offsets que a ponte Linux usa (+48/+52), então forjar a família (testado: 150, 145, 143 por um stub do
`GetProcAddress` da DLL) não mudou nada: 13,6–14,9 ms em todos. Por isso `PS3RECOMP_TU_FSR4_MODEL`
vale só no Linux (ponte) e o combo "Modelo do FSR 4" some da aba Mods no Windows.

**VC++ runtime.** As DLLs da AMD importam `MSVCP140`, `VCRUNTIME140` e `VCRUNTIME140_1` (o resto é UCRT do
Windows 10+). `scripts/build-windows.sh` copia as três para `dist/fsr4/` quando existem em
`work/build-deps/vcrt/` (copiadas uma vez do System32 de um Windows 11, assinadas pela Microsoft; o
Redistributable permite a distribuição app-local). O mod carrega as DLLs com
`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`, então a pasta `fsr4/` vem antes do sistema: verificado no Ally, com o
Redistributable instalado, que as três DLLs carregadas são as de `C:\infamous2\fsr4\`. Sem
`work/build-deps/vcrt/` o kit precisa do Redistributable (o aviso "falta o VC++ Redistributable x64" segue).

**Primeiro start de um .exe novo demora ~20 s.** Medido: o .exe recém-copiado (265 MB) levou 21,9 s para
iniciar e sair (`--help`), a segunda vez 0,09 s; ler o arquivo inteiro leva ~1 s, então não é leitura de
disco. O Defender (proteção em tempo real e proteção na nuvem ligadas, sem exclusões) consulta a nuvem
na primeira execução (evento 2010 "used cloud protection" no log do Defender). Nenhuma configuração do
Defender foi mudada; `bench.ps1` agora espera o processo aparecer (até 150 s) antes de contar "morreu".

**Imagem (Ally, 1080p, câmera parada vs. girando, `work/shots/`).** Sem PS3_PROF_MAIN, câmera parada: a
diferença média entre quadros seguidos (250 ms) é 0,7–1,1 (escala 0–255) em FSR 1, FSR 3.1 (Qualidade e
Performance) e FSR 4 (Qualidade): o mesmo piso de ruído da cena (folhagem, vagalumes); sem tremida do
jitter. Girando a câmera, FSR 3.1/4 não deixam rastro nem dobra visível. A tremida que o usuário viu
durante o bench vem do próprio bench (`PS3_PROF_MAIN=1` suspende a thread principal 1000x/s e o pad corre em
círculos), não do jitter. Corrigido um caso real: se o quadro era jitterado mas a cadeia de pós não chamava o
upscaler (janela menor que a imagem, por exemplo, depois de ter rodado), o jitter continuava ligado e a
imagem tremia sem nada para resolvê-la; agora `ups_vk_frame` zera o tamanho de render quando o quadro
anterior ficou sem upscaler. O caso "janela subiu 1280x720 e o upscaler nunca rodou" não reproduziu no
Ally (várias aberturas, sempre 1920x1080); com a janela menor que a imagem (`RES_SCALE_Y` forçado 1,5 e
janela 720p) o mod fica parado sem jitter (`0 jittered draws a frame`), como esperado.

Fontes: [FSR SDK 2.4](https://gpuopen.com/learn/amd-fsr-sdk-2-4-rx-6000-ryzen-apus/),
[ffx-vk-linux](https://github.com/DuIslingr/ffx-vk-linux) (MIT).

### Tremor do FSR 4 (29/11/2026)

O FSR 4 treme onde o FSR 2/3 só amolece: **conteúdo que chega com um jitter diferente do informado**.
Medido offline (`tests/run_fsr2_test.sh fsr4`, imagem parada, shimmer = média |quadro − anterior| da
saída, 0..255): jitter certo 0,43; y invertido 7,2; x invertido 27,5 — no FSR 2 e no FSR 3.1 os mesmos
erros dão 0,4–1,2. O sinal do mod está certo nos três.

No jogo, por quadro: ~2300 draws na profundidade da cena, ~1860 com jitter; ficam de fora ~340 draws em
4+ render targets e ~148 passes que testam profundidade sem escrever e leem um alvo (passes de luz: leem
os alvos já com jitter no próprio pixel; com jitter neles os rostos das cutscenes ficavam com manchas
pretas, #3). O que estava errado: os ~105 draws do **display buffer** depois da cena (3D transparente
desenhado direto ali, HUD, minimapa) nunca tinham jitter, mas a imagem toda vai ao upscaler como se
tivesse. Agora os que não leem render target recebem o jitter (o composite não). O número de fases do
Halton sai da escala real (maior eixo saída/render), não do preset — com a imagem esticada (`stretch`)
as linhas crescem mais que o fator.

Parado, 3440×1440 Equilibrado, o FSR 4 fica na faixa do FSR 3 e perto do "sem jitter"
(`work/tests/upscale_shake.sh`: diferença em bordas 3,7–4,6 × 2,8–3,7 sem jitter; deslocamento global
< 0,03 px, nenhum registro de quadro perdido); girando, sem dobra visível. Detalhes e números:
`rpi/upscale-fsr4-shake/NOTES.md`.

| Variável | Efeito |
|---|---|
| `PS3RECOMP_TU_JITTER_RULE=0\|1\|2` | quais draws da cena levam jitter: 2 (padrão) fora MRT4 e passes que leem alvo; 1 fora todo draw só-teste (#3); 0 todos |
| `PS3RECOMP_TU_HUD_JITTER=0` | draws do display buffer sem jitter (A/B) |
| `PS3RECOMP_TU_DEBUG_SHIFT=mrt\|pass` | desloca 20 px os draws MRT4 / só-teste, para ver o que são |
| `PS3RECOMP_VK_POST_SHOT_GATE=<arquivo>` | toolkit: shots do present chain só enquanto o arquivo existe (`_FROM=<quadro>,<n>`: só essa janela) |

## Limitações conhecidas

- **Objetos que se movem** (personagens, carros, partículas) ganham, por
  padrão, só o vetor da câmera: o FSR 2 recupera pela checagem de
  profundidade/cor (no A/B correndo, o contorno do Cole sai sem rastro — ver
  “Vetores por objeto”). O caminho por objeto existe mas fica desligado.
- O quadro que chega ao upscaler já passou pelo pós do jogo (bloom, DoF): o
  upscaler trabalha sobre ele, não sobre o HDR.
- Split screen (co-op): sem upscaler temporal (as duas vistas se alternam).
- O HUD passa pelo upscaler (não há “imagem sem HUD” no stream deste jogo):
  onde o HUD escreve profundidade ele recebe vetor zero; partes do HUD que não
  escrevem profundidade (textos, ícones) ficam com o vetor da cena atrás delas
  e podem deixar rastro curto num giro. A máscara reativa cobre só o que
  escreve profundidade.
- A profundidade guardada depende do jogo limpar o buffer da cena depois dos
  draws 3D (é o que o inFAMOUS 2 faz); sem esse clear o mod usa o buffer do
  present, como antes.

## Próximos passos

1. Refazer o de vetores por objeto com a profundidade guardada e o HUD corrigido
   (`work/tests/upscale_ab.sh`); um A/B de movimento com vistas pareadas pede um
   giro determinístico (hoje o tempo de carga muda o ponto do giro).
2. FSR 3.1 mais barato (variante com wave ops/FP16 gerada pelo `FidelityFX_SC`).
3. Vetores para malhas skinned na SPU (posições do buffer do quadro anterior);
   máscara reativa para partículas/transparências (o HUD já tem).
4. XeSS com a cadeia de features; DLSS testado numa RTX.

## Arquivos

| Onde | O quê |
|---|---|
| `libs/video/rsx_upscale_hooks.h/.c` (fork) | a tabela de hooks; pontos em `cellGcmSys.c`, `rsx_draw_engine.c`, `rsx_vulkan_backend.c` |
| `work/port/mods/upscale/upscale_mod.c` | câmera, jitter, cena do quadro, anel drain → Vulkan, preset |
| `.../upscale_math.h` | matemática da câmera (compartilhada com o teste) |
| `.../upscale_vk.c` | lado Vulkan: cópias, passes, debug, HUD, chamada do upscaler |
| `.../upscale_fsr2.cpp`, `upscale_fsr3.cpp`, `upscale_fsr4.cpp`, `upscale_dlss.cpp`, `upscale_xess.c` | os upscalers (`fsr4` carrega as DLLs da AMD em tempo de execução) |
| `.../third_party/ffx_api/` | cabeçalhos da API do FidelityFX SDK 2.4 (MIT), só os usados pelo FSR 4 |
| `.../third_party/ffx_sdk/` | FidelityFX SDK 1.1.4, subset do FSR 3.1 (MIT), `VERSION` |
| `.../upscale_ui.cpp` | settings (`[mod.upscale]`) e o bloco da aba Mods |
| `.../shaders/` | `upscale_mv/debug/hud.comp`, `gen_spv.sh`, SPIR-V gerado |
| `.../third_party/fsr2/` | FidelityFX FSR 2.2.1 (MIT), versão em `VERSION` |
| `.../tests/` | `mv_test.c`, `run_mv_test.sh` |
