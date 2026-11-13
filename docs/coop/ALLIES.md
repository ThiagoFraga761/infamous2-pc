# P2 como aliado do Cole (Zeke, Kuo, Nix)

Fontes: o `EBOOT.elf` (BCUS98125 01.00) via `work/tools/re/who.py -d`; os pacotes `.xpps` dos
`.psarc` do disco, lidos só para medir (nada extraído vai para o git); e o core
`coredumpctl 1243235` (run7 de 12/11, mundo aberto com o clone vivo), lido como memória de guest
(`vm_base` = onde os bytes do EBOOT em `0x10230` aparecem; endereço guest `ea` em `vm_base + ea`,
big-endian). Nenhum código liftado copiado aqui: só endereço e paráfrase.

Legenda: **[medido]** = lido no core ou nos pacotes; **[código]** = lido na instrução;
**[palpite]** = hipótese; **[testado]** = visto rodando.

## 0. Resumo

1. **Aliado não é classe: é um `CNpc` vindo de um pacote de personagem.** Zeke, Kuo e Nix
   são registros `SNpcData` (tipo 0x239) na entrada 0 do arquivo de proxy do pacote dele, com
   armas, partículas e estímulos nas outras entradas. [medido]
2. **Os pacotes de aliado não ficam residentes no mundo aberto.** Há 5 slots de personagem
   (`0x9BF8B0`); no core estavam `first_thug`, `swamp_monster_melee`, `police`,
   `militia_heavy`, `attack_chopper`. Quem escolhe é uma fila de *slot specs* (`0xA250F8`) que
   as missões e os sistêmicos alimentam. [medido]
3. **O jogo tem API para pedir um personagem**: construir um spec (`func_00307D6C`), pôr a
   lista (`func_00307FFC`), submeter (`func_003087CC`) e perguntar se carregou
   (`func_003082A4`). A fila ordena por `kind` (maior primeiro), depois por score (menor
   primeiro), e enche os 5 slots na ordem. [código]
4. **Todo esqueleto de NPC, aliados inclusive, é o do Cole com 1 junta a mais.** Cole tem 88
   juntas; Zeke, Kuo (as 3 versões), Nix (as 2), polícia, Bertrand, John, Sara: 89 = as 88 do
   Cole + a junta `0x7E4F`, inserida no índice 6; o resto na mesma ordem. [medido]
5. **`SHeroData` e `SNpcData` têm o mesmo layout** (os dois são `SStepData`, 0x280 bytes, sem
   campo próprio). O modelo é `+0x110`, o `ROOT_SCALE` é `+0x250` (Cole 1,11; polícia 0,95).
   [medido + código]
6. **Caminho escolhido (a): o clone continua sendo o `CHero` do site, só o corpo é do
   aliado.** Pede o pacote pela fila, faz uma cópia do registro do herói com `+0x110` (e o
   `ROOT_SCALE`) do aliado e aponta a entrada 0 do arquivo do herói para a cópia só durante o
   `func_00158998` do clone. Pad, poderes, câmera, skills e HUD do P2 ficam como estão.
   `work/port/coop_ally.c`, atrás de `PS3RECOMP_COOP_P2_CHAR` (padrão: cole).

## 1. Onde os personagens estão

### 1.1 Pacotes [medido]

`cache/psarc/install1/infamous1.psarc_s` (prólogo, Empire City) e
`install2/infamous2.psarc_s` (New Marais). `core.psarc` é só áudio (`.ogg`).

| Personagem | Pacote | Onde |
|---|---|---|
| Cole (skins do `CHeroSite`) | `cole_default`, `cole_gold_amp`, `cole_jbintro`, `cole_kessler` | install1 |
| Zeke | `zeke` (prólogo), `zeke_militia` (New Marais) | install1 / install2 |
| Kuo | `kuo_fbi`, `kuo_conduit`, `kuo_prisoner` | install1 / install2 / install2 |
| Nix | `nix`, `nix_militia` | install2 |
| outros | `john`, `bertrand`, `laroche`, `sara`, `wolfe`, `beast`, inimigos, veículos | |

