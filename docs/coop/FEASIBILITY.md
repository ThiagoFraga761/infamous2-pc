# Segundo personagem controlável (aliado no controle 2): viabilidade

Análise estática do `EBOOT.elf` (BCUS98125 01.00) e do índice em
`work/runs/re`. Nada foi rodado. **[código]** = lido; **[palpite]** = hipótese.
Nomes de personagem e classes: ver [CHARACTERS.md](CHARACTERS.md).

## Veredito

**Plausível, com risco médio-alto.** O motor já tem três ganchos que parecem
feitos para isso (objetos "jogáveis" em lista, controle por objeto, dois
controles lidos por frame), mas o código de `CHero` assume ser *o* herói em
centenas de lugares, e a câmera ainda não foi lida. Um aliado jogável de verdade
(poderes, mira, HUD) é grande; um aliado que anda, pula e ataca com o
controle 2 é viável. Primeiro passo barato: um teste ao vivo de `PLAYABLE`
e do ponteiro de controle (seção 6), sem mexer no lift.

## 1. O herói [código]

- `CHero`: classe 11, filha de `CStep`, 0x2BC0 bytes, ctor 0x14E914, Create
  0x6BCEE4 (chamado por ponteiro, via info de classe +0x10). Irmã de `CNpc`.
- É criado como qualquer objeto do nível: a fábrica genérica por id de tipo
  (tabela de infos de classe), vinda dos dados do mapa. Nenhum ctor grava
  global: `CHero::CHero` tem 0 escritas em dados.
- **Singleton**: não achei o ponteiro. Candidato [palpite]: global
  0x9BFC70, campo +4 (0x9BFC74), lido por 812 funções; p.ex.
  `CFollowHeroTactic::vf6` (0x6FBDC) grava `*(0x9BFC74)+0x5A0` na tática
  (+0xB0). A mesma estrutura tem o relógio de frame em +0x24 (0x9BFC94,
  lido em 0x18C38C e 0x18BBFC). O indexador não vê escritor de 0x9BFC74
  (grava por base diferente); falta achar quem escreve. Não confundir com
  0xA011A4: é uma lista de ouvintes de eventos do herói (passada a
  `func_004A3770`/`4A38E0`, que são add/remove de nó de evento), não o
  ponteiro do herói [código].
- Flags de herói por campo (script): `IS_PAUSE_ENABLED` +0x1F06,
  `IS_PING_ENABLED` +0x1F05, `INCAPACITATED` +0x1EFD, pontos de magia +0x1F38
  etc. Vivem no objeto, então um segundo `CHero` teria estado próprio.

## 2. NPCs [código]

Um aliado é um `CNpc` (id 9, 0x2070 B, ctor 0x1E0900, Create 0x6BD01C),
criado pelo mesmo mecanismo. Kuo/Nix etc. são dado, não classe
(CHARACTERS.md, seção 1). Comportamento = `CNpcSkill` + lista de
`CTactic`.

## 3. Como o controle chega ao CHero

Cadeia lida do código:

1. `cellPadGetData` tem um único chamador, `func_0018B724` (0xBB4 B), que
   atualiza **uma** estrutura de controle (porta em `+0x20`).
2. Seu chamador `func_0018C2D8` roda `cellPadGetInfo2` e chama
   `func_0018B724` **duas vezes**: para 0xA058D0 e 0xA05F60 (stride 0x690),
   ou seja, **dois controles já são lidos por frame** [código]. Um terceiro
   slot em 0xA065F0 (base + 0xD20) é o padrão do próximo item
   [palpite: pad "combinado"]. Falta confirmar se o port runtime
   (`PAD_*` do ps3recomp) entrega dados na porta 1.
3. Objetos leem o controle através de `CJoyStickThunk` (classe 348, 0x18
   B; ctor 0x18A08C). Guarda um ponteiro em +0x14; os getters leem floats
   dele (`get_?` 0x189A40 = `lfs 4(ptr)`). Se o ponteiro vier nulo, usa
   **0xA065F0** [código].
4. `CPo::get_JOYSTICK` (0x28FC0C) cria o thunk com `*(this+0x2B4)`:
   **cada `CPo` tem um slot de controle no offset 0x2B4**, nulo = padrão
   [código para a leitura; que 0x2B4 seja só do `CPo` é palpite, outras
   classes usam 0x2B4 para campos próprios, mas `CPo` termina em 0x320].
5. As skills (`CPoleSkill::vf8` lê +0x2B4 em 0x220728; tipos de skill de
   movimento/herói não foram lidas uma a uma) consomem o thunk. Não li o
   caminho completo de `CHero` até os botões.
6. Câmera: `CCmStandard` (id 180, ctor 0x77628, 0x350 B) tem
   `DISABLED_JOYSTICK_AXES` +0x270, ou seja lê um stick. Alvo/sujeito da
   câmera **não achado** [lacuna]. Câmera de jogo = família `CCm*`
   (`CCmStandard`, `CCmSnipe`, `CCmFixed`, ...), disparada por `CCameraDriver`
   (id 144) e `CCameraVolume`; nenhum membro de script chamado
   target/hero/focus.

