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

## 6. Fase B, primeiro passo: a Kuo anda sob o P2 [código + medido + testado]

Como ficou (`PS3RECOMP_COOP_P2_MODE=possess`, `coop_ally.c` `poss_drive`):

- O clone continua sendo o que o P2 controla (pad, câmera, leash, menus, pulo/escalada), mas
  **escondido** (`hide_body` + `hide_kit`), e a Kuo **segue o clone** pela locomoção dela: em vez de colar
  o clone nela, a meta de movimento dela é a posição do clone. Assim a câmera do P2, o analógico relativo
  à câmera e todo o co-op seguem funcionando sem mexer no `coop.c`.
- Movimento: `func_002F6FF8(gerente, 389)` acha o `CMoveToPointSkill` (vtable `0x8E4CA8`) na cadeia do NPC;
  se não está, `func_002F6C24(npcSkill, 389, 10)` empurra (é o que o `func_001F0FDC`, troca de modo do
  `CNpcSkill`, faz) e só pede de novo depois de 500 ms (o push vale no próximo tick do gerente). Por
  quadro do jogo: `func_002FBF60(skill, 0, folga 80 cm, posição do clone)`. Quando ela chega, a skill acaba
  e é empurrada de novo.
- Longe demais (> 12 m no plano ou > 6 m na altura: escalada, pulo, corrida do Cole mais rápida que a
  dela): `CXo::set_pos` ao lado do clone.
- Morte: `CNpc::get_IS_DEAD` (0x1DC2F4) -> `UNSPAWN` e spawn de novo do arquivo 2 s depois.

Medido (`runs/allyanim_kuo_170307_401217`): o `CMoveToPointSkill` fica vivo e ela anda/corre com a
animação **dela** atrás do P2 (posições do log seguindo as do clone com 3..9 m de atraso); correndo, o
Cole é mais rápido e há "put back" a cada poucos segundos. Screenshot:
`runs/allyanim_kuo_170307_401217/kuo_possess_walk.png` (1º quadro: a Kuo correndo na rua com o próprio
passo; o Cole que aparece é o P1).

Ataque de gelo: `func_00381B88(estratégia, 486)` (o corpo do `ADD_TACTIC`) cria uma
`CAngelIceAttackTactic` (vtable `0x8D7A58`) na estratégia dela, mas **a tabela de ataques vem vazia**
(`+0x54 = 0`). A tabela (`+0x50`, entradas de 176 B, id na palavra 0; procurada por `func_00067C54`) não é
preenchida pelo `SET_ATTACK_PARAMS` (0x4E58A4 -> `func_00068AC8`: só atualiza um id que já existe; args
`[0]` id, `[3]` padrão 506, vetores de alcance/ângulo com padrões 15/0,25, 1, 500/1000, 700/800,
-400/400). **Quem cria as entradas e quais são os ids: não achado ainda** (palpite: dados da tática no
pacote da missão da Kuo, que não está carregado). Por isso o R1 só loga (`[coop possess] R1: attacks 0`)
e ainda não dispara.

Ainda não feito: ataques (Kuo/Nix/Zeke), HUD de vida, câmera colada nela em vez do clone, velocidade
igual à do Cole.

## 7. Velocidade e o ataque de gelo [medido + testado]

**Velocidade**: o `CMoveToPointSkill` tem dois blocos de parâmetros: animações em `+0x40` (`IDLE` `+0x40`
= `0x3928D`, `LAUNCH` `+0x44`, `MOVE` `+0x48` = `0x3928E`, o strafe de locomoção **próprio da Kuo**,
`LAND` `+0x4C`) e movimento a partir de `+0x40` também (offsets dos membros + 0x40: `MIN_MOVE_SPEED`
`+0x64` = 5, `MAX_MOVE_SPEED` `+0x68` = FLT_MAX, `max_acceleration` `+0x6C` = 1000,
**`MASTER_MOVE_SPEED` `+0x70` = 1,0**, `SLACK_DISTANCE` `+0x7C` = 50, `LOOK_AHEAD_DISTANCE` `+0x88` = 300).
A velocidade vem do clipe vezes o `MASTER_MOVE_SPEED`; agora ele vai de 1,0 (até 3 m do P2) a 2,4 (9 m).
Corrida de 8 s sem "put back" (`runs/allyanim_kuo_171032_475303`); os que restam vêm de teleportes do
próprio clone (unstick/leash do co-op, 47..49 m de uma vez) e do início.

