# UI por jogador: HUD, pausa e o que aparecia repetido

Relato (Thiago, 12/11/2026): "o HUD não é separado; muitas coisas que eu faço, até pausar, pausa para os
2; tá tudo repetindo". Fontes: leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, tabela de
vtables lida do ELF), `work/port/coop.c` e os logs `work/runs/play-20261112-*.log`. **O jogo não estava
rodando**: nada aqui foi medido ao vivo depois da mudança. As linhas de log da seção 5 decidem o que
falta.

Marcas: **[code]** = li a instrução; **[log]** = visto num log de hoje; **[guess]** = hipótese, com o
que decide.

---

## 0. Resumo

1. **Por que "tudo repetindo"**: o clone sai do `CHeroSite` do herói 1, e o container dele (C2) traz
   cópia de tudo que o container do herói (C1) tem: **79 `CUno`** (o HUD inteiro: medidores, prompts,
   mapa, contadores), 23 `CTextBox`, 23 `CFill` (preenchimentos de tela, DOF/blur), um `CRadio`,
   câmeras **[log: contagem de classes do site spawn, `play-20261112-195919.log`]**. Os dois HUDs eram
   desenhados em todo quadro, um em cima do outro: as duas metades mostravam o mesmo (o último a
   desenhar) e todo prompt/popup saía duas vezes. O `CRadio` do C2 tocava toda fala de rádio de novo.
2. **HUD por jogador (hud2)**: o portão é o desenho por widget e por view (`CUno::vf43`, já usado pelo
   menu2). Widget do C2 só na view do P2; widget do C1 sai da view do P2 assim que um widget da mesma
   classe do C2 foi desenhado (o que o C2 não tiver continua nas duas). Widgets do nível (missão,
   história) ficam nas duas. Os scripts do C2 já recebem o P2 quando pedem "o herói" (nativo 0x9AF,
   `on_get_hero`), então o HUD do C2 segue o P2: mapa, ícones, prompts.
3. **Medidores**: `CDamageMeter`/`CMagicMeter` leem o herói em `+0x320`; `CMeleeComboMeter` lê o global
   `0xA011A4` **[code]**. Medidor do C2 com `+0x320` = herói 1 ou 0 passa a apontar o clone. Se o C2 não
   tiver medidor daquela classe, o do C1 mostra o P2 nos quadros do P2 (herói trocado no update e estado
   da barra `CAnimationMeter +0x1A0..+0x1CF` guardado por jogador, trocado a cada quadro).
4. **Pausa por jogador**: START abre o menu 688 pelo `CHero::vf83` do herói **daquele pad** **[code]**.
   Agora o menu de pausa (e tudo que ele abre: mapa, opções, 691) é do jogador que apertou: só na view
   dele, só o pad dele navega, e o mundo **não para**. O mundo para (relógio slot 3 = 0 e pausa de som,
   como a pausa do jogo) só quando os dois estão num menu que pausaria, ou quando um aperta START com o
   menu de pausa do outro aberto ("os dois querem pausar"). `PS3RECOMP_COOP_PAUSE=global` devolve a pausa
   clássica (global, nas duas views).
5. **Rádio**: o `CRadio` do C2 nasce com `VOLUME` (+0xB0) = 0. O rádio toca uma vez, pelo do herói 1.

---

## 1. Quem lê o quê (estático)

| Peça | Leitura | Marca |
|---|---|---|
| `CDamageMeter` update `func_0042A090(meter, snap)` (vf80 = `li r4,0; b`) | `hero = [m+0x320]`; `bar = [m+0x31C]` (`CAnimationMeter`); GOAL `bar+0x1C4` = clamp(`[0x948780]` − `hero+0x7C0`); com snap também CURRENT `+0x1C0` | code |
| `CMagicMeter::vf80` 0x4299EC | `hero+0x1F40` (MAX_MAGIC_POINTS) e `hero+0x1F38` → `bar+0x1C0/+0x1C4` | code |
| `CMeleeComboMeter` update `func_00429CDC` | global `0xA011A4`, `CHero::get_MAX_MELEE_COMBO`, `get_IS_MELEE_ULTRA_AVAILABLE` | code |
| Chamada dos updates | `CLiveMeter::vf77` põe `meter+0x314` na lista de update por quadro `0xA331CC` (contagem `0xA331D0`); o sub-objeto `@0x314::vf2` = `vf80` | code |
| `CAnimationMeter` (classe 264) | `+0x1A0` GOAL_SMOOTHING (16 B), `+0x1B0` VALUE_RANGE, `+0x1C0` CURRENT, `+0x1C4` GOAL, `+0x1C8` flag | code |
| `CMapDisplay` | `VIEW_CENTER +0x320`, `VIEW_HEADING +0x334`, `IS_MINIMAP` = `+0x34C == 1`; centro e rumo vêm de script (setters `kind 0x12`) | code |
| HP do herói | `MAX_HIT_POINTS +0x7BC`, HP `+0x7C0`, morto se `+0x7C0 <= [+0x7D0].x` (`get_SHOULD_BE_DEAD`) | code |
| Pausa | `CHero::vf83`: `IS_PAUSE_ENABLED +0x1F06` e `func_0018932C([hero+0x2B4], 0x1000)` → `func_001BADB8(688, -1)` em 0x14DA38; `vt_008DED60::vf1` (0x189F74): o mesmo com o pad em `[this+4]` | code |
| Pausa do menu | `func_001B8C94` (dentro do `CMenu::vf77` com `IS_PAUSE_MENU`): slot 3 = 0 (se `[[0xA251E0+0x10]+0x1C] <= 0`), `func_00316C78(0xA251E0, 7)`, `pad[joyid]->vf1`, `func_0018A3FC(0xA26C80,-1,0)`, fundo `[0xA08350]` vcall #75, contadores `0xA08354/58`; o inverso é `func_001B89B0` | code |

---

## 2. O que foi implementado (`work/port/coop.c`)

### 2.1 HUD (`PS3RECOMP_COOP_HUD2`, ligado com `PUPPET=1 CLONE=1`; `=0` desliga)

| Peça | Como |
|---|---|
| mundo do widget | `hud_world(o)`: sobe a cadeia de pais (`+0x1C`, 12 níveis); o primeiro com `[[p+0x18]+0x1C]` = C2 → 2, = C1 → 1; marca se algum é `CMenu`. Cache de 2048 entradas (objeto + vtable), zerado quando C1/C2 mudam |
| portão | `on_uno_draw` (gancho de `CUno::vf43` 0x426A70): primeiro o dono do menu (menu2); depois, fora de menus: mundo 2 só na view do P2 (registra a vtable em `seen2`); mundo 1 fora da view do P2 se a vtable está em `seen2`. Com uma view só (sem split e sem stream), o C2 não é desenhado |
| medidores | ganchos em 0x42A090, 0x4299EC, 0x429CDC (`on_meter`): mundo 2 → `+0x320` = clone (ou o global trocado, no combo); mundo 1 sem cópia no C2 → herói trocado quando o próximo quadro é do P2 |
| estado por jogador | `hud_flip(next)` no fim do driver de render (`on_render_driver`): para cada medidor rastreado, guarda `bar+0x1A0..+0x1CF` do jogador atual e carrega o do próximo; volta ao P1 quando a alternância para |
| rádio | `make_site_clone`: `CRadio` (vt 0x8E0290) do C2 com `VOLUME = 0` |

