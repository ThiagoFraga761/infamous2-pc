# Menu de poderes por jogador na tela dividida

Sintoma (Thiago, 12/11/2026, com print): abrir o menu de poderes ("Raio Alfa / Detonação / Granada
Alfa / Lançamento de Gelo / Vórtex Iônico", aberto pelo direcional) congela/desacelera o jogo **dos dois**
e o mesmo menu aparece nas duas metades. Pedido: "tinha que ser separado: se um abre, não interfere no
outro".

Fontes: leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, `runs/re/index.json`) e
`work/port/coop.c`. **O jogo não estava rodando** quando isto foi escrito (`pgrep MyGameRecomp` vazio,
último log `work/runs/play-20261112-182114.log` termina em `window closed`), então nada aqui é
medido. A implementação loga o que falta medir (seção 5).

Marcas: **[code]** = li a instrução/dado; **[measured]** = lido na memória do jogo; **[guess]** =
hipótese, com o que decide.

---

## 0. Resumo

1. **Quem abre**: `CHeroGunSkill::vf8` (0x1768B8), com `CHero.IS_POWER_MENU_ENABLED` (`hero+0x1F07`)
   ligado, lê o pad **do dono da gun** (`[hero+0x2B4]`): bit 2 de `pad+0x1C` → `func_001BADB8(690, -1)`;
   senão o botão 8 (`func_0018932C(pad, 8)`) → `func_001BADB8(691, -1)`. **[code]** (0x176DCC..0x176F38)
   Qual dos dois é a lista do print é **[guess]**; o código trata os dois.
2. **Um menu só**: `func_001BADB8(record, joyid)` → `func_001B873C(record)` procura, na lista de objetos
   da classe 77 do gerente `0xA26C80`, **o** `CMenu` cujo registro (`[[m+0x14]+0x10]`) é aquele, grava
   `joyid` em `m+0x348` só se for 0/1 (a gun passa -1: não grava) e ativa: `vcall #75` = `CUno::vf75`
   (põe `IS_TRIGGERED` `+0x30E = 1`) → `vcall #77` = `CMenu::vf77`. **[code]** Há uma instância por
   registro: os dois jogadores disputam o mesmo objeto.
3. **Captura de entrada**: o `CRadialMenu` (classe 86) dentro do menu registra o foco de entrada no pad
   `0xA058D0 + 0x690*[radial+0x49C]` camada 3 (`func_0018A1C0`, em `vf75`/`vf76`/`vf2`/`vf3`).
   O ctor põe `+0x49C = 0` e nada mais grava esse campo. **[code]** (`--disp 0x49c`: só o ctor
   escreve) — por isso só o pad 0 navega a roda, mesmo quando foi o P2 que abriu.
4. **Desaceleração/pausa (relógio do mundo)**: o relógio é `C = 0x9BFC70`. `func_00085014(C, pausa)`,
   uma vez por quadro, mede o dt real (`C+0x00`) e faz `C+0x08 = dt × C+0x10` (dt do jogo),
   `C+0x18 = dt × C+0x20`, `C+0x28 = dt × C+0x30`. `func_00084A90(C, slot, f1)` grava um **fator**
   `C+0x34+4*slot` e `func_00084A0C` refaz: `C+0x10` = produto dos slots 0..18, `C+0x20` = 0..5,
   `C+0x30` = slot 0. **[code]** Quem grava fatores (dos 28 chamadores):

   | Slot | Quem | Valor |
   |---|---|---|
   | 3 | `CMenu` com `IS_PAUSE_MENU` (`+0x350`): `func_001B8C94` na ativação / `func_001B89B0` na saída | 0.0 / 1.0 (`[0x93FCD0]`/`[0x93FCC8]`) **[code]** |
   | 11 | nativo de script **0x948** (OPD `0x95E570`, tabela `0x97E7E8`) → `func_004BB200` → `func_0004D1A0` | o float do script **[code]** |
   | 14 | gun: rampa de volta a 1.0 em `func_00174EB8` (0x175BB0) a partir de `gun+0x720` | <1 → 1.0 **[code]** |
   | 0, 2, 4, 5, 13, 15..18 | `func_0018C2D8` (quadro), `CMessageBox`, `func_001D0AA8`, garra, pulo... | fora do menu |

   O slot que o menu de poderes usa não está no C++: é 3 se o registro 690/691 tem `IS_PAUSE_MENU`
   (pausa total), ou 11 se o script do menu chama o nativo 0x948 (câmera lenta). **[guess]**; o log da
   seção 5 decide em uma abertura.
