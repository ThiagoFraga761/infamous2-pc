# Testes ao vivo: partida rápida

Toda execução de teste do jogo (harness de co-op, prints, medições funcionais) deve sair do launch até o
primeiro passo em menos de 2 minutos. Tudo abaixo vale só com variáveis de ambiente de teste: o jogo do
Thiago (`work/play.sh`) não muda.

## Para onde ia o tempo (medido, 13/11)

`runs/coopui_pause_032911_3359946` (antes): primeiro passo do harness **70 s** depois do launch.

| Fase (s desde o launch) | Antes | Agora (`runs/fastprobe_*`) |
|---|---|---|
| janela + pipelines quentes | 0-1 | 0-1 |
| filme de abertura `movies/cutscene/splash_america.bik` | 8 → 21 | pulado |
| herói criado (`CHero ctor`) | 21 | 10-11 |
| portão do co-op (30 s depois do herói) | ~51 | +3-4 s (teste) |
| P2 nasce, depois habilidades/pad/view2 (5 s) | 52 → 57 | +1 s (teste) |
| harness: `sleep 12` depois do view2 | 70 | espera a 1ª linha `split:` + 2 s |
| **primeiro passo** | **70** | **20-21** |

O save do harness já entra direto no mundo: o `PAD_SCRIPT` antigo, com CROSS fixo aos 45-85 s, saiu.
Ele apertava X no P1 (pulo) no meio dos passos. Se um save parar numa tela de título,
`fs_wait_world` aperta CROSS no P1 a cada 3 s a partir de 40 s. Os 0-8 s iniciais (telas de carga
antes do filme) ficaram como estão.

## Variáveis (só para teste)

| Variável | Onde | O que faz | Padrão do jogador |
|---|---|---|---|
| `PS3_SKIP_LAUNCHER=1` | `ui.cpp` | vai direto ao jogo, sem a janela do launcher | launcher |
| `PS3RECOMP_TEST_SKIP_MOVIES=splash_` | fork `runtime/ppu/ppu_fs.cpp` (`cellFsOpen`) | arquivo cujo caminho contém um dos trechos (separados por vírgula) responde ENOENT; o jogo pula o filme. Linha `[fs] test: '...' hidden` | nada é escondido |
| `PS3RECOMP_COOP_SPAWN_DELAY_MS` | `coop.c` `puppet_tick` | espera entre o herói e o spawn do P2 (teste: 4000; 3000 medido sem problema) | 30000 |
| `PS3RECOMP_COOP_SKILLS_DELAY_MS` | `coop.c` `puppet_tick` | espera entre o spawn e habilidades/pad/view2 do P2 (teste: 1000) | 5000 |
| `PS3RECOMP_FPS_LIMIT=0` | já existia | sem limite de fps, também nas telas de carga | `settings.ini` |
| `PS3RECOMP_TEST_FAST=1` | marca | indica que a execução é de teste | — |

Os dois `coop.c` logam o valor quando setados (`[coop] test: ...`).

## `work/tests/lib_fast_start.sh`

Biblioteca para qualquer agente:

```bash
. "$(dirname "$(readlink -f "$0")")/lib_fast_start.sh"
fs_guard || exit 2      # nunca junto do work/play.sh; no máximo 2 jogos na máquina (FS_MAX_GAMES)
fs_new_run meu_teste    # $FS_OUT próprio, cópia própria do save, $FS_LOG, pads $FS_PAD1 / $FS_PAD2
fs_env                  # as variáveis acima (cada uma pode ser sobrescrita pelo chamador)
fs_launch PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1
fs_wait_world 200       # herói criado e quadros do mundo
fs_wait 'view2: start' 120
# ... passos ...
fs_stop                 # encerra só o jogo desta execução e imprime as fases
```

- `$FS_OUT/marks.txt` guarda, em segundos desde o launch, a primeira vez de cada fase: `window`,
  `pipelines`, `splash_movie`, `hero`, `world_frames`, `coop_gate`, `p2_spawned`, `view2`, `split_frames`.
- `fs_report` também aponta `<log>.crash.txt` se houve crash.
- Medição de FPS/desempenho roda sozinha: `flock -x /tmp/infamous-perf.lock`. Testes funcionais usam
  `flock -s`, como faz o `coop_ui_test.sh`.

## Scripts

- `work/tests/fast_start_probe.sh`: só mede launch → pronto (co-op em tela dividida) e encerra.
- `work/tests/coop_ui_test.sh`: casos de co-op (`CASES=pause|map|power|power1|ping|p2powers|hurt`; `p2powers` com `P2_POWERS=fire|ice|cole`, docs/coop/P2_POWERS.md; `hurt` com `FILL2=0|1`, docs/coop/SPLIT_UI.md §16), já com a
  partida rápida.
EOF
echo ok
## Pendência

O `PS3RECOMP_TEST_SKIP_MOVIES` está commitado no fork (`~/tools/ps3recomp-infamous` 4454c12,
`runtime/ppu/ppu_fs.cpp`), mas **não** foi para `work/patches/ps3recomp.patch`. Regenerar o patch agora
(`scripts/make_patch.sh`) mudaria trechos de outros agentes que estão no fork sem commit (remaster, vídeo).
Quem regenerar o patch depois leva isso junto. Sem a variável, nada muda.