Missões que usam aliados existem como pacote de missão (`msn_save_kuo_good`,
`msn_mini_d37_kuo_patrol`, `msn_mini_e10_nix_patrol`, `msn_mini_e29_ice_buddy_finale`...). Não
abri os scripts delas.

### 1.2 Formato `.xpps` [medido]

Cabeçalho `PACK`, versão 9. `+0x28` = início da seção de dados no arquivo, `+0x2C` = tamanho.
Ponteiros dentro dos dados são deslocamentos a partir do início da seção (no core:
`memória - arquivo` = base constante, conferido em 3 ponteiros do `first_thug`). A palavra 0 de
um registro no arquivo é um id de tipo do arquivo (`0x1E11` para `SNpcData`), trocado pelo id
de runtime (`0x239`) na carga. Ponteiros externos ficam 0 no arquivo.

### 1.3 Tipos de pacote carregados [medido]

`CPack`: `+0x40` nome (`"first_thug.xpp"`), `+0x4C` estado (`0x13` = carregado; o lookup exige
`> 14`), `+0x4F` tipo. Tipos vistos: 2 `i2.core`, 3 `i2`, 4 setor (`d1`, `d2`...), 8
personagem, 9 skybox, 0xA missão (`.sprig`), 0xB som, 0xE skin do herói (`cole_default`).

## 2. Como o jogo monta um personagem

### 2.1 Gerente de slots `0x9BF8B0` [medido + código]

5 slots de 148 B em `+0x50`: `+0` estado (3 = carregado), `+4` índice no catálogo, `+0xC`
`CPack*`, `+0x14` nome (128 B). O catálogo é um hash em `+0x334` (`func_0007F154(mgr, símbolo)`
devolve o índice, ou -1; o hash é `func_00607FF4`): 45 entradas.

### 2.2 Símbolos e índices [medido]

A tabela `{id, nome}` em `0x8D2868` do EBOOT dá o símbolo; o catálogo do core dá o índice:

| Nome | Símbolo | Índice |
|---|---|---|
| first_thug | 0x764 | 0 |
| militia_heavy | 0x76F | 1 |
| zeke | 0x788 | 11 |
| Zeke_Militia | 0x789 | 12 |
| Nix | 0x78A | 13 |
| Nix_Militia | 0x78C | 14 |
| kuo_fbi | 0x78D | 15 |
| kuo_conduit | 0x78E | 16 |
| kuo_prisoner | 0x78F | 17 |
| police | 0x790 | 18 |

(`coop_ally.c` não fixa o índice: pergunta ao `func_0007F154` em runtime.)

### 2.3 Arquivo de proxy do personagem [medido]

Registro de arquivos de proxy: `0x9C0100`, multimapa em `+0x344` (id do arquivo -> holder).
`func_000AAFB4(0x9C0100, pacotePreferido, id)` devolve o holder: prefere o do pacote dado,
senão o de pacote tipo 8, 14 ou 10, sempre com o pacote carregado. Holder: `+0` id, `+4`
pacote, `+0x10` vetor de entradas de 0x44 B, `+0x14` contagem; `entrada+0` = célula cujo
conteúdo é o registro de dados.

**Um pacote de personagem registra o arquivo com id = símbolo do personagem**
(`first_thug.xpp` registra `0x764`, `police.xpp` `0x790`, `attack_chopper.xpp` `0x79A`...).
Arquivo `0x790` (polícia): 68 entradas, a 0 é `CNpc` (`SNpcData`), depois `CRpg`, `CGun`,
`CProxySite`, `CParticleSystem`, `CLight`, `CStimulus`, `CLightningWrap`, `CJointWarpAnim`...
O do herói (`0x7A87` = `cole_default`): 679 entradas, a 0 é `CHero`.

A fábrica lê a classe pelo tipo do registro: `func_000AA718` indexa a tabela `0x91C514`
(stride 0x48) com a palavra 0 e chama o `Create` da classe em `+0xC` dessa entrada. Tipos:
0x232 SLo (0x34 B), 0x234 SXo (0x90), 0x236 SSo (0x250), 0x238 SStep (0x280), 0x239 SNpc,
0x23A (filha de SNpc), 0x23B SHero, 0x23C (DeadDropBird) — todos os 4 últimos com 0x280 B e pai
SStep. [medido]

