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
   `work/port/coop_ally.c`, atrás de `PS3RECOMP_COOP_P2_CHAR` (padrão: cole). **Substituído em 13/11
   pela seção 10**: o clone fica Cole (escondido) e o corpo do aliado é um `CDoppelganger` que copia a
   pose dele.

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

Estado em 13/11 de manhã: `p2_char` não congelava mais (`anim`), mas o aliado ficava em T-pose. Ver a
seção 10 para o caminho que substituiu este.

## 8. Próximos passos (antigos; ver 10.6 para os atuais)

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
`PS3RECOMP_COOP_P2_BODY=dop|anim|model|full` (padrão `dop`, seção 10). Só existe com
`-DINFAMOUS_COOP=ON`. Troca durante a sessão não foi feita.

## 10. Corpo do aliado como `CDoppelganger` (caminho 3, 13/11)

Os caminhos 1 e 2 do pedido, olhando o lift:

- **1 (o grafo de animação do aliado no clone)**: é o modo `anim` da seção 7.1. O dicionário do NPC
  não tem os clipes que as skills do herói pedem; o clone fica em T-pose. Ligar o NPC inteiro (tática,
  `CNpcSkill`) tiraria pad/poderes do P2. Descartado.
- **2 (remapear o esqueleto para os clipes do Cole)**: os clipes são amostrados no job do SPU, por índice
  do rig, e o formato não está decodificado; com rig de NPC o job nunca termina (7.1). Descartado.
- **3 (corpo visual copiando a pose de um Cole escondido)**: o jogo já tem a máquina, o `CDoppelganger`
  (classe 75, do `CIceShell` e do `CPlagueManager`). Escolhido. É o padrão (`PS3RECOMP_COOP_P2_BODY=dop`).

### 10.1 Como fica montado [código + testado]

1. O clone nasce **Cole** (sem trocar o registro: nada de 7.x), com pad, poderes, câmera e física.
2. O pacote do aliado entra pela fila como antes (3.x) e o registro dele é conferido.
3. 1,5 s depois do clone, `coop_ally_tick` (chamado do `puppet_tick`, antes do teardown):
   - copia os primeiros 0x250 B do `SNpcData` do aliado para `0x5A00B000` e troca a palavra 0 para
     **`0x27B` (`SDoppelgangerData`)**. Tabela de tipos `0x91C514`: 0x27B tem 0x250 B, o mesmo do
     `SSoData` (0x236/0x237), ou seja, nenhum campo próprio. O modelo (`+0x110`) e o dicionário
     (`+0x24`) continuam os do aliado. Posicionamento lido por `func_001B2494` nesses tipos: `+0x40`
     escala (1 1 1), `+0x50` quatérnio (0 0 0 1), `+0x60` posição (0).
   - `func_001B2494(registro, [clone+0x18], clone)`: um `CDoppelganger` filho do clone (anda com ele;
     `+0x90` do corpo fica 0, é local).
   - mapas de junta: vetor em `+0x2B0` (dados) / `+0x2B4` (contagem), entradas de 0x70 B **inline em
     `+0x2C0` só até 32** (os paradigmas começam em `+0x10C0`; `func_000156B0` não confere limite). O
     ponteiro de dados vai para `0x5A00C000` (128 x 0x70) e volta para `+0x2C0` antes do `UNSPAWN`.
   - `ADD_JOINT_MAP` (thunk `0x4E2B48`: `args[0]` junta destino, `[1]` origem, máscara 3 = vetores
     padrão 0 / 0 / 1 1 1 1) uma vez por junta do aliado; `WRAP` (thunk `0x4E42B8`: `[0]` o clone,
     `[1]` -1 = sem paradigma).
   - **conserto obrigatório**: `ADD_JOINT_MAP` e `WRAP` gravam em `mapa+0x60`/`+0x64` o retorno de
     `func_0030CB80`, um *jntid* (índice + 1000), mas o `vf33` (0x14840 / 0x151E4) usa os dois como
     índice cru (origem: `buffer + i*48`; destino: `[+0xF8] + 64 + i*64`). Sem subtrair 1000 ele lê e
     escreve 48..64 KB fora dos buffers (no teste: nenhum efeito visível, T-pose). `coop_ally.c`
     subtrai depois do `WRAP`.
   - esconde o corpo do clone: `REMOVE_GEOM` (`func_0030BA6C(obj, grupo)`) para cada grupo das
     entradas de glob (`[obj+0x128]+0x54`, 16 B, contagem `[[obj+0x128]+0x30]+4`; o bit 3 do byte 0
     esconde). Cole: 17 entradas, 15 grupos.