5. **Pausa completa** (`func_001B8C94`, só com `IS_PAUSE_MENU`): slot 3 = 0, `func_00316C78(0xA251E0, 7)`
   (pausa de som), `pad[joyid]->vf1`, `func_0018A3FC(0xA26C80, -1, 0)`, contadores em `0xA08354/58`
   (que o `CUno::vf79` usa para esconder HUD com `HIDE_DURING_PAUSE_MENU`) e, com `USE_PAUSE_BACKGROUND`
   (`+0x351`), ativa o fundo de pausa `[0xA08350]` — o **desfoque** é esse fundo. **[code]**
6. **Desenho**: o menu é um `CUno`; visível se a opacidade efetiva (`+0x2D8` × alpha do HUD × pai, com
   `INHERIT_PARENT_OPACITY` `+0x312`, `func_00426760`/`func_00426648`) passa do limiar `[0x94872C]`
   (`CUno::vf79`). **[code]** Como o HUD, ele entra no display buffer de cada quadro, então aparece nas
   duas metades (SPLIT_HUD §0). Em que ponto do quadro a opacidade é lida (dentro ou fora do
   `func_002D07CC`) é **[guess]**: dentro.
7. **Loadout**: um só, `S+0x1C0..0x1FB` (15 slots, `S = 0x9F7620`), lido pela gun
   (`func_001638BC` via `vf8`), por `CHeroPowersManager::vf5` (`S+0x1E8`) e pelo sync `0x162D38`
   (CLONE_POWERS §3). **[code]** O script do menu equipa "o herói" pelo nativo 0x9AF, que devolve o
   global `0xA011A4` = H1: sem correção, a escolha do P2 vai para o P1. **[code no nativo; guess que o
   script do menu usa esse nativo]**

---

## 1. Desenho (implementado)

Atrás de `PS3RECOMP_COOP_MENU2=1`, ligado por padrão com `PS3RECOMP_COOP_SPLIT=1`
(`PS3RECOMP_COOP_MENU2=0` desliga). Tudo em `work/port/coop.c`, bloco "the power menu per player".

| # | Peça | Como |
|---|---|---|
| M1 | **dono** | gancho em `CHeroGunSkill::vf8` (0x1768B8) roda o corpo pelo `coop_call_addr` com `t_gun_owner = [gun+0x1C]`; gancho em `func_001BADB8` (só 690/691 vindos de uma gun) acha o menu (`func_001B873C`), marca dono = P1/P2 **antes** do corpo, e recusa (`r3 = 0`) o pedido do outro jogador enquanto o menu está aberto. Também copia `IS_POWER_MENU_ENABLED` do H1 para o H2 a cada tick da gun do H2 (o P2 pode abrir quando o P1 pode). |
| M2 | **pad** | gancho em `CRadialMenu::vf75` (0x2C4A20): se o radial está debaixo do menu aberto (cadeia de pais `+0x1C`), `+0x49C = dono-1` antes do corpo registrar o foco; o `vf76` solta o mesmo pad. |
| M3 | **relógio** | gancho em `func_00084A90`: com o menu aberto, gravações < 1.0 nos slots da máscara (padrão 3, 11, 14; `PS3RECOMP_COOP_MENU2_SLOTS=0x4808`) viram 1.0 (o corpo roda com f1 = 1.0). E `IS_PAUSE_MENU` (`+0x350`) é zerado **antes** da ativação e devolvido no fechamento: sem pausa de som, sem esconder HUD, sem fundo de pausa. |
| M4 | **loadout** | `S+0x1C0` (60 B) troca com uma cópia do P2 (nasce copiando o do P1) em volta do `vf8` da gun do P2 e enquanto o menu do P2 está aberto (e então o `vf8` do P1 roda com o do P1). O nativo 0x9AF devolve o H2 quando o `self` do script está debaixo do menu do P2. `PS3RECOMP_COOP_MENU2_LOADOUT=0` desliga. |
| M5 | **metade** | dentro do wrap do driver de render (`on_render_driver`), nos quadros da view do **outro** jogador, `+0x2D8` do menu e dos radiais dele = 0 durante a chamada, e volta depois. `PS3RECOMP_COOP_MENU2_HIDE=0` desliga. |
| — | fechamento | uma vez por quadro (`menu2_tick`, no driver e no `puppet_tick`): menu não mais `IS_TRIGGERED` → devolve `+0x350`, S volta ao P1, loga. Mundo novo (`coop_world_reset`) zera tudo; a cópia do P2 fica. |

