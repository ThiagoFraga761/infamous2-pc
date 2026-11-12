# Skills do clone: por que ele não anda nem anima, e o que dá pra fazer

Estático. Só leitura do `EBOOT.elf` (BCUS98125 01.00) com `work/tools/re/who.py` (`-d`, `-v`),
`work/runs/re/{symbols,index}.json` e o lift (`work/src/recomp/`, só consultado; nada copiado
aqui, só endereço e paráfrase curta). **Nada foi rodado, nenhum processo tocado.** Endereços são
de guest (PPU), `r3` = this, `r4..` = argumentos, tudo big-endian. Complementa `HERO_LOADER.md`,
`CLONE_MOTION.md`, `CLONE_PROBLEMS.md` e `CLONE_TELEPORT.md`.

Legenda: **[código]** = li a instrução / o dado do ELF; **[palpite]** = hipótese sem prova (sempre
com teste); **[lacuna]** = existe e eu não achei / não abri.

---

## 0. Resumo (leia isso se tiver pressa)

1. **A hipótese está certa pelo código: um `CHero` recém nascido por `func_001B2494` não tem
   nenhuma skill.** O `CSkillManager` nasce vazio dentro do ctor do `CStep`
   (`CStep::CStep` 0x3448A8 -> `func_002F7994`, guardado em `obj+0x378`): raiz pendente
   `-1`, lista de skills vazia. Nenhum código nativo do `CHero` cria a raiz. **[código]**
2. **A skill raiz do herói vem de script, não de C++.** O único jeito de pôr raiz é
   `SET_ROOT_SKILL` (0x4DB6A4 -> `func_003421F8` -> `func_002F4B5C`), e os chamadores nativos
   dele são só (a) o método de script, (b) NPC/veículo com `CNpcSkill` (397, arg 15) em
   `func_002CC114`/`func_002CC978`, (c) o "ensure root" do próprio manager
   (`CSkillManager::vf8` 0x2F7D34, que pede `CScriptSkill` 351 / arg 43). Para o `CHero` não há
   chamador nativo. **[código]**
3. **A raiz típica do herói é uma `CScriptSkill` (351, arg 43) que roda uma função de script em
   thread.** `CScriptSkill` é só uma máquina de estados que hospeda a thread
   (`skill+0x2C` estado, `+0x50` id da thread, `+0x54` handle da função). Quem põe a função é o
   método de script `CStep::SCRIPT` (0x4DB65C -> `func_0034200C`). O corpo do script (corrida,
   pulo, mira, `new CJumpSkill`...) **não está no EBOOT**. **[código para a máquina, lacuna
   para o script]**
4. **O clone provavelmente é ticado, mas ticando um manager vazio.** `CStep::vf17` (que o
   `+0x59 = 1` prova que rodou) empurra o nó do `CStep` (`obj+0x314`) no array global `0xA331CC`
   e o nó do manager (`mgr+0x1C`) no array `0xA331F4`. O tick do manager é
   `CSkillManager::vf5` (0x2FC3BC); o tick do herói é `CHero::vf83` (0x14D968). Sem skill, o
   manager não faz nada, então nenhum `CAnimation` é criado e o clone fica em pose padrão.
   **[código nos registros e nas funções de tick; lacuna no laço que consome os arrays]**
5. **Para as skills lerem o pad sombra basta `clone+0x2B4`** (as skills leem
   `skill->ROOT_OBJECT(+0x1C)+0x2B4`). Um byte do clone pode matar tudo: **`CStep::FROZEN`
   em `obj+0x375` != 0 faz o manager pular o tick inteiro.** **[código]**
6. **Menor sequência que vale testar** (detalhe na seção 6): ler o manager do herói 1 e do
   clone; se o clone não tem raiz, `func_003421F8(clone, id_raiz_do_h1, arg_raiz_do_h1)` e, se a
   raiz for `CScriptSkill`, conferir se o estado/thread (`+0x2C`, `+0x50`, `+0x54`) sobe.
   **Não sei se isso basta**, porque a função de script é anexada por `CStep::SCRIPT` a partir
   do frame de script que a chama. O plano B nativo (sem script) é a seção 6.4.

---

## 1. O `CSkillManager` e as skills (layout lido do código)

### 1.1 Manager (`CSkillManager`, id 428, vtable 0x8E5408, 0x18C B) **[código]**

Ctor `func_002F7994(this, owner)`; é um objeto `CBasic` com refcount em `+4` e **quatro
sub-objetos embutidos**, cada um com vtable própria (por isso aparecem os nomes
`CSkillManager@0x14/@0x1C/@0x24`).

| Off | Conteúdo | Evidência |
|---|---|---|
| `+0x14` | sub-objeto A (vtable 0x8E543C; slot 2 = `vf6`, que chama o vcall 9 em cada skill da cadeia) | ctor, `0x65E450` |
| `+0x1C` | **nó de tick** (vtable 0x8E5454; slot 2 = thunk `0x65EDC0` = `CSkillManager::vf5`). `+0x20` = índice dele no array `0xA331F4` (`-1` = fora) | ctor, `0x65EDC0`, `func_002F4238` |
| `+0x24` | sub-objeto C (vtable 0x8E546C): slot 0 -> `vf8`, slot 1 -> `vf9`, slot 2 -> `vf10` | `0x65E91C..2C` |
| `+0x28` | **id de classe da raiz pendente** (`-1` = nenhuma) | ctor, `func_002F4B5C` |
| `+0x2C` | **arg ("trait") da raiz pendente** (`-1`) | idem |
| `+0x30` | **dono** (`CStep*`, referência fraca; `skill+0x1C` copia daqui) | ctor, `func_002F69F4` |
| `+0x34` | **cabeça da cadeia = skill raiz** (0 = nenhuma) | `func_002F3760`, `func_002F4B5C` |
| `+0x38` | **cauda da cadeia = skill folha / ativa** | idem |
| `+0x70` | referência à skill "aguardando completar" (`vf5` chama o vf7 dela e, se verdadeiro, o `vf10` do manager) | `0x2FC4DC..` |
| `+0x74/+0x78` | encadeamento do manager na lista global `0xA24F38/0xA24F3C` | ctor, dtor |