### 2.4 Esqueletos [medido]

`registro+0x110` = modelo/rig: hword `+0` total de nomes, hword `+2` primeiro índice de junta,
`+0x1C` contagem, `+0x20` vetor de símbolos (`func_0002C8B8` / `func_0002C6B8` procuram por
nome; `func_0030CB80` devolve índice + 1000). Juntas = nomes `[primeiro..total)`.

| Rig | Total | Juntas | Juntas do Cole presentes | Extra |
|---|---|---|---|---|
| Cole (`cole_default`) | 286 | 88 | - | - |
| zeke, zeke_militia | 263 | 89 | 88 | `0x7E4F` no índice 6 |
| kuo_fbi, kuo_prisoner | 263 | 89 | 88 | idem |
| kuo_conduit | 275 | 89 | 88 | idem |
| nix, nix_militia | 285 | 89 | 88 | idem |
| police, first_thug, john, sara, bertrand | 263..269 | 89 | 88 | idem |

Tirando a `0x7E4F`, a ordem é idêntica à do Cole. Ou seja: o que procura junta por nome acha
tudo no rig do aliado; o que usa índice do rig do Cole erra por 1 a partir do índice 6.

### 2.5 Registros do herói x NPC [medido]

Comparando o `SHeroData` do Cole com o `SNpcData` da polícia, 62 palavras diferem: tipo, pacote,
refcount (`+0xC`: 2 no herói = herói + clone), ponteiros de script/dicionário de animação
(`+0x24`, `+0x2C`), listas em `+0xA0..+0xE4`, flags `+0x108/+0x10C`, **modelo `+0x110`**,
caixa/inércia `+0x120..+0x1CC`, ponteiros `+0x1D4..+0x244` (componentes que o `CSo::vf16`
0x311754 aloca: `+0x224..+0x240`), **`ROOT_SCALE` `+0x250..+0x258`** e `+0x268`.

## 3. A fila de slot specs

### 3.1 API [código]

| Função | Uso |
|---|---|
| `func_00307D6C(spec, kind)` | ctor: vtable `0x8E5680`, `+0x8` serial (contador `0xA250F0`), `+0x15` kind, `+0x34` score = FLT_MAX, `+0x3C`/`+0x40` = -1 |
| `func_00307FFC(spec, n, int* índices)` | lista de personagens (`+0x18` contagem, `+0x1A` hwords) |
| `func_00308FB4(spec, prio)` | `+0x3C` (não entra na ordenação) |
| `func_003087CC(0xA250F8, spec)` | submete: põe no vetor `+4` da fila, `spec+0x10` = fila, marca a fila suja |
| `func_003086C4(fila, spec)` | retira (é o que o destrutor `0x308AEC` chama) |
| `func_003082A4(spec)` | 1 quando todos os personagens do spec estão carregados |
| `func_00309084(fila, 0)` | arbitragem quando a fila está suja (chamada por `func_0007F47C`) |

Quem usa: `CMission::vf9` (0x1C2528) submete o spec embutido em `missão+0xA8` com kind 4
(ctor 0x1C2728); os scripts usam `CSlotSpecThunk` (spec em `thunk+0x18`, `CHARACTERS`,
`SUBMIT`, `IS_FULLY_LOADED`).

### 3.2 Ordenação [código]

Comparador `0x308400` (OPD `0x956F58`) para o qsort `func_005E17C8`: kind decrescente; com kind
igual, score `+0x34` crescente; empate, serial mais antigo. Depois a arbitragem soma os
personagens dos specs em ordem até 5 e pula o spec que estouraria.

### 3.3 Fila no core [medido]

11 specs: um kind 3 vazio (herói/mundo), um kind 2 vazio (`0xA25158`) e 9 sistêmicos kind 0
com 1 personagem cada e score dinâmico (-35, -10, 44, 100...). Os 5 carregados eram os 5 de
menor score. Um spec kind 4 com score -1e30 passa na frente de todos os sistêmicos; numa missão
disputa com o spec dela (mesmo kind) e ganha pelo score.

## 4. Caminhos