### 2.2 Menus e pausa (`PS3RECOMP_COOP_MENU2`, extensão do SPLIT_MENU.md)

| Peça | Como |
|---|---|
| entradas | `g_m2[8]`, uma por `CMenu` com dono (era 2 fixas, 690/691). Registro em `e->rec` |
| quem abriu | `m2_opener`: gun (`t_gun_owner`), `CHero::vf83` (lr 0x14DA3C, herói em r31), `vt_008DED60::vf1` (lr 0x189FAC, pad visto por `on_pad_start` no 0x189F74), ou script de um menu com dono |
| clone pode pausar | `on_tick_hero`: `IS_PAUSE_ENABLED` (+0x1F06) do clone = o do herói 1 |
| menus abertos de dentro | `on_cmenu_activate`: `CMenu` ativado pelo script de um menu com dono (`PUSH_MENU`, `SWITCH_TO_MENU`, mapa/opções) ou submenu com `IS_PAUSE_MENU` vira entrada do mesmo dono, com `IS_PAUSE_MENU` zerado |
| pad | `joyid = dono-1` também no menu de topo com `joyid -1` (antes só 0/1) |
| outro jogador | pede o mesmo menu aberto: recusado; se é menu de pausa, vira "os dois querem pausar" (`joined`): o mundo para e o menu aparece nas duas views até fechar |
| pausa real | `m2_pause_eval` (uma vez por quadro, thread do jogo): os dois com menu que pausaria (`IS_PAUSE_MENU` original) ou `joined` → `func_00084A90(CLOCK, 3, 0)` e `func_00316C78(0xA251E0, 7)`; ao sair, slot 3 = valor do jogo e `func_00316A9C` |
| relógio (H6) | `on_clock_slot` só troca escrita **do menu com dono** (nativo 0x948 em lr 0x4D1C0 com `script_self` debaixo do menu, ou o slot 14 da gun do dono no menu de poderes), e troca pelo último valor que **o resto do jogo** pediu naquele slot (`g_clk_other`), não por 1.0. Toda outra escrita passa e vira esse valor. Ao fechar o último menu, os slots trocados recebem de volta o valor do jogo |
| clássico | `PS3RECOMP_COOP_PAUSE=global`: só 690/691 têm dono; o resto é do jogo |

### 2.3 Itens do BUG_HUNT.md resolvidos aqui

| Item | Mudança |
|---|---|
| H1 morte do P2 | ganchos: `func_0016D36C` (estado da gun) com estado 17 no clone → recusado; `func_003454E8` (DIE_IMMEDIATE) no clone → recusado; `CHero::vf49` (0x14BB94) no clone roda o corpo e, com HP no limiar, põe o P2 "caído". Caído: HP = máximo, sem dano, e após `PS3RECOMP_COOP_RESPAWN_MS` (2000) volta ao lado do P1 (`place_clone`). Piso de HP também por quadro (`clone_down_tick`) |
| H2 | `on_claim_pad` bloqueia só `r4 == 0`; a liberação (-1) passa |
| H3 | `clone_forget` (reset de mundo) guarda v2/cam2/C2 para `coop_teardown` no próximo tick da thread do jogo: `set_joyid(v2,-1)` (ou lista do pad 1 esvaziada se v2 sumiu), devolve o +1 de ref, UNSPAWN de cam2 e v2. Já no reset, o sujeito do cam2 vira 0 (não aponta o clone morto) |
| H4 | `hero_swap_call`: troca do global só na thread do jogo, restaura só se a chamada não mexeu (ou deixou o clone); `on_get_hero`, `swap_owner_call` e o medidor de combo usam |
| H5 | clone sem vtable num mundo que segue: `clone_forget` + co-op desligado até o próximo mundo (sem segundo clone) |
| H6 | ver relógio acima |
| M1 | `clone_forget` põe o loadout do P1 de volta em S antes de tudo |
| M2 | `coop_teardown` solta a ref do C2 (`func_001B2624`, ref em `+0xC`) se a vtable ainda é a do spawn e a ref é plausível; `SITE_OUT` zerado |
| M3 | `place_clone` guarda e devolve `t_in_puppet` |
| M4 | `ok()` e vtable do clone antes de ler `+0x378`/`+0x34` |
| L2 | `g_pairs_dropped` zera no reset |

Infra: PROBES novos `0x00189F74`, `0x0042A090`, `0x004299EC`, `0x00429CDC`, `0x0016D36C`,
`0x003454E8` (o 0x14BB94 já estava). `coop_call_addr` ganhou `0x00084A90`, `0x00316C78`, `0x00316A9C`,
`0x0042A090`, `0x004299EC`, `0x00429CDC`, `0x0014BB94`. O observador de dano do BLEED virou parte do
`on_hero_damage`. Relift: `python3 tools/ppu_native_entries.py --recomp src/recomp` (mudou
`ppu_recomp_000/001/002.cpp`).

---

## 3. Dono de cada coisa (auditoria)

| Coisa | Dono | Rota agora |
|---|---|---|
| vida, energia, combo | jogador | C2 → P2; C1 → P1 (ou troca por quadro se o C2 não tiver) |
| ícones de poder, mapa, prompts "aperte X", `CControlPrompt` | jogador | cópia do C2 na view do P2 (scripts do C2 recebem o P2), cópia do C1 na do P1 |
| contadores (`CUiCounter`: XP, fragmentos), karma | global (save único) | o do C2 e o do C1 mostram o mesmo valor; cada um na sua view |
| texto de missão, `CMissionStamp`, `CBriefingBox`, `CDialogBox` do nível | história | fora dos containers: nas duas views |
| menu de poderes 690/691 | quem abriu | menu2 (SPLIT_MENU.md) |
| pausa 688 e o que abre | quem apertou START | menu2/pausa acima |
| rádio `CRadio` | global | só o do C1 toca |
| preenchimento de tela `CFill` (vermelho de dano, DOF, blur, fundo de pausa) | jogador | por view desde §16 (não é `CUno`; o blend do pós-processo deixa de fora os do outro jogador) |
| tremor de câmera | jogador | cada câmera é própria (v1/v2); tremor por câmera **[guess]** |
| vibração | jogador | `cellPad` por porta; não mexido **[guess]**: o pad de cada herói |

---

## 4. Como rodar

```
cd ~/Documentos/ps3infamou/work
PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1 ./coop-stream.sh
```

Teste (5 min): (a) cada metade com a vida/energia do seu herói (P2 leva dano, só a barra de baixo cai);
(b) nenhum prompt duplicado; (c) P1 aperta START: menu só em cima, P2 continua andando, o pad 1 não mexe
no menu; (d) P2 aperta START com o menu do P1 aberto: o mundo para até o P1 fechar; (e) P1 no menu de
pausa e P2 no 691: o mundo para; um sai, volta a andar; (f) P2 cai de um prédio ou morre para inimigos:
2 s depois aparece ao lado do P1, o mundo **não** recarrega; (g) morte do P1 (reload de verdade): split
volta sozinho no mundo novo.

## 5. Linhas esperadas no log