4. A cada quadro o próprio jogo faz o resto: `CDoppelganger::vf33` roda o `CSo::vf33` (o job de pose
   dele, sem animação = pose de bind) e, com o job pronto, escreve em `+0xF8` (entrada do próximo job:
   `[0]` = matriz de mundo, depois 64 B por junta) a matriz de mundo da junta de origem do clone. A
   dependência (`vf32` devolve `wrapped+0xA0`) ordena o clone antes do corpo.

Teardown: clone sumindo → `UNSPAWN` do corpo antes do `coop_teardown`; herói novo (mundo novo) → o
ponteiro é esquecido sem tocar (o mundo já levou o objeto).

### 10.2 Buffers de pose [medido]

| Onde | Formato | Conteúdo |
|---|---|---|
| `obj+0x238 + slot*0x60` (`slot = obj+0x11E`) | 48 B por junta, 3x4 linhas, translação na coluna 3 | saída do job: matriz de *skin* (mundo x bind inverso). Junta em pose de bind = matriz do objeto |
| `[obj+0xF8]` | 64 B, `[0]` = mundo do objeto, junta `j` em `64 + 64*j`, vetores-linha (translação na 4ª linha) | entrada do job: mundo de cada junta |
| `[[modelo+0x14]+0x24]` | 48 B por junta, 3x4 `[R\|t]` | bind inverso (mundo → junta). Posição da junta = `-R⁻¹ t`. Dedos do Cole têm escala (norma da linha até 1,71) |
| `[[modelo+0x14]+0x20]` | 48 B por junta | outra tabela por junta (local?) não decodificada |
| bloco `[modelo+0x14]` | `+0` hwords total de nomes / primeiro índice de junta (Zeke 263 / 174 → 89) | |

Com o mapa "por nome", o `+0xF8` do corpo ficou igual ao do herói 1 junta a junta (alturas 128,4 /
131,3 / 120,0... nos dois): a cópia funciona.

### 10.3 Os nomes não dizem a mesma coisa nos dois rigs [medido]

Os dois rigs têm os mesmos símbolos de junta na mesma ordem (2.4), mas posições de bind sem relação:
`0x7CFB` é raiz no Cole e quadril (z 111) no Zeke; os índices 14..33 são pernas no Cole e mão
esquerda no Zeke. Estrutura medida (posições de bind, cm do modelo):

| | Cole (88) | Zeke (89) |
|---|---|---|
| raiz / quadril | 0, 2, 3, 10 raiz; 1, 4, 5 (108..118); 11, 12, 36 pélvis 97 | 0, 7 raiz; 1, 2, 8, 10 (111..118) |
| pernas | 14..23 esquerda, 24..33 direita (coxa 86, joelho 46, tornozelo 8, dedos) | só 3..6 (pés, z 2) e 9 |
| coluna / pescoço | 34, 37, 38, 39/70 (até 135,5) | 11 (123), 12 (145), 13 (172) |
| braços | 40..69 esquerdo, 71..87 direito, em A (mãos z 70..90, y ±35) | 14..40 esquerdo, 41..68 direito (mãos y ±63..78, z 100..118) |
| cabeça / rosto | nenhuma junta (topo 135,5) | 69..88 (z 176..206) |

Por isso o mapa por nome amassa o corpo (um tubo com a cabeça esticada,
`runs/allyanim_zeke_125653_280266`). `PS3RECOMP_COOP_P2_JMAP=name` ainda liga esse mapa.

### 10.4 Mapa por posição de bind (o padrão) [testado]

`map_by_bind`: cada junta do aliado pega a junta do Cole de bind mais perto, com os dois rigs nivelados
pela junta 1 (escala 0,978); juntas acima do topo do Cole (cabeça e rosto, 24 no Zeke) vão para a junta
central mais alta do Cole (39). Resultado (`runs/allyanim_zeke_130739_366164`,
`zeke_walk_3frames.png`): o Zeke aparece inteiro, de jaqueta amarela, braços para baixo, pernas e
tronco seguindo o clone enquanto anda; sem T-pose, sem travar, 89 mapas, ~120 quadros/5 s por vista com
outras 2 instâncias rodando.

Defeitos que sobram:
- ~~**cabeça esticada**~~ (resolvido em 10.8). Histórico: as juntas da cabeça copiam o *frame* da junta do pescoço do Cole, não
  o deslocamento. Tentei pôr no mapa a matriz `O = B_cole * B_aliado⁻¹` (`PS3RECOMP_COOP_P2_RIGID=1` e
  `t`, as duas ordens de linha): as duas viram polígonos pretos enormes. A composição do `vf33` com a
  matriz do mapa (`+0x10..+0x4F`, identidade por padrão, translação em `+0x40`) não está decodificada.
- braços e pernas são aproximados: rig em T (Zeke) contra rig em A (Cole), e não achei joelhos no Zeke [palpite: a tabela pode não ser a única];
  nos quadros os passos aparecem pouco.