| | Caminho | Resultado | Custo / risco |
|---|---|---|---|
| (a) | Clone `CHero` com o modelo do aliado (registro copiado, `+0x110`/`ROOT_SCALE` do aliado) | P2 com corpo do aliado, movimento e poderes do Cole | baixo: 3 ganchos; risco de pose torta se algo indexar junta pelo rig do Cole (2.4) |
| (b) | Spawnar o proxy do aliado (`func_002A2B78(out, site, símbolo, 0, -1)`) e dirigir o `CNpc` com o pad | corpo, animações e voz do aliado | alto: `CNpc` anda por tática/`CNpcSkill`, não lê pad; sem poderes de herói; o boneco antigo (set_pos) congelava a pose (PUPPET_APPEARANCE.md) |
| (c) | Trocar `+0x14`/`+0x190` de um `CNpc` vivo | - | os componentes de `+0x1AC..+0x1C8` já foram montados pelo rig antigo |

Escolha: (a). É o único que reaproveita tudo o que o clone já faz (pad, poderes, câmera, HUD
por jogador, respawn) e o pacote e o registro são do próprio jogo. (b) fica para os
**aliados como IA** (seção 6).

## 5. Implementação (fase 2)

`work/port/coop_ally.c` + `coop_ally.h`; ganchos em `coop.c` (`puppet_tick` antes de criar o
clone e em volta do `func_00158998` de `make_site_clone`) e 7 casos novos em `coop_call_addr`
(`main.cpp`). Configuração: `PS3RECOMP_COOP_P2_CHAR=cole|zeke|kuo|nix` (também
`zeke_classic`, `kuo_fbi`, `kuo_prisoner`, `nix_militia`) ou `user/settings.ini`, `[coop]
p2_char = zeke`. `PS3RECOMP_COOP_P2_SCALE=hero` mantém o `ROOT_SCALE` do Cole.

1. `coop_ally_ready` (a cada tick até o clone existir): pede o índice ao catálogo, monta o spec
   kind 4 em `0x5A00A000` (página livre que o coop já usa), score -1e30, submete, e espera
   `func_003082A4` == 1 (30 s no máximo; senão retira o spec e o P2 é Cole). Com o pacote
   dentro, acha o registro do aliado pelo `func_000AAFB4`, confere tipo 0x239 e que o rig dele
   cobre as 88 juntas do Cole.
2. `coop_ally_swap_in` (antes do `func_00158998` do clone): resolve o arquivo do herói como o
   `func_002A2B78` resolve (skin atual do site), confere que a entrada 0 aponta para o registro
   do herói, copia os 0x280 B para `0x5A00A100`, refcount 0x10000, `+0x110` = modelo do aliado,
   `+0x250..+0x258` = escala do aliado, e aponta a célula da entrada 0 para a cópia.
3. `coop_ally_swap_out` (logo depois): devolve a célula. O herói 1 nunca vê a cópia.

O spec fica submetido enquanto o jogo roda: o pacote do aliado não sai enquanto o clone usa o
modelo. Uma missão que precise de 5 personagens próprios perde um slot para o aliado [palpite
sobre o efeito]. Com `PS3RECOMP_COOP_SITE=0` (clone por `func_001B2494`) o aliado não se aplica.

`PS3RECOMP_COOP_P2_BODY=full` (experimento) leva também `+0xA0..+0x247` do registro do aliado
(listas de nós, modelo, caixa, componentes).

### 5.1 Teste

Ver seção 7.

## 6. Aliados como IA (próximo passo, não implementado)

Com o pacote no slot (mesma fila), `func_002A2B78(out, siteDoHerói, símbolo, 0, -1)` spawna o
arquivo inteiro do aliado (68..92 objetos: `CNpc` + armas + efeitos) [código para o spawn; não
testado]. O comportamento de companheiro existe como táticas: `CFollowHeroTactic` (484, ctor
0x68508), `CBuddyAttackTactic` (487, ctor 0x6C0A0, `SET_ATTACK_RANGE_HERO`), `CEscortSkill`
(`SET_HERO`) [código, CHARACTERS.md]. Falta achar como as missões ligam essas táticas no `CNpc`
(script da missão) e o contêiner precisa do mesmo cuidado do `SITE_SPAWN_CRASH.md` (listas
globais de capacidade fixa).

