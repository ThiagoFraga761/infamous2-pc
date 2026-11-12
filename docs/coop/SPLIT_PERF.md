# Split screen: erros e fps (logs de 12/11/2026, 17:07..18:23)

Fonte: `work/runs/play-20261112-{170723,171946,173856,175806,180406,182114}.log`,
`play-20261112-182114.perf-182245.txt`, `.threads.txt` e o stall em
`work/runs/freezes/play-20261112-182114/`. Comparação de visão única:
`play-20261112-114954.log` (área pesada, 13 mil draws) e as sessões da manhã
que também passaram do limite de luzes (`082126`, `084326`, `084933`).
Nada foi medido ao vivo: o jogo já tinha fechado quando a análise começou
(`[rsx] window closed`), e não há `perf` instalado (o `.perf-*.txt` é de antes).

## 1. Onde vai o tempo

### Rua: o split não custa quase nada no total

| Situação | fps total | Fonte |
|---|---|---|
| Visão única, rua | 104..126 | `171946`, `170723` |
| Split, rua (cada metade = metade disso) | 98..130 | `175806`, `180406` |

Sem `[vk hitch]` nesses trechos (nenhum quadro passou do limiar). O A-alt
desenha uma view por quadro, então cada metade fica com fps/2; o custo
próprio do split (troca da lista, `vf21` da outra view, `SetFov` de checagem,
duas cópias na composição) não aparece no número.

### Telhado (z 2276): 47 fps total, 23 por metade

Linha típica (`182114`, 4300..4480), quadro de 25..28 ms:

```
rsx_drain=25.1 readback=4.3/3, 6 flushes 3.7 ms, tex_upload 6/3897K, eng_hash 4/7225K,
ppu_usleep=18.5/1858 ppu_refpoll=2.6 draws=14129 | cpu main=25.1 rsx=21.6 spurs=46.4 rec=15.4
```

Mesma métrica nos quadros pesados (12..16 mil draws) de cada sessão:

| Sessão | quadro | main em `usleep` | readback | main CPU | SPUs (soma) |
|---|---|---|---|---|---|
| visão única `114954` | 27,3 ms | 4,4 ms | 0 | 25,2 | 66 |
| split `182114` (telhado) | 25..28 ms (p50 22,9) | **18..27 ms** | **4,7 ms / 3** | 26..35 | 47..49 |

A thread principal passa ~70% do quadro em `sys_timer_usleep` (laço de poll;
no perf é o símbolo mais quente, 15,3%), esperando a lista de jobs SPU, com
os SPUs a 46% (threads.txt). Não é desenho de draws a mais: é o **job de
iluminação rodando no SPU** em vez da GPU.

Causa: `rsx_draw_engine.c` só manda a iluminação para a GPU com até 256 luzes
(`NLT_MAX_LIGHTS`). No telhado o jogo passa disso
(`[rsx engine] native lighting: more than 256 lights; the SPU job does that
frame`, linha 3122, e os readbacks começam na 3132). Daí, todo quadro:

1. as cópias de normais e profundidade voltam da GPU para a memória do guest
   (3 readbacks síncronos, `vk_eng_aspect_readback_guest` 2,9% do perf,
   ~4,5 ms na thread RSX, 6 flushes em vez de 1);
2. o job do SPU acende 40x18 tiles com centenas de luzes e a thread principal
   espera (`ppu_usleep` 18 ms);
3. as duas imagens que o SPU escreveu sobem de novo (`tex_upload 6/3,9 MB`,
   `eng_hash 7 MB`).

**Não é custo do split.** As sessões de visão única 082126/084326/084933 batem
no mesmo limite (com 70..86 fps, `usleep` 3..13 ms, readback 1,7..4,6 ms
nos quadros lentos). O telhado de hoje é só o lugar mais carregado de luzes.
O que fica em aberto: se a mesma posição em visão única dá 47 também
(`rpi/decomp-scene/REQUEST.md` mede 40..55 fps em telhado, main 99..100%).

### Custos do split em si (pequenos)

| Item | Custo | Status |
|---|---|---|
| Sonda `ec5f` (`coop_split_probe_ec5f`) | 1 teste + atomic por job ec5f, ~6 mil/s em 5 SPUs | **desligada por padrão** |
| `CView::vf21` da view não desenhada | 1 chamada liftada por quadro | necessária (snapshot por paridade) |
| `split_fix_aspect` | 2 leituras por view por quadro; `SetFov` só se errado (0 correções nos logs) | ok |
| Composição | 1 blit da metade + 1 blit 3440x1440 por present | GPU, desprezível |
| Alvo 3440x720 por metade | metade dos pixels de 3440x1440 | GPU não limita (main a 100%) |
| Streaming/LOD centrado no P1 | draws iguais nos dois quadros (14,1 mil) | sem sinal de thrash |
| Cache de textura/shader entre views | 0 shader builds, `tex_create` 0 no regime | sem churn por alternância |

O churn de textura que aparece (6 uploads/quadro) é o item 3 acima, não a
alternância.

## 2. Problemas encontrados (por gravidade)