**Ataque**: entrada da tabela de ataques (`+0x50` dados, `+0x54` contagem, até 8 entradas inline de
176 B a partir de `+0x60`; `func_00068AC8` cria quando o id é novo, atualiza quando já existe):
`+0` id, `+4` chave da animação do ataque (tocada por `func_001F5C5C(npcSkill, chave, 49, 0, -1)`),
`+8` chave da mira (feita como `CAnimBlendAim`, tipo 839, do dicionário dela), `+0xC` = 506 por padrão,
`+0x30` float, `+0x34` flags. O `FORCE_ATTACK` só grava id/alvo/flag (`+0x658/+0x65C/+0x660`); a
execução é do `vf6`/`vf8` da tática (`func_0006FC30`), quando a tática fica ativa.

O dicionário da Kuo (`kuo_conduit`) tem 387 `CAnimation`, 3 `CAnimBlendAim` e 11 `CProxySite`;
os dela (chaves > 0x10000) ficam em `0x3925C..0x392E1`. Com `SET_ATTACK_PARAMS(id 0x39288, ataque
0x39288, mira 0x39289)` + `FORCE_ATTACK(0x39288, P1)` a tática fica ativa e **a Kuo solta o jato de
gelo** (screenshot: `runs/allyanim_kuo_171032_475303/runr1.png`, 2ª linha: o jato branco saindo da mão
dela). O alvo ainda é o P1 (o `FORCE_ATTACK` pede objeto). Depois do 1º ataque o estado `+0x654`
fica em 1 e os seguintes não entram (a tática segura o ataque): falta liberar (`END_FORCED_ATTACK`).

## 8. R1 repetível e alvo de mira [medido]

- Repetir: antes de cada ataque, se a tática ainda tem um ataque forçado (`+0x654 != -1` ou `+0x658`
  setado), `func_0006C810` (o corpo do `END_FORCED_ATTACK`, 0x4D903C) encerra; depois `SET_ATTACK_PARAMS`
  + `FORCE_ATTACK`. Segurar R1 dispara de novo a cada `PS3RECOMP_COOP_P2_COOLDOWN_MS` (padrão 900).
  Medido (`runs/allyanim_kuo_171608_527923`): 4 ataques seguidos com R1 segurado, cada um deixa a tática
  ativa (`+654 1`, `IS_ACTIVE 1`, entrada em `+0x5EC`).
- Alvo: 1º o objeto sob o retículo do P2 (o `RETICLE_TARGET_OBJECT` da gun skill do clone,
  `[[clone+0x378]+0x34]+0xD08`), se for um `CNpc` que não é o P1 nem ela; senão o `CGunTarget`
  (vtable `0x8DD718`) do próprio arquivo dela, posto 7 m à frente do P2 a 1,2 m de altura. Com o marcador
  a 15 m a tática **não** ativava (`+654` ficava 0): o alcance do ataque é menor que isso
  (`SET_ATTACK_PARAMS` padrão: 500/1000 cm) [palpite na causa].
- **Não confirmado em imagem**: nessa rodada a câmera do P2 ficou presa num canteiro e ela saiu do quadro;
  os screenshots não mostram o jato. O jato em si está provado em §7.
- O P1 nunca é alvo (filtro acima).

## 9. Alvo inimigo, varredura, vida, morte [medido]

- **Posição do alvo no log**: agora por `CXo::get_pos` (0x46B568, volta em `v2`); o `CGunTarget` dela não
  tem a matriz em `+0xB0` (o log antigo mostrava ponteiros).
- **Inimigo de teste** (`PS3RECOMP_COOP_P2_TESTENEMY=<cm>`): um `first_thug` spawnado pelo mesmo
  `func_002A2B78` (arquivo `0x764`, o pacote já está nos slots em mundo aberto), com a roupa ligada
  (`show_body`). Ele aparece e fica parado (sem tática). Vira o alvo do R1.
- **Ataque contra ele: a tática ativa, mas nada acerta.** Com o militia a 4,4 m ou 7,3 m da Kuo:
  `+0x654` = 1 e `IS_ACTIVE` = 1 700 ms depois, ela se vira e gesticula, mas não sai jato visível e a vida
  dele fica 300/300 (`runs/possess_kuo_172056_574589/aim.png`). O jato visível de §7 foi contra o P1.
  **Por que contra o NPC não sai: não achado ainda** (palpites: a animação `0x39288` é o gelo de "assist"
  da Kuo para o herói — a tática tem `ASSIST_SOURCE/TARGET_POINT` — e o golpe de dano é outra entrada;
  ou o alvo precisa estar com IA/ativo no mundo).