```
[coop] menu2: pause split: START opens the pause menu in the presser's view only and the world goes on; ...
[coop] hud2: on (P2's HUD only in P2's view, hero 1's out of it where P2 has its own; two views)
[coop] site: 1 CRadio of the clone's container muted (VOLUME 0): the radio is heard once, from hero 1's
[coop] hud2: P2's HUD draws a vt 0x008EFFF8 widget (0x........): hero 1's copies of it now only in P1's view
[coop] hud2: P2's meter 0x........ (vt 0x008EFFF8) read hero 1: now reads P2
[coop] hud2: draws/10s kept out of P1's view 2400 (P2's HUD), out of P2's view 2100 (P1's HUD) | P2 widget classes 9 | meters on frame swap 0, swapped updates 0
[coop] menu2: P1 opened menu 688 0x........ (hero START, lr 0x0014DA3C) | ... | IS_PAUSE_MENU 1 (cleared) ... | joyid 0 -> 0 | open 1 | clock scale 1.000 ...
[coop] menu2: CMenu 693 0x........ opened from menu 688 of P1: P1's too (IS_PAUSE_MENU 1, cleared)
[coop] menu2: P2 asked for menu 688 that P1 has open: both want the pause, the world stops until it closes
[coop] menu2: both players asked for the pause: world and sound paused | clock slot 3 0.000, scale 0.000
[coop] menu2: a player left the menus: world and sound run again | clock slot 3 1.000, scale 1.000
[coop] menu2: clock slot 11 0.000 -> 1.000 (menu 691 of P2 asked; the rest of the game's value) lr=0x0004D1C0
[coop] menu2: clock slot 11 back to the game's 1.000 (was 0.000)
[coop] P2's gun asked for state 17 (death) lr=0x........, hit points 0.0: refused
[coop] P2 down (hit points, lr=0x........): hit points 0.0 / 100.0 (dead at 0.0) -> refilled, respawn beside P1 in 2000 ms (downs 1)
[coop] P2 respawned beside P1 (hit points) at (...), hit points 100.0
[coop] teardown (new world): v2 0x........ off pad 1 (pad1 views now 0x00000000), cam2 unspawned, v2 unspawned, C2 0x........ released (ref 1 -> 0)
```

## 6. O que cada linha decide

| Linha / ausência | Leitura |
|---|---|
| nenhum `hud2: P2's HUD draws` | os widgets do C2 não passam no `vf43` ou não são achados por `[[p+0x18]+0x1C]`: logar `hud_world` de 20 widgets desenhados |
| `meters on frame swap` > 0 | o C2 não tem aquele medidor: a troca por quadro está valendo; olhar se a barra treme |
| HUD do P1 ainda na metade do P2 | a classe não tem cópia desenhada no C2 (`P2 widget classes` baixo) |
| `P1 opened menu 688` sem `(cleared)` | o 688 não tem `IS_PAUSE_MENU`: a pausa vem de outro lugar (slot 11 por script?): ver `clock slot` |
| herói do dono anda enquanto navega no menu | o foco do pad (`func_001BA658`) não bloqueia a leitura do herói; ver lacuna 7 |
| `P2 down` seguido de `CHero ctor again` | a morte reinicia o mundo por outro caminho (script do nível checando SHOULD_BE_DEAD, ou evento): ver lacuna 7 |
| `refused` de estado 17 com HP alto | 17 não é só morte: reduzir para "HP no limiar" no `on_gun_state` |
| `teardown ... not released` | a ref do C2 não estava onde se pensava; o vazamento continua (um container por mundo) |

## 7. Lacunas

- **Medido nada** depois da mudança. Tudo em "como" é código; o efeito é **[guess]** até as linhas acima.
- **`CFill`** (vermelho de dano, DOF, blur, fundo de pausa) não é `CUno` e não passa no `vf43`: o do C2
  ainda aparece nas duas metades quando o P2 leva dano. Caminho: achar onde o `CFill` acumula no estado
  de pós-processo e manter um por view (salvar/trocar no driver, como o `hud_flip`).
- **Fundo de pausa / esconder HUD na pausa**: com `IS_PAUSE_MENU` zerado não há desfoque nem HUD
  escondido na view do dono (o mesmo do SPLIT_MENU.md).
- **Herói do dono com o menu aberto**: sem a pausa, se o foco do pad não barra a leitura do herói, o
  herói do dono anda com o direcional do menu. Remédio, se aparecer: zerar o pad lido pelo herói dono
  (`[hero+0x2B4]`) enquanto o menu dele está aberto.
- **Morte do P2**: coberto o que passa por estado 17, DIE_IMMEDIATE e HP. Um script de nível que
  reinicia ao ver o herói morto, ou um evento de morte instantânea que não passe por esses caminhos,
  ainda reinicia o mundo.
- **Um menu por registro**: os dois não podem estar no mesmo menu (688) ao mesmo tempo; o segundo vira
  "os dois querem pausar".
- **Minimapa**: só fica certo se o `CMapDisplay` do C2 existir e o script dele pedir "o herói" (recebe o
  P2). Se não, o do C1 continua nas duas metades (não há troca por quadro para o mapa).
- **Vibração**: não auditada no código; cada herói lê o próprio pad, então o motor deve ser o do pad
  dele **[guess]**.
- **`coop_teardown`** usa UNSPAWN em v2/cam2 fora da lista de render (A4 zerou `+0x2CA`); não testado.

---

## 8. Sessão online de 12/11 22:42 (`/tmp/coop_host_live.log`, build bbac1d8) e correções

Sessão do Thiago como host (`PS3RECOMP_COOP_REMOTE=host`, sem `SPLIT`), amigo no ROG, 4 conexões.

### 8.1 Medido

| Linha (log) | Leitura |
|---|---|
| 5-7 | menu2, pausa split e hud2 ligados **[log]** |
| 2581 | `CRadio` do C2 mudo **[log]** |
| 2594-2597, 3033 | hud2 achou 4 classes de widget do P2 (`0x8F0358`, `0x8EFFF8`, `0x8EF938`, `0x8EFAE8`); `draws/10s kept out of P1's view ~27000, out of P2's view ~27000`: o HUD de cada um sai da view do outro **[log]**. Sem print ainda de como ficou na tela |
| 2594, 2706 | dois medidores do C1 sem cópia desenhada no C2: trocados por quadro (`swapped updates 397`) **[log]** |
| 3041-3044 | **P2 aperta START**: `P2 opened menu 688 ... IS_PAUSE_MENU 1 (cleared) | joyid 0 -> 1 | open 0` e logo `closed (the activation left it closed) after 1 ms`. A pausa do P2 não abre **[log]** |
| 2992-3035 vs 3044-3140 | antes do START o clone anda com o stick (`pad1 0.52,0.86` → clone de (-54711,-11713) a (-55653,-11975)); **depois do START o clone não anda mais**: `pad1 0.78,0.63`, `0.42,-0.91`, `-0.58,0.81`, `-0.99,-0.17` com o clone parado em (-55694,-11955,1) e depois (-55868,-12234,-23) por 209 amostras, até o fim da sessão e nas reconexões. A câmera do P2 continua mexendo **[log]** |
| 2582 | `clone placed beside the hero at spawn -> z 16 ground 0x00000000`: chão não achado no spawn, mas o clone andou normalmente depois (z 16-18, pulo a z 602) **[log]**: não é a causa |

O stick chega no objeto do pad 1 (`0xA05F60 +4/+8`, que o `ticks/2s` imprime) com o clone parado: o
problema é o herói do P2 não ler o pad, não a rede.

### 8.2 Causa provável do P2 travado (foco do pad)