- ~~o Amp do Cole continua visível nas costas~~: resolvido em 10.7.
- o corpo usa as proporções do Cole (o `ROOT_SCALE` 1,11 vem do clone pai).
- ~~só Zeke testado~~: Kuo e Nix em 10.10.

### 10.5 Variáveis novas (testes)

`PS3RECOMP_COOP_P2_BODY=dop` (padrão), `PS3RECOMP_COOP_P2_JMAP=name`, `PS3RECOMP_COOP_P2_RIGID=1|t`,
`PS3RECOMP_COOP_P2_XJOINT=<n>` (junta do Cole para a extra do NPC no mapa por nome),
`PS3RECOMP_COOP_P2_NOWRAP=1` (corpo sem `WRAP`: loga o `+0xF8` em pose de bind e a tabela de bind dos
dois rigs, foi daí que saiu 10.3).

### 10.6 Próximos passos

1. Ler a matemática do `vf33` (0x14BB8..0x153D0, `func_00032D40`, `func_005FD4FC`) para saber como a
   matriz do mapa entra; com isso, o deslocamento de bind (`O`) conserta a cabeça e também resolve
   T contra A nos braços.
2. Achar a tabela de pais do rig (bloco `[modelo+0x14]`, hwords em `+0x04..+0x14`) e mapear por cadeia
   (coluna, braço, mão) em vez de só posição.
3. ~~Esconder o Amp~~ (10.7).
4. Testar Kuo e Nix.

### 10.7 O Amp e o resto do kit do Cole [medido + testado]

No contêiner do clone (`[[clone+0x18]+0x1C]`, `+0x24` lista, `+0x28` contagem, 679 objetos), os que
desenham (glob em `[+0x128]+0x54`) além do próprio `CHero` (17 globs) e do HUD (`CUno`,
`CDamageMeter`, `CMeleeComboMeter`, `CControlPrompt`, `CTextListWidget`):

| Classe | Pai | Globs / 1ª chave | O quê |
|---|---|---|---|
| `CSo` | clone | 3 / `0x8508` (2 objetos, pacote da skin) | kit do Cole |
| `CSo` | clone | 3, 1, 1 / `0x96C4`, `0x96C7`, `0x96C8` | kit do Cole |
| `CSo` | um `CSo` sem globs, filho do clone | 4 / `0x8C45` | **o Amp** |
| `CSwoosh` (`0x8E7870`) | os `CSo` acima | 1..2 | rastros de golpe |

`hide_kit` passa `REMOVE_GEOM` em todo `CSo` puro (vtable `0x8E5730`) do contêiner que tenha o clone
na cadeia de pais (`+0x1C`, até 8 níveis): 6 objetos. Esconder só os filhos diretos deixava o Amp
(`runs/allyanim_zeke_131725_446698`). Depois: Zeke sem o Amp nas costas,
`runs/allyanim_zeke_131945_467233/zeke_no_amp.png`. Os `CSwoosh` ficam (só aparecem com golpe).

### 10.8 A cabeça: cópia da matriz de skin depois do update [código + medido + testado]

**Como o `vf33` aplica a matriz do mapa** (sonda `PS3RECOMP_COOP_P2_MAPTEST`: `+0x40 = (10,20,30)` num
mapa): o alvo ficou na origem + (10,20,30) exatos, sem rotação. Ou seja, `alvo = origem * M` em
vetores-linha, **M em espaço de mundo, aplicada depois** (`+0x10/+0x20/+0x30` eixos, `+0x40`
translação). Um deslocamento rígido `O` no espaço da junta (`O = B_cole * B_aliado⁻¹`) precisa de
`M = S⁻¹ * O * S`, que depende da pose `S` do quadro.

O que foi tentado e medido:

| Tentativa | Resultado |
|---|---|
| `M` constante (`RIGID` antigo, as duas ordens) | polígonos pretos enormes |
| `M` reescrita por quadro no `puppet_tick` | parado: exato (erro 0,1 cm); correndo: 20..70 cm de atraso |
| idem, com extrapolação de 1 e 2 quadros | 13 cm / pior; o `puppet_tick` roda ~25 vezes por quadro (contador de quadro `0x9BFC74`), agora só 1 |
| sobrescrever o bind inverso do aliado (`PS3RECOMP_COOP_P2_RIGLAG=-2`) | estica igual: o `vf33` usa o bind do próprio rig no cálculo |
| cópia da **matriz de skin final** depois do update (padrão) | sem atraso; cabeça no lugar |

