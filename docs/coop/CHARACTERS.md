# Personagens do inFAMOUS 2: elenco achado no EBOOT

Estático, só leitura do `EBOOT.elf` (BCUS98125 01.00). Nada foi rodado.
Endereços são de convidado (guest). Legenda: **[código]** = lido do binário
ou do índice (`work/runs/re`); **[palpite]** = hipótese sem confirmação.
Regerar: `work/tools/re/list_characters.py disc/PS3_GAME/USRDIR/EBOOT.elf`
(saída tem strings do jogo: não commitar).

## 1. Achado central: Kuo, Nix e cia. NÃO são classes [código]

Não existe `NpcKuoConduit`, `NpcNix`, `NpcJohn`, `NpcBertrand`, `NpcSara`,
`NpcLaroche`, `NpcIce*`, `NpcPlant*` nem `NpcMilitia*` como classe, RTTI ou
vtable. O binário não tem RTTI; o registro de tipos (553 classes, tabela de
nomes em 0x981780) tem **uma única classe de personagem não-herói: `CNpc`**
(id 9), mais `CBeast` (id 10, filha de `CNpc`) e `CDeadDropBird` (id 12).
Aqueles nomes são strings numa tabela de **marcos de progresso** em
0x9837A8 (36 entradas, ponteiros para as strings em 0x7967E8...):

`NewGame, AreaVilleCochon, NpcKuoFbi, PowersUpgrades1, NpcBertrand,
NpcPlantMelee, NpcPlantEliteA, NpcPlantSuicide, NpcMilitiaHeavy, NpcNix,
PowersUpgrades2, SavedKuo, NpcMilitiaShield, AreaAscentionParish, NpcSara,
NpcPlantGolem, NpcKuoConduit, PowersUpgrades3, NpcPlantSwarmer,
NpcPlantEliteB, PowersChoice, AreaFloodTown, NpcIceSoldier, NpcIceHeavy,
NpcLaroche, PowersUpgrades4, PowerSpawnSwarmer, BeastArrived, AreaGasWorks,
NpcIceGolem, NpcIceElite, PowersUpgrades5, PowerPlagueVision, NpcJohn,
PowersUpgrades6, GameComplete`

Ordem da campanha; função da tabela [palpite]: ids de "primeira
aparição/marco" (telemetria ou troféu). Ninguém a referencia por `lis/addi`;
só o ponteiro de dados em 0x9837A8 (nenhum código lido que a use ainda).

Identidade de personagem é **dado**, em outras três tabelas [código]:

| Tabela | Endereço | Entradas |
|---|---|---|
| códigos de ator (3 letras) | 0x983C50 | Imposter Hro Zek Jhn Kes Kuo Nix Clk Brt Wlf Lro Sra Mil Mm1-4 Plt Pm1-3 |
| nomes de ator | 0x984050 | Zeke John Kessler Kuo Nix Clackity Bertrand Wolfe LaRoche Sara |
| grupos de voz | 0x984084 | HelperEvil HelperGood Cop Npc MaleA-C FemaleA-C AssistBuddy VictoryBuddy SystemicSuccessBuddy HurryUpBuddy HeroSeen... Kuo Nix |

Os códigos de ator e os nomes casam na ordem (Zek=Zeke, Jhn=John,
Kes=Kessler, Kuo, Nix, Clk=Clackity, Brt=Bertrand, Wlf=Wolfe, Lro=LaRoche,
Sra=Sara; Hro = herói) [palpite no casamento, ordem é código]. "Kuo" e "Nix"
aparecem como grupo de voz de aliado: o jogo trata os dois como *buddy*
com falas próprias.

Conclusão: um aliado é um `CNpc` instanciado de dados do nível, com
scripts/skills/tactics diferentes. Nome, modelo e comportamento vêm do
dado (`SNpcData`, struct de dados em 0x791AE0), não de uma subclasse.

## 2. Hierarquia dos objetos controláveis [código]