Atenção: o `HERO_LOADER.md` e o `CLONE_PROBLEMS.md` já descrevem `+0x28` e `+0x34`; os
demais offsets são novos.

### 1.2 Skill (`CSkill`, id 350, vtable 0x8E5360) **[código]**

| Off | Conteúdo |
|---|---|
| `+0x00` | vtable (identifica a classe; tabela no apêndice A) |
| `+0x04` | refcount |
| `+0x14` | `SKILL_MANAGER` |
| `+0x18` | (copiado de `mgr+0x54` em `func_002F69F4`; uso não li) |
| `+0x1C` | **`ROOT_OBJECT` = dono** (`CStep*`). É isto que as skills usam para achar o pad |
| `+0x20` | **arg / "trait" id** passado na criação (ex.: 43 = script, 82 = corrida equilibrada, 2 = idle) |
| `+0x24` | skill filha (próxima na cadeia) |
| `+0x28` | skill pai (anterior) |
| `CAnimSkill`: `+0x2C` animação (símbolo), `+0x30` velocidade inicial, `+0x3C` `CAnimation*`, `+0x40` contexto | ver `PUPPET_APPEARANCE.md` 2.1 |
| `CScriptSkill`: `+0x2C` **estado** (0..3), `+0x30` carimbo de quadro, `+0x50` **id da thread**, `+0x54` **handle da função de script** (`-1` = nenhuma) | `0x2F8234`, `0x2F8678` |

Slots de vtable da skill [código nos endereços, palpite nos nomes]: `vf4` = classinfo
(`classinfo+4` = id de classe), `vf5` = **start** (o `APPLY` do script), `vf6` = **stop**
(`RETRACT`), `vf7` = **"terminou?"**, `vf8` = **tick por quadro**, `vf9` = ativar de novo / resume.
`CScriptSkill`: vf5 0x2F8784, vf6 0x2F9620, vf7 0x2F3A70, vf8 0x2F8678.

### 1.3 Funções do "skill manager" que importam **[código]**

| Função | Assinatura (PPU) | O que faz |
|---|---|---|
| `func_002F36FC` | `r3 = 0`, `r4 = id de classe` -> skill | cria pela tabela de classinfo (`0x91C514 + id*0x48`, `+0x10` = `Create`), heap 0. É o mesmo mecanismo do `HERO_LOADER.md` §1 |
| `func_002F3760` | `r3 = mgr+0x34` (cabeça), `r4 = skill` | anexa no fim da cadeia (`tail.+0x24 = nova`, `nova.+0x28 = tail`), refcount++ |
| `func_002F69F4` | `r3 = mgr, r4 = skill, r5 = arg, r6 = n, r7 = extras` | liga `skill+0x14 = mgr`, `+0x1C = mgr+0x30` (dono), `+0x20 = arg`; resolve o trait por `func_004CFC8C`; termina em `func_002F67E0` |
| `func_002F37A4` | `r3 = skill` | vcall 5 (start) |
| **`func_002F6BB0` = `func_002F6C38`** | **`r3 = mgr, r4 = id, r5 = arg`** -> skill | **criar + anexar + iniciar, imediato**. Não confere se já há raiz. É o que `RESET_SKILLS` usa para recriar a raiz |
| `func_002F6C24` | `r3 = skill pai, r4 = id, r5 = arg` | igual ao anterior usando o manager do pai (`pai+0x14`). Usado por skills que empilham filhas (ex.: `CIdleSkill` 353/2, `CBalancedRunSkill` 382/82, `CMoveToPointSkill` 389/10) |
| `func_002F6B40` | `r3 = skill pai, r4 = id, r5 = arg` | cria + anexa + inicializa, **sem** start |
| `func_002F4B5C` | `r3 = mgr, r4 = id, r5 = arg` | **`SET_ROOT_SKILL` do manager**. É **no-op se já existe raiz** (`mgr+0x34 != 0`) ou `id == -1`. Se já há id pendente (`+0x28 != -1`), só sobrescreve id/arg. Senão aloca um evento de 0x28 B (vtable 0x8E5480) agendado para o quadro atual (`[0x9BFC74]`) e grava `+0x28/+0x2C`; o evento (`vf1` 0x65E7A4) chama `func_002F6C3C` |
| `func_002F6C3C` | `r3 = mgr` | aplica o pendente: só se `+0x28 != -1`, `+0x30 != 0` (dono) e `+0x34 == 0` (sem raiz); zera o pendente e chama `func_002F6C38` |
| `func_003421F8` | **`r3 = CStep*, r4 = id, r5 = arg`** | `CStep::SET_ROOT_SKILL`: carrega `mgr = [r3+0x378]` e faz tail em `func_002F4B5C` |
| `func_00342140` | `r3 = CStep*` | `RESET_SKILLS`: se há raiz, lê `id` (classinfo do `+0x34`) e `arg` (`+0x20` dela), faz retract (`func_002F940C` -> `func_002F7FB0`) e recria com `func_002F6C38` |
| `func_002F6C80` | `r3 = mgr` | aplica o pendente e devolve a skill folha/ativa; usado por `CStep::SCRIPT`, `MOVE_TO`, `TELEPORT`... |
| `func_002F6FF8` | `r3 = mgr, r4 = id` | `GET_SKILL`: percorre a cadeia comparando `classinfo+4` |

Observação sobre `CStep::vf9` e `CHero::vf9`: o `RESET_SKILLS` está dentro de `CHero::vf9`
(0x14D03C -> `func_0014CF28`) e de `CHero::vf24`. Com manager vazio os dois são inofensivos
para skills.

---

## 2. Como as skills do herói 1 nascem (o que dá pra afirmar)

### 2.1 Nativo, achado [código]

- O manager é criado vazio pelo ctor do `CStep` (0x3448A8, chama `func_002F7994` por volta de
  0x344D1C).
- **`CSkillManager::vf8` (0x2F7D34) é um "ensure root"**: se a referência `mgr+0x70` é nula ou
  tem `+0x2C == 0`, ela chama o `vf10` do manager e pede `func_002F4B5C(mgr, 351, 43)` (raiz
  `CScriptSkill` com trait 43), depois `func_002F6C3C`. Chegada ao `vf8`: pelo sub-objeto `+0x24`
  (slots 0 e 1, via `vf9`). **Quem chama esse sub-objeto eu não achei.** [lacuna]