**O padrão**: `coop_ally_frame()`, chamado no começo do hook do render driver do `coop.c`
(`0x2D07CC`, depois do update do mundo e antes de desenhar), copia para o buffer de pose do corpo
(slot atual `+0x238 + slot*0x60`, 48 B por junta, o que o renderer lê) a matriz de skin da junta do Cole
que cada junta "do tronco" monta: skin do aliado = skin do Cole, logo os vértices andam com o delta do
Cole desde o bind dele. Isso vale para as juntas com `|y| < 30` no bind do aliado (quadril, coluna,
pescoço, cabeça, rosto, pés: 37 no Zeke). Os braços continuam com a cópia de matriz do `vf33`
(o aliado tem o braço em T no bind e o Cole em A; com skin copiado o braço fica aberto:
`PS3RECOMP_COOP_P2_SKIN=all`, `runs/allyanim_zeke_133913_625073`).

Misturar as duas convenções em juntas vizinhas é o que esticava: com só a cabeça (24 juntas) copiando
skin e o pescoço copiando matriz, o pescoço ainda puxava a malha (`PS3RECOMP_COOP_P2_SKIN=head`,
`runs/allyanim_zeke_133758_617264`).

Resultado: `runs/allyanim_zeke_134024_635073/zeke_head_zoom.png` (Zeke de costas andando, cabeça e
cabelo no lugar, braços para baixo) e `zeke_head_sheet.png`.

Limite: só existe quando o hook do render driver está ligado (tela dividida ou stream para o amigo, ou
seja, quando o P2 tem câmera). Sem ele as juntas do tronco ficam com a cópia de matriz (cabeça esticada).

Variáveis: `PS3RECOMP_COOP_P2_SKIN=all|head`, `PS3RECOMP_COOP_P2_RIGLAG` (`-2` bind, `0..3` mapa
por quadro), `PS3RECOMP_COOP_P2_RIGLOG=1` (sonda de atraso), `PS3RECOMP_COOP_P2_HEAD=free` (juntas da
cabeça sem mapa), `PS3RECOMP_COOP_P2_MAPTEST=1`.

### 10.9 Mapa por cadeia, a partir da tabela de pais [medido + testado]

**Tabela de pais**: o bloco `[modelo+0x14]` é um esqueleto Edge (`"ES03"` em `+0x30`: tamanho, nº de
nós 174/198, pose base em `+0x40`). Os `int16` de pai de todos os nós ficam em
`(bloco + 0x12) + hword[bloco + 0x12]` (deslocamento relativo ao campo; Zeke `bloco+0x2EC8`, Cole
`bloco+0x36C4`). As juntas de skin são os nós `0..n-1` (n = 89 / 88): lendo assim, o osso médio dá
15,6 cm; lendo como `primeiro..total` dá 106 cm. Subindo cada junta até a junta de skin mais próxima saem
as duas árvores (`k_npc_tree` / `k_cole_tree` em `coop_ally.c`, conferidas em runtime):

| Papel | NPC (Zeke) | Cole |
|---|---|---|
| raiz, quadril | 0; 1, 2 | 0; 4, 5 |
| ajudantes do pé (z 1..2) | 3/4, 5/6 | 6/7, 8/9 |
| raiz 2, coluna | 7; 8, 9, 10, 11, 12 (peito 145) | 10; 11, 12, 36, 37, 38 (123) |
| raiz da clavícula (alta) | 13 / 41 (z 172) | 39 / 70 |
| clavícula, ombro, ajudante | 14, 15, 16 / 42, 43, 44 | 40, 41, 42 / 71, 72, 73 |
| mão, 5 dedos (4 juntas cada), extra | 17, 18..39, 40 / 45, 46..67, 68 | 46, 47..68, 69 / 77, 78..87, 76 |
| pernas | nenhuma junta de skin | 14..23 / 24..33 |
| pescoço e cabeça | 69..88 | nenhuma junta |

**Mapa** (`k_npc_to_cole`): cada papel na sua contraparte; dedos andam com a mão (copiados um a um
viravam garras longas: os binds dos dedos do Cole têm escala 1,25); raízes de clavícula do NPC e a
cabeça andam com o peito do Cole (38).

**Como aplica**: todas as 89 juntas pegam, em `coop_ally_frame`, a matriz de skin da contraparte. Copiar
o *frame* de mundo (o jeito do `vf33`) dobrava os ombros e esticava o pescoço
(`runs/allyanim_zeke_134639_686024`): os eixos das juntas dos dois rigs não batem. Duas correções:

- **rígido**: os binds do Cole têm escala (38: 0,5 num eixo; ombro/clavícula 1,22..1,54; mão 1,25), então
  a matriz de skin dele não é rígida. Cada cópia vira rotação ortonormal (Gram-Schmidt nas colunas) na
  escala uniforme do objeto (a da raiz, 1,11), em volta da posição de bind da junta do Cole;
