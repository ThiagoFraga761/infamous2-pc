# Fantoche com cara e movimento do Cole: o que o código diz

Estático, só leitura do `EBOOT.elf` (BCUS98125 01.00) via `work/tools/re/who.py`
e do lift. Nada foi rodado. Endereços de convidado (guest). Código liftado não
é copiado aqui: só endereços de função e paráfrase.

Legenda: **[código]** = lido no disassembly/lift; **[palpite]** = hipótese.
Convenção PPU: `r3` = this, `r4..r10` = argumentos, float em `f1/f2`, retorno em
`r3`/`f1`. Métodos de script (`CSo::TRIGGER_ANIMATION`, `CAnimation::SEEK_TIME`,
...) são *thunks*: `r3` = this, `r4` = ponteiro para um vetor de células de 4
bytes (args, big-endian), `r5` = máscara de argumentos fornecidos (bit 0 = 1º
arg). Células de referência guardam o ponteiro do objeto e mantêm uma lista
intrusiva em `obj+8` (`func_004A3770` liga, `func_004A38E0` desliga).

## 0. Resumo

1. **Modelo/esqueleto não é campo de `CNpc`: é dado.** Todo `CLo` guarda em `+0x14`
   o registro de dados (`SNpcData`, `SHeroData`, ...). O esqueleto vem de
   `data+0x110` e vira uma instância de 0x7A0 bytes em `obj+0x190` na ativação
   (`CSo::vf16`, 0x311754). Trocar o visual de um `CNpc` vivo = trocar `+0x14` e
   `+0x190` juntos (ou respawnar de outro registro). Não achei setter de modelo.
2. **Animação não pertence ao `CNpc`/`CHero`: pertence às skills.** Cada skill de
   animação (`CAnimSkill` e filhas) guarda um `CAnimation*` em `skill+0x3C`. O
   herói chega nelas por `CStep+0x378` (gerente de skills).
3. **O jogo já sabe tocar animações de outro objeto**: `CAnimSkill.context`
   (`+0x40`, setter 0x6B438C) e `CSo::TRIGGER_ANIMATION_FROM` (0x4EA7C0) escolhem
   o dicionário de clipes pelo dado do *outro* objeto. É o caminho mais barato
   para o fantoche usar os clipes do Cole.
4. **`CDoppelganger` copia a pose de um objeto "wrapped" para o esqueleto dele
   mesmo**, a cada quadro, com mapa de juntas. Não recebe pose de rede; só de
   outro `CXo` vivo. Bom para espelhar o herói local, não o remoto.
5. Caminho que mais provavelmente dá "parece e anda como o Cole": um segundo
   `CHero` (ou `CNpc` respawnado com o dado do herói) com entrada alimentada pela
   rede. Alto risco (ver 4).

## 1. Visual de um CNpc

### 1.1 Layout dos objetos [código]

| Offset | Onde | Conteúdo |
|---|---|---|
| `+0x00` | todo objeto | vtable |
| `+0x14` | `CLo` | registro de dados (`SxxxData`) |
| `+0x18` | `CLo` | `PROXY_FILE` (contado por referência: contador em `proxy+4`) |
| `+0x1C` | `CLo` | pai |
| `+0x5A`, `+0x58` | `CLo` | flags; `+0x5A != 0` impede criar animação (0x30B454); `+0x58 == 0` faz `func_001B0610` (ADD no mundo) não fazer nada |
| `+0xB0` | `CXo` | matriz de mundo (64 B) |
| `+0xF4`, `+0xF8` | `CXo` | `+0xF8` = vetor de matrizes de junta do próprio objeto (escrito pelo doppelganger) |
| `+0x11E` | `CXo` | byte (assinado) índice do slot de pose duplo |
| `+0x190` | `CSo` | instância de modelo/esqueleto (0x7A0 B) |
| `+0x1F0 + i*0x60` | `CXo` | cópia por quadro da matriz de mundo (+0x40 carimbo de quadro, +0x44 contador) |
| `+0x230 + i*0x60` | `CXo` | slot de pose; `+8` = ponteiro do vetor de matrizes de junta (4x4 float, 64 B por junta) |
| `+0x2B4` | `CPo` | slot do controle (nulo = padrão 0xA065F0), ver FEASIBILITY |
| `+0x378` | `CStep` | `CSkillManager*` (`get_SKILL_MANAGER` 0x69CC6C) |
| `+0x1280` | `CStep` | `CHARACTER_KIND` (int) |
| `+0x90` | `CHero` | posição (já medido no PROBE) |

