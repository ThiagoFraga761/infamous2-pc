# HUD por jogador na tela dividida (pesquisa)

Estático (`work/tools/re/who.py`) + o que a tela dividida M2 (A-alt, `SPLIT_SCREEN.md` §5,
`work/port/coop.c` `on_render_driver`) já mostrou ao vivo. Nada medido ao vivo para este doc.
Legenda como nos outros: **[código]**, **[medido]**, **[palpite]** (com o teste que decide).

## 0. Resumo

- Em A-alt **cada quadro já desenha o seu próprio HUD**: o HUD são draws planos no display buffer
  do quadro, depois da cena (`[uw-hud] flat draws into the display buffers`, `rsx_draw_engine.c`),
  e o backend põe o display buffer inteiro na metade do tag. Então a metade de baixo já mostra "um
  HUD" — o do P1, porque os medidores apontam para o h1. **Não é preciso desenhar nada em outro
  lugar nem cortar o HUD por metade**: basta que, nos quadros da v2, os medidores mostrem o clone.
  **[medido]** (o HUD aparece nas duas metades) + **[código]**.
- Os medidores guardam o herói num membro próprio, não no global `0xA011A4`:
  `CDamageMeter.hero` e `CMagicMeter.hero` em `+0x320` (HERO_LOADER §4) **[código]**.
- Caminho mais barato: **E-HUD1** (ler) e **E-HUD2** (trocar `+0x320` para o clone nos quadros
  ímpares, só no trecho em que o medidor lê o herói). O caminho limpo (segunda instância de HUD
  ligada ao clone, visível só nos quadros da v2) vem depois, se o E-HUD2 mostrar animação
  misturada.

## 1. Classes [código]

| Classe | id | Tamanho | Vtable | Membros que importam |
|---|---|---|---|---|
| `CUno` (UI_NEW) | 76 | 0x320 | 0x8F0358 (+ sub-objetos @0xA0 0x8F04A0, @0x100 0x8F04BC, @0x108 0x8F04D4) | `USE_HUD_ALPHA` +0x310, `INHERIT_PARENT_OPACITY` +0x312, `IS_TRIGGERED`, `width`/`height` |
| `CLiveMeter` | 79 | - | 0x8F01A8 | `METER` +0x31C (o widget da barra) |
| `CDamageMeter` (vida) | 80 | 0x330 | 0x8EFFF8 | `hero` +0x320 |
| `CHealthMeter` | - | - | - | filho de `CLiveMeter` (não lido) |
| `CMagicMeter` (energia) | 82 | 0x330 | 0x8EFC98 | `hero` +0x320, `BOOST_UI` +0x324, `BOOST_METER` +0x328 |
| `CMeleeComboMeter` | 83 | 0x330 | 0x8EFAE8 | `ULTRA_UI_ANIMATION` (sem `hero` próprio: **[palpite]** lê o global ou o pai) |
| `CLayout`, `CWidget` (0x380), `CTextWidget`... | 105, 97 | | | a árvore de UI montada por script (`ADD_WIDGET_BY_CLASS`, `SET_LABEL`) |

Outros filhos de `CUno`: `CControlPrompt`, `CDialogBox`, `CMapDisplay`, `CMenu`, `CMissionStamp`,
`CRadialMenu` (roda de poderes), `CUiCounter` (contadores). Todos de um só jogador.

## 2. Onde o HUD entra no quadro

| Passo | O que se sabe | Status |
|---|---|---|
| Valor do medidor | o tick do medidor (`CXoSolve`, lógica do jogo, antes do driver de render) lê `hero` e anima o `METER` | **[palpite]**: o tick de `CLiveMeter`/`CDamageMeter` não foi lido; decide: E-HUD1 (o valor muda antes ou dentro de `func_002D07CC`?) |
| Desenho | `CLayout::vf80` (0x6888DC, slot 80 de `CLayout`/`CWidget`) é chamado de `func_002D5C34` (montagem do passe da view) e de `func_002D73D4` | **[código]**; que esse vf80 seja o desenho dos widgets é **[palpite]** (o corpo tem 4 bytes: stub/`blr`, então o desenho real é outro slot ou outro gerente) |
| Destino | display buffer do quadro, depois da cena; o backend aperta os draws planos no meio 16:9 (`PS3RECOMP_UW_HUD`) | **[código]** (rsx_draw_engine `[uw-hud]`) |
| Tela dividida | display buffer inteiro -> metade do tag (`vk_split_compose`); o HUD vai junto | **[código]** + **[medido]** |

Consequência: não existe um "passe de HUD" separado a recortar. O HUD de cada metade é o HUD do
quadro daquela metade.

## 3. Opções

| # | O quê | Custo | Risco |
|---|---|---|---|
| H1 | Nos quadros da v2, `+0x320` de `CDamageMeter`/`CMagicMeter` = clone (salvar, trocar, restaurar), no mesmo ponto do quadro em que o medidor lê o herói | baixo (`coop.c`, mesmo padrão da troca da view) | o medidor interpola/anima (piscada de dano, recarga): com o herói trocando a cada quadro, a animação mistura os dois (barra "tremendo" entre dois valores) **[palpite]**; poderes da roda (`CRadialMenu`) continuam do P1 |
| H2 | Segunda instância de cada medidor, `hero` = clone, visível (`IS_VISIBLE`/opacidade) só nos quadros da v2, e a do P1 escondida nesses quadros | médio: spawn pelo bloco do medidor (`Create` 0x6BF010 / 0x6AB1C8, como `v2_spawn`), pendurar no mesmo `CLayout` do HUD (`ADD_WIDGET_BY_CLASS` / árvore do script) | a posição/escala vem do layout do script; achar o pai certo |
| H3 | HUD inteiro duplicado pelo script do HUD com `hero` = clone | alto | scripts de missão mexem no HUD do P1 |

## 4. Primeiro passo mais barato

**E-HUD1 (só leitura, ~30 linhas em `coop.c`)**: uma vez por segundo, achar as instâncias de
`CDamageMeter`/`CMagicMeter` (vtables 0x8EFFF8 / 0x8EFC98; varrer a lista de objetos do mundo
como `pick_puppet` varre os NPCs, ou observar os construtores 0x423F24 / 0x423E4C com
`ppu_native_register`, como `on_hero_ctor`) e logar `+0x320` (deve ser h1), `+0x31C` (METER) e o
valor da barra. Responde: quantas instâncias, se `hero` é mesmo h1, e em que ponto do quadro o
valor muda (antes ou dentro do driver).

**E-HUD2**: H1 atrás de `PS3RECOMP_COOP_SPLIT_HUD=1`: trocar `+0x320` nos quadros da v2 no trecho
que E-HUD1 apontar (se o valor é calculado no desenho: dentro de `on_render_driver`, junto da troca
da view; se no tick: precisa de um gancho no tick do medidor, um `ppu_native_register` no slot do
tick, com troca e restauração em volta). Olhar a barra de baixo com o P2 levando dano. Se a
animação misturar, passar para H2.

## 5. Lacunas

- Tick e desenho de `CLiveMeter` não lidos (qual slot da vtable 0x8F01A8 lê `hero`).
- `CMeleeComboMeter` e `CRadialMenu`: de onde tiram o herói.
- O HUD ainda vai para o meio 16:9 de cada metade (UW_HUD); numa metade 4,8:1 ele fica pequeno
  no centro. Escala do HUD por metade é outro ajuste (backend), não do jogo.