- NPC: `CNpcSkill` (397, arg 15) por `SET_ROOT_SKILL` em `func_002CC114` / `func_002CC978` /
  `func_0041EB64`; `CNpc::vf99` (0x1E0764) chama `func_0034398C` (ajusta
  `CMovementSkill` 386 / `CHeroGunSkill` 383). O NPC tem raiz nativa, o herói não.
- UGC: `func_003412DC` (de `CStep::vf73`) troca a raiz por `CUgcIdleSkill` (414, arg 253) com
  `func_002F6C38` e guarda a anterior num objeto de vtable 0x8E6D68 cujo `vf2` (0x342220)
  restaura. Prova que **trocar a raiz em tempo de execução via `func_002F6C38` é um caminho
  suportado pelo jogo.**
- `CHeroGunSkill` (383) cria e anexa as próprias filhas (a `func_0016D36C` de 0x22BC bytes é
  quase só isso: `CBalancedIdleSkill` 363/181, `CBalancedRunSkill` 382/82, `CJumpSkill` 385/218,
  `CRollSkill` 370/223, `CAttackSkill` 364/197, `CScriptSkill` 351/43...). Ela também cria o
  próprio `CHeroPowersManager` (ctor `func_0033C208`, chamado de `CHeroGunSkill::vf5`). Isso
  mostra o padrão: **skill raiz/script cria filhas via `func_002F6C24`/`func_002F6B40`**.

### 2.2 Script, não achado [lacuna]

- `CStep::SCRIPT` (0x4DB65C -> `func_0034200C`): pega a folha do manager (`func_002F6C80`),
  aloca um registro de 0x18 B (vtable 0x8E5348, `func_002F388C`), grava `skill+0x54` com um
  campo (`+0x78`) de uma entrada da pilha da VM de script (`[0x9BF760]+0x10/+0x14`) e inicia
  (`func_000FB244`). **[palpite]**: é "anexa a função de script que está chamando como thread
  da skill folha". Por isso não dá para chamar `CStep::SCRIPT` do port sem um frame de VM.
- `CScriptSkill::vf8` / `func_002F8234`: estado 0 parado, 1 rodando (inicia a thread:
  `func_001007A4`), 2 pausado (`func_002F8174`), 3 terminado; `skill+0x54 == -1` = não há
  função.
- `CLo::vf16` (0x1B118C), que roda no spawn do clone com o **mesmo** registro, só **carrega a
  classe de script** de `data+0x2C` (`func_00323788`) e guarda em `obj+0x10`. Não vi nada nativo
  que **inicie** esse script. Quem põe `SET_ROOT_SKILL`, `PLAYABLE` e `joyid` no herói 1 é
  esse script (ou o script do nível), conforme já suposto no `HERO_LOADER.md`. **[palpite]**

### 2.3 O que o herói 1 deve ter na lista (palpite informado, confirmar com D2)

Raiz `CScriptSkill` (vtable 0x8E4C00, arg 43) com a thread da função de controle, e abaixo
dela, conforme o estado: `CIdleSkill`/`CBalancedIdleSkill`, movimento de chão (a corrida **não** é
`CBalancedRunSkill`, que é a corda-bamba), `CJumpSkill`, `CHeroGunSkill`, `CMeleeCombatSkill`,
`CPoleSkill`, `CEdgeSkill`, `CHeroDashSkill`, `CParkourSwitchSkill`...

---

## 3. O que faz um personagem tocar animação a cada quadro

### 3.1 Cadeia de tick **[código nas funções e thunks; lacuna no laço consumidor]**

```
laço do mundo (não achei)                    consome os arrays de nós
  array 0xA331CC  (nó do CStep, obj+0x314)   -> thunk "CHero@0x314::vf2" (0x626704)
                                              -> CHero::vf83 (0x14D968)
                                              -> CStep::vf83 (0x34CFFC)
  array 0xA331F4  (nó do manager, mgr+0x1C)  -> thunk "CSkillManager@0x1C::vf2" (0x65EDC0)
                                              -> CSkillManager::vf5 (0x2FC3BC)
                                                 -> skill.vf8 em cada skill da cadeia (folha -> raiz)
                                                    CAnimSkill / CIdleSkill criam e movem o CAnimation
```

- `CHero::vf83` (0x14D968): `CStep::vf83` + pausa por `obj+0x2B4` (`func_0018932C`) + rotinas do
  herói (`0x14C8E4`, `0x14B3AC`, `0x14D4F8`, `0x14CC0C`, `0x14C518`, `0x148E38`).
- `CStep::vf83` (0x34CFFC): movimento/orientação (`0x347E94`, `0x34A240`, `0x347408`), velocidade e
  velocidade angular (`0x34CEDC`), chão (`0x343C14`), ajuste de velocidade da animação
  (`func_00022070`, é um setter de `MASTER_SPEED` do `CAnimation`, não o avanço do tempo).
- `CSkillManager::vf5` (0x2FC3BC), em ordem: se `dono && dono+0x375 != 0` (**FROZEN**) **sai sem
  fazer nada**; senão percorre a cadeia da folha (`+0x38`) para trás por `+0x28`, chamando o
  `vf8` de cada skill; se `func_002F37E4(skill)` (skill solta da cadeia, palpite) destrói; depois
  trata `mgr+0x70`.

### 3.2 O `CAnimation` **não** se registra em lista de update **[código]**

`CAnimation` (id 244, vtable 0x8D53D0) tem `vf17`/`vf18` = os stubs de `CLo` (só `+0x59 = 1`),
ao contrário de `CAnimJolt::vf17`, `CBomb::vf17`... que empurram em `0xA331CC`. Ele é criado
como **objeto filho do dono** (`func_00028D98` -> `func_0002048C` -> `func_001B2494(registro,
dono+0x18, dono)`, depois `vf9`) por `CAnimSkill::vf5` (0x2FDCE4). Ou seja: **sem skill de
animação, não existe `CAnimation` para o clone.** O avanço do tempo do clipe (campo em
`clip+0x28`) **não achei** (nenhuma função de 0x8 KB com o padrão de escrita). **[lacuna]**
Medir ao vivo (D6).

### 3.3 O clone entra mesmo nas listas de tick? **[código, alta confiança que sim]**

