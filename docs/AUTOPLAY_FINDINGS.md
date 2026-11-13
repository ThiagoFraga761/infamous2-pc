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

---

# Rodada 2 (13/11, 06:54–08:12): build com as correções do commit 83968f2

Pedido: duas sessões co-op de 30 min no build atual (binário de 06:53), forçando morte do P2 na
água, os dois atirando e o mapa do P1 abrindo/fechando sempre; confirmar sem crash/travamento; listar
toda linha `[coop] relax ... cut` e `[coop] rumble pattern ... ended` com as entradas de 60 s e o log
ao redor; conferir os achados 3–5.

## Mudanças no bot para esta rodada

- `--profile stress`: mapa do P1 3× mais frequente; ações conjuntas a cada 35–90 s com peso para
  `both_fight` (os dois atirando), `map_fight` (P1 abre/fecha o mapa 3–6 vezes enquanto o P2 luta) e
  `p2_water` (o P2 é guiado até o rio do píer, (−69300, −6700), pela própria câmera: `view2 eye` →
  `clone` dá a frente da câmera; o sinal do giro é aprendido pela distância; parado = sobe/contorna;
  dentro d'água continua andando até cair).
- `--env PS3RECOMP_COOP_LEASH=40000` nas duas sessões: com a coleira de 80 m do jogador o P2 é puxado
  de volta antes de chegar ao rio (145 m do spawn). Única diferença de configuração para o jogador.
- Cada linha de guarda vira uma falha com `inputs.jsonl` (60 s antes) e `log_context.txt` (300 linhas
  antes e 300 depois, escrito 20 s depois; a linha da guarda marcada com `=>`).
- Parser: o mapa do P1 agora loga `opened outside menu2 by P1`; o mapa do P2, `P2's SELECT: map 703
  opened for P2`; um fechamento encerra o menu para os dois (antes, um P2 que "entrava" no mapa aberto
  do P1 ficava aberto no estado do bot, o que gerou um `menu_wont_close` falso na sessão A);
  menu pausante sem dono (`owner unclear, left to the game`) aberto por mais de 8 s → os dois apertam
  CIRCLE; mais de 60 s → falha `unowned_menu_stuck`.

## Sessões

| sessão | seed | mundo rodando | crash | travamento | P2 down | linhas de guarda | pasta (`work/runs/`) |
|---|---|---|---|---|---|---|---|
| A | 41 | 29,5 min | 0 | 0 | 2 (1 no rio) | rumble 8, relax 0 | `autoplay_coop_20261113_065733` |
| B (1ª tentativa, parada aos 13 min) | 57 | 12,8 min | 0 | 0 | 0 | rumble 8, relax 0 | `autoplay_coop_20261113_072741` |
| B | 58 | 29,5 min | 0 | 0 | 4 (2 no rio, 1 no ar) | rumble 8, relax 0 | `autoplay_coop_20261113_074102` |

A 1ª tentativa de B foi parada porque o P2 ficou preso para sempre no pad nulo (achado 7 abaixo);
o bot ganhou a reação ao menu sem dono e B rodou de novo com outra seed. Mais uma tentativa curta de A
(`autoplay_coop_20261113_065454`, 3 min) foi parada para melhorar o caminho até o rio.

FPS (B): p50 58,7, p5 46,1, mínimo 43,7; pior quadro 55 ms. Memória: A 821 → 853 MB, B 827 → 853 MB
em 28 min (mesma subida lenta de antes).

**Nenhum crash e nenhum travamento** em 72 min de mundo rodando, com 6 mortes do P2 (3 claramente na água do
rio), 140 SELECT do P1 (44 ações de mapa + 9 `map_fight`) e 12 `both_fight`.

## Linhas de guarda

**`relax 0x00254ACC ... cut`: nenhuma** nas três execuções, inclusive nas 3 mortes na água
(`P2 down (gun death state)` em (−66109, −5681, −119), (−68118, −7882, −435), (−69004, −7860, −842)).
O cenário do crash de 13/11 (morte na água seguida de teleporte) não voltou a causar recursão.

**`rumble pattern ... would loop forever: ended`: 24 linhas** (8 em cada execução — o jogo só imprime
as 8 primeiras de cada execução, então o número real é maior). Todas com a mesma forma:

```
[coop] rumble pattern 0x40125950 (1074944368 steps, cycle 0 ticks) on 0x00A05F34 would loop forever: ended
[coop] rumble pattern 0x40125970 (1074944400 steps, cycle 0 ticks) on 0x00A05F34 would loop forever: ended
```

Leitura **[log]**: só duas tabelas (`0x40125950`, `0x40125970`) e só dois objetos (`0x00A05F34`,
`0x00A065C4`). O "número de passos" é sempre **a própria tabela + 0x20** (`1074944368 = 0x40125970 =
0x40125950 + 0x20`; `1074944400 = 0x40125990 = 0x40125970 + 0x20`): a primeira palavra da tabela é um
ponteiro, não uma contagem. **[guess]** a guarda está lendo o layout errado e encerra padrões normais
de vibração (ela dispara 76 s depois do mundo carregar, a cada poucos minutos, quase sempre com o P1
atirando com L1+R1 ou aterrissando de um pulo — os eventos normais de vibração). Ou seja, estas linhas
**não** são evidência do laço de 13/11; efeito colateral provável: a vibração desses padrões é cortada.
Vale conferir o layout (`[tab+0]` → entradas em `tab+0x20`?) antes de usar a guarda como sinal.

| sessão | t (s) | tabela | objeto | P1 (últimas entradas) | P2 | evidência (`failures/…`, com `inputs.jsonl` e `log_context.txt`) |
|---|---|---|---|---|---|---|
| 065733 | 76 | `0x40125970` | `0x00A05F34` | L1 RX=81 → L1 R1 RX=81 | LX=95 LY=4 | `failures/001_guard_rumble_ended` |
| 065733 | 84 | `0x40125950` | `0x00A05F34` | L1 RX=116 → (solto) | LX=1 LY=136 | `failures/002_guard_rumble_ended` |
| 065733 | 108 | `0x40125950` | `0x00A05F34` | L1 R1 RX=102 → L1 RX=102 | LX=105 LY=2 | `failures/003_guard_rumble_ended` |
| 065733 | 210 | `0x40125950` | `0x00A065C4` | L1 RX=101 → L1 R1 RX=101 | LX=129 LY=255 | `failures/004_guard_rumble_ended` |
| 065733 | 278 | `0x40125950` | `0x00A05F34` | CROSS LX=207 LY=28 → LX=207 LY=28 | LX=48 LY=227 | `failures/005_guard_rumble_ended` |
| 065733 | 369 | `0x40125950` | `0x00A065C4` | CROSS LX=247 LY=171 → LX=247 LY=171 | LX=8 LY=84 | `failures/006_guard_rumble_ended` |
| 065733 | 417 | `0x40125950` | `0x00A065C4` | LX=172 → L3 | LX=160 LY=4 | `failures/007_guard_rumble_ended` |
| 065733 | 442 | `0x40125970` | `0x00A05F34` | L1 RX=111 → (solto) | LX=146 LY=1 | `failures/008_guard_rumble_ended` |
| 074102 | 218 | `0x40125950` | `0x00A05F34` | LX=4 LY=99 → LX=1 LY=139 | L1 RX=83 | `failures/001_guard_rumble_ended` |
| 074102 | 312 | `0x40125950` | `0x00A05F34` | SELECT → (solto) | LX=52 LY=139 RX=59 RY=120 | `failures/002_guard_rumble_ended` |
| 074102 | 377 | `0x40125950` | `0x00A05F34` | LX=138 LY=0 → CROSS LX=138 LY=0 | LX=248 LY=167 | `failures/003_guard_rumble_ended` |
| 074102 | 394 | `0x40125950` | `0x00A065C4` | CROSS LX=52 LY=138 → LX=52 LY=138 | CROSS LX=239 LY=66 | `failures/004_guard_rumble_ended` |
| 074102 | 397 | `0x40125950` | `0x00A05F34` | LX=52 LY=138 → L1 RX=85 | LX=254 LY=133 | `failures/005_guard_rumble_ended` |
| 074102 | 438 | `0x40125950` | `0x00A065C4` | CROSS LX=97 LY=3 → LX=97 LY=3 | LX=149 LY=1 | `failures/006_guard_rumble_ended` |
| 074102 | 513 | `0x40125950` | `0x00A05F34` | L1 RX=168 → (solto) | CROSS LX=145 LY=254 | `failures/007_guard_rumble_ended` |
| 074102 | 634 | `0x40125950` | `0x00A05F34` | L1 RX=157 → LX=149 LY=167 | CROSS LX=10 LY=78 | `failures/008_guard_rumble_ended` |

(A 1ª tentativa de B tem mais 8 iguais em `autoplay_coop_20261113_072741/failures/00[1-8]_guard_rumble_ended`.)

## Achados 3–5 de novo

| achado | resultado |
|---|---|
| 3. Travamento em `func_002D2150` depois de fechar o mapa / com os dois atirando | **não voltou**: 140 SELECT do P1, 9 `map_fight`, 12 `both_fight`, nenhum log parado, pior quadro 55 ms (B). Como a guarda dispara em padrões normais (acima), não dá para dizer pelo log se ela evitou um laço real |
| 4. Destrava teleporta quem escala | **corrigido no que importa**: 5 (A) e 8 (B) teleportes em 30 min, todos com 6 s sem mover em 3D (antes: 16 em 25 min com 3 s). Os que restam são o P2 empurrando parede por 6 s no caminho guiado até o rio — artefato do bot |
| 5. SELECT do P2 não abre o mapa | **corrigido**: 8 `P2's SELECT: map 703 opened for P2` em A (11 SELECT, os outros fecham) e 8 em B (19 SELECT) |
| 6. Mapa do P1 vira pausa global | o mapa do P1 não teve mais `owner unclear` (o dono agora é quem segura SELECT). O caso que sobrou é outro: achado 7 |

## Achados novos

### 7. Página de poderes aberta de dentro da pausa fica sem dono: pausa global e P2 preso no pad nulo

**[log]** 1ª tentativa de B (`autoplay_coop_20261113_072741/failures/009_p2_null_pad`): P1 e P2 com a
pausa (688) aberta (`both want the pause`); o P2 aperta BAIXO e START dentro dela; abre o 691 (a tela
de poderes/XP, tela cheia — `shot_036176.png`):

```
[coop] menu2: pausing CMenu 691 0x49308CB0 opened outside menu2, pads +1C 0x00000000 / 0x00000000: owner unclear, left to the game
```

Daí em diante o P2 fica com `clone +2B4 0x00A065F0` (pad nulo), `pad1 focus 0x00A065B4`, até o fim da
execução (mais de 3 min; nenhum fechamento do 691 no log); o P1 segue jogando. Na sessão A
(`failures/010_world_paused`) o mesmo caminho (P2 aperta CROSS dentro da sua pausa → 691 sem dono,
depois `pausing CMenu 688 ... owner unclear`) parou o mundo dos dois (`hero1 vf83 0`) por 16 amostras.

Entradas: `docs/autoplay/repro_powers_page_from_pause_p2_null_pad.jsonl` e
`docs/autoplay/repro_unowned_pause_menu_world_paused.jsonl`. Repro manual: os dois na pausa, P2 desce
até "Poderes" e confirma. **Bug real (co-op)**: um menu aberto *de dentro* de um menu com dono deveria
herdar o dono (o 691 abre com os dois pads soltos, por isso a regra de "quem segura o botão" não acha
ninguém).

### 8. P2 lançado ao céu depois de dois "put back" seguidos

**[log]** B (`autoplay_coop_20261113_074102`, `p2_sky_context.txt`): o P2 cai de um telhado longe
do P1; a coleira o põe de volta duas vezes em 1 s, a segunda abaixo do chão sem chão achado:

```
[coop] stream: clone was 3260 cm away (dz -851), put back beside the hero -> z 1152 ground 0x00000000
[coop] stream: clone was 1022 cm away (dz -936), put back beside the hero -> z -10 ground 0x00000000
[coop] view2 eye ... clone (-43051,-9638,3903)
[coop] view2 eye ... clone (-43353,-9290,17604)
[coop] view2 eye ... clone (-43701,-9248,29672)
[coop] view2 eye ... clone (-44052,-9213,40331)
[coop] P2 down (gun death state ...)
```

O corpo sobe 400 m em ~6 s e morre. **[guess]** posto dentro da geometria (z −10, sem chão), a
física o ejeta para cima. Entradas: `docs/autoplay/repro_p2_putback_launched_into_sky.jsonl` (60 s antes
da morte). **Bug real (co-op)**, uma vez em 72 min.

## Artefatos do bot nesta rodada

| o que | por quê |
|---|---|
| `menu_wont_close` (A, `009`) | o P2 "entrou" no mapa já aberto do P1; o fechamento veio como `of P1 closed` e o bot não tirava o mapa do P2; corrigido |
| teleportes do destrava em B | o P2 guiado até o rio empurra parede por 6 s; o destrava faz o que deve |
| coleira em 400 m | a sessão usa `PS3RECOMP_COOP_LEASH=40000` para o P2 chegar ao rio; com a coleira do jogador o achado 8 pode ser mais ou menos frequente |