## 7. Resultado (12/11, `work/runs/coop_ui_test.sh` com cópia do save, split screen)

Comando: `PS3_SKIP_LAUNCHER=1 PS3RECOMP_COOP_P2_CHAR=zeke bash work/runs/coop_ui_test.sh`
(o harness para no launcher sem `PS3_SKIP_LAUNCHER=1`).

**Funciona [testado]:**
- O pedido pela fila: `pack zeke_militia in after 210 ms`; os slots ficaram
  `first_thug, swamp_monster_melee, police, militia_heavy, Zeke_Militia` (saiu o
  `attack_chopper`, o sistêmico de score mais alto). Confirma 3.2.
- O registro: `SNpcData` 0x4567E6D0, modelo 0x4567EB80, 89 juntas cobrindo as 88 do Cole,
  `ROOT_SCALE` 0,80 (Cole 1,11).
- O spawn: `func_00158998` com a cópia deu um `CHero` com contêiner de 679 objetos, global do
  herói devolvido, lista de pares intacta. Clone posto ao lado do herói, skills montadas.

**Não funciona [testado]: o jogo congela** logo depois (último log: `hud2: meter ...`; o fps
para; SPU 0 fica esperando mailbox em `pc 0x161DC`). `eu-stack` do processo de teste, três
amostras: a thread principal está sempre em `func_00314BC8` (chamada pelo laço principal
`func_001DB544`), girando no laço de `0x315168..0x3151F4` (varredura com bytes de "visitado" e
índices de pai, cara de ordenação de dependências / hierarquia de nós) [medido]. Com
`PS3RECOMP_COOP_P2_BODY=full` (0xA0..0x247 do aliado) congela igual [testado]. Com
`PS3RECOMP_COOP_P2_CHAR` sem valor (Cole) o mesmo harness segue normal: `view2: start`, 83 fps
[testado]. Ou seja: o pacote e o spawn estão certos; **o modelo do NPC dentro de um `CHero`
quebra uma estrutura por-quadro**. Hipótese [palpite]: algo do herói (fora do registro: o
script do herói, os 679 objetos do contêiner com `CJointWarpAnim`/anexos por índice de nó, ou o
dicionário de animação) guarda índices de nó do rig do Cole (286 nomes) e, no rig do aliado
(263..285), vira um ciclo na hierarquia que `func_00314BC8` percorre.

Por isso o recurso fica **desligado por padrão** (P2 = Cole) e marcado experimental.

### 7.1 Causa do congelamento (13/11) [medido + código]

Com o jogo congelado (processo do teste, `/proc/<pid>/mem`):
- O laço de `func_00314BC8` (r3 = `0xA26C80`) percorre listas de nós de update em
  `0xA26C80 + 0xC610 + fase*0x14` (`+4` dados, `+8` contagem). O clone está lá como `clone+0xA0`
  (vtable `0x8DDB90`: slot 2 = `CSo::vf33`, o update; slot 3 = `CStep::vf32`, a dependência).
- `func_00315168` repete `vf2` até ele devolver 2. `CSo::vf33` (0x30B810) devolve o estado da
  instância de modelo: `func_00032C50(obj+0x190)`, que com `inst+0x66C != 0` espera o job em
  `0xA93900 + id*0x180` (`func_003707BC`). É exatamente o endereço em que o SPU 0 fica parado
  (`ch-wait ... resv ea=0x00A93900`, `pc 0x161DC`). Ou seja: **o job de pose/animação do SPU
  para o modelo do aliado nunca termina** e o laço de update espera para sempre.
- Prova: com `PS3RECOMP_COOP_P2_BODY=anim` (o registro também leva o dicionário de animação do
  aliado, `+0x24`) **não congela** (view2 sobe, 40..50 fps com outra instância rodando).
  Conclusão: são os clipes do Cole aplicados ao rig de NPC (89 juntas) que derrubam o job.
- Efeito colateral do `anim`: as skills do herói pedem clipes do Cole, que não existem no
  dicionário do NPC; o Zeke aparece **em T-pose e não anda** (P2 moveu 46 cm num teste de 6 s).
  Screenshot: `work/runs/coopui_zanim_031018/step11.png` (Zeke de jaqueta amarela em T-pose).