- **T contra A**: no bind o braço do NPC (ombro 15 -> mão 17) aponta (0,43, ±0,63, -0,65); o do Cole
  (41 -> 46) (0,21, ±0,39, -0,90). `P` (por lado, rotação de Rodrigues em volta do ombro do NPC, 23°)
  leva o braço do aliado para o A do Cole; as juntas do braço recebem `skin_cole * P`.
  `PS3RECOMP_COOP_P2_ARMFIX=0` desliga.

Resultado: `runs/allyanim_zeke_135301_736657/zeke_chain_p1view.png` (vista do P1: o Zeke andando, cabeça,
cabelo, braços balançando, mãos normais) e `zeke_chain_p2view.png` (câmera do P2, colada atrás: a cabeça
parece alta pela perspectiva). Se as árvores não baterem (outro rig), cai no mapa por posição (10.4);
`PS3RECOMP_COOP_P2_JMAP=bind` força esse.

Sobra: as pernas do NPC não têm junta de skin além de quadril e pés, então não dobram joelho; os dedos não
mexem; a cabeça não vira (anda com o peito).

### 10.10 Kuo e Nix [testado]

Mesmo harness (`/tmp` local, tela dividida, P2 anda, pula e vira; uma instância, ~80 quadros/5 s por vista
com outras 2 rodando). Nos dois as árvores batem com a do NPC (mapa por cadeia), nenhum travamento,
nenhum crash:

| Aliado | Pacote | Juntas | `ROOT_SCALE` | Braço T->A | Screenshot |
|---|---|---|---|---|---|
| Zeke | `zeke_militia` | 89 | 0,80 | 23° | `runs/allyanim_zeke_135301_736657/zeke_chain_p1view.png` |
| Kuo | `kuo_conduit` | 89 | 0,96 | 55° | `runs/allyanim_kuo_135531_753252/kuo_walk.png` |
| Nix | `nix` | 89 | 1,00 | 25° | `runs/allyanim_nix_135655_767130/nix_walk.png` |

A Kuo tem o braço quase horizontal no bind (-0,17 em z); com 55° de correção em volta do ombro ele ainda
sai um pouco aberto e com o punho dobrado (a clavícula, 14/42, não gira junto). Ninguém dobra o joelho
(10.9).

## 11. Segunda fase (13/11 à tarde)

### 11.1 Pernas: os nós do esqueleto além das 89 juntas com nome [medido + testado]

As pernas existem: estão no próprio esqueleto ES03, nos nós que não têm nome de junta.

- O ES03 do NPC tem **174 nós** (`numJoints` em `bloco+0x40`); o do Cole, 198. Os 263 / 286 nomes do
  modelo são os nós `0..173` + 89 nós intermediários (`174..262`, offsets fixos pendurados em nós do
  esqueleto: `pai[174] = 1`, `pai[176] = 3`...). Os "89 juntas" de 2.4 e 10.x eram esses intermediários
  pelo nome, mas o índice que o `func_0030CB80` devolve (`nome - 174`) é usado nos buffers como índice de
  **nó** 0..88: por isso o mapa funcionava no tronco e nos braços.
- O buffer de pose (saída do job) e a tabela de bind inverso (`[bloco+0x24]`) têm **uma entrada por nó**
  (174 x 48 B no NPC). As pernas do NPC são os nós **150..160**: 150 centro do quadril (z 96), 151 coxa,
  152 joelho (51,8), 153 tornozelo (10,5), 154 pé, 155 ponta (esquerda); 156..160 a direita. Nada as
  escrevia, então ficavam na pose do próprio job (retas).
- O Cole também tem a cabeça além dos 88: nós **101/102** pescoço (140), **103/104** cabeça (151) e
  105..181 rosto.

Mapa novo (`k_npc_to_cole[174]`): pernas 150..160 -> Cole 13..18 / 24..28 (quadril, coxa, joelho,
tornozelo, pé, ponta); pescoço/cabeça do NPC 69..72 -> Cole 101..104; rosto (89..149, 170) -> cabeça do
Cole (104); soquetes da mão 163..166 -> mãos (com a correção T->A). A conferência da árvore (10.9) segue
nos nós 0..88; a contagem de nós (174 / 198) também é conferida.

Resultado: `runs/allyanim_zeke_151455_129391/zeke_legs.png` (vista do P1: o Zeke andando com o joelho
dobrado e a passada aberta, cabeça no lugar).

### 11.2 Clipes do próprio NPC (`PS3RECOMP_COOP_P2_ANIM=native`) [código + medido + testado]