## 4. Jogável: lista de objetos [código]

`CPo.PLAYABLE` (get 0x28F8EC, set 0x28F92C) é flag de **todo** `CPo`,
incluindo `CNpc`: ligar insere o objeto numa lista encadeada (cabeça
0xA112B0, próximo em `obj+0x2B8`). Desligar tira. Só `set/get` e o
inicializador 0x28F9EC aparecem como usuários da cabeça no índice, então
**não sei quem lê a lista** (o consumidor deve usar outra base de TOC)
[lacuna]. Também existe `CXoSolve::DROP_CONTROLLER` (0x4E51F4, só chama
0x4694CC): método de script para largar o controlador do objeto.
Hipótese [palpite]: `PLAYABLE` é a base do possess de torreta, míssil,
binóculos e do modo editor (todos `CPo`), logo já existe "trocar quem eu
controlo".

## 5. Táticas de aliado [código, exceto interpretação]

- `CFollowHeroTactic` (484): `vf5` (0x681CC) = ativa se a tática base está
  ativa e a lista de eventos do herói tem destino; `vf6` (0x6FBDC) mira em
  `hero+0x5A0`. Campos: `HERO_PREDICTION_TIME` +0x54, `TELEPORT_TARGET`,
  `CAN_RESTART_TELEPORT` +0x4C, `IMPATIENT_ANIMATION` +0x48.
- `CBuddyAttackTactic` (487): campo `target` +0x5D0 (1488); `vf8`
  (0x71758) valida o alvo com a classe: `vtable#4` (info) e `id <= 8`,
  isto é, só aceita alvo que seja `CPo`/`CStep` [código]. Parâmetros por
  script: `SET_ATTACK_RANGE_HERO`, `FORCE_ATTACK`, `IS_FIRE_ALLOWED`.
- Escolha de alvo/movimento é por tática com prioridade (`PRIORITY` +0x28,
  `ENABLED`). Ambas têm "hero" cravado: a distância/posição vem do ponteiro
  global do herói. Um aliado controlado por humano precisa **desligar**
  estas táticas (`ENABLED`, via `set` 0x36E4C4) em vez de reescrevê-las.

## 6. O que um gancho do controle 2 precisaria

Do mais barato ao mais caro:

1. **Provar o slot**: com o aliado como `CNpc` na cena, gravar em `npc+0x2B4`
   um ponteiro para a estrutura de controle da porta 1 (0xA05F60), e ligar
   `PLAYABLE`. Ver se o thunk lê o stick do controle 2. Gancho no host:
   `work/port/ppu_native.cpp` (convenção das funções PPU nativas) ou
   `re_trace.c` para observar.
2. **Cortar a IA**: `ENABLED=false` nas táticas do aliado e na skill de
   comportamento (`CNpcSkill`), para ele não brigar com o input.
3. **Movimento**: as skills do herói (`CHero*Skill`, balanced run
   `CBalancedRunSkill`) não são do `CNpc`; o aliado teria que ganhar uma
   skill que traduza o thunk em locomoção. Não existe: custo alto.
4. **Câmera**: manter a do herói (screen compartilhada) é o caminho de menor
   risco; câmera por jogador = fora do alcance.
5. **Entrada do menu/UI**: `CMenu.JOYSTICK_THUNK` (get 0x1B8E18) mostra
   que a UI também usa thunk; o controle 2 não deve abrir menu do herói.

## 7. Riscos

| Risco | Nota |
|---|---|
| Ponteiro global do herói em ~800 funções | Qualquer código "do herói" que mire o aliado errado quebra a IA inimiga; não se resolve sem trocar o ponteiro por frame. |
| Slot 0x2B4 e a porta 1 não confirmados | Ponto de falha do plano 1; o teste ao vivo decide. |
| Quem lê a lista `PLAYABLE` | Sem leitor visto; pode ser inútil sem script do jogo. |
| Câmera | Sem alvo achado; um aliado fora da tela do herói ficaria sem câmera. |
| Poderes (`CHeroGunSkill` 0x1170 B, `CHeroPowersManager`) | Presos a `CHero`; aliado terá no máximo movimento e golpe. |
| Port/lift | Funções PPU são lifted; hook só por `ppu_register_function` (indireto) ou por substituição em `ppu_native`. Chamadas diretas `bl` entre funções não passam por hook (ver RESEARCH.md, seção 5). |
| Rede/save | Estado do aliado entra no save do herói? Não lido. |

## 8. Lacunas, em ordem de utilidade

1. Escritor do ponteiro do herói (0x9BFC74?).
2. Quem lê a lista 0xA112B0 e o que `PLAYABLE=1` muda.
3. Alvo da câmera (`CCm*` update, `CCameraDriver`).
4. Confirmar o slot +0x2B4 e a porta 1 em execução (traço, `re_trace.c`).
5. Quem chama o `Create` de `CHero` e `CNpc` (spawner genérico, dados do nível).