Dentro do registro: `data+0x110` = esqueleto/rig; `data+0x24` = ponteiro para
uma estrutura cujo **primeiro campo** (`*(u32*)[data+0x24]`) é o *dicionário de
animações* do personagem (tabela hash em `dict+0x24`). `data+0x110` também é o
que `func_0030CB80(data, nomeDeJunta)` consulta: devolve o id de junta
(índice + 1000) ou -1.

### 1.2 Como o modelo entra [código]

- Spawn genérico de qualquer objeto a partir de um registro: `func_001B23A8`
  (r3=registro, r4=proxy, r5=pai, r6=contexto, r7=ativar). Aloca com
  `func_000AA784` (usa a classe do registro e a heap do contexto), inicializa com
  `func_001B1E4C` (grava `+0x14`=registro, `+0x18`=proxy, `+0x1C`=pai) e, se
  r7 != 0, chama vf6 e `func_001B0610` (ADD no mundo). Invólucro:
  `func_001B2494(registro, proxy, pai)`.
- Ativação do esqueleto: `CSo::vf16` (0x311754, r3=this, r4=contexto). Se
  `data+0x110 != 0`: aloca 1952 B com `func_000AE198(heap, 1952, 16)`, ctor
  `func_0002F934`, `func_00031BC8(inst, data+0x110, this, ctx)` e grava a
  instância em `this+0x190`. Depois monta luz, físicas e componentes (muitas
  chamadas a `func_000AE198`).
- `CHero::Create` (0x6BCEE4) e `CNpc::Create` (0x6BD01C) só alocam e chamam o
  ctor; nada de modelo no ctor. `CHero` e `CNpc` são irmãos (`CStep`), e cada um
  tem a sua classe de dado, então **não dá para criar um `CNpc` a partir do
  registro do herói** pelo caminho normal (a classe do registro manda).
- `CStep::set_CHARACTER_KIND` (0x34185C): grava `+0x1280` e atualiza uma tabela
  de registro global em 0x9C7700 (`func_000C43C8`, índice <= 0xFD, troca o
  ponteiro com contagem de referência). É contabilidade por tipo, **não** troca
  modelo. Tabela de nomes do enum: 0x9854C8 (`Pedestrian, Cop, Rebel,
  MilitiaThug, MilitiaHeavy, IceThug, ...`, 15 entradas; herói não está nela).
  `CHARACTER_GROUP` (0x6ABD54, tabela 0x94B9A0: Hero, Militia, Army, NonHero)
  deriva de `CHARACTER_KIND` por uma tabela (0x340BC8).

### 1.3 As tabelas citadas na tarefa [código]

- 0x983C50 (códigos de ator `Hro Zek Jhn ... Fpd`, 35 entradas), 0x984050 (nomes
  de ator, 24) e 0x984084/0x9840E4 (grupos de voz): só aparecem em
  `EnumName_*` (0x4C6D20, 0x4C6D5C, 0x4C6D98, 0x4C6DD4), ou seja, **tabelas de
  nome de enum para script/editor**, sem leitor que escolha modelo. Os códigos
  de 3 letras provavelmente são prefixo de nome de asset fora do EBOOT
  [palpite].
- `CWaitCharPacks` (ctor 0x7FA10, criado por 0x80798): barreira de carga. 5
  slots de 148 B (0x50..0x334) com nome de 128 B, heap `CharacterPages`. Espera
  o pacote do personagem terminar de carregar; não escolhe pacote. Os pacotes são
  `CPack` (psarc, `cache/psarc/%s.psarc`, seções `Character`, `Hero`,
  `SlottablePacks`, `SkinPack1`). Não rastreei quem decide qual pacote o `CNpc`
  usa (lacuna).
- `cole_default` (0x7631B0) é nome de perfil de save (usado em `CGameState`,
  0x126AA8). Não é nome de modelo.

### 1.4 Dá para re-skinar um CNpc vivo?

Nenhum setter de script muda `+0x14`/`+0x190` (nada tipo `set_MODEL`). Opções:

- (a) **Trocar o ponteiro** `npc+0x14 = hero+0x14` e reconstruir `+0x190` com
  `func_00031BC8`. [palpite, perigoso]: os subsistemas do `CNpc` (`SNpcData`:
  skills, táticas, offsets de 0x7B4..0x2068) leem campos do registro que a
  classe `SHeroData` não tem no mesmo lugar. Alta chance de lixo.
- (b) **Respawn**: `UNSPAWN` (0x2009C) e `func_001B2494` com outro registro de
  `SNpcData` cujo esqueleto seja o do Cole. Só funciona se existir um registro
  de NPC com o rig do Cole (cutscenes? a classe `CBuddy*`/Kuo? [palpite]).
- (c) Segundo `CHero` pelo mesmo caminho do jogo (`CHero::Create` +
  `func_001B1E4C` com o registro do herói + `func_001B23A8` com ativar=1). É o
  único que dá rig e skills reais do Cole. Ver 4.

## 2. Animação

### 2.1 Quem tem o quê [código]

`CAnimation` (id 244, ctor 0x20258, 0x190 B, vtable 0x8D53D0, é um `CLo`):

| Offset | Campo |
|---|---|
| `+0x14` | dado da animação (`+0x34` lista de definições de clipe, `+0x4C`, `+0x54` clipe inicial ou <0, `+0x58` lista aleatória, `+0x68`, `+0x74`) |
| `+0x1C` | dono (o `CSo` que ela anima; usa `dono+0x190` para empurrar velocidade) |
| `+0x60 / +0x64` | vetor de `CAnimationClip*` e contagem |
| `+0x70` | índice do clipe-alvo (goal), -1 = nenhum |
| `+0x74` | índice do clipe atual, -1 = nenhum |
| `+0x80` | `ALPHA` (float) |
| `+0x84` / `+0x78` | `PRIORITY` / valor copiado do dado (`+0x68`/`+0x4C`) |
| `+0x8C` | estado de reprodução do clipe atual |
| `+0x90` | `MASTER_SPEED` (float, padrão 1.0) |
| `+0xAD` | `IS_MIRRORED` |

Estado de reprodução (`anim+0x8C`): **tempo em `+0x28`** (float, lido por
`get_CURRENT_TIME` 0x1E254), **velocidade em `+0x38`**
(`get_CURRENT_SPEED` 0x21490). `func_0001FDD8(anim, estado)` recalcula
`estado+0x38 = estado+0x30 * estado+0x34 * anim+0x90` e avisa o modelo do dono.

`CAnimationClip`: `clip+0x14` -> dado do clipe, onde `+0x10` e `+0x14` são ids
(símbolos internados, int) casados por `set_CURRENT_CLIP`.

`CAnimSkill` (id 352, 0x44 B, vtable 0x8E52A0) e filhas (`CIdleSkill`,
`CBalancedIdleSkill` 363, `CAttackSkill`, `CRollSkill`, `CEdgeSkill`,
`CPoleSkill`, `CFlinchSkill`, ...):

| Offset | Campo |
|---|---|
| `+0x14` | `SKILL_MANAGER` |
| `+0x1C` | `ROOT_OBJECT` (dono, o `CStep`) |
| `+0x24` / `+0x28` | skill filha / skill pai (`CSkill`) |
| `+0x2C` | `animation` (id simbólico da animação a criar) |
| `+0x30` | `initial_speed` (float) |
| `+0x34` | byte espelhar (vai para `set_IS_MIRRORED`) |
| `+0x3C` | **`CAnimation*` ativo** (`ANIMATION_OBJECT`, 0x6AC640) |
| `+0x40` | **`context`**: objeto cuja animação-dicionário é usada |

`CSkillManager` (id 428, vtable 0x8E5408): `+0x30` objeto raiz, `+0x34` skill
raiz. `GET_SKILL` (0x4E9C58 -> `func_002F6FF8(mgr, idDeClasse)`) percorre a cadeia
`+0x34`, `+0x24`, ... comparando `classinfo+4` (id de classe, via vf4).

### 2.2 Como uma skill cria a animação [código]