**Dicionário de animação**: `[registro+0x24]` aponta para uma estrutura cujo 1º campo é o dicionário;
nele `+0x24` = vetor ordenado de pares `{chave, célula}` (8 B) e `+0x28` a contagem; `func_0029F650`
faz a busca binária (`func_00654128`) e devolve o registro da célula. Zeke: 303 entradas (Cole 831).
Tipos (tabela `0x91C514`): 233 `CAnimation` (0x324), 38 `CAnimBlendStrafe` (0x328), 1 `CAnimIdle`
(0x327, chave `0x898A`), 4 `CAnimBlendParkour`, 4 `CAnimBlendFlinch`, `CAnimBlendAim`,
`CAnimBlendNpcGun` x2... **Não há `CAnimBlendRun`** no NPC: a locomoção dele são os `CAnimBlendStrafe`
(5 clipes direcionais cada). O float em `registro+0x78` dos strafe parece a velocidade do conjunto
(cm/s): 60, 68, 94, 114, 137, 149, 164, 350, 404, 432, 474, 529, 600, 617, 667, 675...

**Nomes**: as chaves são símbolos sem string no EBOOT (a tabela `{nome, id}` de 0x8D2868 não tem
juntas nem animações): **nome dos clipes não achado**. Escolhi pelos tipos e pela velocidade: idle
`0x898A` (o único `CAnimIdle`), andar `0x8100` (149 cm/s), correr `0x80CE` (667 cm/s); dá para trocar
com `PS3RECOMP_COOP_P2_NATKEYS=idle,walk,run` (hex).

**Como liga**: `func_0030BF40(corpo, 0x324, chave, dicionário)` (o que `CAnimSkill::vf5` faz) cria as
três `CAnimation` no corpo. A cada quadro do jogo (`0x9BFC74`): velocidade do clone no chão (delta de
`+0x90`, suavizada 0,7/0,3), `ALPHA` (`set_ALPHA` 0x6AC0A4) de cada uma pela velocidade (idle -> andar
entre 0 e 149, andar -> correr entre 149 e 667) e `MASTER_SPEED` (0x1FE34) = v / velocidade do conjunto
(0,5..2). Sem chão (`clone+0x390 == 0`: pulo, queda, escalada, barra, grind, planar) os alphas vão a 0, os
mapas do doppelganger voltam e a cópia de pose (10.x/11.1) assume.

**Como o NPC alimenta o próprio grafo** (tática -> `CNpcSkill` -> qual strafe e o parâmetro de
direção): **não rastreado ainda**. O strafe aqui recebe só o alpha e a velocidade; a direção é a do
corpo (filho do clone, sempre de frente), então andar de lado/de costas toca o clipe para a frente.

**Medido** (`runs/allyanim_zeke_152242_193034`, log `native:` 1x/s): parado `idle 1,00`; correndo
800..940 cm/s `run 1,00`; desacelerando 334 cm/s `walk 0,64 run 0,36`; 20..32 cm/s `idle 0,8 walk 0,2`.
A mistura entre os três é contínua (por quadro). **A troca native <-> cópia é seca** (um quadro):
`native off: pose copy (no ground)` no pulo e `native on (grounded)` na volta. Screenshot:
`runs/allyanim_zeke_152242_193034/zeke_native.png` (parado com a pose de espera do NPC; andando
com os braços do NPC, não os do Cole).

Padrão continua `copy`.

### 11.3 Outros modelos como corpo do P2 [testado]

Fonte da lista: a tabela `{nome, id}` de personagens do EBOOT em `0x8D2868` (69 entradas; as de
personagem são as 33 primeiras, o resto são pacotes de UGC/missão/vídeo). Atenção: o nome em cada
entrada é o do **id anterior** (a tabela fica deslocada de uma posição); os símbolos certos são os de
2.2 (`zeke` 0x788, `police` 0x790...), conferidos pelo `func_0007F154` (catálogo) e pelo registro de
proxy do pacote. Todos os pacotes testados entram pela fila em 0,2..0,6 s, o registro é `SNpcData` e o
rig tem 89 juntas com nome; nenhum travou, nenhum crashou (1 execução curta cada, ~70 quadros/5 s com
outras instâncias rodando).

| `p2_char` | Pacote | `ROOT_SCALE` | Nós ES03 | Mapa | Desenha? | Screenshot (`runs/.../body.png`) |
|---|---|---|---|---|---|---|
| zeke, kuo, nix | (10.10) | | 174 | cadeia | sim | ver 10.10 / 11.1 |
| john | `john` | 1,00 | 174 | cadeia | **sim** (terno escuro, anda) | `allyanim_john_152607_220810` |
| bertrand | `bertrand` | 1,10 | | cadeia | **sim** | `allyanim_bertrand_152919_248220` |
| sara | `sara` | | | cadeia | **sim** (blusa roxa) | `allyanim_sara_153134_267602` |
| ice_soldier | `ice_soldier` | 1,13 | 174 | cadeia | **sim** (armadura) | `allyanim_ice_soldier_152743_236027` |
| swamp_monster | `swamp_monster_melee` | 1,45 | | cadeia | **sim** (corpo de monstro, braços longos) | `allyanim_swamp_monster_152830_241538` |
| militia_heavy | `militia_heavy` | | | cadeia | **sim** | `allyanim_militia_heavy_153222_273189` |
| militia | `first_thug` | 1,17 | | cadeia | **não** (corpo invisível) | `allyanim_militia_152654_229681` |
| police | `police` | 0,95 | **179** | cadeia (papéis por posição) | **não** (53 globs, 11 visíveis, nada na tela) | `allyanim_police_153348_286550` |