Infra: `ppu_native.cpp` `PPU_NATIVE_MAX` 32 → 64 (o `coop.c` já registrava 23 + 4 do `ppu_native.cpp`;
com o `PS3RECOMP_COOP_BLEED=1` passava de 32 e o excedente sumia sem aviso). PROBES novos:
`0x001BADB8`, `0x00084A90`, `0x002C4A20` (0x1768B8 já estava). `coop_call_addr` ganhou `0x001768B8`,
`0x001BADB8`, `0x001B873C`. Relift: `python3 tools/ppu_native_entries.py --recomp src/recomp`
(mudou `ppu_recomp_000.cpp` e `_001.cpp`). Build limpo (só os avisos que já existiam).

---

## 2. Como rodar

```
cd ~/Documentos/ps3infamou/work
PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1 ./coop-stream.sh
```

Teste (2 min): (a) P1 abre o menu: o P2 continua a correr em velocidade normal, o menu só na metade de
cima, o pad 1 não mexe na roda. (b) P2 abre: o mesmo ao contrário, a roda navega pelo pad 1, o P1 corre.
(c) P2 equipa um poder diferente do P1, fecha, dispara: sai o poder do P2; o P1 continua com o dele.
(d) Com o menu de um aberto, o outro aperta o direcional: nada abre.

## 3. Linhas esperadas no log

```
[coop] menu2: on (power menu 690/691 per player: owner's pad, clock slots 0x04808 held at 1.0 while open, own loadout on, hidden in the other half on)
[coop] menu2: P2 opened menu 690 0x........ | IS_PAUSE_MENU 1 (cleared) USE_PAUSE_BACKGROUND 1 joyid -1 | open 1 | clock scale 1.000 (slot3 1.000 slot11 1.000 slot14 1.000)
[coop] menu2: radial 0x........ of menu 690 -> pad 1 (P2)
[coop] menu2: clock slot 11 0.150 -> 1.0 (menu of P2 open) lr=0x........
[coop] menu2: the menu's script asked for the hero (self 0x........): gave P2
[coop] menu2: P1 asked for menu 690 while P2 has it open: refused
[coop] menu2: menu 690 0x........ of P2 closed (game closed it) after 2310 ms | clock writes held at 1.0: 3 | frames hidden P1 69 P2 0 | P2 loadout: 50 56 -1 ...
```

## 4. O que cada linha decide

| Linha / ausência | Leitura |
|---|---|
| `IS_PAUSE_MENU 1 (cleared)` | o menu pausava o mundo (slot 3): a pausa sai pelo M3 |
| `IS_PAUSE_MENU 0` + `clock slot 11 ...` | a câmera lenta é do script (nativo 0x948) |
| nenhum `clock slot` e o P1 ainda trava | o fator vem de outro slot: rodar com `PS3RECOMP_COOP_MENU2_SLOTS=0x7FFFF` e ler qual slot aparece |
| nenhum `radial ...` | o widget da lista não é `CRadialMenu`, ou não está debaixo do `CMenu` pela cadeia `+0x1C`: logar `rd32(r)` no `vf75` dos `CUno` |
| `frames hidden P1 0` com P2 dono | o driver não passou com o menu aberto (split desligado?) |
| menu ainda na metade do outro com `frames hidden` > 0 | a opacidade é lida fora do driver ou os filhos não herdam (`+0x312 = 0`): ver seção 6 |
| `P2 loadout` igual ao do P1 depois de trocar | o menu grava a tabela da gun e confia no sync 0x162D38 (pulado no clone) para escrever `S`: ver seção 6 |
| P2 aperta e nada abre, sem `opened` | `IS_POWER_MENU_ENABLED` do H2 não basta, ou o estado de `func_00098A84(0x9BFF28)` (`!= 2/4/6`) barra |