`CAnimSkill::vf5` (0x2FDCE4): escolhe `ctx = skill+0x40`; se nulo usa
`dono+0x14` (dado do dono), senão `ctx+0x14`. Pega o dicionário
`*(u32*)[dado+0x24]` e chama `func_0030BF94(dono, 804, skill+0x2C, dicionário)`;
grava o resultado em `skill+0x3C` (com contagem de referência), aplica
`set_IS_MIRRORED(skill+0x34)`, `func_00028C2C` (inicia o clipe inicial) e
`func_0001FE78` se `initial_speed != 1.0`.

`CSo::TRIGGER_ANIMATION` (0x4EA234): `func_0030BF40(this, 804, args[1],
*(u32*)[this->dado+0x24])`, resultado na célula `args[0]`.
**`CSo::TRIGGER_ANIMATION_FROM` (0x4EA7C0)**: igual, mas o dicionário vem do
objeto `args[2]` (`*(u32*)[args[2]->dado+0x24]`).

Assinatura direta: `func_0030BF40(dono=r3, tipo=r4 (804), idAnimação=r5,
dicionário=r6)` -> `CAnimation*` ou 0. Por dentro: `func_0030B454` (falha se
`dono+0x5A != 0`; procura o registro por `func_0029F650(dicionário, id)`;
confere que a classe do registro descende de 804) e `func_00028D98` (cria o
objeto filho via `func_0002048C`/`func_001B2494(registro, dono+0x18, dono)`,
ativa vf9 e `func_00028C2C`). 804 é o id do tipo de registro de animação
[código]; o id de animação (`r5`) e o de clipe são símbolos (ints).

### 2.3 Ler o estado do herói [código nos offsets, palpite na semântica]

1. `mgr = *(hero+0x378)`; `s = *(mgr+0x34)`; seguir `s = *(s+0x24)` até 0.
2. Para cada skill, `classinfo = vf4(s)`; `id = *(classinfo+4)`. Se descende de
   `CAnimSkill` (352), `anim = *(s+0x3C)`.
3. Da `anim`: clipe atual `idx = *(anim+0x74)`; id do clipe =
   `*(*(*(*(anim+0x60)+4*idx)+0x14)+0x10)` (é o que `get_CURRENT_CLIP` 0x20FA0
   devolve; -1 sem clipe); tempo = `*(float*)(*(anim+0x8C)+0x28)`; velocidade =
   `*(float*)(*(anim+0x8C)+0x38)`; `MASTER_SPEED` = `*(float*)(anim+0x90)`;
   espelho = `*(u8*)(anim+0xAD)`.
4. **[palpite]** a folha da cadeia é a skill ativa (a que toca o clipe agora) e
   a cadeia pode ter vários `CAnimSkill` (movimento + mira/gun). Há
   `CAnimBlend*` (`CAnimBlendStrafe`, `CAnimBlendAim`...) que misturam clipes
   dentro de uma mesma `CAnimation`; para esses o estado é o vetor
   `CURRENT_BLEND_FACTORS` (getter 0x2975C).

O que mandar pela rede, por quadro: `skillClassId`, `idDoClipe`, `tempo`,
`velocidade`, `espelho`. **Risco de símbolos [palpite]**: ids de clipe/animação
são símbolos internados; entre duas instâncias do jogo devem coincidir (mesma
carga), mas o sinal disso é confirmar no experimento E1.

### 2.4 O que faz um NPC tocar clipe X no tempo T [código]

Por baixo da skill, com uma `CAnimation* a` já criada (ver 2.2):

| Chamada | Efeito |
|---|---|
| `CAnimation::set_CURRENT_CLIP` 0x28388 (`r3=a`, `r4=idClipe`) | se o clipe atual já tem esse id (`+0x10` ou `+0x14`), nada; senão acha o índice (`func_00020164`, cai no dicionário `func_0001DED0` e sorteia variante com `func_004AEDCC`) e chama `func_00027E24(a, idx)` (troca o clipe atual) |
| `CAnimation::set_GOAL_CLIP` 0x28898 (`r3=a`, `r4=id`) | tail-call de `func_00028760(a, id, 0)`; faz transição suave |
| `CAnimation::SEEK_CLIP` 0x4DE890 / `func_00028B80(a, id)` | salta de clipe |
| `CAnimation::SEEK_TIME` 0x4DE81C -> `func_0001FF2C(a, idClipe=r4, tempo=f1, fator=f2)` | posiciona o tempo (padrões: clipe 0, tempo 0.0, fator 1.0) |
| `CAnimation::set_MASTER_SPEED` 0x1FE34 (`r3=a`, `f1`) | grava `a+0x90` (clamp por `fsel`) e chama `func_0001FDD8` |
| `CAnimation::set_IS_MIRRORED` 0x212D4 | espelho |
| `CAnimation::REBLEND` 0x4E3670 -> `func_0001F9E4` | refaz a mistura |