Os demais nomes da tabela de `coop_ally.c` (`laroche`, `wolfe`, `shotgun_militia`, `ice_heavy`,
`ice_elite`, `ice_golem`, `swamp_bomber`, `plant_elite`, `plant_giant`, `beast`) **não foram testados**;
gigantes e golems devem ter rig diferente (o mapa por cadeia cai no por posição).

Mudanças para isso: o mapa por cadeia aceita esqueletos com mais de 174 nós (os nós além de 89 ganham
papel pela posição de bind: perna por altura, cabeça/rosto acima dos ombros, soquetes de mão);
`check_record` só avisa (não desiste) quando o rig não tem os nomes de junta do Cole; `show_body` loga os
globs do corpo e, se todos vierem escondidos, faz `ADD_GEOM` em cada grupo. **Por que police e
first_thug não aparecem: não achado ainda** (palpite: o NPC escolhe roupa/cabeça por script na
inicialização, que o corpo não roda; 42 dos 53 globs do police vêm escondidos).

`settings.cpp`: `coop_p2_char` passou de 16 para 24 bytes (`swamp_monster`, `shotgun_militia`); a
validação continua minúsculas + `_`.

## 12. Terceira fase (13/11, fim da tarde)

### 12.1 Direção do strafe no `native` [medido]

Sonda (`PS3RECOMP_COOP_P2_NATPROBE=1`): a cada 500 ms, as palavras do `CAnimBlendStrafe` de andar e de
correr que mudaram, e 0x80 B do estado em `[anim+0x8C]`. Andando, virando e mirando de lado, **só mudam
`+0x80` (`ALPHA`) e `+0x90` (`MASTER_SPEED`)**, os dois que nós escrevemos; no estado só o tempo
(`+0x28`). Os vfuncs próprios do `CAnimBlendStrafe` (0x69EE40, 0x69EDF0, 0x4CD17C) são só destrutor e
classinfo: a mistura dos 5 clipes é do código genérico de `CAnimation` guiado pelo registro.
**De onde vem a direção: não achado ainda.** Palpite: do movimento físico do dono (`CXoSolve +0xF4`,
que o `VELOCITY_LOCAL` lê); o corpo é um `CSo` sem físico, então fica no clipe da frente.

O que foi feito: o Cole sempre vira para onde corre, então fora da mira não há andar de lado. Quando o
clone se move a mais de 45° da direção para onde olha (mirando com L1 e andando de lado), o corpo volta
para a cópia de pose (`side` suavizado, histerese 0,6 / 0,3). Medido no log: mirando e andando de lado
`native off: pose copy (side 0,51..0,63)`.

### 12.2 Golpe e crossfade [medido + testado]

- **Golpe**: o dicionário do Zeke **não tem `CAnimMelee`** (nenhum registro 0x339; tipos em 11.2). Os
  golpes do NPC, se existem, estão entre os 233 `CAnimation` sem nome: **não achados ainda**. Então o golpe
  do P2 usa a cópia de pose: o botão de golpe na palavra de botões do jogo (pad 1 `+0x1C`) segura a cópia
  por 900 ms. Bits medidos: CROSS `0x20`, SQUARE `0x40` (golpe), TRIANGLE `0x10`, CIRCLE `0x80`, R1
  `0x400`. `PS3RECOMP_COOP_P2_MELEE_MASK` troca.
- **Crossfade** (`PS3RECOMP_COOP_P2_XFADE_MS`, padrão 120): o peso da cópia `g_xw` anda até 0 ou 1 nesse
  tempo; enquanto está no meio, os clipes do NPC ficam com os últimos pesos de chão e `coop_ally_frame`
  mistura, matriz a matriz, a cópia com a pose que o job dos clipes deixou. Os mapas do doppelganger só
  voltam com a cópia em 100%. Quadros do pulo andando sem salto visível:
  `runs/allyanim_zeke_154550_388457/zeke_jump_fade.png`.

### 12.3 Police e first_thug: roupa escolhida por grupos de glob [medido + testado]

Dump dos globs do corpo (`show_body`: chave do grupo / byte de flags / palavras `+8`/`+0xC` de cada
entrada de `[obj+0x128]+0x54`):