Caminho `func_001B2494` -> `func_001B23A8(flag=1)` -> `func_001B0610(obj)`:

1. `func_001B0610` só continua se `obj+0x58 != 0` (ligado, feito por `func_001B1E4C`) e se o pai
   (`obj+0x1C`) é nulo ou está no mundo.
2. Chama o vcall 8 = `CSo::vf8` (0x30DA68): se "no mundo" e `obj+0x59 == 0`, chama o vcall 17 =
   `CStep::vf17` (0x34BACC) e depois os filhos (`obj+0x110`).
3. `CStep::vf17`: chama `CSo::vf17` (que acaba em `CLo::vf17`, `+0x59 = 1`), depois
   `func_002F4238([obj+0x378])` (empurra `mgr+0x1C` em `0xA331F4`, só se `mgr+0x20 < 0`) e, mais
   adiante, empurra `obj+0x314` em `0xA331CC` (só se `obj+0x318 < 0`).

Como o usuário mediu `+0x59 = 1`, o `vf17` rodou, então o nó do `CStep` e o do manager do clone
estão nos arrays **[código, mas confirme com D3]**. Portanto o clone **é** ticado; o que falta
é conteúdo no manager. Duas ressalvas que derrubariam o tick: `FROZEN` (`obj+0x375`) e
`mgr+0x30 == 0` (dono nulo, o que impediria até a criação de skills).

---

## 4. O que faz as skills do clone lerem o pad sombra

Tudo **[código]**:

- Os leitores nativos (CPoleSkill 0x220544, CHeroDashSkill 0x1551E4, voo/planeio 0x10BE4C,
  CJumpSkill, CHeroGunSkill, CBarSkill...) leem `skill->ROOT_OBJECT(+0x1C)->+0x2B4`.
  `skill+0x1C` é copiado de `mgr+0x30`, que é o `CStep` do próprio clone. Logo **basta
  `clone+0x2B4 = sombra`** (o port já faz). Não precisa de flag nem de `joyid`.
- O script do herói lê `self.JOYSTICK` -> `CPo::get_JOYSTICK` (0x28FC0C) -> `CJoyStickThunk` com
  `*(obj+0x2B4)`. Mesma fonte.
- `CHero::vf83` lê `obj+0x2B4` para a pausa (`func_0018932C`, que usa `vf0/vf1` do pad). O pad
  sombra é cópia do pad 1, com a vtable 0x8DEDB8, então isso funciona.
- A **view** de um dono com `joyid == -1` é a do pad 0 (câmera local) (`get_VIEW` 0x28FFD0).
- Não chamar `CPo::vf79` no clone (reivindica o pad real, ver `CLONE_MOTION.md` §2) nem
  `set_PLAYABLE`.
- Flags de habilitação no objeto do herói (bytes simples em `CHero+0x1EF8..0x1F0B`:
  `IS_JUMP_ENABLED` 0x1EFF, `IS_GAP_JUMP_ENABLED` 0x1F00, `IS_DROP_ENABLED` 0x1F01,
  `IS_PARKOUR_ENABLED` 0x1F03, `IS_PING_ENABLED` 0x1F05, `IS_PAUSE_ENABLED` 0x1F06,
  `IS_POWER_MENU_ENABLED` 0x1F07, `IS_FORCED_STRAFE` 0x1F09, `IS_FORCED_AIM` 0x1F0A, mais
  `INCAPACITATED` 0x1EFD): são membros de script com valor inicial que o script do herói pode
  ajustar. Se o clone nascer com `IS_JUMP_ENABLED = 0`, ele não pula mesmo com tudo certo.
  **[código nos offsets, palpite nos valores]**. Comparar com o herói 1 (D8).

---

## 5. O que NÃO compartilhar com o herói 1

| Item | Por quê | Status |
|---|---|---|
| Global `[0xA011A4]` | o ctor do `CHero` o sequestra; o port já restaura | já tratado (HERO_LOADER §4/5) |
| `CHeroPowersManager` | é criado por `CHeroGunSkill::vf5` (`func_0033C208`) **por instância de skill**, não é global nem campo do herói. Se o clone ganhar uma `CHeroGunSkill` própria, ela cria o dela. **Nunca copiar o ponteiro `+0xC00` da gun skill do h1 para a do clone** | código |
| Skills de h1 | copiar ponteiros de `skill` do h1 para o manager do clone corrompe refcounts e cadeias (`+0x24/+0x28`, `+0x14`, `+0x1C` apontam para o h1). **Sempre criar skills novas** com `func_002F6C38`/`func_003421F8` | código |
| `mgr` de h1 | cada `CStep` tem o dele; não escrever `clone+0x378` | código |
| HUD (`CMagicMeter`/`CDamageMeter`, `.hero` em `+0x320`) | guardam o herói por membro próprio, não pelo global. Continuam no h1. Não atribuir o clone a eles | código (HERO_LOADER §4) |
| Pad real / `joyid` / lista `PLAYABLE` (`0xA112B0`) | `vf79`/`set_PLAYABLE` roubariam o controle do h1 ou mudariam quem a câmera/UI considera jogável | código |
| Câmera | `CCmInterpolated::vf44` lê direto o pad 0; não precisa de nada do clone | código |
| `data` (registro `D`) | já é compartilhado (refcount em `D+4`). Qualquer escrita via clone muda o h1 | código |
| Poderes (`CURRENT_MAGIC_POINTS` etc., `CHero+0x1F38..`) | são campos do próprio objeto; o clone tem os dele (vazios/resetados pelo `vf9`) | código nos offsets |

Leitores do global do herói entre as **skills**: só `CNpcSkill::vf21` e `CHeroShield::vf34`
(varredura em `index.json`). **Nenhuma skill de herói (`CJump`, `CHeroGun`, `CHeroDash`...) lê
`0xA011A4`.** Então as skills do clone dependem do dono (`skill+0x1C`), não do global.
Já o script do herói pode ler o global (não dá pra saber daqui). **[código para as skills,
lacuna para o script]**

---

## 6. Plano ranqueado para fazer o clone animar

Regras (do `PROBE.md`): tudo no ponto limpo do laço principal, thread do jogo, com o contexto
real salvo e restaurado (padrão de `make_clone`). **Nunca `kill`/`pkill`.** Nada abaixo foi
executado.