Objetos desse tipo só avançam se forem filhos ativos do dono (são `CLo` com pai
em `+0x1C` e ADD no mundo, 0x1B0610). **Não confirmei** quem os atualiza a
cada quadro nem como o resultado chega ao esqueleto do dono (vf19/vf21 da
`CAnimation`, 0x28DD0 e 0x5FE7B4 não lidos a fundo). Mantenha o fantoche com o
`CNpcSkill`/skills dele vivos e só troque o `context` e o `animation` da skill
de animação ativa, em vez de criar `CAnimation` solta.

Plano mínimo com a máquina que o jogo já tem:

1. Achar no fantoche a skill `CAnimSkill` ativa (cadeia 2.3).
2. `set_context` (0x6B438C, `r3=skill`, `r4=hero`) para o herói: as próximas
   `vf5` criarão a animação com o dicionário do Cole.
3. Gravar `skill+0x2C` com o símbolo lido da skill do herói e chamar `vf5` de
   novo (ou `set_CURRENT_CLIP` na `skill+0x3C`).
4. Tempo/velocidade: `SEEK_TIME` e `set_MASTER_SPEED`.

[palpite]: o rig de civil não tem os mesmos nomes de junta do Cole; clipes que
animam juntas ausentes devem ser ignorados, mas pode haver pose torta.

## 3. CDoppelganger

### 3.1 Estrutura [código]

Classe 75, filha de `CSo`, 0x1CF0 B, vtable 0x8D4E18 (75 slots), ctor 0x12B0C,
`Create` 0x6BF280, dado `SDoppelgangerData`. Sub-vtables em +0xA0, +0x100, +0x108.

| Offset | Campo |
|---|---|
| `+0x2B0 / +0x2B4` | vetor de mapas de junta (ponteiro de dados em `+0x2C0` inline) e contagem; entrada de 0x70 B |
| `+0x10C0 / +0x10C4` | vetor de paradigmas (inline em `+0x10D0`), entrada de 0x180 B, máximo 8 |
| `+0x1CD0` | `WRAPPED_OBJECT` |
| `+0x1CD4` | quadro em que o wrap foi feito (lido de 0x9BFC74) |
| `+0x1CD8` | paradigma escolhido no WRAP |
| `+0x1CDC`, `+0x1CE0` | referências criadas no WRAP (efeito do paradigma e animação 804) |

Entrada de mapa de junta (`func_000156B0`, chamado por `ADD_JOINT_MAP`): `+0x00`
nome de junta destino (símbolo), `+0x04` nome de junta origem (o do destino se
`-1`), `+0x10..0x3F` quatro vetores (offset/escala/rotação vindos dos args, com
padrões 0 e 1,1,1,1), `+0x50..0x5C` alfa por junta (4 floats), `+0x60` índice da
junta destino no esqueleto do doppelganger (`func_0030CB80(dado, nome)`),
`+0x64` índice da junta origem (-1 até o WRAP).

### 3.2 Métodos [código]

| Método | Thunk | Função real | Argumentos |
|---|---|---|---|
| `WRAP` | 0x4E42B8 | `func_00013200(this, obj, paradigmaId)` | `args[0]`=objeto origem, `args[1]`=id do paradigma (-1 = nenhum) |
| `UNWRAP` | 0x4E4294 | `func_00013F14(this)` | sem args |
| `ADD_JOINT_MAP` | 0x4E2B48 | `func_000156B0(this, nomeDestino, nomeOrigem, v2,v3,v4)` | args em `r4`: `[0]`, `[1]` (opcional, -1) e vetores alinhados em `+0x10/+0x20/+0x30` |
| `ADD_PARADIGM` | 0x4E433C | `func_00012E14(this, id, a, b, c, d, vec4*)` | 5 ints + vec4 em `args+0x14` |
| `ADD_PARADIGM_JOINT_ALPHA` | 0x4E4300 | `func_00012D50(this, idParadigma, nomeJunta, vec4*)` | até 16 juntas por paradigma |