Estado: `p2_char` não congela mais (padrão `anim`), mas o P2 aliado ainda não é jogável.

## 8. Próximos passos

1. Animação do aliado: descobrir por que o job do SPU (`jobmod_2025343b09d0`, espera mailbox em
   `0x161DC`) trava com clipes do Cole num rig de 89 juntas (ligação de trilha por índice?
   contagem de juntas no descritor do job?). Se for a contagem, um dicionário que remapeie as
   trilhas do Cole para o rig do NPC resolveria; se não, sobra o caminho 3.
2. Testar kuo/nix com `anim` (rigs de 275 e 285 nomes).
3. Alternativa sem esse risco: caminho (b) só como visual — spawnar o proxy do aliado, desligar
   as táticas dele e copiar a pose do clone (escondido) com `CDoppelganger`/
   `TRIGGER_ANIMATION_FROM` (PUPPET_APPEARANCE.md).
4. Aliados como IA (seção 6).

## 9. Skins do Cole por jogador (13/11)

### 9.1 Como o jogo aplica uma skin [código + medido]

- A tabela é do `CHeroSite`: `siteData+0x98` (16 B por entrada: string do nome, id do arquivo
  de proxy, id de texto, condição de desbloqueio), contagem em `+0x9C`, atual em `site+0xA8`.
  Medido: `[0 cole_default 0x7A87] [1 cole_gold_amp 0x6940D] [2 cole_jbintro 0x109E6]
  [3 cole_kessler 0x10A10]`; desbloqueio -1, 6, 5, 4.
- `func_00158998` (o spawn do herói) pega o id do arquivo de `[site+0xA8]`; o arquivo vem do
  pacote tipo 0xE `<nome>.xpp`, pedido por `func_00158E78` (`func_000AA8EC(0x9C0100, nome,
  14, ...)`).
- `SET_CURRENT_SKIN_AND_RELOAD` (0x4DA160 -> `func_00158A3C(site, idArquivo)`) grava o nome no
  `CGameState` (0x9F7620, `func_00125260`), marca o save sujo e recarrega o mundo
  (`func_0035E974(0xA26C80)`). `AVAILABLE_SKINS` só lista a skin cujo desbloqueio passa em
  `func_00422AA0(0xABB170, id)`.

### 9.2 Segunda skin em jogo: não carrega [testado]

- Pedido do pacote `cole_kessler.xpp` (tipo 14) com o mundo rodando: fica em `+8 = 1`
  (enfileirado) por 30 s. Com o flush síncrono do registro (`func_000AAD1C`, que o próprio
  caminho da skin usa) **o jogo trava** (o flush espera para sempre). O jogo só mantém um
  pacote de skin de herói (`HeroSlotPages`).
- Pelo slot de personagem (pegando emprestado o nome de `crashed_chopper` na tabela de símbolos
  `0x8D19A4`) o slot fica em estado 1 por 30 s também.
- Por isso **P2 veste a skin do P1**; `p2_skin` diferente da carregada só gera um aviso no log.

### 9.3 Skin do P1 [testado]

`p1_skin` chama a troca do próprio jogo (`func_00158A3C`) uma vez, antes de criar o clone, e o
P2 nasce com a mesma skin (o spawn do clone lê `[site+0xA8]`). Antes, confere o desbloqueio
como o menu faz. No save de teste a Kessler está bloqueada (`unlock 4`) e o log diz
`P1 skin cole_kessler is locked in this save`; sem o teste, o jogo recarregava e voltava para a
`cole_default`. Não contornei o desbloqueio: são skins de DLC/pré-venda.

### 9.4 Configuração

`[mods] coop_characters = 1` liga tudo; `[coop] p1_skin`, `p2_skin`, `p2_char`; ou as variáveis
`PS3RECOMP_COOP_P1_SKIN`, `PS3RECOMP_COOP_P2_SKIN`, `PS3RECOMP_COOP_P2_CHAR`,
`PS3RECOMP_COOP_P2_BODY=anim|model|full`. Só existe com `-DINFAMOUS_COOP=ON`. Troca durante a
sessão não foi feita.