- Zeke: 11 entradas, flags `0xC0/0xC4`, nenhuma escondida.
- police: 53 entradas; quase todas `0x88` (bit 3 = escondido) em **sequências de chaves consecutivas**
  (`7D7D..7D80`, 3 entradas cada; `8B6E..8B75`, todas com a mesma malha; `450E4`; `450E6..450E9`),
  visíveis só `7B5C/7B5D` e `450F5..450FC`.
- first_thug: 54 entradas, 2 visíveis; sequências `8F54/8F55`, `8F57/8F58`, `8F5A..8F5E`.

Leitura: cada sequência é um "slot" de roupa/cabeça e o NPC escolhe uma variante de cada. **Quem escolhe
no jogo: não achado ainda** (nenhum `ori 0x40`/`stb` nas funções de glob; `ADD_GEOM` tem 5 chamadores,
entre eles a troca de clipe `func_000263BC`, então clipes também ligam geometria). Emulação: `ADD_GEOM`
(0x30BAA4) na **primeira chave de cada sequência escondida** (ordenadas; a sequência quebra em salto > 1
ou em chave que já tem entrada visível). Police: `7D7D 8B6E 450E4 450E6`, 11 -> 20 entradas visíveis;
first_thug: `8F54 8F57 8F5A`, 2 -> 32. Os dois aparecem e andam:
`runs/allyanim_police_155823_494112/body.png`, `runs/allyanim_militia_155910_501264/body.png`
(o first_thug sai agachado/curvado: a variante escolhida pode não ser a "de pé"). O ice_elite também
tinha sequências escondidas (`785 1312B 13133 38C40`) e agora desenha.

### 12.4 Lista que faltava [testado, `PS3RECOMP_COOP_P2_ANIM=native`]

| `p2_char` | Carrega | Desenha? | Nota | Screenshot (`runs/.../body.png` ou `native.png`) |
|---|---|---|---|---|
| laroche | sim | **sim** | colete, anda | `allyanim_laroche_160127_521037/body.png` |
| wolfe | sim | **sim** | cabelo branco, anda | `allyanim_wolfe_160216_526938/body.png` |
| shotgun_militia | sim | **sim** | | `allyanim_shotgun_militia_160304_534187/body.png` |
| ice_heavy | sim | **sim** | armadura com escudo, `ROOT_SCALE` 1,25 | `allyanim_ice_heavy_160522_553209/body.png` |
| ice_elite | sim | **sim** (com a escolha de roupa) | cristais de gelo, `ROOT_SCALE` 1,65 | `allyanim_ice_elite_160740_576667/body.png` |
| ice_golem | sim | **sim** | gigante (`ROOT_SCALE` 3,0), mas fica no tamanho do Cole e ocupa a câmera do P2 | `allyanim_ice_golem_161004_597945/body.png` |
| swamp_bomber | sim | **sim** (pequeno, amarelo) | | `allyanim_swamp_bomber_161053_604604/body.png` |
| beast | sim | **sim** | corpo de lava; na câmera do P2 aparece alto, contra o céu (rig grande) | `allyanim_beast_161929_52992/native.png` |
| plant_elite | sim | **não** | `model name table bad (n 76 first 76)`: o modelo **não tem junta de skin** (todos os nomes são nós sem pose); não é um rig de personagem como o resto. P2 fica Cole | - |
| plant_giant | sim | **não** | idem | - |

Nenhum travou nem crashou. Para golem/beast (e o `ROOT_SCALE` em geral) o corpo usa a escala do clone;
escala própria e câmera mais longe ficam como pendência (só relatório).

### 12.5 `native` como padrão? Não (ainda) [testado]

Rodada com `native` em Kuo, Nix, John e beast (`runs/allyanim_{kuo_162156_74510,nix_162421_94605,
john_162646_113775,beast_161929_52992}/native.png`): troca para a cópia no pulo, na mira de lado
(`side 0,66`) e no golpe (`side 0,00` com velocidade, 900 ms), e volta no chão, como desenhado.
Achados que seguram o padrão em `copy`:

- os registros de locomoção são **os mesmos para todos** (`0x4192C500` idle, `0x42AA1810` andar,
  `0x42AA0B20` correr em Zeke, Kuo, Nix, John): é um conjunto genérico de NPC, não o do aliado. Na Kuo,
  o idle genérico sai agachado;
- beast, ice_golem e outros não têm `CAnimIdle`: o `native` não liga (precisa dos três);
- a direção do strafe não foi achada (12.1).

Escolha automática das chaves por dicionário (`6a13b0f`): idle = o `CAnimIdle` do dicionário; andar /
correr = o strafe com velocidade mais perto de 150 / 650 cm/s, quando as chaves do Zeke não existem.