### 6.0 Antes de escrever qualquer coisa: leituras D1..D8 (seção 7)

O resultado decide o ramo:

- **R-A**: clone com `mgr+0x34 == 0` e `mgr+0x28 == -1`, h1 com raiz -> não tem skill. Ir ao 6.1.
- **R-B**: clone com raiz mas `clone+0x375 != 0` -> `FROZEN`; ir ao 6.2.
- **R-C**: clone com raiz e cadeia crescendo, mas sem `CAnimation` -> ir ao 6.3.
- **R-D**: `mgr+0x30 == 0` no clone -> o manager nem sabe o dono; ver 6.5.

### 6.1 [1º] Dar ao clone a mesma skill raiz do herói 1

1. Ler do h1: `mgr1 = [h1+0x378]`, `root1 = [mgr1+0x34]`; `id1 = classinfo(root1)+4` (ou mapear a
   vtable de `root1` pelo apêndice A), `arg1 = [root1+0x20]`.
2. No clone, se `[mgr2+0x34] == 0`: chamar **`func_003421F8`** com `r3 = clone`, `r4 = id1`,
   `r5 = arg1`. Isso só agenda (evento do quadro atual -> `func_002F6C3C`), e **só funciona se
   `mgr2+0x30 != 0`**. Esperar 2 quadros e reler `mgr2+0x34`.
   - Alternativa imediata: **`func_002F6C38`** com `r3 = mgr2`, `r4 = id1`, `r5 = arg1` (cria,
     anexa e inicia no ato; é o caminho do `RESET_SKILLS` e do UGC idle). Preferir esta se o
     evento do quadro não disparar.
3. Se `id1 == 351` (`CScriptSkill`): a raiz sobe com estado 0/`+0x54 == -1` e **fica parada sem
   a função de script**. Seguir para 6.3.
   **Probabilidade de resolver só com isso: baixa (palpite)**, porque o locomotion está no
   script; mas é a leitura mais barata e prova se o manager do clone ticka.

### 6.2 [2º, quase de graça] Zerar `FROZEN`

Se D1 mostrar `clone+0x375 != 0`, gravar 0. Era a única coisa que fazia o `vf5` do manager sair
sem tick. Provavelmente já é 0 (nasce zerado), mas custa um byte e a leitura.

### 6.3 [3º] Fazer a raiz do clone rodar um script de controle

Opções, da mais barata para a mais invasiva (tudo **[palpite]**; ler antes `skill+0x2C/+0x50/+0x54`
do h1):

a. **Chamar o `vf9` do clone** (`CHero::vf9` 0x14D03C: vcall 9, `r3 = clone`). É o "init pós-spawn"
   que o jogo faz nos objetos que ele mesmo cria com `func_001B2494` (padrão em `func_002A5C6C`
   e `func_0002048C`: `1B2494`, `vf5(pai)`, `func_001B0B10`, **vcall 9**). O spawn do herói
   via `CHeroSite` não passa por esses chamadores que achei. `vf9` roda `CStep::vf9`, reseta
   magia, `RESET_SKILLS` (noop sem raiz) e `func_0014A3A4`. Risco baixo, mas pode **resetar** o
   que o passo 6.1 criou: fazer **antes** do 6.1.
b. **Copiar o handle da função**: depois de `CScriptSkill` do clone existir, gravar
   `clone_script_skill+0x54 = h1_script_skill+0x54` e forçar `func_002F8234(skill, 1)`. **Risco
   alto**: a thread da VM também usa o "frame" (campo `+0x78` da entrada da pilha) e o `self`
   do script; se o `self` do script for o h1, o clone controlaria o h1. Só tentar se D2
   mostrar que a thread do h1 é de fato um handle global por classe.
c. **Descobrir quem inicia o script do herói**: breakpoint por leitura (sem parar o processo)
   em `h1+0x10` (classe de script) e em `0x9BF760..` durante o carregamento do nível. Sem isso
   não dá para reproduzir o início.

### 6.4 [4º] Plano B nativo, sem script: dar ao clone um conjunto mínimo de skills

Se o script não puder rodar, ainda dá para animar com skills nativas **sem** o script do herói:

1. Raiz: `func_002F6C38(mgr2, 353 /*CIdleSkill*/, 2)` (o par `353/2` é o que as skills do jogo
   empilham em `0x13DAA4`, `0x41EB64`, `0x1A48F4`). **[código no par; palpite no efeito]**
   Resultado esperado: o clone toca o clipe de idle (a `CIdleSkill` cria o `CAnimation`
   pelo dicionário do registro `D`, igual ao herói 1, `PUPPET_APPEARANCE.md` 2.2).
2. Locomoção: as funções de script `CStep::WALK_TO` (0x4DED14) e `CStep::MOVE_TO` (0x4DEDCC)
   montam uma `CMoveToPointSkill` (389/10) filha da skill folha (`func_002FBD24` ->
   `func_002F87DC`) e andam com animação, sem pad. **[código nas chamadas; palpite de que
   funcionam num `CHero` sem a `CMovementSkill`/dados de NPC]**. Cuidado: ler campos de
   `SNpcData` que o `SHeroData` não tem (HERO_LOADER/PUPPET §1.4).
3. Corrida/pulo reais: `CJumpSkill` 385/218, `CHeroDashSkill` 400, `CPoleSkill` 378... são
   filhas empilhadas pelo script/pela gun skill; sem script teria que reproduzir a lógica de
   escolha à mão. **Não recomendo** antes do 6.3.
4. Ajuste de posição: manter `set_pos` apenas para correção (R=800 u, ver CLONE_PROBLEMS §1),
   senão ele sobrescreve a velocidade das skills.

### 6.5 [5º] Se `mgr2+0x30 == 0`

O dono do manager está nulo (não esperado). Nesse caso `func_002F6C3C` não aplica nada e
`CSkillManager::vf5` ignora a checagem de FROZEN. Gravar `mgr2+0x30 = clone` **não é
suficiente** (é referência fraca com contagem em `clone+8`); fazer via `func_004A3770(clone+8, mgr2+0x30)`
(add na lista fraca do dono). Só se D1 mostrar zero.

---

## 7. Leituras ao vivo (só leitura, `/proc/<pid>/mem`)