`CBasic > CSpawnable > CLo > CXo > CXoSolve > CSo > CPo(7) > CStep(8) > {CNpc(9) > CBeast(10), CHero(11), CDeadDropBird(12)}`.
`CPo` = enum `PLAYABLE_OBJECT`: base de tudo que o jogador pode comandar
(também `CTurretPo`, `CSteerableMissile`, `CUvSpotlight`, `CBinoculars`,
`CTool` e as ferramentas do editor UGC). **`CHero` e `CNpc` são irmãos sob
`CStep`**: o herói não herda de `CNpc`.

Tamanho de objeto = `li r4,N` do `Create`. Tabela (ferramentas do editor
omitidas; rodar o script para todas). Táticas: filhas de `CTactic`
(id 447, vtable 0x8E7BB0), criadas pelo alocador 0x48BA90.

| Classe | id | pai | tamanho | ctor | Create | vtable |
|---|---|---|---|---|---|---|
| CPo | 7 | CSo | 0x320 | 0x00290110 | 0x006BD154 | 0x008E2650 |
| CStep | 8 | CPo | 0x1EE0 | 0x003448A8 | 0x006BD0B8 | 0x008E6D98 |
| CNpc | 9 | CStep | 0x2070 | 0x001E0900 | 0x006BD01C | 0x008E0908 |
| CBeast | 10 | CNpc | 0x2080 | 0x0004A160 | 0x006BCF80 | 0x008D6418 |
| CHero | 11 | CStep | 0x2BC0 | 0x0014E914 | 0x006BCEE4 | 0x008DD9F8 |
| CDeadDropBird | 12 | CStep | 0x1EF0 | 0x000588AC | 0x006BCE48 | 0x008D6950 |
| CTurretPo | 13 | CPo | 0x350 | 0x003A5524 | 0x006BCDAC | 0x008E9390 |
| CSteerableMissile | 14 | CPo | 0x3A0 | 0x001BE5E0 | 0x006BCD10 | 0x008DFCA8 |
| CUvSpotlight | 15 | CPo | 0x370 | 0x004300D8 | 0x006C17E8 | 0x008F0890 |
| CBinoculars | 16 | CPo | 0x330 | 0x000581F8 | 0x006C174C | 0x008D66B8 |
| CPicker | 40 | CPo | 0x3A0 | 0x0027B0DC | 0x006C0798 | 0x008E21D8 |
| CTactic | 447 | CBasic | - | - | - | 0x008E7BB0 |
| CIdleTactic | 448 | CTactic | - | 0x00384520 | 0x006AB0D0 | 0x008E8910 |
| CGuardTactic | 449 | CTactic | - | 0x00208494 | 0x006AB07C | 0x008E1190 |
| CBaseScriptTactic | 450 | CTactic | - | 0x00384420 | 0x006AB028 | 0x008E87D8 |
| CDodgeTactic | 451 | CTactic | - | 0x00385D5C | 0x006AAFD4 | 0x008E8290 |
| CMoveToPointTactic | 452 | CTactic | - | 0x00208388 | 0x006AAF80 | 0x008E11F8 |
| CPatrolTactic | 453 | CTactic | - | 0x00385970 | 0x006AAF2C | 0x008E88A8 |
| CFollowPatrolTactic | 454 | CTactic | - | 0x00384484 | 0x006AAED8 | 0x008E8840 |
| CSkirmishTactic | 455 | CTactic | - | 0x003028FC | 0x006AAE84 | 0x008E5498 |
| CCreateShieldTactic | 456 | CTactic | - | 0x0017AB58 | 0x006AAE30 | 0x008DE858 |
| CPanicTactic | 457 | CTactic | - | 0x0035C2FC | 0x006AADDC | 0x008E7698 |
| CJumpEscapeTactic | 458 | CTactic | - | 0x00180C7C | 0x006AAD88 | 0x008DE628 |
| CReacquireEnemyTactic | 459 | CTactic | - | 0x0035AB40 | 0x006AAD34 | 0x008E7700 |
| CReactToNoiseTactic | 460 | CTactic | - | 0x00385CA0 | 0x006AACE0 | 0x008E8770 |
| CThrowGrenadeTactic | 461 | CTactic | - | 0x003858DC | 0x006AAC8C | 0x008E86A0 |
| CUseStimulusTactic | 462 | CTactic | - | 0x003843BC | 0x006AAC38 | 0x008E8638 |
| CMeleeTactic | 463 | CTactic | - | 0x0038434C | 0x006AABE4 | 0x008E85D0 |
| CHoldPositionTactic | 464 | CTactic | - | 0x00384D94 | 0x006AAB90 | 0x008E8568 |
| CFleeTactic | 465 | CTactic | - | 0x001FCB40 | 0x006AAB3C | 0x008E0F80 |
| CIceSpoutTactic | 466 | CTactic | - | 0x0017AD6C | 0x006AAAE8 | 0x008DE7F0 |
| CIceTowerTactic | 467 | CTactic | - | 0x0017E6F4 | 0x006AAA94 | 0x008DE990 |
| CIceTowerIdleTactic | 468 | CTactic | - | 0x0017AEBC | 0x006AAA40 | 0x008DE928 |
| CBumRushTactic | 469 | CTactic | - | 0x003899B4 | 0x006AA9EC | 0x008E8500 |
| CHarryTactic | 470 | CTactic | - | 0x00385AE0 | 0x006AA998 | 0x008E8498 |
| CIceTkThrowTactic | 471 | CTactic | - | 0x0017AFCC | 0x006AA944 | 0x008DE760 |
| CIceMeleeTactic | 472 | CTactic | - | 0x0017AE18 | 0x006AA8F0 | 0x008DE6F8 |
| CAvoidGrenadeTactic | 473 | CTactic | - | 0x00386074 | 0x006AA89C | 0x008E8430 |
| CCustomTactic | 474 | CTactic | - | 0x00387A60 | 0x006AA848 | 0x008E83C8 |
| CSwarmTactic | 475 | CTactic | - | 0x00385FB8 | 0x006AA7F4 | 0x008E8360 |
| CUseTurretTactic | 476 | CTactic | - | 0x0038632C | 0x006AA7A0 | 0x008E82F8 |
| CSniperTactic | 477 | CTactic | - | 0x00309828 | 0x006AA74C | 0x008E5690 |
| CSuicideBomberTactic | 478 | CTactic | - | 0x0005CC1C | 0x006AA6F8 | 0x008D6EF8 |
| CShootAtObjectTactic | 479 | CTactic | - | 0x00384294 | 0x006AA6A4 | 0x008E8228 |
| CGiantTactic | 480 | CTactic | - | 0x0012D724 | 0x006AA650 | 0x008DC858 |
| CGroundVineTactic | 481 | CTactic | - | 0x000B89F0 | 0x006AA5FC | 0x008D9EF0 |
| CFetchPedTactic | 482 | CTactic | - | 0x000BA57C | 0x006AA5A8 | 0x008D9E20 |
| CTeleportStompTactic | 483 | CTactic | - | 0x000B8D40 | 0x006AA554 | 0x008D9DB8 |
| CFollowHeroTactic | 484 | CTactic | - | 0x00068508 | 0x006AA500 | 0x008D7B28 |
| CDevilMoveTactic | 485 | CTactic | - | 0x0006C370 | 0x006AA4AC | 0x008D7AC0 |
| CAngelIceAttackTactic | 486 | CTactic | - | 0x0006C22C | 0x006AA458 | 0x008D7A58 |
| CBuddyAttackTactic | 487 | CTactic | - | 0x0006C0A0 | 0x006AA404 | 0x008D79D0 |
| CWanderTactic | 488 | CTactic | - | 0x001FC368 | 0x006AA3B0 | 0x008E1050 |
| CFollowTactic | 489 | CTactic | - | 0x001FB8B0 | 0x006AA35C | 0x008E0FE8 |
| CReactLightsOutTactic | 490 | CTactic | - | 0x001FC0E4 | 0x006AA308 | 0x008E0F18 |
| CReactToHeroTactic | 491 | CTactic | - | 0x001FC07C | 0x006AA2B4 | 0x008E0EB0 |
| CCaughtInCombatTactic | 492 | CTactic | - | 0x001FC5B4 | 0x006AA260 | 0x008E0E48 |
| CCowerTactic | 493 | CTactic | - | 0x001FB854 | 0x006AA20C | 0x008E0DE0 |
| CPedMeleeTactic | 494 | CTactic | - | 0x001FE03C | 0x006AA1B8 | 0x008E0D78 |
| CZombieTactic | 495 | CTactic | - | 0x0047F184 | 0x006AA164 | 0x008F2FE0 |
| CJumpToEnemyTactic | 496 | CTactic | - | 0x0035AA4C | 0x006AA110 | 0x008E7768 |
| CZombieApproachTactic | 497 | CTactic | - | 0x0047F25C | 0x006AA0BC | 0x008F2F70 |
| CShotgunChargeTactic | 498 | CTactic | - | 0x0017ABE4 | 0x006AA068 | 0x008DE8C0 |
| CIceBeamsTactic | 499 | CTactic | - | 0x0017A2E0 | 0x006AA014 | 0x008DEB60 |
| CSoldierIceBeamsTactic | 500 | CIceBeamsTactic | - | 0x0017B1C8 | 0x006A9FC0 | 0x008DEAE0 |
| CGolemIceBeamsTactic | 501 | CIceBeamsTactic | - | 0x0017B11C | 0x006A9F6C | 0x008DEA60 |
| CGolemMoveTactic | 502 | CTactic | - | 0x0017C3A4 | 0x006A9F18 | 0x008DEBE0 |
| CIceBarrierTactic | 503 | CTactic | - | 0x0017E908 | 0x006A9EC4 | 0x008DE9F8 |
| CIceEliteTactic | 504 | CTactic | - | 0x0017B490 | 0x006A9E70 | 0x008DE690 |
| CScatterTactic | 505 | CTactic | - | 0x00360FC8 | 0x006A9E1C | 0x008E7808 |
| CTackleTactic | 506 | CTactic | - | 0x0028CCC0 | 0x006A9DC8 | 0x008E2518 |
| CFirebirdTactic | 507 | CTactic | - | 0x000B9A30 | 0x006A9D74 | 0x008D9E88 |
| CReactToTargetTactic | 508 | CTactic | - | 0x00388E48 | 0x006A9D20 | 0x008E8708 |