**[code]** `func_0018A1C0(pad, prio, holder)` grava o slot `prio` em `[pad+0x610]` e
`func_0018A11C` recalcula: o slot mais alto não-zero vira o foco (`pad+0x600`) e recebe o pad no `+4`;
os outros recebem o pad nulo `0xA065F0`. O herói fica no slot 0 com `hero+0x2B0` (`CPo::vf79`), então
`hero+0x2B4` é o pad que ele lê. `CMenu::vf77` → `func_001BA658` → `func_001B88D8` põe `menu+0x314` no
slot 4 do pad `[menu+0x348]`; `CMenu::vf78` → `func_001BA35C` → `func_001B8820` tira do pad que
`[menu+0x348]` aponta **naquela hora**, e só se o slot ainda for `menu+0x314`. O menu2 muda o `joyid`
(`+0x348`) do 688 para 1 e o devolve para 0 no `m2_close` quando `+0x30E` é 0. Se o foco do pad 1 ficou
com o menu (o fechamento do menu, ou de um menu filho, correu com `joyid` já devolvido), o slot 4 do pad 1
nunca é solto: o herói do P2 lê o pad nulo para sempre, e a câmera (que não passa por esse foco) continua.
Isso bate com tudo em 8.1, mas o slot em si **não foi lido ao vivo** (sem linha que o mostre na build
bbac1d8). As linhas novas abaixo decidem.

### 8.3 Correções (`work/port/coop.c`, `main.cpp`, `tools/ppu_native_entries.py`)

| Mudança | Como |
|---|---|
| menu "aberto" | `menu_is_open` = `+0x30E` **ou** segura o slot 4 de algum pad (`menu_focus_pad`). A entrada do menu2 não fecha (e o `joyid` não volta) enquanto o menu ainda pode soltar o foco no pad em que pegou |
| `m2_close` | só devolve o `joyid` de um `CMenu` que não segura foco |
| `focus_sweep` (por quadro, thread do jogo, só com clone) | `CMenu` com `+0x30E` 0 no slot 4 de um pad por 2 quadros → `func_0018A1C0(pad, 4, 0)` (novo em `coop_call_addr`), que recalcula o foco: o herói volta a ler o pad. Linha `[coop] focus: pad N held by closed CMenu ...: slot 4 cleared | P2 +2B4 now 0x...` |
| `ticks/2s` | agora com `clone +2B4` (0x00A05F60 = pad 1; 0x00A065F0 = pad nulo) e `pad1 focus`/`slot4` |
| destrava (`PS3RECOMP_COOP_UNSTICK_MS`, 6000; 0 = desliga) | stick empurrado (folgas < 1 s perdoadas) por 6 s sem o clone sair de 50 cm, sem menu do P2 aberto → `place_clone` ao lado do P1. Linha `[coop] P2 stuck: ... clone +2B4 ... -> beside P1`: separa foco roubado de corpo preso no chão (z -23 abaixo do piso z 16) |
| quem fecha o 688 | PROBE novo `0x001BABD0` (`CMenu::vf76`), observador: `[coop] menu2: menu 688 ... deactivated (lr, script self, inside the open, ...) | joyid, focus pad, +2C4, IS_PAUSE_MENU | pad1 +1C` |
| teste do herói da pausa | `PS3RECOMP_COOP_PAUSE_HERO=p1`: os scripts da árvore de pausa do P2 (não os menus de poder) recebem o herói 1, como no jogo. Se com isso o 688 do P2 fica aberto, "o herói = P2" é o que o fecha |

Relift feito (`changed 1 chunk(s): ppu_recomp_000.cpp`). **Não compilado nem testado**: o jogo do
Thiago estava aberto o tempo todo (`pgrep -x MyGameRecomp` = 579855); só checagem de sintaxe
(`gcc -fsyntax-only -Wall -Wextra`, sem aviso novo).

### 8.4 Harness

`work/tests/coop_ui_test.sh` (link em `work/runs/coop_ui_test.sh`): por passo imprime ticks do herói 1,
**quanto o P2 andou** (`[coop stats] clone`), o pad que o herói do P2 lê (`+2B4`), as linhas
`menu2/hud2/focus/P2 stuck`, e um PNG da tela (`stepNN.png`, `ENG_SHOT_EVERY=400`, PPMs apagados no fim).
Casos: P2 anda; P2 START e anda (o caso do travamento); P2 fecha e anda; P1 START com o P2 andando;
os dois pausam; fecham; P2 anda no fim; mapa do P2. Rodar duas vezes (`PS3RECOMP_COOP_PAUSE_HERO=p1` na
segunda) para decidir 8.3, última linha. A execução das 22:39 (`runs/coopui_223957`) não chegou ao mundo:
0 quadros 3D em 90 s e o jogo do Thiago abriu às 22:42.

### 8.5 O que fica

- **Pausa do P2 fecha na hora**: causa não achada estática. O `vf83` do herói já consome o START
  (`func_0018932C` = `vf0` lê, `vf1` consome) [code], então não é o mesmo START fechando. As duas linhas
  novas (deactivated + PAUSE_HERO) decidem.
- **CFill** (vermelho de dano, DOF, blur, fundo de pausa): `trigger` (0x4D86BC) → `func_00104DB0` monta os
  valores empacotados em `fill+0x180..+0x192` [code]; falta achar onde os fills ativos são somados no
  estado global de pós-processo para separar por view. Não feito.
- **Minimapa**: sem mudança (8.1 mostra 4 classes do C2 desenhadas; qual delas é o `CMapDisplay` não está
  no log).
- **Vibração** [code]: `cellPadSetActDirect` (fork `libs/input/cellPad.c:1397`) vibra o controle SDL da
  **porta** pedida. Local: cada porta, o seu controle. Online: a porta 1 é do amigo, alimentada pela rede;
  a vibração dela vai para um 2º controle local do host, se houver, e nunca chega ao ROG (a sessão não
  manda vibração). Não mexido.
- **SIGABRT do ImGui** (`SDL_GetGlobalMouseState` fora da thread principal): o `NewFrame` do ImGui do
  jogo está em `libs/video/rsx_ui.cpp:439` (área do agente de vídeo); nenhum log de hoje tem o abort.
  Não mexido.
- **Fundo de pausa / esconder HUD**: igual a 7.

---

## 9. Testes ao vivo de 13/11 (harness, split local) — a pausa por jogador funciona

### 9.1 O que a seção 8 errou

`runs/coopui_234401` (build 66897fc) **[log]**: o `focus_sweep` disparou e o `+2B4` do P2 ficou no pad
real, mas o P2 continuou parado e a página de pausa continuou na tela (`step02.png`) depois de o menu2
dar o 688 por fechado "after 12 ms". O foco roubado não era a causa; o teste de "aberto" estava errado.

Trace de `CMenu::vf77`/`vf78` (`runs/coopui_000020`) **[log]**: o 688 é ativado por `vf77` vindo de
`lr 0x425818` e desativado por `vf78` de `lr 0x425138`, com **`+0x30E` = 0 o tempo todo** e `+0x2C4` 1
enquanto está ativo. O 688 é a própria página (sem CMenu filho). O menu2 fechava a entrada em 1-12 ms,
devolvia o `joyid` com a página no ar, o `IS_PAUSE_MENU` voltava a 1 antes do `vf78`, e a liberação do
slot 4 não acontecia: o pad do dono ficava preso (P1 também: `focus: pad 0 held ... for 52442 ms`).

### 9.2 Correção