Mapeamento igual ao `CLONE_TELEPORT.md` §8: `vm_base` = linha de `/proc/<pid>/maps` com tamanho
`0x100010000`; guest `ea` em `vm_base + ea`, big-endian. Para achar o `vm_base` casando bytes do
EBOOT: procurar a sequência dos 16 primeiros bytes do segmento de código de `EBOOT.elf` no início
do mapeamento, ou simplesmente usar o filtro de tamanho. `h1` e `h2` vêm do log do `coop.c`.

```python
import struct, sys
pid = int(sys.argv[1]); h1 = int(sys.argv[2], 16); h2 = int(sys.argv[3], 16); base = None
for l in open(f"/proc/{pid}/maps"):
    a, b = l.split()[0].split("-")
    if int(b, 16) - int(a, 16) == 0x100010000: base = int(a, 16); break
m = open(f"/proc/{pid}/mem", "rb", 0)
def rb(ea, n): m.seek(base + ea); return m.read(n)
u32 = lambda ea: struct.unpack(">I", rb(ea, 4))[0]
s32 = lambda ea: struct.unpack(">i", rb(ea, 4))[0]
u8  = lambda ea: rb(ea, 1)[0]
f32 = lambda ea: struct.unpack(">f", rb(ea, 4))[0]
SK = {  # vtable -> classe (apêndice A)
 0x8E5360:"CSkill",0x8E4C00:"CScriptSkill",0x8E52A0:"CAnimSkill",0x8E51F8:"CIdleSkill",
 0x8E5140:"CAnimFacingSkill",0x8D5DD8:"CBalancedIdleSkill",0x8D5850:"CAttackSkill",
 0x8D5E80:"CBalancedRunSkill",0x8DE430:"CHeroGunSkill",0x8DEE38:"CJumpSkill",
 0x8E4F28:"CMovementSkill",0x8E4CA8:"CMoveToPointSkill",0x8E0C70:"CNpcSkill",
 0x8DDC70:"CHeroDashSkill",0x8E1570:"CPoleSkill",0x8E1350:"CEdgeSkill",0x8E1B98:"CParkourSwitchSkill",
 0x8DF598:"CMeleeCombatSkill",0x8DEF78:"CRollSkill",0x8D4BE0:"CFrozenSkill",0x8EF348:"CUgcIdleSkill",
 0x8DDDC0:"CStumbleCowerSkill",0x8DC160:"CGlideSkill",0x8DC208:"CFlySkill",0x8E7530:"CFlinchSkill",
 0x8E75D8:"CStunSkill",0x8DBF48:"CFendGroundSkill",0x8E16F0:"CBarSkill",0x8E1830:"CBarHangSkill",
 0x8E4758:"CGroundSkill",0x8E7CF8:"CTeleportSkill",0x8DDD18:"CHeroTeleportSkill",
}
def chain(h):
    mgr = u32(h + 0x378)
    print(f"hero {h:08X} vt={u32(h):08X} mgr={mgr:08X} owner(+0x30)={u32(mgr+0x30):08X} "
          f"pend id/arg={s32(mgr+0x28)}/{s32(mgr+0x2C)} head={u32(mgr+0x34):08X} tail={u32(mgr+0x38):08X} "
          f"cur(+0x70)={u32(mgr+0x70):08X} node idx(+0x20)={s32(mgr+0x20)} FROZEN={u8(h+0x375)} "
          f"+0x377={u8(h+0x377)}")
    s = u32(mgr + 0x34); n = 0
    while s and n < 40:
        vt = u32(s); name = SK.get(vt, "?")
        extra = ""
        if name == "CScriptSkill":
            extra = f" state={s32(s+0x2C)} thread={s32(s+0x50)} fn={s32(s+0x54)}"
        if name in ("CAnimSkill","CIdleSkill","CAnimFacingSkill","CBalancedIdleSkill") or True:
            anim = u32(s + 0x3C)
            if name in ("CAnimSkill","CIdleSkill","CAnimFacingSkill") and anim:
                extra += f" anim={anim:08X} clipIdx={s32(anim+0x74)} master={f32(anim+0x90):.3f}"
        print(f"  [{n}] {s:08X} vt={vt:08X} {name} owner={u32(s+0x1C):08X} arg={s32(s+0x20)}{extra}")
        s = u32(s + 0x24); n += 1
    return mgr
m1 = chain(h1); m2 = chain(h2)
# D3: registro nos arrays de tick
p = u32(0xA331CC); cnt = u32(0xA331D0)
for nome, h in (("h1", h1), ("h2", h2)):
    i = s32(h + 0x318)
    print(nome, "no A331CC: idx", i, "entrada", f"{u32(p+4*i):08X}" if i >= 0 else None, "esperado", f"{h+0x314:08X}", "count", cnt)
q = u32(0xA331F4)
for nome, mg in (("mgr1", m1), ("mgr2", m2)):
    i = s32(mg + 0x20)
    print(nome, "no A331F4: idx", i, "entrada", f"{u32(q+4*i):08X}" if i >= 0 else None, "esperado", f"{mg+0x1C:08X}", "count", u32(0xA331F8))
print("pad ptr h1/h2:", f"{u32(h1+0x2B4):08X}", f"{u32(h2+0x2B4):08X}", "joyid", s32(h1+0x2BC), s32(h2+0x2BC))
print("script classe (obj+0x10) h1/h2:", f"{u32(h1+0x10):08X}", f"{u32(h2+0x10):08X}")
```

