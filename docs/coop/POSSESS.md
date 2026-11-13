# P2 "possuindo" um aliado NPC (Kuo, Nix, Zeke): fase A

Objetivo: o P2 joga como o personagem de verdade (animações, golpes e poderes dele), não como um Cole com
outra pele. Ideia: o jogo já spawna Kuo/Nix/Zeke como NPC aliado nas missões, com grafo de animação,
ataques e poderes próprios, dirigidos por IA; trocar a decisão da IA pelo pad do P2.

Fontes: `EBOOT.elf` via `work/tools/re/who.py` (estático) e um spike rodando
(`PS3RECOMP_COOP_P2_MODE=possess`, `coop_ally.c` `poss_tick`). Legenda: **[código]** lido na instrução,
**[medido]** visto rodando, **[palpite]**, **não achado ainda** (procurei e não achei),
**não existe** (procurei e o jogo não tem).

## 0. Veredito: GO, com ressalvas

- O spawn fora de missão funciona: Kuo nasce como `CNpc` com a própria estratégia, de pé, com a pose e o
  idle dela, sem travar e sem crash [medido].
- O "cérebro" é em camadas (estratégia -> táticas -> skills), e os ataques dos aliados já têm entrada de
  script para **forçar um ataque** contra um alvo (`FORCE_ATTACK`) [código]. Isso é a costura para os
  botões.
- Movimento: o NPC só anda por skills de movimento (`CMoveToPointSkill`, com alvo em posição), em geral
  presas à malha de caminhos [código]. É a costura para o analógico, mas ninguém cria essa skill sem uma
  tática; o protótipo precisa adicionar uma tática ou empurrar a skill.
- Ressalvas grandes: pulo e escalada livres **não existem** para NPC (só pulos roteirizados até um ponto);
  câmera, HUD, morte e o leash do co-op hoje são todos do `CHero` clone.

## 1. Spawn fora de missão [código + medido]

- Pacote: pela fila de slots (ALLIES.md 3), como já é feito para o corpo de aliado.
- Spawn: `func_002A2B78(out, site, idDoArquivo, 0, -1)` com o site do herói (`CHeroSite`) e o id do arquivo
  = símbolo do personagem (ALLIES.md 2.3: `kuo_conduit` 0x78E...). O contêiner de Kuo tem **76 objetos**;
  o 0 é o `CNpc` (vtable `0x8E0908`, classe 9, registro `SNpcData` 0x239); o resto são `CGun`/efeitos/
  luzes/`CSo` do arquivo.
- Medido (`runs/allyanim_kuo_165650_350432`, screenshot `kuo_npc.png`): `CNpc 0x4A25D8B0`, gerente de
  skills `+0x378`, a skill raiz é o próprio `CNpcSkill` (vtable `0x8E0C70`), estratégia
  `CAngelCustomStrategy` (vtable `0x8D4F98`). Posta ao lado do clone com `CXo::set_pos` (0x46C884) ela
  **fica parada** no idle dela: a estratégia custom vem sem táticas (quem as põe é o script da missão,
  `ADD_TACTIC`).

## 2. O cérebro do NPC [código]

| Peça | Onde | Notas |
|---|---|---|
| `CNpcSkill` (397, 0x820 B) | `func_002F6FF8([npc+0x378], 397)` (é o `get_NPC_SKILL` 0x6ABBB4) | `STRATEGY` em `+0x350` (getter 0x69CD7C); ordens `SET_IDLE/WANDER/ASSAULT/GUARD/PATROL_ORDER`, `CANCEL_ORDER`, `ADD_ATTACK`, `gun`, `ENEMY` |
| `CStrategy` (430) e filhas | `CAngelCustomStrategy` (Kuo), `CDevilStrategy` (Nix), `CSkirmishStrategy`... | `FIND_TACTIC` (0x4E9AA4 -> `func_0036F254`), `ENABLE_TACTIC` (0x4E3334 -> `func_00370078`), `ENABLE_ALL_TACTICS`; `CCustomStrategy`: `ADD_TACTIC` (0x4EA730), `REMOVE_TACTIC`, `SET_HANDLER`, `PRE_UPDATE_FUNCTION` |
| `CTactic` (447) | 58 filhas; vtable base `0x8E7BB0` | `PRIORITY` `+0x28`, `ENABLED`, `IS_ACTIVE`: a estratégia escolhe a tática ativa por prioridade **[palpite no critério]** |
| skills de movimento | `CMovementSkill` (386) -> `CMoveToPointSkill` (389, 0x180 B), `CFollowPointListSkill`, `CFollowShapeSkill` | alvo: `target_position` `+0x140`, `target_object` `+0x12C`, `GOAL_SLACK` `+0x160`; `SET_GOAL` (0x4DEA04) -> **`func_002FBF60(skill, objAlvo, folga f1, posição v2)`**, chamado por 28 lugares (táticas). `MAX_MOVE_SPEED` `+0x28`, `MASTER_MOVE_SPEED` `+0x30`, `LIMIT_TO_PATH_MESH` `+0x94`, `IDLE/MOVE/LAUNCH/LAND_ANIMATION` |

**Pontos de decisão por quadro**: o tick é o do gerente de skills (`CSkillManager::vf5`, CLONE_SKILLS.md)
que roda o `CNpcSkill`; a estratégia escolhe a tática; a tática (`vf5`/`vf6` de cada uma, ex.
`CFollowHeroTactic::vf5` 0x681CC chama `CTactic::vf5` 0x36E478) empurra skills de movimento/ataque.
**A função que escolhe a tática a cada quadro: não achada ainda** (o laço do `CStrategy` não foi lido).