`WRAP` (já cheio `1CD0 == 0` ou retorna): grava `+0x1CD0`, procura o paradigma
(`func_00012A4C` por id, estride 0x180), liga referências intrusivas, grava o
quadro atual, resolve `+0x64` de cada mapa com `func_0030CB80(obj+0x14, nome)`,
chama vf32 (0x12F20: devolve `obj+0xA0` se o objeto tem `+0xA8 != -1`, senão
`CXoSolve::vf32`), liga o paradigma (alfa por junta em `+0x50..+0x5C` do mapa,
`func_0030D0AC`, `func_00107458`, `func_0030BF40(this,804,...)`) e por fim
`func_005FD5F4`.

### 3.3 Atualização [código nos fluxos, palpite na matemática]

`CDoppelganger::vf33` (0x14840; corpo em `func_00014BB8`+`func_000151E4`,
0xAF8 B) chama `CSo::vf33`; se devolver 2 e `wrapped != 0` e `this+0x190 != 0`:

- seleciona o slot de pose do wrapped (`wrapped+0x11E`, estride 0x60) e lê as
  matrizes de junta do wrapped (`*(slot+0x230+8)`, 64 B por junta) e a matriz de
  mundo `wrapped+0x10`;
- para cada mapa de junta, combina com os vetores do mapa e o alfa do paradigma
  (muitos `vmaddfp`) e **escreve as matrizes de junta do próprio doppelganger**
  (`this+0xF8`) e a matriz de mundo dele (`this+0xB0`, copiada a cada quadro para
  `this+0x1F0+i*0x60`);
- usa o tempo (`quadro_atual - this+0x1CD4`) para o paradigma.

`vf34` (0x16050) usa `IS_IN_WORLD` do wrapped e matrizes do slot `+0xF8` do dono
dele (render/pós).

Conclusão **[código]**: o doppelganger é um *retargeter por junta* "wrapped ->
eu". O wrapped é só leitura. Quem escreve é o próprio doppelganger, no esqueleto
dele, que vem do dado (`data+0x110`), portanto precisa de:

1. um objeto `CDoppelganger` com `SDoppelgangerData` (esqueleto e mapas). O jogo
   os tem no dado do nível, ligados a `CIceShell+0x2BC` (`set_DOPPELGANGER`
   0x136FC: só guarda a referência e reinicializa o tamanho) e a
   `CPlagueManager+0x410` (`set_DOPPELGANGER_FACTORY` 0x28C77C: referência a uma
   fábrica); a fábrica instancia clones em jogo [palpite sobre o uso];
2. um `CXo` vivo com pose (o wrapped) e os nomes de junta de origem existentes
   nele.

Não dá, só com isso, para o doppelganger espelhar a pose **remota**: a origem tem
de ser um objeto real. Dá para: (i) `WRAP` no herói local e ver o doppelganger
espelhar o Cole local (prova que a máquina funciona); (ii) criar um segundo
objeto "origem" (um `CHero` oculto) animado pela rede e usar o doppelganger só
como retargeter para o corpo do fantoche (precisa do segundo `CHero` de qualquer
jeito).

## 4. Caminhos, ordenados por custo

| # | Caminho | Resultado | Risco |
|---|---|---|---|
| A | Skill de animação do fantoche com `context = hero` e clipe/tempo lidos do herói (2.4) | fantoche (civil) toca os clipes do Cole | rig errado: pose torta; skill do fantoche pode brigar (desligar `ENABLED` das táticas) |
| B | `CDoppelganger` com `WRAP(hero)` posicionado no fantoche | espelha o Cole *local* no ponto do fantoche; prova a máquina | exige achar/criar instância e dado; a pose é do herói local, não do remoto |
| C | Segundo `CHero` com o dado do herói, `+0x2B4` apontando para um bloco de controle sintético, alimentado com a entrada remota | Cole completo (rig, skills, animação) | 800 funções leem o ponteiro global do herói; o clone não deve virar o global; entrada por rede e câmera; HUD/poderes presos ao herói |
| D | Re-skin de `CNpc` trocando `+0x14`/`+0x190` | mesmo modelo do Cole no NPC | classes de dado diferentes: lixo provável |