- **Varredura** (`PS3RECOMP_COOP_P2_ATKSCAN=1`, 16 chaves `0x39288..0x392DF` contra o militia): todas
  aceitas pela tática, nenhuma tirou vida do alvo. Os screenshots dessa rodada pegaram a vista errada
  (sem ela no quadro), então **o que cada chave faz na tela: não medido ainda**
  (`runs/possess_kuo_172159_585423`).
- **Vida**: `CStep` `MAX_HIT_POINTS` `+0x7BC`, `CURRENT_HIT_POINTS` `+0x7C0` (Kuo 300/300, militia
  300/300). Leitura só no log a cada 2 s (`[coop possess] hp ...`): o port não tem uma API de overlay de UI
  para desenhar texto na tela (**não existe** no código do port hoje).
- **Morte** (`PS3RECOMP_COOP_P2_TESTKILL_MS`): `set_CURRENT_HIT_POINTS(0)` (0x6ABD84) deixa a vida em 0,
  mas **ela não morre**: `IS_DEAD` continua 0 e o respawn não dispara. A morte de NPC vem do caminho de dano
  (`CNpc::vf49` 0x1DCCE8 / `ADJUST_HIT_POINTS` 0x4DB490 -> `func_00349584`), não do valor; testar com dano
  real fica pendente.

## 10. Combate nativo: o que destrava e o que ainda não [código + medido]

**Save de teste**: o slot `_0` do save de origem mudou em 14/11 00:35 para "2. Invadindo New Marais"
(24%, cena do barco com a Kuo). Uma rodada nessa versão deu um falso positivo (o militia caiu na água e
morreu com -201). Os testes agora usam uma cópia fixa do save antigo ("23. Energizando Floodtown", 43%):
`runs/allyanim_tools/save_floodtown` via `FS_SAVE_SRC`.

**`CNpcSkill +0x354` é a arma** (`get_gun` 0x69CC28 / `set_gun` 0x6B413C; o objeto apontado tem
`MAX_CLIP_COUNT` `+0x2D4` e `CURRENT_CLIP_COUNT` `+0x2D8`, que é o que `func_001EECF8` lê). Sem arma a
skill não escolhe modo (`+0x3A4` = -1) e nenhuma tática roda. Quem dá a arma no jogo é o script da
missão; aqui `npc_arm` pega o `CGun` (vtable `0x8DD478`) do próprio contêiner do NPC. Medido: com a arma,
o militia vai para o modo 3 (`+0x360`/`+0x3A4` = 3) e a Kuo para o modo 0.

Outras peças medidas:
- militia spawnado fora de missão vem **sem skill raiz** (sem cérebro): `func_002F6C38(gerente, 397, arg)`
  com o arg da raiz da Kuo (0xF) dá a ele um `CNpcSkill` e a `CSkirmishStrategy` (vtable `0x931CA8`);
- `ENEMY_OVERRIDE` (0x1DF148) registra o alvo no rastreador (`CStep +0x1DE8`, `+0x14` = inimigo, via
  `func_00346BA8` e o gerente `0x9BD900`); a relação Kuo<->militia (`func_003441A8`) já é 6 (hostil);
  `CHARACTER_KIND` Kuo 4, militia 11;
- `SET_ASSAULT_ORDER` (0x4E4C9C) e `ENABLE_ALL_TACTICS` (`func_0036F1CC`) não mudam nada visível;
- `KILLABLE_BY_NPC` do militia (`CNpcSkill +0x7D9`) vem 0; foi posto em 1.

**Ainda não há dano**: com tudo isso, o militia em modo 3 não atira na Kuo, a Kuo (modo 0) não ataca
sozinha, e o R1 forçado (tática de gelo ativa, `+0x654 = 1`) não tira vida do militia (300/300 em
`runs/possess_kuo_212038_4182078`, `possess_kuo_212350_32443`). **Por que nenhum NPC causa dano a outro
fora da missão: não achado ainda.** Próximas pistas: o militia em modo 3 precisa da tática de tiro ativa
(`IS_ACTIVE` das táticas da `CSkirmishStrategy`), o `CGun` dele não está na mão (`FIRE_AMMO`/registro da
munição), e o dano da Kuo pode sair por evento de animação (`CStimulus`/`CAttackDamage` do contêiner dela)
que exige que o objeto de dano esteja no mundo.
