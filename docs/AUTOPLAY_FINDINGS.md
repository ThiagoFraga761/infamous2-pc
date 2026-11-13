# Bot de autoplay — achados (13/11/2026)

Bot: `work/tests/autoplay.py` (+ `work/tests/autoplay.sh`). Ele joga sozinho por sessões longas, com uma
cópia do save, controlando o P1 (`PS3_PAD_FILE`) e, no co-op, o P2 (`PS3RECOMP_COOP_P2_FILE`). Reage
ao log ao vivo e registra cada falha numa pasta com o fim do log, as últimas capturas de tela e as
entradas dos últimos 60 s, que dá para reproduzir com `--replay`.

```
work/tests/autoplay.sh solo 25                 # 25 min, só o P1
work/tests/autoplay.sh coop 25 --seed 7        # tela dividida, P1 + P2 (clone)
work/tests/autoplay.py --mode coop --minutes 4 --replay docs/autoplay/repro_p2_unstick_climbing.jsonl
```

Saída: `work/runs/autoplay_<modo>_<hora>/report.md` (duração, falhas por tipo com o caminho da
evidência, distribuição de fps, frametime, curva de memória, eventos do log, o que o bot fez),
`failures/NNN_<tipo>/` (`log_tail.txt`, `inputs.jsonl`, PNGs, `stacks.txt` e dumps de stall no caso de
travamento, `crash.txt` se existir) e `trace.jsonl` (todas as mudanças de controle, em segundos desde o
mundo carregar).

Marcas: **[log]** = visto no log da sessão; **[core]** = lido no coredump; **[repro]** = reproduzido pelo
replay; **[code]** = lido no código; **[guess]** = hipótese.

## Sessões

| sessão | modo | duração com o mundo rodando | falhas | pasta (`work/runs/`) |
|---|---|---|---|---|
| teste curto | co-op | 2 min | 1 travamento | `autoplay_smoke_coop` |
| 1 | solo, seed 11 | 24,4 min | nenhuma | `autoplay_solo_20261113_044630` |
| 2 | co-op, seed 21 | 24,5 min | nenhuma pelos detectores; 16 teleportes do destrava | `autoplay_coop_20261113_052403` |
| 3 | co-op, seed 33 | 15,5 min (3 execuções) | 1 crash, 1 travamento | `autoplay_coop_20261113_055858` |

FPS com o mundo rodando (amostras de 10 s): solo p50 59,7 / p5 53,4; co-op p50 56,0–57,7 / p5 45–48.
Memória: solo 807 → 847 MB em 23 min, co-op 821 → 847 MB em 23 min (sobe ~1,5 MB/min sem
estabilizar; abaixo do alarme de 300 MB/10 min; vale uma sessão de 2 h para ver se para).

## 1. Crash no co-op: estouro da pilha do host no tick da arma, depois de o P2 morrer na água

**[log]** `autoplay_coop_20261113_055858/launch_01`: o P2 cai no rio perto do píer (z −411),
`P2's gun asked for state 17 (death) ... hit points -1.0: refused`, `P2 down (gun death state) ... respawn
beside P1 in 2000 ms`, dois `clone was 6152 cm away ... put back beside the hero`, `P2 has ground again`;
14 s depois o processo morre com SIGSEGV e **sem `crash.txt`**.

**[core]** `coredumpctl` PID 441860 (13/11 06:02:22): thread principal com **47 551 quadros**, `rsp`
exatamente no limite da pilha, falha num `push` na entrada de `func_002545F0`. Caminho:

```
main → ppu_run → ... → func_001768B8 (tick da arma) → on_gun_tick (coop.c) → coop_call_addr
  → func_001768B8 → func_0016C38C → func_0021D5B4 → func_00257D78 → func_00257068
  → func_00254ACC → func_00254ACC → ... (≈47 500 vezes) → func_002548F4 → func_00640E78 → func_002545F0
```

`func_00254ACC` é um percurso recursivo de árvore (chama a si mesma e `func_002548F4`). Profundidade
dessas não existe numa árvore sã: **[guess]** um ciclo na estrutura que a arma percorre, criado pela
morte recusada do P2 (estado 17 negado + recarga de vida + teleporte). O binário foi recompilado às
06:00 por outro agente; os nomes do backtrace vêm do binário novo, mas a cadeia é coerente (termina em
`main`/`ppu_run`, `on_gun_tick` no meio).

Replay das entradas (`docs/autoplay/repro_p2_water_death_crash.jsonl`, 190 s desde o mundo) **não**
reproduziu: o P2 tomou outro caminho (a física não é determinística entre execuções) e não morreu.
Repro manual: co-op em tela dividida, levar o P2 até a água do píer a oeste do spawn
(≈ −68 900, −6 400) e deixá-lo morrer; esperar ~15 s atirando com os dois.

**Bug real (co-op)**. Dono: `coop.c` (morte do P2 / `on_gun_tick`).

## 2. Relatório de crash não sai num estouro de pilha

**[code]** `work/port/crash_report.cpp:287` registra o handler com `SA_ONSTACK`, mas ninguém chama
`sigaltstack` (nem `work/port` nem o runtime). No estouro da pilha (achado 1) o kernel não tem onde
rodar o handler e mata o processo direto: nada de `<log>.crash.txt`. Correção: `sigaltstack` de
64 KB na thread principal (e nas threads PPU) antes de instalar o handler. **Bug real (ferramenta)**.