Skills de personagem relevantes (também no índice): `CNpcSkill` (id 397,
0x820 B, ctor 0x1F1728, vtable 0x8E0C70), `CHeroGunSkill` (383, ctor
0x165F14), `CHeroDashSkill` (400, 0x152230), `CHeroTeleportSkill` (406,
0x151844), `CEscortSkill` (404, ctor 0x1FBDA4), `CFollowSkill` (393,
0x112180). `CHeroPowersManager` (429, vtable 0x8E69F8) e `CHeroShield` (67,
ctor 0x48718) também. Subtipos "Npc*" de inimigos (Ice, Plant, Militia,
Golem, Swarmer) existem só como **táticas** (`CIceEliteTactic`,
`CGolemMoveTactic`, `CSoldierIceBeamsTactic`, ...), nunca como classe
de objeto.

## 3. Mapa dos nomes pedidos

| Nome | O que é de fato | Origem |
|---|---|---|
| CHero | classe 11, ctor 0x14E914, Create 0x6BCEE4, vtable 0x8DD9F8 | código |
| CHeroPowersManager | classe 429, só vtable 0x8E69F8 (sem ctor achado) | código |
| CNpcSkill | classe 397 | código |
| CFollowHeroTactic | classe 484, ctor 0x68508, vtable 0x8D7B28 | código |
| CBuddyAttackTactic | classe 487, ctor 0x6C0A0, vtable 0x8D79D0 | código |
| NpcKuoConduit, NpcKuoFbi, SavedKuo, NpcNix | marcos de progresso (0x7968C8, 0x7967E8, 0x796870, 0x796858) | código |
| NpcBertrand, NpcSara, NpcLaroche, NpcJohn | marcos de progresso (0x796808, 0x7968B0, 0x796948, 0x7969E8) | código |
| NpcIce*, NpcPlant*, NpcMilitia* | marcos de progresso, sem classe | código |