| Mudança | Como |
|---|---|
| vida do menu | conjunto `g_act`: entra no `vf77` (0x1BA9D8), sai no `vf78` (PROBE novo 0x1BAE80). `cmenu_up(m)` = `+0x30E` ou em `g_act`; a entrada fica aberta enquanto o menu ou um filho ativado sob ele está de pé |
| `m2_close` | devolve o `joyid` de quem não está mais de pé |
| `focus_sweep` | só limpa o slot 4 de um `CMenu` que já passou do `vf78` (2 quadros) |
| destrava | 4000 ms (era 6000) e nunca com o mundo pausado pelo menu2 |
| trace | `[coop] menu trace: +/- CMenu ...` (160 linhas por sessão com clone) |

### 9.3 Resultado (`runs/coopui_000858`, `tests/coop_ui_test.sh`) **[log]**

| Passo | Medido |
|---|---|
| P2 START | 688 do P2: `-> skipped` na view do P1, `-> drawn` na do P2; mundo segue (ticks 120-168/2s); P2 não anda (o pad dele dirige o menu: em `step02.png` o stick do P2 moveu a seleção para MENSAGENS SECRETAS) |
| P2 CIRCLE | `deactivated ... 10305 ms after open`, `closed (game closed it)`; P2 volta a andar |
| P1 START com P2 andando | menu só na view do P1; **P2 andou 2258 cm** |
| P2 START com o menu do P1 aberto | `both want the pause` → mundo para (ticks 0) |
| P1 CIRCLE | menu fecha, `world and sound run again`, ticks voltam (36 → 123) |
| P2 SELECT / CIRCLE e anda | P2 anda (2187 cm) |

Os prints são um quadro por arquivo (as views alternam), então cada `stepNN.png` mostra uma metade.
O "P2 moved" do harness inclui o teleporte do destrava: nas linhas `P2 stuck` o clone tinha andado e
batido numa parede (andar reto por 6 s com `LY=0`).

### 9.4 Ainda aberto

- Sem fundo de pausa e sem HUD escondido na view do dono (o `IS_PAUSE_MENU` continua zerado).
- O mapa (SELECT) não passa pelo menu2 (nenhuma linha); não medido se aparece nas duas metades.
- A sessão online não foi testada com esta build.
- CFill, minimapa, vibração, SIGABRT do ImGui: como em 8.5.

---

## 10. Menu de poderes do P2 travando, pulso de eletricidade, "puppet = NPC" (13/11)

### 10.1 Menu de poderes (690) não fechava para o P2

Live (`/tmp/coop_host_live.log` 3809-3834) e harness (`CASES=power`, `runs/coopui_025155`) **[log]**: o
690 abre com o direcional **ESQUERDA** segurado (bit `0x4` de `pad+0x1C`, lido pela gun em 0x176E30). Para o
P2, o script do 690 fazia UNTRIGGER (`vf76`, `lr 0x4E0578`) **dentro da abertura**, antes do `vf77`, com
`joyid 0`. Mesmo assim a ativação seguia e o menu ficava aberto para sempre, segurando o slot 4 do pad 1:
o P2 lia o pad nulo. Para o P1 (`CASES=power1`, `runs/coopui_025532`) não há UNTRIGGER na abertura: o
script fecha o menu quando o botão é solto, 2002 ms depois.

Causa: na hora em que é disparado, o script confere o botão no `JOYSTICK_THUNK` do próprio menu
(`[m+0x318]` via `func_001B8698`). Com `joyid 0`, ele lia o pad do P1 (botão solto) e fechava na hora; a
vigia de soltar o botão se perdia.

Correção: `on_menu_open` põe `joyid = dono-1` e `[m+0x318]` = pad do dono **antes** do corpo (antes era só
no `vf77`). Resultado (`runs/coopui_025844`) **[log]**: P2 segura ESQUERDA 2 s → `deactivated ... 2002 ms
after open` e `closed (game closed it) after 2175 ms`; o P2 anda 1453 cm em seguida. P1 igual.

### 10.2 Pulso de eletricidade (L3) aparecendo nas duas metades

**[code]** L3 → `func_0016356C` (da gun) → `func_0028A8D4(0xA111E0)`: grava a hora num de 4 slots
(`+8..+0x14`, livre = `0x80000000`) e manda o evento 74. Nenhum herói é passado. Agora cada pulso é
atribuído ao jogador: `[coop] ping: P1 pulsed (slot 0, ...)` / `P2 pulsed` **[log]**.

Tentei esconder os pulsos do outro jogador durante a chamada do driver de render de cada view. **Não
mudou nada na tela**: em `runs/coopui_030253` (prints a cada 7 quadros) o brilho nas fontes de eletricidade
aparece nas duas metades **[measured]**. O efeito é consumido fora do desenho (o evento 74 vai para os
alvos do ping, que acendem no mundo). A máscara saiu do código; separar por view exige achar os efeitos
dos alvos do ping e filtrar o desenho deles por view. **Não feito.**

### 10.3 "puppet = NPC" e o SIGSEGV de 12/11 16:53 (STABILITY.md item 3)

A linha era impressa também para o **clone** (o caminho `pick_puppet` só roda com `PS3RECOMP_COOP_PUPPET=1`
sem `PS3RECOMP_COOP_CLONE=1`; os modos `stream`/`net` ligam o clone). Agora ela diz `clone (hero 2)` ou
`NPC (PS3RECOMP_COOP_CLONE unset)`. O crash depois dela é o estouro da lista de pares de
`SITE_SPAWN_CRASH.md`. A guarda `on_pair_push` entrou em c15661d (12/11 17:12). Desde então, 13 sessões
com spawn pelo site: todas com `pair list count 4 (must stay 4)` e **nenhuma** linha `null-call` /
`bctr to NULL` **[log: runs/play-20261112-170723 .. play-20261113-004135]**. A sessão de 16:50 era
anterior à guarda.

### 10.4 Harness

- Segue a regra nova: só não roda com `work/play.sh` (o jogo do Thiago), espera se há 3 jogos abertos,
  segura `flock -s /tmp/infamous-perf.lock`.
- `CASES=pause` (padrão), `power` (procura o botão), `power1` (P1 para comparar e procura o botão do
  ping), `ping` (menu de poderes do P2 + ping de cada um).
- `KEEP_SHOTS=1` mantém os PPMs; `PS3RECOMP_ENG_SHOT_FROM=quadro,n` e `SHOT_EVERY` ímpar dão prints
  densos alternando as metades.

Ainda aberto: o mapa pelo SELECT do P1 abre o 703 com pausa global (não passa pelo menu2).

---

## 11. Mapa do SELECT, origem do ping, destrava (13/11, madrugada)

Execuções uma por vez, com no máximo 2 jogos na máquina. Uma rodada anterior com 3 em paralelo é
descartada: as três caíram na mesma pasta `coopui_HHMMSS` e o log ficou misturado. A pasta agora leva o
caso e o PID: `coopui_<caso>_<hora>_<pid>`.

### 11.1 Mapa do P1 (menu 703) com pausa global