Recomendação: começar por A, usar B só como prova de rig, deixar C para depois.

## 5. Experimentos que precisam do jogo rodando

Todos de leitura primeiro. Use o contexto da thread principal e um ponto limpo do
laço, como já foi feito para `set_pos`. Nunca sinalizar/matar o processo.

- **E1. Ler o herói.** No tick limpo: `mgr = *(hero+0x378)`; percorrer
  `+0x34, +0x24...`; para cada skill logar `classId` (vf4 -> `+4`), `+0x2C`,
  `+0x3C`. Para cada `CAnimation`: `+0x74`, id do clipe, `+0x8C -> +0x28/+0x38`.
  Andar, correr, pular, atirar, levar dano e registrar. Confirmar: folha =
  skill ativa? ids são estáveis entre as duas instâncias? Ver se `get_CURRENT_TIME`
  é em segundos (comparar com a duração real do clipe).
- **E2. Ler o fantoche.** Mesma varredura no `CNpc` movido por `set_pos`. Por que
  a pose congela: há `CAnimSkill` ativa? o tempo em `+0x8C->+0x28` avança? A
  `CAnimation` do fantoche está `IN_WORLD` (`func_001B016C`)? Hipótese
  [palpite]: skill de idle parada ou `CNpcSkill` suspensa.
- **E3. Dicionário.** Logar `*(u32*)[hero+0x14+0x24]` e o equivalente do fantoche;
  confirmar que são diferentes e que `func_0029F650(dicHero, simbolo)` devolve
  registro para o símbolo lido em E1.
- **E4. Clipe do Cole no fantoche.** `set_context(skillDoFantoche, hero)`,
  gravar `skill+0x2C` com o símbolo do herói e chamar `CAnimSkill::vf5`
  (0x2FDCE4). Observar se `+0x3C` muda e a pose muda. Em paralelo, alternativa:
  `func_0030BF40(fantoche, 804, simbolo, dicHero)` e `set_CURRENT_CLIP`.
- **E5. Tempo e velocidade.** Com E4 funcionando, copiar tempo/velocidade do
  herói por quadro via `SEEK_TIME` (`func_0001FF2C`, tempo em `f1`) e
  `set_MASTER_SPEED`; medir deriva entre as duas instâncias.
- **E6. Doppelganger existente.** Varrer a heap por objetos com vtable
  `0x8D4E18` (e `CIceShell` 0x2BC) depois de carregar zonas com gelo; logar
  `+0x1CD0`, contagens `+0x2B4`/`+0x10C4`, `+0x14` (dado). Se existir um, fazer
  `UNWRAP` e `WRAP(hero)` e ver o corpo espelhar o Cole.
- **E7. Pose bruta.** Ler `hero+0x230+i*0x60+8` (ponteiro) e a contagem de juntas
  do `data+0x110`, para saber quanto custa mandar a pose por rede (64 B por junta
  x N). Comparar com mandar só id de clipe + tempo.
- **E8. Segundo CHero (só depois).** `CHero::Create(heap)`, `func_001B1E4C` com o
  registro do herói, `+0x2B4` com bloco zerado, `func_001B23A8(..., ativar=1)`.
  Primeiro com a entrada zerada para ver se nasce, se vira o ponteiro global e
  se o jogo trava. Salvar o estado antes.

## 6. Lacunas

- Setter de modelo em `CNpc`: não existe nos membros de script; o spawn é por
  registro. Quem escolhe o registro de cada NPC (e o pacote `Character`) não foi
  rastreado.
- Quem atualiza as `CAnimation` por quadro e como empurram a pose para o esqueleto
  do dono (vf19/vf21 da `CAnimation`, `func_0002CC80`, `func_00031BC8`).
- A matemática do corpo de `CDoppelganger::vf33` (0xAF8 B) não foi decodificada
  além dos campos que lê/escreve.
- Se a folha da cadeia de skills é sempre a skill ativa, e como `CAnimBlend*`
  empacotam o estado.
- Origem dos registros de `SDoppelgangerData` em jogo.