## 3. Travamento: thread principal presa num laço em `func_002D2150`

**[log]** `autoplay_coop_20261113_055858/launch_02`, 264 s após o mundo: o P1 abre e fecha o mapa
(SELECT, menu 703, 3,3 s), o P2 está a 43 m dando socos (SQUARE); 1,5 s depois o log para. Nenhuma
linha por 30 s, `[stall] no frame for 2500 ms`, frametime de 10 045 ms.

**[log: `failures/002_hang/stacks.txt` e `stall-1.stacks`]** nas duas capturas (2,5 s e 30 s) a
thread principal está em `func_002D2150 ← func_0018B724 ← func_0018C2D8 ← func_001DB544` sem nada
acima: laço dentro de `func_002D2150` (0x3C4 bytes, chama `func_002D122C`/`func_002D1338`/...). SPUs
ociosos, FIFO do RSX drenado. **[guess]** mesma família do achado 1: uma lista que virou ciclo.

O teste curto (`autoplay_smoke_coop`) travou do mesmo jeito (log parado, SPUs ociosos, GCM drenado,
sem pilha porque a pasta de stalls não existia ainda), 58 s após o mundo, com os dois mirando (L1) e
atirando (R1) ao mesmo tempo e o P2 num telhado. Replay das entradas desse caso
(`docs/autoplay/repro_hang_both_fire.jsonl`) **não** reproduziu.

Entradas do segundo caso: `docs/autoplay/repro_hang_after_p1_map.jsonl` (60 s, os últimos 30 já com o
jogo parado). **Bug real**, causa não isolada; próximo passo: `PS3_SCTRACE`/dump do objeto que
`func_002D2150` percorre na hora do travamento.

## 4. Destrava do P2 teleporta quem está escalando

**[log]** sessão 2: as 16 linhas `P2 stuck` (o log para de imprimir em 16) são todas `(no ground)`,
com `+2B4` no pad real (`0x00A05F60`) e z entre 52 e 2564: o P2 estava pendurado/escalando parede (ou no ar) com o
stick empurrado e foi jogado para o lado do P1. **[code]** `clone_unstick_tick` (`coop.c:1940`) usa
metade do tempo (3 s) quando não há chão (`+0x390 == 0`), regra feita para o corpo enterrado de 12/11,
mas escalar também não tem chão.

**[repro]** `docs/autoplay/repro_p2_unstick_climbing.jsonl` (9 s a partir do mundo carregado, P2 anda
em diagonal e pula numa parede perto do spawn): no replay saiu
`P2 stuck: stick -0.84,0.54 for 3000 ms at (-54929,-11755,350) without moving (no ground)` — o
original foi em (−54752, −11695, 316).

```
work/tests/autoplay.py --mode coop --minutes 3 --replay docs/autoplay/repro_p2_unstick_climbing.jsonl
```

**Bug real (co-op, jogabilidade)**: separar "sem chão porque está numa parede" (estado de escalada do
herói) de "enterrado" antes de teleportar.

## 5. SELECT do P2 não abre o mapa

**[log]** sessões 2 e 3: 19 SELECT do P2, **0** mapas abertos (nenhuma linha `menu trace`/`703` do P2);
os 33 SELECT do P1 abriram 17 mapas (os demais fecharam o mapa). O mapa por jogador (SPLIT_UI.md §11.1)
só cobre o P1. **Lacuna real** (co-op).

## 6. Mapa do P1 vira pausa global quando o P2 está apertando algo

**[log]** 3 de 20 aberturas do 703: `opened outside menu2, pads +1C 0x00002000 / 0x00001000: owner
unclear, left to the game` → o mundo para para os dois. Acontece sempre que o P2 está com qualquer
botão pressionado no quadro em que o P1 aperta SELECT — comum jogando de verdade. Melhor usar a borda
de SELECT (bit 0x0001 que acabou de descer) em vez de "algum botão no pad". **Bug real (menor)**.

## Artefatos do bot (não são bugs do jogo)

| o que | por quê |
|---|---|
| menu 691 aberto 15–23 s, 15 fechamentos por reação | o d-pad DIREITA abre o 691 (pausa de poderes); o bot não esperava e fechou pela reação. Fecha normal com CIRCLE |
| `menu_wont_close` no replay do crash | no replay o bot só toca o trace, sem reação; corrigido (replay não roda essa checagem) |
| 105 `clone was N cm away, put back beside the hero` numa sessão | coleira do co-op quando o bot afasta os dois (`apart`, `p2_far`), funcionando como projetado |
| `swapchain_timeout` (50 no primeiro teste) | janela do jogo em outro workspace do niri; o teto de 100 ms segura (STABILITY.md §1) |
| `boot_timeout` na 1ª tentativa solo | o bot esperava `CHero ctor`, que só o co-op imprime; corrigido (solo espera 2 amostras com mundo) |

## Limites do bot

- Solo não tem posição do herói no log: "parado" é detectado por captura de tela igual com o stick
  empurrado, mais fraco que o do co-op.
- O replay reproduz o que depende pouco de tempo (achado 4); o que depende de física/IA (1, 3) diverge.
- O binário foi recompilado por outros agentes durante as sessões (04:23, 05:19, 05:45, 06:00); cada
  `report.md` registra o horário do binário.