| # | Problema | Evidência | Causa provável |
|---|---|---|---|
| 1 | Telhado a 47 fps (23 por metade) | `182114`: 10 janelas de 10 s a 42..47 fps; `usleep` 18 ms/quadro | limite de 256 luzes da iluminação nativa (seção 1) |
| 2 | Travada de 2,7 s no telhado | `[stall] no frame for 2500 ms` (3686); `[vk hitch] 2748.6 ms ... ppu_usleep=2717.5/267523 ... faults main=22/18`; seguinte `bq_sync=2713.0` | thread de gravação presa em `radv_queue_submit -> ioctl` por 2,7 s enquanto a RSX esperava num `t_submit_and_wait` do writeback (`nv3089_blit -> rsx_draw_engine_writeback`); 18 faltas maiores na main (zram/disco). Só acontece no caminho de readback síncrono, ou seja, no fallback do item 1 |
| 3 | P2 sem chão a 275 m | `P2 without ground for 1.5 s at 27517 cm` + `clone was 27555 cm away (dz -1436)` (`182114`, 2954) | spawn do clone em (0,0,0)/longe no carregamento; o leash puxa de volta (funciona). Mesmo puxão de 27432 cm em todas as sessões, logo após o load |
| 4 | P2 sem chão a 1,8 m, por 1,5 s | `182114`: 3097, volta ~10 s depois | chão do P2 no telhado (`clone+0x390 == 0`) entre objetos de colisão; não puxou (dz -69) |
| 5 | Ruído de log | `[coop] hero` + 5 linhas `hero+0x..` a cada 0,5 s: 1669 de 5101 linhas (33%) | thread `probe()` de `coop.c`; **agora só com `PS3RECOMP_COOP_HERO_DUMP=1`** |
| 6 | `script of P2 asked for the hero` | 20 linhas (limite de log) em `182114` | redirecionamento esperado do `coop.c`, não erro |
| 7 | `pair list 0x009D66A0 full: dropped` | 4 por sessão, todas as sessões | esperado (SITE_SPAWN_CRASH.md) |
| 8 | 15 fps em `173856` | main 64 ms, sem `x/y` no log | build anterior (antes do conserto de aspecto); não se repete depois |

Sem `SetFov again` (fixes 0/0), sem `split off`, `held 0` no regime,
`flip tag` com lag 0 e P1/P2 alternando 117/118 por 5 s. Nada cresce com o
tempo nos logs (texturas criadas 0 no regime, draws estáveis, `tick` do coop
0). Memória não é logada; não medido.

## 3. Mudanças (não commitadas)

1. **Iluminação nativa até 1024 luzes** (fork `~/tools/ps3recomp-infamous`):
   - `libs/video/rsx_vulkan_backend.c`: `VK_LT_MASK_WORDS 32` (1 bit por luz
     por tile), `VK_LT_TILE_WORDS 40`, buffers dimensionados por eles, o
     `vkCmdUpdateBuffer` das palavras em pedaços de 64 KB (1024 luzes passam
     do limite de uma chamada), `s_ltw` com `VK_LT_WORDS`. O passe de pixel só
     lê as palavras de máscara que o número de luzes usa.
   - `libs/video/rsx_draw_engine.c`: `NLT_MAX_LIGHTS = 1024`; a mensagem de
     fallback diz a contagem; linha nova a cada 5 s quando há fallback ou mais
     de 512 luzes: `[rsx engine] native lighting/5s: N job loads, M on the
     SPU, most lights K (cap 1024)`.
   - Os 5 passes compilados e validados offline (`glslangValidator -D -S comp
     -V` + `spirv-val`), antes e depois. Com até 256 luzes a ordem de soma é a
     mesma de antes.
2. `work/port/coop.c`: sonda do split desligada por padrão
   (`PS3RECOMP_COOP_SPLIT_PROBE=1` liga); dump do herói só com
   `PS3RECOMP_COOP_HERO_DUMP=1`.

Build `cmake --build port/build-vk` limpo (os warnings que aparecem são de
linhas que não foram tocadas).

## 4. Ganho esperado e como verificar

Se o telhado tiver até 1024 luzes: some o readback (~4,5 ms na RSX), os
uploads e a espera da main no job de iluminação (18 ms). O piso fica no
trabalho próprio da main (~7..10 ms nos números acima) e nos 14 mil draws:
**palpite** de 47 para 70..90 fps total no mesmo telhado (35..45 por metade),
e a travada do item 2 deixa de ter o readback síncrono como gatilho.
Visão única em telhados ganha o mesmo.

Verificar (sem nada novo ligado):

1. Mesmo save/telhado em split: `grep 'native lighting' log` — não deve
   aparecer `the SPU job does that frame`; a linha `/5s` mostra `0 on the
   SPU` e o `most lights`.
2. `[vk hitch]` no telhado sem `readback=` e com `ppu_usleep` de poucos ms;
   `[rsx fps]` acima de 47.
3. Se `most lights` passar de 1024, o fallback continua (a linha `/5s` diz):
   aí o próximo passo é cap 2048 (64 palavras de máscara) ou ordenar/limitar
   luzes por tile.
4. Visual: iluminação do telhado igual à do SPU. `PS3RECOMP_NATIVE_LIGHTING=2`
   (`work/port/native_passes.c`) roda os dois e compara GPU x SPU.
5. Se algo quebrar na iluminação: `PS3RECOMP_NATIVE_LIGHTING=0` volta tudo
   para o SPU sem rebuild.