**[log: runs/coopui_025532]** O SELECT abre o 703 por `vf75` sem passar pelo `func_001BADB8` e sem
script; com `IS_PAUSE_MENU` 1, o mundo parava para os dois. Agora um `CMenu` que pausaria, aberto fora
do menu2 durante o co-op, vira do jogador que tem botão apertado no pad (`+0x1C`): só um dos dois pads →
dono; os dois ou nenhum → fica com o jogo, com uma linha. Resultado em `runs/coopui_map_032525_3322991`
**[log]**:
- `pausing CMenu 703 ... with P1's pad down: P1's`;
- o mundo segue (ticks 106-143/2s) e o P2 anda 3599 cm com o mapa do P1 aberto;
- o mapa sai da metade do P2 (`-> skipped` em v2);
- CIRCLE e um segundo SELECT fecham.

### 11.2 Pulso de eletricidade

**[code]** O update do ping (`vt_008E23C0::vf2`, 0x28AAA4) acende um alvo quando a onda, que cresce com
a idade do pulso, alcança a distância guardada no alvo; ao acender, chama o `vf2` do objeto. A distância
é medida por `func_0028A380`, a cada 432 ticks, a partir de `func_0028FC60(0)`: o `Po` no slot 0 do foco
do pad 0, ou seja, sempre o P1. Por isso o pulso do P2 acendia as fontes em volta do P1.

Correção: com o pulso mais novo sendo do P2, a medida roda com o herói do P2 no slot 0 do pad 0 durante
a chamada. O slot é só lido ali (`func_00189DC8`) e volta logo depois. A troca de dono força uma nova
medida. **[log: runs/coopui_ping_*]** `ping: P2 pulsed` seguido de `targets measured from P2`. O efeito
visual da origem não foi confirmado em print: no harness o P2 fica ao lado do P1.

**Por view: não feito.** Os alvos acesos são estado do mundo (o `vf2` de cada objeto), desenhados para
qualquer câmera. Esconder na outra metade exige filtrar o desenho desses objetos (efeitos e partículas,
que não passam pelo `CUno::vf43`) por view.

### 11.3 Destrava

Não há sinal limpo de "parede" lido até agora. Voltou para 6 s com chão (`+0x390` != 0) e 3 s sem chão,
que é o caso do corpo enterrado. No harness o P2 anda reto até a mesma parede (-50609,-16250) e fica lá:
com caminhadas de 6 s ou menos o destrava não dispara mais nesse ponto **[log: runs/coopui_pause_*]**.

### 11.4 Regressão

`runs/coopui_pause_*` **[log]**:
- pausa do P2 só na metade dele, CIRCLE fecha e o P2 anda depois;
- os dois pausam → mundo para (0 ticks); P1 fecha → volta (134).

`runs/coopui_ping_*` **[log]**: menu de poderes do P2 e do P1 fecham ao soltar (2184 / 2160 ms).

---

## 12. Partida rápida dos testes (13/11)

O harness passou a usar `work/tests/lib_fast_start.sh` (ver `docs/TESTING.md`). O primeiro passo agora
sai aos **23 s** depois do launch; antes eram 70 s. Os casos `pause`, `map` e `ping` passam iguais com a
partida rápida **[log: runs/coopui_{pause,map,ping}_04*]**. O `PAD_SCRIPT` fixo (CROSS no P1 dos 45 aos
85 s) saiu.

---

## 13. Achados do bot de autoplay (`docs/AUTOPLAY_FINDINGS.md` 1, 3-6), 13/11 de madrugada

| Achado | Causa | Mudança (`coop.c`) | Resultado |
|---|---|---|---|
| 1. SIGSEGV: pilha do host estourada (47 551 quadros) em `func_00254ACC`, vindo do tick da arma do P2 depois da morte na água | **[code]** `0x254ACC` é um passo de relaxamento num grafo de nós: escolhe a aresta mais barata (custo `+0x28`, aresta `+0x2C`) e chama a si mesma para cada nó da lista de saída (`+0x44`, elo `+0x14`). Um ciclo com custo caindo, ou um custo NaN, nunca termina. O que criou o ciclo depois da morte recusada **não foi achado** | PROBE `0x254ACC`, guarda de profundidade medida pela pilha do guest (0x90 por nível): passou de 2048 níveis, a chamada volta na hora e sai uma linha `[coop] relax ... cut` com o nó, o custo e o HP do P2 | não reproduzido (o replay do bot não reproduz, a física diverge). A guarda impede o estouro; a linha vai dizer qual nó cicla |
| 3. Travamento em `func_002D2150` depois do mapa do P1 e com os dois atirando | **[code]** `0x2D2150` toca os padrões de vibração do pad (chamado pelo update do pad, 0x18B724). Laço de alcance: `while (next <= now) { passo++; next += (int)(dur[passo]*1440 + 0.5) }`. Se o ciclo do padrão soma 0 (todos os passos < 1/2880) ou tem NaN, o laço nunca acaba | PROBE `0x2D2150`: antes do corpo, um padrão assim tem o fim posto no passado, e a própria função o remove. Linha `[coop] rumble pattern ... would loop forever: ended` | não reproduzido; a guarda corta o laço infinito |
| 4. Destrava teleporta quem está escalando | a regra de metade do tempo (3 s) "sem chão" pegava parede (sem chão também) | movimento medido em 3D (escalar muda z); um tempo só, 6 s | **[repro]** replay `repro_p2_unstick_climbing.jsonl` (`runs/autoplay_coop_20261113_064604`): o P2 fica pendurado em (-54752,-11695,316), mesmo ponto do original, e **nenhum** `P2 stuck` |
| 5. SELECT do P2 não abre o mapa | o mapa só é aberto pelo pad 0 | SELECT **solto** no pad 1, sem menu do P2 aberto → `func_001BADB8(703, -1)` com o P2 como dono. Na descida, o script do próprio mapa ainda via SELECT apertado e fechava em 11 ms **[log]** | **[log: runs/coopui_map_*]** `P2's SELECT: map 703 opened for P2`; o mapa fica 7 s, sai da metade do P1 (963 desenhos pulados), o mundo segue (167-184 ticks), CIRCLE fecha |
| 6. Mapa do P1 vira pausa global se o P2 aperta algo | o dono era "quem tem algum botão" | dono = quem tem **SELECT** (`0x2000` no `+0x1C` do jogo, medido: `pads +1C 0x00002000 / 0x00000000`); `PS3RECOMP_COOP_PAD_SELECT` muda | **[log]** P2 segurando QUADRADO (`0x40`): `by P1 (pads +1C 0x00002000 / 0x00000040): P1's` |

O achado 2 do bot (relatório de crash sem `sigaltstack`) é do `crash_report.cpp`, não do co-op.

---

## 14. Rodada 2 do bot (`docs/AUTOPLAY_FINDINGS.md`, "Rodada 2"), 13/11 de manhã