## 5. Lacunas

- **Medido nada** (jogo fechado). Qual registro (690/691) é a lista do print, que slot o menu usa, e se o
  `IS_PAUSE_MENU` dele é 1: tudo sai nas linhas da seção 3 na primeira abertura.
- **Um menu de cada vez**: há um só `CMenu` por registro. Dois menus abertos ao mesmo tempo pedem uma
  segunda instância (spawn pelo bloco do registro, como `v2_spawn`, e um segundo `func_001B873C` que a
  ache): não feito.
- **Desfoque só na metade do dono**: com `IS_PAUSE_MENU` zerado o fundo de pausa `[0xA08350]` não ativa,
  então **não há desfoque** em co-op. Para tê-lo só na metade do dono: ativar `[0xA08350]` (`vcall #75`)
  na abertura e esconder a opacidade dele (`+0x2D8`) nos quadros do outro, como o M5. Não feito.
- **Opacidade dos filhos**: o M5 zera só o `CMenu` e os radiais vistos no `vf75`. Textos/ícones sem
  `INHERIT_PARENT_OPACITY` continuam. Próximo passo: listar os filhos do menu (`+0x110`, como
  CLONE_POWERS mediu no herói) e zerar todos.
- **Entrada do próprio `CMenu`**: o `CMenu` fica com `joyid -1` (como o jogo deixa). Se ele mesmo lê
  algum botão de fechar/confirmar no pad 0 (não visto no `vf80`), o P1 pode fechar o menu do P2.
- **Loadout**: (a) se a escolha passar pela tabela da gun + sync, o P2 não grava `S` (sync pulado no
  clone, `on_power_sync`); solução: rodar o sync do clone com o loadout do P2 trocado (CLONE_POWERS §3
  tem a versão "pula só se diverge"). (b) leitores de `S+0x1C0` fora do `vf8` (`func_001705B4`,
  `CHeroPowersManager::vf5` fora do tick da gun, `func_000F0020`, `func_00128F44`) veem o loadout de quem
  estiver em `S` no momento. (c) um autosave no meio da janela do P2 grava o loadout do P2 como do P1.
- **Outras lentidões globais** fora do menu (slot 14 da mira da gun, slots de garra/pulo) continuam
  valendo para os dois; só ficam presas em 1.0 enquanto um menu de poderes está aberto.
- Com `PS3RECOMP_PPU_PROBE=1` o probe de contagem também se registra em 0x1768B8; quem vence é o
  primeiro registro (o do `coop.c`, construtor). Não testado.

## 6. Confiança

| Afirmação | Marca |
|---|---|
| gun `vf8` abre 690/691 pelo pad do dono, com `+0x1F07` | code |
| `func_001BADB8` = acha o `CMenu` do registro e ativa; joyid só se 0/1 | code |
| radial lê o pad `[+0x49C]`, só o ctor grava (= 0) | code |
| relógio `0x9BFC70`: slots 0..18, produto = escala do dt do jogo | code |
| pausa de menu = slot 3 = 0.0, som, fundo, contadores | code |
| nativo 0x948 → slot 11 | code |
| o menu de poderes usa slot 3 ou 11 | guess (log decide) |
| opacidade lida dentro do driver de render | guess (`frames hidden` + olho decidem) |
| script do menu equipa pelo nativo 0x9AF | guess (`the menu's script asked for the hero` decide) |
| comportamento em jogo de M1..M5 | não medido |