**Costura mais estreita** [palpite, a provar na fase B]:
- movimento: manter (ou criar) um `CMoveToPointSkill` no gerente do NPC e chamar `func_002FBF60` a cada
  quadro com `posição do NPC + direção do analógico (relativa à câmera do P2) x 300 cm`, `folga` pequena,
  e as táticas de movimento da IA desligadas (`ENABLE_TACTIC 0`). A locomoção, o grafo de animação e a
  malha de caminho continuam sendo os do NPC;
- ataques: `FORCE_ATTACK` da tática de ataque (abaixo) contra um alvo; nada da IA de mira roda.

## 3. Poderes [código]

| Quem | Classes | Entrada para forçar | Alvo |
|---|---|---|---|
| Kuo (gelo) | `CAngelCustomStrategy`, **`CAngelIceAttackTactic`** (486, ctor 0x6C22C) | `FORCE_ATTACK` (0x4E5AF0 -> `func_0006C87C(tática, idAtaque, objAlvo, flag)`), `SET_ATTACK_PARAMS`, `ENABLE_ATTACK`, `END_FORCED_ATTACK`, `CURRENT_ATTACK` | `target` `+0x5E8` (objeto); **`ASSIST_SOURCE_POINT` `+0x670` / `ASSIST_TARGET_POINT` `+0x680`** (pontos) |
| Nix (fogo/óleo) | **`CDevilStrategy`** (439), `CDevilMoveTactic`, **`CFirebirdTactic`** (507), `CGroundVineTactic`, `CTeleportStompTactic`, `CFetchPedTactic` | na estratégia: `FORCE_FIREBIRD` (0x4E085C -> `func_000BDA60`), `FORCE_GROUND_VINE`, `FORCE_MAGIC`, `FORCE_TELEPORT_STOMP`, `FORCE_FETCH_PED`, `END_*`; `CFirebirdTactic::FORCE_ATTACK` | `CFirebirdTactic.target` `+0xB8`; `NOTIFY_HIT_OBJECT` |
| Zeke (armas) e aliados genéricos | **`CBuddyAttackTactic`** (487) + `CNpcSkill.gun` / `CGun` (`FIRE_AMMO`) | `FORCE_ATTACK` (0x4E131C -> `func_0006EBD4`), `SET_ATTACK_PARAMETERS`, `SET_ATTACK_RANGE_SELF/HERO` | `target` `+0x5D0`, `target_position` getter 0x69C5C |

"Angel" = Kuo e "Devil" = Nix nos nomes de classe [palpite pelo conjunto de táticas].

**Atirar num ponto em vez de num alvo**: a Kuo tem `ASSIST_TARGET_POINT`, mas quem o lê **não achado
ainda**; os `FORCE_ATTACK` recebem um objeto. Plano: um objeto marcador (um `CXo`/`CSo` do próprio
arquivo, sem modelo) posto a cada quadro no ponto de mira da câmera do P2, e passado como alvo.
**Os ids de ataque** (`idAtaque` do `FORCE_ATTACK`) são símbolos do script da missão: **não achados ainda**.

## 4. O que quebra

| Sistema | Hoje | Com o NPC |
|---|---|---|
| Câmera do P2 | `cam2` com sujeito = clone (`func_00076D14`, `stw r4,0x11C(cam)`) | trocar o sujeito para o NPC é uma escrita; ou manter o clone escondido e colado no NPC (o resto do co-op segue funcionando) |
| Dano/morte | `CHero` do clone, respawn do co-op (BUG_HUNT H1) | o NPC tem vida/morte próprias (`IS_DEAD`, `WOUNDABLE`, `KILLABLE_BY_NPC`); morre como NPC, sem reiniciar o mundo; respawn = respawnar o arquivo |
| HUD do P2 | medidores do `CHero` (`CDamageMeter`...) | não há HUD de NPC: **não existe**; teria que ser desenhado à parte ou ler a vida do NPC |
| Leash/put-back, unstick | `coop.c` sobre o clone | precisam de versão para o NPC (ou o truque do clone colado) |
| Menu do P2 (menu2) | por pad | segue igual (é por pad); os poderes do menu são do herói e não valem para o NPC |
| Pulo / escalada | `CHero` (parkour, barras, grind, planar) | **não existe** para NPC: só `CJumpToEnemyTactic`, `CJumpEscapeTactic`, `CAnimJumpToPoint` (pulo roteirizado até um ponto), `CTeleportStompTactic` (Nix), e o andar na malha (`LIMIT_TO_PATH_MESH`, desligável) |

## 5. Plano da fase B (Kuo primeiro)

1. Desligar as táticas que ela tiver e garantir um `CMoveToPointSkill` no gerente (adicionando
   `CMoveToPointTactic` via `ADD_TACTIC` ou criando a skill); por quadro, `func_002FBF60` com o alvo do
   analógico.
2. Câmera do P2 no NPC (sujeito do `cam2`), clone escondido e colado nela.
3. R1 = `FORCE_ATTACK` da `CAngelIceAttackTactic` contra o marcador no ponto de mira (ids de ataque a
   achar: logar os `FORCE_ATTACK`/`ADD_ATTACK` que o script das missões da Kuo chama).
4. Nix (`FORCE_FIREBIRD`...) e Zeke (`CBuddyAttackTactic`).