| Achado | Causa | Mudança (`coop.c`) | Teste |
|---|---|---|---|
| Guarda da vibração (`0x2D2150`) cortando vibração normal: 24 linhas, sempre as tabelas `0x40125950` e `0x40125970` | a guarda lia `[tab]` como número de passos e somava os passos. Nas tabelas que o jogo usa, `[tab]` vale `tab + 0x20`: o "número de passos" passava de 512, então todo padrão de tiro e de aterrissagem era encerrado | a guarda agora roda o laço do jogo **exatamente como o jogo** (`idx = (idx+1) % [tab]`, `next += fctiwz(f32[tab + 12*idx + 0xC] * 1440 + 0.5)`), em cópias, por até 4096 voltas; só encerra o nó que não alcança `now` nelas | `CASES=powerspage` (`runs/coopui_powerspage_081710_1652722`): P1 mira e atira (L1+R1), pula e aterrissa, P2 atira; **nenhuma** linha `rumble` |
| 7. Página de poderes (691) aberta de dentro da pausa fica sem dono | o 688 troca para o 691 com os dois pads soltos: nem SELECT nem botão segurado, então ficava "owner unclear" | um menu que pausaria, aberto fora do menu2 e sem dono pelo SELECT, herda o dono da entrada do menu2 mais nova que ainda existe. O 688 é desativado antes do 691 abrir, mas a entrada dele só cai no quadro seguinte | **[log]** sem a mudança, o mesmo caso reproduzido (`runs/coopui_powerspage_081553_1643524`): `owner unclear`, mundo parado (ticks 0), P2 no pad nulo até o fim. Com a mudança (`..._081710_...`): `691 ... opened while P2's menu is up: P2's`; o mundo segue (100-105 ticks); CIRCLE volta ao 688 (também do P2); CIRCLE fecha; o P2 anda 2983 cm |
| 8. P2 lançado ao céu depois de dois "put back" em 1 s | o segundo put-back mediu a partir de um P1 ainda caindo (sem chão) e pôs o P2 a z −10 dentro do mapa | put-back no máximo a cada 2 s; com o P1 sem chão (`+0x390` 0), o alvo é o último ponto do P1 **com chão**, guardado a cada quadro e zerado a cada mundo novo; sem ponto conhecido, nenhum put-back. Velocidade: `CXo::get_VELOCITY` é derivada (posição menos a anterior), e o reset de passo (`CStep::vf24`) que o `place_clone` já chama refaz a anterior | replay `repro_p2_putback_launched_into_sky.jsonl` com `LEASH=40000` (`runs/autoplay_coop_20261113_081822`): não reproduziu (a física diverge; nenhum put-back, z máx. 1312) |

Regressão (`runs/coopui_pause_*`, `runs/coopui_map_*` de 08:2x) **[log]**:
- pausa do P2 só na metade dele, mundo segue, CIRCLE fecha;
- os dois pausam → mundo para e volta;
- mapa do P1 e do P2 por jogador;
- P1 abre o mapa com o P2 segurando QUADRADO → mapa do P1.

---

## 15. Brilho do pulso por view e teste do put-back (13/11, tarde)

### 15.1 Brilho das fontes de eletricidade só na view de quem pulsou

**[code]** O update do ping (`0x28AAA4`) acende um alvo chamando o `vf2` dele em `lr 0x28AD3C`. Numa fonte
de eletricidade (vt `0x8DBEB8`, `vf2` = `0xF1C14`) isso cai em `func_000F1934(fonte, alvo, f1, 0, 1)`, que
pega o `CLightningEmitter` (classe 341) do particle system da fonte (`[fonte+0x1C]`, senão o compartilhado
em `[0x9D6470]`) e põe raios nele (`func_000F1658`). Os raios são o brilho. Eles desenham por view:
`CParticleSystem::vf43` (`0x2A5BBC`, r4 = view) chama o `vf13` de cada emissor filho (lista `+0x170`, elo
`+0x58`; `CLightningEmitter::vf13` = `0x2B91F4`). A tentativa de 10.2 (esconder os slots do pulso durante o
driver de render) não pegava isso: o raio já existe no emissor, o slot não importa mais no desenho.

Correção (`coop.c`, 3 PROBEs novos em `ppu_native_entries.py`):
- `0xF1934` (observador, só com `lr 0x28AD3C`): acha o nó do alvo na lista do ping (`[0xA111E0+0x1C]`, nó
  `+0..+0xC` = hora de cada slot, `+0x10` alvo, próximo `+0x1C`) e marca o particle system com os jogadores
  cujo slot vivo acendeu o alvo (P1, P2; os dois = nada a fazer);
- `0x2A5BBC` (observador): lê os `CLightningEmitter` (vt `0x8E3270`) do particle system marcado;
- `0x2B91F4`: na view do outro jogador, pula o `vf13` desses emissores por `PS3RECOMP_COOP_PING_GLOW_MS`
  (3000; 0 desliga) a partir da última vez que o pulso acendeu algo. Linha `[coop] ping glow: window over:`
  com os desenhos pulados/feitos por view.

**[log]** Todas as fontes acesas no harness usam o particle system **compartilhado** (`(the shared one)`),
com 2 emissores de raio. Então, por 3 s, qualquer raio desse emissor (não só o do pulso) some da outra view.

**[measured]** `CASES=ping`, mesmo save e mesmos passos, A/B:
- sem a correção (`PS3RECOMP_COOP_PING_GLOW_MS=0`, `runs/coopui_ping_124735_202255`): pulso do P1 → raios
  grandes na parede e no poste **na view do P2**; pulso do P2 → raios na placa da farmácia e na parede do beco
  **na view do P1**;
- com a correção (`runs/coopui_ping_124855_212891`): pulso do P1 → `draws kept out of P1's view 0 (drawn there
  56), out of P2's view 58 (drawn there 0)`; pulso do P2 → `kept out of P1's view 48 (drawn there 0), out of
  P2's view 0 (drawn there 46)`. Nos prints, nenhum raio na view do outro; o brilho continua na do dono.
- Comparação lado a lado (linha de cima sem, de baixo com): `ab_p1_pulse.png` (view do P2 depois do pulso do
  P1) e `ab_p2_pulse.png` (view do P1 depois do pulso do P2, e a do P2 à direita), na pasta da execução com a
  correção. Folhas completas: `ping_p1.png`, `ping_p2.png`; os quadros em `ping_p1/`, `ping_p2/`.

O harness agora tira print a cada 3 quadros no caso `ping` (as views alternam), guarda os de 0,3 s a 3 s
depois de cada pulso e apaga o resto durante a execução.

**Ainda aberto:** a onda do pulso (o anel que cresce e o tom azul quando passa pela câmera) continua nas duas
views: não é do emissor de raio. O ícone do pulso no minimapa também aparece nos dois.

### 15.2 Teste do put-back com o P1 no ar (seção 14, achado 8)

O replay do bot não reproduz (física diverge). Agora há um gancho de teste em `coop.c`:
`PS3RECOMP_COOP_TEST_PUTBACK=1` pede o put-back do leash quando o P1 está há 100 ms sem chão (`+0x390`), duas
vezes com 500 ms entre elas, pelas mesmas guardas do leash, e segue o z do P2 por 3 s. `=old` roda a regra de
antes de ce9dea7 (ponto do P1 como está, sem intervalo de 2 s). Linha por episódio:
`[coop] putback test: episode N ... -> ok | FAIL under the map | FAIL launched | FAIL target is P1's mid-air spot`
(embaixo do mapa: 300 cm abaixo do z do último chão do P1 sem chão; lançado: subida de mais de 400 cm num tick
ou 1500 cm acima desse z).

Caso `CASES=putback` (`PUTBACK_RULE=old` para a regra velha): o P2 anda para longe, o P1 pula 6 vezes.

**[log]**
- regra atual (`runs/coopui_putback_125224_242679`): `6 episodes, 6 ok, 0 FAIL`. Em 2 episódios o 2º pedido
  veio a 500 ms com o P1 ainda no ar e foi recusado (`2 s spacing`); o alvo foi sempre o último ponto com chão
  (z 116-126 = chão do P1 + 50); P2 de z 16 a 22, subida máxima 0 cm, chão achado logo depois;