| ID | Ler | Esperado / interpretação |
|---|---|---|
| **D1** | `u8(clone+0x375)` (FROZEN), `u8(clone+0x377)`, `u32(mgr2+0x30)` (dono) | `0`, `0`, `== clone`. Se FROZEN != 0, o manager não ticka (6.2). Se o dono for 0, ver 6.5 |
| **D2** | cadeia do h1 e do clone (script acima): `mgr+0x28/+0x2C` (pendente), `+0x34` (raiz), `+0x38` (folha), por skill vtable/`+0x20`/`+0x24` | h1: raiz `CScriptSkill` (vt 0x8E4C00, arg 43) + filhas. Clone: `head = 0` e `pend = -1/-1` confirma "nasceu sem skill". Anotar `id`, `arg`, `+0x2C` (estado), `+0x50`, `+0x54` da `CScriptSkill` do h1 |
| **D3** | registro do clone nos arrays: `s32(clone+0x318)` e `u32(u32(0xA331CC)+4*idx) == clone+0x314`; `s32(mgr2+0x20)` e `u32(u32(0xA331F4)+4*idx) == mgr2+0x1C` | confirma 3.3. Se `idx < 0` ou a entrada não bate, o clone **não** está sendo ticado: o problema é registro, não skill (`CStep::vf17` não rodou até o fim ou o array foi realocado) |
| **D4** | Duas amostras do h1 e do clone com 1 s de intervalo: `u32(mgr+0x34)`, `u32(mgr+0x38)`, `s32(skill+0x2C)` da `CScriptSkill` | h1 muda de folha ao andar/pular; clone fica fixo. Mostra se a cadeia do clone é estática |
| **D5** | `u32(h1+0x10)` e `u32(h2+0x10)` (classe de script) | iguais e != 0 confirmam que o clone carregou a classe de script (a `vf16`). Se for 0 no clone, o `vf16` não carregou |
| **D6** | Para cada `CAnimSkill`/`CIdleSkill` da cadeia, `anim = u32(skill+0x3C)`; se != 0: `s32(anim+0x74)` (índice do clipe), `u32(anim+0x8C)` e `f32(u32(anim+0x8C)+0x28)` (tempo) a 30 Hz | no h1 o tempo avança entre amostras. No clone, sem skill de animação, nem existe `anim`. Se existir e o tempo **não** avançar, o avanço não é feito pela cadeia que listei (lacuna da 3.2) |
| **D7** | `[0xA95700]` e `u32(clone+0x59)` | `[0xA95700] != 0` aciona o vcall 90 no `CStep::vf17` e um desvio (`func_0039CC40`); documentar o valor. `+0x59 == 1` |
| **D8** | Diff do corpo `h1..h1+0x2BC0` contra `h2..h2+0x2BC0` (ignorando ponteiros e posição), em especial `+0x1EF8..+0x1F0B`, `+0x1F38`, `+0x1F40`, `+0x7B4..` | achar membros que o h1 recebeu do script (flags `IS_*_ENABLED`, vida, magia) e o clone não |
| **D9** | Observador sem efeito: `ppu_native_register(0x002F4B5C, ...)` e `(0x002F6C38, ...)` e `(0x0034200C, ...)`, só logando `r3..r5` e o chamador | no carregamento do nível, mostra **quem** pôs a raiz do h1, com que id/arg, e se `CStep::SCRIPT` roda (e com que `r4`). É a prova mais forte de script-driven e dá os argumentos exatos para copiar |
| **D10** | Contar chamadas a `CSkillManager::vf8` (0x2F7D34) e ao sub-objeto `0x65E924`, por objeto | descobre quem dispara o "ensure root" (2.1) e se o clone já passou por ele |

---

## 8. Tabela de confiança

| Afirmação | Status |
|---|---|
| Manager nasce vazio no ctor do `CStep`; layout `+0x28/+0x2C/+0x30/+0x34/+0x38/+0x70` | código |
| `func_002F4B5C` é no-op com raiz existente; agenda evento quando não há | código |
| `func_002F6C38(mgr, id, arg)` cria + anexa + inicia imediato; `RESET_SKILLS` e UGC idle usam | código |
| Nenhum chamador nativo põe raiz num `CHero`; `CScriptSkill` 351/43 é o "ensure root" do manager | código (varredura de chamadores de `2F4B5C/2F6C38/2F6C24/2F6B40`) |
| Raiz do h1 é `CScriptSkill` 351/43 que roda função de script | palpite informado (D2/D9 confirmam) |
| Locomotion do herói está no script | palpite (já em `CLONE_MOTION.md` §3) |
| `CScriptSkill` precisa de `skill+0x54` (função) para fazer algo | código na máquina de estados; origem do handle: palpite |
| Tick: nó do `CStep` (`obj+0x314`, array 0xA331CC) e nó do manager (`mgr+0x1C`, array 0xA331F4) | código nos registros e nos thunks de tick |
| Laço que consome os arrays | **lacuna** (nenhuma função do índice lê os arrays de forma que pareça um laço) |
| `FROZEN` (`obj+0x375`) faz o manager pular o tick | código |
| `CAnimation` não entra em lista de update; é filho do dono criado por `CAnimSkill::vf5` | código |
| Onde o tempo do clipe avança | **lacuna** |
| Skills de herói leem o pad por `skill+0x1C -> +0x2B4`, não pelo global | código |
| Nenhuma skill de herói lê `0xA011A4` | código (índice; funções sem nome do índice podem esconder leituras: só `CNpcSkill::vf21` e `CHeroShield::vf34` têm nome de skill) |
| `CHeroPowersManager` é por instância de `CHeroGunSkill` | código |
| Chamar `CHero::vf9` no clone dá o init que o jogo dá a objetos nascidos por `1B2494` | palpite (padrão visto em 2A5C6C e 2048C, não confirmado para o `CHero`) |
| `SET_ROOT_SKILL(id1, arg1)` basta para o clone andar | **palpite fraco / não testado** |
| `MOVE_TO`/`WALK_TO` andam um `CHero` com animação | palpite |

## 9. Lacunas

1. Corpo do script do herói e **quem o inicia** (e quem chama `SET_ROOT_SKILL`/`SCRIPT` para o h1).
2. Laço do mundo que consome `0xA331CC` e `0xA331F4` (e quando o sub-objeto `mgr+0x24` é
   chamado).
3. Onde o tempo de um clipe avança por quadro (`CAnimation`/instância de clipe).
4. Semântica exata de `func_002F37E4` (skill solta) e de `mgr+0x70`.
5. O que `CStep::SCRIPT` exatamente anexa (frame da VM, `[0x9BF760]`).
6. Valores iniciais dos flags `IS_*_ENABLED` do `CHero` (ctor 0x14E914 não foi lido byte a byte).

---

## Apêndice A. Skills: id, nome, vtable (lido de `symbols.json`)