- regra velha (`runs/coopui_putback_125328_252194`): `1 ok, 5 FAIL` — dois put-backs em 1 s aceitos e o alvo
  no ponto do P1 no ar (z 188-206).

Limite: no harness o P1 pula numa rua plana, então mesmo a regra velha não enterra nem lança o P2 (z 16..23):
o caso prova que a regra atual nunca mira o ponto no ar e nunca põe dois put-backs em 1 s, que eram as duas
condições do lançamento; não reproduz o lançamento físico (para isso o ponto no ar do P1 precisa cair dentro
de geometria, como no telhado do achado 8).

Regressão: `CASES=pause` (`runs/coopui_pause_125509_264734`) igual a 14 (pausa do P2 só na metade dele,
os dois pausam → 0 ticks, volta a 88). O "P2 moved 0 cm" depois do primeiro passo é a mesma parede de 11.3
(-50635,-16276), igual à execução de 08:20.

As execuções desta seção rodaram com o trabalho dos aliados ainda não commitado no `coop.c`/`coop_ally.c`.

---

## 16. Preenchimentos de tela (`CFill`) por view: vermelho de dano, pouca vida, blur (15/11)

### 16.1 Caminho **[code]**

- `CFill::trigger` (0x4D86BC) e `CHero::vf50` (dano; 0x14DC14 dispara `DAMAGE_SCREEN_FILL` = herói `+0x2604`,
  `WATER_DAMAGE_SCREEN_FILL` = `+0x2608`) chamam `func_00104DB0`: calcula os tempos (`+0x280..+0x28C`) e põe o
  fill no fim da lista ativa `{cabeça 0x9D67A0, cauda 0x9D67A4}` (próximo `+0x2B0`, anterior `+0x2B4`, ligado
  `+0x2A4`).
- Uma vez por quadro, **depois** do driver de render (`func_001DB544`: `0x2D07CC` em 0x1DB7BC, `func_0042C680` em
  0x1DB990), `func_0042C680` chama `func_00105E30(0x9D67A0)`: parte do estado base `0x9D25E0`, mistura cada fill
  da lista (`func_00105124`, que também encerra o fill cujo tempo acabou: `func_001048A4` zera `+0x2A4` e
  desliga da lista) e grava o estado de pós-processo em `0x9D24E0..0x9D25E0` (`[0x9D26F0]` aponta para
  `0x9D24D0`). O próximo quadro desenha com ele. Não há estado por view: um fill de qualquer jogador valia para
  as duas metades.

### 16.2 Correção (`coop.c`, `PS3RECOMP_COOP_FILL2`, ligado com a tela dividida ou o stream; `=0` desliga)

A tela dividida desenha uma view por quadro, alternando, e `g_split_k` depois do driver já é a view do próximo
quadro. Então o gancho em `func_00105E30` (PROBE novo) faz a mistura **sem os fills do jogador cuja view o
próximo quadro não é**:

| Fill | Dono |
|---|---|
| `+0x2604/+0x2608/+0x260C` do herói 1 / do clone | P1 / P2 (o clone tem os próprios: os do C2) |
| sob um `CMenu` com dono no menu2 (menu de poderes, pausa) | o dono do menu |
| sob um `CMenu` sem dono | as duas views |
| do contêiner C1 / C2 (`hud_world`) | P1 / P2 |
| o resto (nível) | as duas views |

Os fills deixados de fora saem da lista só durante a mistura (próximo/anterior zerados, então um untrigger no
meio desliga limpo) e voltam no lugar depois; um que a mistura encerrou fica fora, um disparado no meio fica no
fim. Lista com mais de 64 ou ponteiro inválido: a mistura roda como o jogo faz. Log: `fill2: screen fill 0x...
(fade in/peak/out) on: P1's view only|P2's view only|both views, <motivo>` (uma vez por fill) e, a cada 5 s,
`blends with the other player's fills left out: for P1's view N, for P2's view M`.

### 16.3 Teste

`PS3RECOMP_COOP_TEST_HURT=<arquivo>` (só teste): uma linha `<1|2> <fração>` dá ao herói os dois efeitos de tela de
um golpe: `HIT_POINTS` cai a fração de `MAX_HIT_POINTS` (`CStep::set_CURRENT_HIT_POINTS`; os efeitos de pouca
vida do HUD leem isso) e o `DAMAGE_SCREEN_FILL` dele dispara com `func_00104DB0`, a chamada que `CHero::vf50` faz
num golpe. Um registro de dano próprio (`func_0030EA4C`, tipo 1, sem fonte, imediato) **não chegou** ao
`CHero::vf49` no harness (nenhuma linha do observador do dano); não segui. Caso `CASES=hurt` (`FILL2=0` para o
antes): P2 leva 70%, 8 s depois P1 leva 70%; prints a cada 3 quadros (as views alternam) de 0 a 2,5 s depois de
cada golpe em `hurt_p2/`, `hurt_p1/` e folhas `hurt_p2.png`, `hurt_p1.png`.

### 16.4 Resultado **[measured]**

O golpe dispara 3 fills por herói: o `DAMAGE_SCREEN_FILL` (0,05/0,10/0,50 s, o vermelho) e dois do HUD (C1 ou
C2): um de 0,5 s e um que entra em 0,5 s e fica (o escurecido/cinza com veias vermelhas de pouca vida).

- sem (`FILL2=0`, `runs/coopui_hurt_013121_3166540`): o vermelho do golpe no P2 aparece nas duas views; depois,
  o cinza de pouca vida do P2 fica também na view do P1 (no golpe do P1 a view do P1 já está cinza antes do
  vermelho);
- com (`runs/coopui_hurt_013215_3182426`): golpe no P2 → `screen fill 0x4A41AB00 ... on: P2's view only, the
  hero's screen fill`, `0x4A41AE00`/`0x4A4492A0 ... P2's view only, P2's HUD (C2)`; vermelho e depois cinza **só
  na view do P2**, a do P1 limpa. Golpe no P1 → os três do P1 (`hero's screen fill`, `C1`) só na view do P1; a do P2
  continua só com o próprio cinza, sem vermelho. `blends with the other player's fills left out: for P1's view
  142, for P2's view 131 (5 s)`.
- Lado a lado (linha de cima sem, de baixo com): `ab_hurt_p2.png` e `ab_hurt_p1.png` na pasta da execução com a
  correção. A view de cada quadro foi conferida pelo medidor de vida do HUD (o do P2 só desenha na view do P2,
  seção 2.1): o quadro escurecido tem o medidor baixo.
- Os prints são o quadro de cada view (o `ENG_SHOT` pega a view que o quadro desenhou); na janela a do P1 é a
  metade de cima e a do P2 a de baixo.
- De bônus, o blur do menu de poderes (fill filho do 690) agora é do dono do menu: `screen fill 0x4930D9B0 ...
  P2's view only, under a menu the player owns` (`runs/coopui_p2powers_013307_3202763`, `menu_p2/`: a view do P1
  sem blur com o menu do P2 aberto; antes, `runs/coopui_p2powers_011545_2911074/menu_p2/`, a view do P1
  borrada).

**Limites:** um fill de C1 que a história dispara só pelo script do herói 1 (fade de cutscene, por exemplo) fica
só na metade do P1 se o C2 não disparar a cópia dele; não vi nenhum nos testes. A onda do pulso (15.1) não é
`CFill` e continua nas duas views.