350 CSkill 0x8E5360 · 351 CScriptSkill 0x8E4C00 · 352 CAnimSkill 0x8E52A0 · 353 CIdleSkill 0x8E51F8 ·
354 CAnimFacingSkill 0x8E5140 · 355 CGrappleSkill 0x8DCC38 · 356 CGrappleAttackerSkill 0x8DCAA8 ·
357 CGrappleGameHeroSkill 0x8DC9E0 · 358 CGrappleVictimSkill 0x8DCB70 · 359 CGrappleGameNpcSkill 0x8DC918 ·
360 CVampireVictimSkill 0x8F0C88 · 361 CHogtieVictimSkill 0x8F0B18 · 362 CThrowObjectSkill 0x8E9018 ·
363 CBalancedIdleSkill 0x8D5DD8 · 364 CAttackSkill 0x8D5850 · 365 CMeleeAttackTargetSkill 0x8D57A8 ·
366 CTurnToFaceSkill 0x8E4AA0 · 367 CFrozenSkill 0x8D4BE0 · 368 CTeleportVictimSkill 0x8E7C38 ·
369 CFlinchSkill 0x8E7530 · 370 CRollSkill 0x8DEF78 · 371 CMatchShapeSkill 0x8DC7B0 ·
372 CGrabbedByClawSkill 0x8D8328 · 373 CTornadoSkill 0x8E89E8 · 374 CAnimFollowSkill 0x8E5098 ·
375 CElectricDrainSkill 0x8DBD48 · 376 CLightningSkill 0x8DBCA0 · 377 CEdgeSkill 0x8E1350 ·
378 CPoleSkill 0x8E1570 · 379 CSconceSkill 0x8E1968 · 380 CFlySkill 0x8DC208 · 381 CGlideSkill 0x8DC160 ·
382 CBalancedRunSkill 0x8D5E80 · 383 CHeroGunSkill 0x8DE430 · 384 CStumbleCowerSkill 0x8DDDC0 ·
385 CJumpSkill 0x8DEE38 · 386 CMovementSkill 0x8E4F28 · 387 CFollowShapeSkill 0x8E4D88 ·
388 CFollowPointListSkill 0x8E4E58 · 389 CMoveToPointSkill 0x8E4CA8 · 390 CJumpToPointSkill 0x8DF020 ·
391 CTurnAndReactSkill 0x8E4800 · 392 CSpinToFaceSkill 0x8E49F8 · 393 CFollowSkill 0x8DC528 ·
394 CFleeSkill 0x8E4950 · 395 CObserveSkill 0x8E4B58 · 396 CStunSkill 0x8E75D8 · 397 CNpcSkill 0x8E0C70 ·
398 CTattleSkill 0x8E48A8 · 399 CHealOtherSkill 0x8DDE68 · 400 CHeroDashSkill 0x8DDC70 ·
401 CVampireDrainSkill 0x8F0BE0 · 402 CHogtieAttackerSkill 0x8F0A70 · 403 CGroundSkill 0x8E4758 ·
404 CEscortSkill 0x8E10B8 · 405 CTeleportSkill 0x8E7CF8 · 406 CHeroTeleportSkill 0x8DDD18 ·
407 CLeaderSkill 0x8DF228 · 408 CMeleeCombatSkill 0x8DF598 · 409 CTurretSkill 0x8E9570 ·
410 CVehicleSkill 0x8F0D50 · 411 CHandGrenadeSkill 0x8DD2A8 · 412 CFendGroundSkill 0x8DBF48 ·
413 CCursorSkill 0x931D20 · 414 CUgcIdleSkill 0x8EF348 · 415 CMatchMarkerSkill 0x8DC708 ·
416 CChargeAtSkill 0x8E2580 · 417 CDeadDropBirdSkill 0x8D68A8 · 418 CScreenAimSkill 0x8E3EA0 ·
419 CAnimPolycutSkill 0x8E4FF0 · 420 CElectrocutedSkill 0x8DBDF0 · 421 CParkourSwitchSkill 0x8E1B98 ·
422 CBarSkill 0x8E16F0 · 423 CBarHangSkill 0x8E1830 · 424 CWallSkill 0x8E1CC8 ·
425 CUseUsableSkill 0x8F06F8 · 426 CUseStimulusSkill 0x8E6FF0 · 427 CUseMinigameSkill 0x8DF9F8 ·
428 CSkillManager 0x8E5408 · 429 CHeroPowersManager 0x8E69F8.

## Apêndice B. Endereços citados

| Endereço | O que é |
|---|---|
| 0x3448A8 / 0x2F7994 | `CStep::CStep` / ctor do manager |
| 0x3421F8 | `CStep::SET_ROOT_SKILL` (impl.) `r3 = CStep, r4 = id, r5 = arg` |
| 0x2F4B5C | `SET_ROOT_SKILL` do manager (no-op com raiz) |
| 0x2F6C38 (=0x2F6BB0) | criar + anexar + iniciar raiz/skill, imediato |
| 0x2F6C3C / 0x2F6C80 | aplicar pendente / aplicar e devolver folha |
| 0x2F6C24 / 0x2F6B40 | criar filha via skill pai (com / sem start) |
| 0x342140 | `RESET_SKILLS` |
| 0x2F7D34 / 0x2F85FC / 0x2F9420 | manager `vf8` (ensure root 351/43) / `vf9` / `vf10` |
| 0x2FC3BC | manager `vf5` = tick (sai se `dono+0x375`) |
| 0x34BACC | `CStep::vf17` (entra no mundo; registra nos arrays) |
| 0x2F4238 / 0x2F36B4 | registra / remove `mgr+0x1C` em 0xA331F4 |
| 0x14D968 / 0x34CFFC / 0x626704 | `CHero::vf83` / `CStep::vf83` / thunk do nó `+0x314` |
| 0x14D03C / 0x14CF28 | `CHero::vf9` / reset do herói |
| 0x4DB65C / 0x34200C | `CStep::SCRIPT` / impl. |
| 0x2F8784 / 0x2F8678 / 0x2F8234 | `CScriptSkill` vf5 / vf8 / mudança de estado |
| 0x33C208 / 0x172308 | ctor `CHeroPowersManager` / `CHeroGunSkill::vf5` que o chama |
| 0xA331CC/D0/D8 | array dos nós de `CStep` (ptr / contagem / capacidade) |
| 0xA331F4/F8/0xA33200 | array dos nós de manager (ptr / contagem / capacidade) |
| 0xA24F38/3C | lista global de managers |
