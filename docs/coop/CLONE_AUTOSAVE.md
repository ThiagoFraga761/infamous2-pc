# Clone + autosave em loop ("Erro ao salvar." x11000)

Estado: análise estática do EBOOT (disassembly com `llvm-objdump --triple=powerpc64` sobre o
trecho do ELF, vaddr - 0x10000 = offset no arquivo) + leitura do log
`work/runs/play-20261112-111447.log` + leitura (só leitura) de
`~/tools/ps3recomp-infamous/runtime/syscalls/sys_ppu_thread.c` e `libs/system/cellSaveData.c`.
Nada foi executado, nada foi tocado em `work/port`, no fork ou em build.

Marcas: **[código]** = li no disassembly/fonte; **[log]** = visto no log; **[palpite]** = inferência
minha, a confirmar com as leituras da seção 7.

---

## 0. Resumo (leia isso se tiver pressa)

São **dois defeitos encadeados**, e só o primeiro é do clone:

1. **Gatilho (clone): o `CHeroGunSkill` sincroniza o loadout de poderes do save a cada tick, e dois
   `CHeroGunSkill` (herói 1 e clone) brigam pelo mesmo array global.** [código] O tick
   `CHeroGunSkill::vf8` (0x1768B8) chama em 0x17691C a função **F = 0x162D38**. F compara um cache
   por skill (`skill+0xA9C`) com o contador global `S+0x9284` (0xA008A4). Se difere, refaz os 15
   slots de poder do save (`S+0x1C0..0x1F8`) usando a tabela *da própria skill*
   (`skill+0x91C+4*poder`) e, se mudou algo, **chama direto `127EDC(S,1)` = pede autosave**
   (0x162F0C). Cada mudança de slot passa por `128C74`, que termina em `Persist_MarkDirty`
   (0x122C44) e incrementa `S+0x9284`: o outro skill vê o contador mexer e refaz tudo.
   O cache nasce em -1 no ctor (0x165F14, `stw -1, 0xA9C(skill)`), então o primeiro tick do clone
   sempre sincroniza. [palpite] A briga só continua se a tabela do clone divergir da do herói 1
   (provavelmente vazia ou com outros índices); a seção 7 (L4) prova ou derruba isso.
2. **Amplificador (port): vazamento de slots de thread.** [código+log] O jogo cria a
   "Game State Thread" com `flags = 0` (não-joinable no LV2) e nunca faz join. O port ignora
   `flags` e marca toda thread como `joinable = 1`, então o slot nunca volta. `PPU_THREAD_MAX = 64`:
   o log mostra a thread tid=64 como a última a ser criada; depois dela vêm só diálogos, sem
   nenhum `sys_ppu_thread_create`. Sem slot, o create devolve `CELL_EAGAIN`, o jogo grava estado 4
   ("falhou") no bloco da thread, e o laço de update mostra a mensagem 1334 ("Erro ao salvar.")
   **todo quadro**, porque o autosave nunca é concluído e o dirty nunca é limpo.

Correção recomendada: **(a1)** pular F só para o skill do clone (hook nativo em 0x162D38) +
**(d)** corrigir o vazamento no port. (b) e (c) ficam como reserva.

---

## 1. Quem cria a thread e o que a re-dispara [código]

### 1.1 Objetos

| Nome | Endereço guest | Evidência |
|---|---|---|
| `S` (gerenciador de save) | **0x9F7620** estático | TOC `[0x9405BC]` = 0x9F7620, carregado em `r22` no laço principal 0x1DB628 e passado a `0x12B9F4` em 0x1DB780 |
| `T` (bloco da thread, = `S+0x960`) | **0x9F7F80** | é o `arg=0x9F7F80` do log e o `userdata` do cellSaveData; `0x12B9F4` faz `1244F0(S+2400)` |
| OPD da thread | 0x951AF0 -> código 0x12A220 | `[r30-0x7EE8]`, r30=0x9454D4; chama o corpo 0x12A14C e `sys_ppu_thread_exit` |
| OPD funcStat | 0x951AE8 -> 0x129AE8 -> tail em 0x129744 | `lwz r7,-32728(r30)` em 0x12436C |
| OPD funcFile | 0x951AC8 -> 0x124070 | `lwz r8,-32724(r30)` |

### 1.2 Cadeia

```
main loop 0x1DB544  --0x1DB780-->  0x12B9F4 (update do save, 1x por quadro, r3=S)
  update: decide, a cada quadro, se inicia uma operação da fila (fila em S+0x9270 = 0xA00890)
    -> 0x12BF48  li r4,4 (op AutoSave)  /  0x12BF74 li r4,0 (op ListAutoLoad)
    -> 0x12B77C -> 0x12B790 (r3=T, r4=op, r5=...)
         T+0 = 1 (rodando), T+4 = op, 0x12460C/0x1238F4 zeram o buffer de nome (T+0x8018)
         sys_ppu_thread_create  (0x6EAD90): r3=&T+0x8010, r4=OPD 0x951AF0, r5=T, r6=1001,
                                            r7=0x4000, r8=0 (FLAGS), r9=nome "Game State Thread"
         se o create falhar (r3 != 0):  T+0 = 4        <-- 0x12B820
thread: 0x12A220 -> 0x12A14C: switch em T+4 (tabela em 0x12A190):
   op0 -> 0x1243CC (ListAutoLoad)   op4 -> 0x12430C (AutoSave: cellSaveDataAutoSave2 em 0x124380)
   op5 -> 0x129B00 (ListSave2)      ops 1..3 -> 0x129E28/0x12A020/0x129CF8 (não li)
   resultado do op gravado em T+0
```

`0x12430C` (op 4): `errDialog = 2` (o jogo desliga o diálogo do sistema e usa o dele), `setBuf` na
pilha, `funcStat/funcFile` acima, `userdata = T`. Código de retorno da API vira o byte T+0:

| retorno da API | T+0 |
|---|---|
| 0 | 2 (ok) |
| 1 (cancelado) | 3 |
| qualquer outro (inclusive negativo) | **4 (erro)** |

### 1.3 Máquina de estados do update (0x12B9F4)

`0x1244F0(T)` lê T+0 e devolve um código (e, ao consumir, zera T+0 e põe T+4 = -1, 0x124558):

| T+0 | código devolvido |
|---|---|
| 0 | 0 (ocioso) |
| 1 | 1 (ocupado) |
| 2 (ok) | 2/3/4 conforme T+4 (tabela em `[r30-32696]`) |
| 3 | 7 |
| 4 (erro) | T+4 em {0,1,2} -> 5 (erro de load); T+4 em {4,5} -> **6 (erro de save)** |

O update despacha por esse código com a tabela `[r30-32480]` = 0x12BC94:
`{0:12BDB0, 1:12BDB0, 2:12BE34, 3:12BD1C, 4:12BE60, 5:12BEA8, 6:12BEE4, 7:12BF00}`.

**Caso 6 (0x12BEE4)**: `127F98(S, rec, 2)` (marca o registro da fila como falho) e depois
**`0x12B84C(S)`**, a única função que mostra a mensagem de erro de save.

### 1.4 A mensagem

`0x12B84C` monta a string **id 0x536 = 1334** (`li r4,0x536` em 0x12B8A4; tabela de strings em
`[r30-32764]+0x2D8` via `0x4ADDA0`/`0x37FE7C`) e chama `0x123274(0, str+2)` em 0x12B948, que é o
wrapper do `cellMsgDialogOpen2` (o log mostra `Open2(type=0x0, msg='Erro ao salvar.')`).
O texto "Erro ao salvar." é do log; o id 1334 é do código. [log+código]
Outras mensagens no mesmo wrapper: id 1332 (0x534, `0x12A8BC`, [palpite] "Salvando...") e 1326
(0x52E, dentro do funcStat, [palpite] "sem espaço").
A mesma mensagem 1334 também sai de dentro do op5 (`0x129BD8`) quando `ListSave2` falha.

Depois da mensagem, 0x12B978..0x12B990 só reenfileira (`127E78`) se `S+0x9280 != 0`.
**O dirty não é limpo no caminho de erro**, então o próximo quadro repete tudo.

### 1.5 O que dispara um autosave (duas portas) [código]

| Porta | Onde | Condição |
|---|---|---|
| **Direta** | `127EDC(S,1)` -> `127C94(S, kind 0, &out)` enfileira registro de 32 B (kind em +0x14; funde com o último se for o mesmo kind pendente) | chamada por F em 0x162F0C, pelo update em 0x12BCBC, por `CMission::set_KARMA+0x98C` (0x1C4E6C), `CHeroSite::get_CURRENT_SKIN+0x140` (0x158AB4), 0x4C504, 0x366B74, 0x36AF2C, 0x3BC0D8, 0x3D282C/0x3D2878/0x3D30A4 |
| **Por tempo** | update em 0x12BAE0..0x12BCB4 | `S+0x928C != -14400` **e** `(agora - S+0x928C) * K >= limiar` (`K=[r30-32472]`, limiar `[r30-32460]`, `agora = [[r30-0x8000]+0x24]`, `[r30-0x8000]` = 0x9BFC70). Daí chama `127EDC(S,1)` |

Para iniciar de fato, o registro precisa passar por `125804(S)` ("posso salvar agora?"), que
devolve 0 se `S+0x9281 != 0` (0x12581C). [código]

`Persist_MarkDirty` (0x122C44, r3 = S): se `S+0x9281 != 0` sai; senão `S+0x9288++`,
se `S+0x928C == -14400` grava o "agora" nele, `S+0x9284++`.
Fim de um save bem sucedido (0x12BE60..0x12BEA0): se `S+0x9290 == S+0x9288` (nada ficou sujo
durante o save) o dirty é limpo (0x12C3A4 grava -14400); senão `S+0x928C = S+0x9294` e salva de novo.
`127C94`/`127C14` guardam o snapshot em `S+0x9290/0x9294` ao iniciar. [código, leitura parcial]

### 1.6 Campos de S e T (endereços absolutos)

| Campo | Offset | Endereço | Significado |
|---|---|---|---|
| fila (ptr, count, cap) | S+0x9270 | 0xA00890 / +4 / +0xC | registros de operação [código] |
| flag | S+0x9280 | 0xA008A0 | byte; reenfileira após erro [código], semântica fina [palpite] |
| **bloqueio de save** | S+0x9281 | 0xA008A1 | byte; != 0 => `MarkDirty` vira no-op e `125804` devolve 0 [código] |
| ocioso | S+0x9282 | 0xA008A2 | byte = (`1244F0` == 1) a cada quadro [código] |
| **contador de loadout/dirty B** | S+0x9284 | **0xA008A4** | +1 em cada `MarkDirty` e em 126508/1265F4/126664/129638; lido por F [código] |
| contador de dirty A | S+0x9288 | 0xA008A8 | +1 em cada `MarkDirty` |
| marca de tempo do dirty | S+0x928C | 0xA008AC | -14400 (0xFFFFC7C0) = limpo |
| snapshots | S+0x9290 / 0x9294 | 0xA008B0 / 0xA008B4 | ver 1.5 |
| **slots de poder (15 ints, -1 = vazio)** | S+0x1C0..0x1F8 | **0x9F77E0..0x9F7818** | o array que o F reescreve [código] |
| estado da thread | T+0 | 0x9F7F80 | 0 ocioso, 1 rodando, 2 ok, 3 cancel, 4 erro |
| op | T+4 | 0x9F7F84 | 0 AutoLoad, 4 AutoSave, 5 ListSave2 |
| slot atual | T+0x800C | 0x9FFF8C | -1 => funcStat devolve erro |
| id da thread (saída do create) | T+0x8010 | 0x9FFF90 | |
| nome do diretório | T+0x8018 | 0x9FFF98 | |

---

## 2. Por que o clone dispara isso [código, exceto onde marcado]

### 2.1 F = 0x162D38 (sincronização de poderes), chamada só de `CHeroGunSkill::vf8+0x64` (0x17691C)

Pseudo-código fiel ao disassembly (r3 = skill):

```
c = *(S + 0x9284)                          // S = [r30-32712] = 0x9F7620 (r30 = [r2-32088] = 0x9464CC)
if (skill->cache(+0xA9C) == c) return       // 0x162D50..0x162D7C
skill->cache = c
changed = 0
for i in 0..14:                              // laço 1, 0x162DBC..0x162E30
    id = S->slot[i]            // S+0x1C0+4*i
    if id == -1: continue
    if !is_unlocked(S, id)   (0x1251C0)           -> set_slot(S, i, -1) ; changed = 1
    else if get_slot(skill, id) (0x1624E4) != i   -> set_slot(S, i, -1) ; changed = 1
for p = 95 downto 0:                         // laço 2, 0x162E54..0x162EC8
    if is_unlocked(S, p):
        j = get_slot(skill, p)
        if j != -1 and S->slot[j] == -1: set_slot(S, j, p); changed = 1
if changed: 127EDC(S, 1)                      // 0x162F0C: PEDE AUTOSAVE
```

* `get_slot(skill, p)` (0x1624E4) = `obj = *(skill + 0x91C + 4*p); return obj ? *(obj+0x14) : -1`.
  A tabela de 96 ponteiros é zerada no ctor (`memset(skill+0x91C, 0, 384)`, 0x16607C).
* `set_slot` = 0x128C74 (`r3=S, r4=slot, r5=valor`): só age se o valor muda; dispara sinais
  (0x2F2498/0x2F34D0/0x2F2EBC...) e **termina em `Persist_MarkDirty`** (0x128EF4), isto é,
  `S+0x9284++`, `S+0x9288++`, dirty.
* O cache `skill+0xA9C` é **por skill**; `S+0x9284` é **global**. Com dois `CHeroGunSkill` vivos,
  toda mudança que um faz invalida o cache do outro.

### 2.2 Cenário (o que explica o log) [palpite fundamentado]

1. A raiz do clone nasce com cache -1; no primeiro `vf8` o F do clone roda.
2. Se a tabela do clone (`clone_root+0x91C+4p`) não bate com a do herói 1 (por exemplo vazia,
   porque quem a preenche é o init do herói e o clone não passa por ele), `get_slot` devolve -1 ou
   outro índice: o laço 1 do clone **zera slots do save** (`set_slot(S,i,-1)`).
3. O contador `S+0x9284` mexeu, então o F do herói 1 roda: o laço 2 dele **reatribui** os poderes.
4. O contador mexeu de novo, o F do clone roda de novo, e assim por diante. Cada volta tem
   `changed = 1` e chama `127EDC(S,1)`, mais o dirty por tempo. Daí "uma thread nova a cada ~13
   linhas de log" e "o save completa OK" (a cada volta o save de fato roda).

Antes da raiz do clone existir só o herói 1 chamava F: uma sincronização no boot, um autosave e
silêncio. Bate com o que você mediu.

O que **não** li: a função que preenche `skill+0x91C+4p` (os acessores de campo estão em
0x163D54..0x164740: `+0x1C`, `+0x30` e `+0x14` do objeto por poder) nem o init do
`CHeroPowersManager` (ctor 0x33C208, criado em `CHeroGunSkill::vf5`, chamada em 0x1724C8). A leitura
L4 (seção 7) responde se a tabela do clone está vazia ou diferente.

### 2.3 O que o `CHeroGunSkill` / `CHeroPowersManager` toca de global [código, parcial]

* **ctor 0x165F14**: só escreve em `this` (offsets 0x2C..0xBC0; cache `+0xA9C = -1`,
  `+0x910 = -1`, tabela `+0x91C` zerada). Os sub-ctors chamados (0x2F4728 base `CSkill`, 0x2167C0,
  0x3ACA4, 0x14F878, 0x163D04, 0x8F710, 0x14FF10) **não foram lidos**.
* **Chamadores de `Persist_MarkDirty` dentro dessas classes: nenhum** (a lista completa de chamadores
  de 0x122C44 não tem endereço em 0x1688B4..0x1768B8 nem em 0x33xxxx). O único caminho skill -> save
  que achei é F (via `128C74` e `127EDC`).
* **Estado compartilhado que ela lê/escreve**: `S+0x9284` (leitura), `S+0x1C0..0x1F8` (leitura e
  escrita), `S` inteiro via `is_unlocked` (0x1251C0 -> 0x124B38, leitura).
* **Não li** vf2/vf3/vf4/vf6/vf7 do `CHeroPowersManager` (0x33D22C, 0x33C9A8, 0x4CDFA0, 0x33BC60,
  0x33D6D4) nem `vf5` 0x33FD2C. Se eles escreverem em S, é em cima de F que isso acabou aparecendo
  de qualquer jeito; a leitura L3 (slots mudando) mostra quem escreve.

---

## 3. Por que vira "Erro ao salvar." e nunca para

Log `play-20261112-111447.log` [log]:

* linha 2256: primeira "Game State Thread" tid=22 (autosave do boot, normal);
* linhas 2965..3545: tid=23 até tid=64, uma a cada ~13 linhas, todas terminando em
  `SAVE complete ... sys_ppu_thread_exit(status=0)` (43 saves em poucos segundos);
* linha 3582: primeiro `Open2(... 'Erro ao salvar.')`, **logo depois** do `entry RETURNED` da tid=64,
  e dali em diante só diálogos, nenhum `sys_ppu_thread_create` novo.

Fonte do port [código]:

* `sys_ppu_thread.h:31` `#define PPU_THREAD_MAX 64`; `find_free_slot` (sys_ppu_thread.c:96) só aceita
  `state == FREE`; sem slot, `sys_ppu_thread_create` devolve `CELL_EAGAIN` (417-420) **sem log**.
* `flags` é lido e comentado (`/* uint64_t flags = LV2_ARG_U64(ctx, 5); */`) e o create faz
  `t->joinable = 1` (448). Em LV2, `flags = 0` quer dizer thread que se libera sozinha ao sair.
  O slot só vira FREE quando o estado é `DETACHED` (sys_ppu_thread.c:~213) ou depois do join
  (`sys_ppu_thread_join`, 689). O jogo só dá join em 3 threads no log (tid 20/21/22 das linhas
  645/1763/1767, antes das de save) e nunca nas "Game State Thread".
* tid = índice do slot + 1 (`find_thread`, 107), logo tid=64 = último slot da tabela. Bate exato.

Efeito no jogo [código]: `0x12B820` grava T+0 = 4 quando o create falha -> `1244F0` devolve 6 (op 4) ->
caso 6 do update -> `12B84C` -> diálogo. T+0 é zerado (0x124558), o dirty (`S+0x928C`) continua
sujo, o limiar de tempo já passou e a fila tem registro: no quadro seguinte tenta de novo.
Isso é um laço por quadro (os ~11000 diálogos, tela escurecendo por empilhar `Open2`).

[palpite, mas fecha com tudo acima] Sem o clone, um jogador não chega a 64 saves, então o vazamento
nunca apareceu; é um defeito real do port que o clone só expôs.

---

## 4. Correções, em ordem

### (a) Neutralizar o F para o skill do clone [recomendada]

**a1. Hook nativo em 0x00162D38** (padrão de `on_hero_ctor`, `ppu_native_register`):

```c
// coop.c (você edita, eu não toco)
static int on_power_sync(ppu_context* c) {
    uint32_t sk = (uint32_t)c->gpr[3];                 // r3 = skill
    if (g_puppet && sk == clone_root_skill())          // rd32(rd32(g_puppet+0x378)+0x34)
        return 1;                                      // nativo "tratou": não roda o lifted
    return 0;                                          // herói 1: segue o código do jogo
}
// em coop_register():  ppu_native_register(0x00162D38u, on_power_sync);
// em tools/ppu_native_entries.py, PROBES:  0x00162D38,   # F: sync de poderes (co-op)
```

Precisa do ponto de gancho no lift (adicionar 0x00162D38 em `PROBES` e refazer o lift, igual aos
0x14E914/0x1E0900). Convenção do retorno do hook: `ppu_native.cpp:699` devolve `d.fn(ctx)` quando não
há corpo lifted e a linha 724 usa `took = d.fn(&nat)`; `on_hero_ctor` devolve 0 para "deixa o lifted
rodar", então 1 = "tratado". [palpite quanto ao 1; confira em 695..730 antes de contar com isso]

F não devolve valor útil (o epílogo só restaura registradores), então pular não exige setar `r3`.
Efeito: o clone nunca toca `S+0x1C0..`, nunca chama `127EDC`; o herói 1 continua sincronizando com
a tabela dele. Custo: o clone não "vê" o loadout (não precisa para andar/animar).

**a2. Sem relift (paliativo)**: logo depois de `func_002F6C38` criar a raiz, gravar o cache do skill
com o contador atual, para o primeiro tick não sincronizar:

```
root  = rd32(rd32(clone + 0x378) + 0x34)          // mgr+0x34
wr32(root + 0xA9C, rd32(0xA008A4))                // cache := S+0x9284 (BE)
```

Só segura enquanto `S+0x9284` não mexer. Qualquer `MarkDirty` (coletável, karma, pele) mexe nele e o
clone ressincroniza uma vez, o que reabre a briga se a tabela dele divergir. Repetir isso a cada
100 ms em `puppet_tick` reduz, não elimina (corrida com o tick do jogo). Use só para testar a teoria.

**a3. Se o clone já sincronizou uma vez e estragou o save em memória**: tirar foto antes de criar a
raiz e restaurar depois:

```
snap[i] = rd32(0x9F77E0 + 4*i)  for i in 0..14      // antes de coop_call_set_root_skill
... depois, no mesmo ponto limpo:
wr32(0x9F77E0 + 4*i, snap[i])
wr32(0xA008AC, 0xFFFFC7C0)                          // dirty := limpo (-14400)
wr32(0xA008B0, rd32(0xA008A8))                      // snapshot := contador A (save nada sujo)
```

(O herói 1 se reconstrói sozinho pelo F dele; isso só evita um autosave com o loadout vazio.)

### (b) Outra raiz para o clone, sem `CHeroGunSkill` [reserva; não verificado]

Evita F por construção (F só roda em `CHeroGunSkill::vf8`).

1. Raiz: `func_002F6C38(mgr, 353 /*CIdleSkill*/, 2)` com o pendente em `mgr+0x28/+0x2C` e dono em
   `mgr+0x30` (igual a `give_clone_skills`, trocando `id = 353`, `arg = 2`). Par 353/2 vem de
   CLONE_SKILLS 6.4. [código no par, palpite no efeito]
2. Filhas de locomoção: `func_002F6C24(pai, id, arg)` (cria + anexa + start; r3 = skill pai,
   r4 = id, r5 = arg) com `CBalancedIdleSkill 363/181`, `CBalancedRunSkill 382/82`,
   `CJumpSkill 385/218`, `CMovementSkill 386`. Esses pares são os que `func_0016D36C` empilha dentro
   do `CHeroGunSkill` (CLONE_SKILLS 2.1); `func_002F6B40` cria + anexa sem start.
   Para caminhar sem pad: `CStep::WALK_TO` 0x4DED14 / `MOVE_TO` 0x4DEDCC (`CMoveToPointSkill` 389/10
   via `func_002FBD24` -> `func_002F87DC`).
3. Riscos [palpite]: as filhas podem assumir que o pai é `CHeroGunSkill` (campos `+0x910`, tabela de
   poderes); o código do `CHero` que consulta `root->get_CURRENT_POWERK` (0x162154, lê `+0x910`)
   também. Se algo ler a raiz como `CHeroGunSkill` numa raiz `CIdleSkill`, lê lixo.
   Mais trabalho que (a1) para um resultado pior (perde o encadeamento real de pulo/corrida).

### (c) Guarda do lado do host que só segura o gatilho [reserva]

Enquanto o clone existir, manter `S+0x9281 = 1`:

```
wr8(0xA008A1, 1)      // a cada puppet_tick (o jogo também escreve esse byte: 0x126628, 0x1295D4)
```

Efeito [código]: `Persist_MarkDirty` vira no-op e `125804` devolve 0, então nem a fila (porta direta)
nem o limiar de tempo iniciam um save, e o laço de erro deixa de existir. Problemas: (1) bloqueia
**todo** save do jogo enquanto o clone existir, inclusive do menu; (2) o jogo reescreve esse byte em
transições (0x126628 grava 1, outra rotina grava 0), então tem que ser reaplicado e pode haver uma
janela; (3) a briga de F continua rodando (CPU e sinais disparando em loop) só sem salvar. Serve como
curativo, não como correção.

### (d) Corrigir o vazamento de slot no port [independente, necessário]

`~/tools/ps3recomp-infamous/runtime/syscalls/sys_ppu_thread.c`, `sys_ppu_thread_create` (linhas
~405..450): ler `flags` (`LV2_ARG_U64(ctx, 5)`); se `!(flags & 1)` (JOINABLE) a thread tem que ser
criada como destacada: `t->joinable = 0`, estado `DETACHED` para a rotina de saída (213..218)
liberar o slot, e `pthread_detach` na thread host. Cuidado com a corrida: a thread curta pode
terminar antes de o criador marcar o estado; marcar antes de `pthread_create`. [palpite sobre os
detalhes, o diagnóstico é código]
Mesmo sem o clone, cada save do menu/autosave perde um slot; 64 slots acabam.
Esta correção sozinha **não** para as dezenas de saves por segundo, só tira o "Erro ao salvar.".

Ordem prática: (d) + (a1). Se (a1) pedir relift e você quiser testar antes, (a2) com as leituras L1/L2.

---

## 5. Cuidados de como mexer

* Tudo que escreve no guest vai no ponto limpo do laço principal, com o contexto real salvo e
  restaurado (padrão de `give_clone_skills`/`make_clone`).
* `r3 = skill` em F; `r3 = S` em `125804/127EDC/128C74/Persist_MarkDirty`; `r3 = T` em `12B790/1244F0`
  (cuidado: `1244F0` recebe `S+0x960`).
* Valores em BE no guest; o Linux lê com `bswap32`.

---

## 6. Tabela de confiança

| Afirmação | Marca |
|---|---|
| S = 0x9F7620, T = 0x9F7F80 | código + log |
| thread cria a partir de 0x12B790, op 4 = AutoSave, mensagem 1334 vem de 0x12B84C, caso 6 | código |
| T+0=4 quando o create falha, e isso leva à mensagem | código |
| F = 0x162D38, chamada de `vf8+0x64`, enfileira save em 0x162F0C | código |
| `128C74` termina em `Persist_MarkDirty` e incrementa `S+0x9284` | código |
| cache `skill+0xA9C` nasce -1 | código |
| vazamento: `flags` ignorado, `joinable = 1`, tid 64 = último slot | código + log |
| a briga é entre os dois skills por divergência de tabela | palpite (L4 decide) |
| 1332 = "Salvando...", 1326 = "sem espaço" | palpite |
| convenção `return 1` do hook nativo | palpite |
| (b) funcionar sem tocar em campos do `CHeroGunSkill` | palpite |

Lacunas: preenchedor de `skill+0x91C+4p`; vf2..vf7 do `CHeroPowersManager`; sub-ctors do
`CHeroGunSkill`; ops 1..3 da thread; o que decrementa/escreve `S+0x9281` em jogo normal.

---

## 7. Leituras ao vivo (só leitura, `/proc/<pid>/mem`, endereço = `vm_base` + guest, BE)

`H1 = g_hero`, `CL = g_puppet`; `root(X) = rd32(rd32(X+0x378)+0x34)`. Nenhuma delas pausa o processo.

| # | Ler | Esperado se a teoria vale |
|---|---|---|
| L1 | `u32 0xA008A4`, `0xA008A8` duas vezes, 1 s de intervalo | sobem sem parar com o clone; parados sem ele |
| L2 | `u32 root(H1)+0xA9C` e `root(CL)+0xA9C` junto de `0xA008A4` | cada um igual ao contador só às vezes; o do clone começa em 0xFFFFFFFF |
| L3 | 15 ints em `0x9F77E0..0x9F7818`, 10x em 2 s | alternam entre -1 e ids de poder |
| L4 | `u32 root(X)+0x91C+4*p` para p=0..95, em H1 e CL; para cada ponteiro não nulo, `u32 ptr+0x14` | CL com tabela vazia ou com índices diferentes de H1 (essa leitura prova ou derruba 2.2) |
| L5 | `u8 0x9F7F80` (T+0), `u32 0x9F7F84` (T+4), `u32 0x9FFF90` (id da thread), `u32 0xA008AC` | fase de erro: T+0 passando por 4, `0xA008AC != 0xFFFFC7C0` parado |
| L6 | `u32 0xA00894` (contagem da fila em S+0x9274) | pequena, regenerando |
| L7 | `u8 0xA008A1` | 0 em jogo normal; confirma o byte da opção (c) antes de pinar |
| L8 (port) | quantidade de linhas `sys_ppu_thread_create` no log vs 64 | 64 slots esgotados quando o primeiro "Erro ao salvar." aparece |

Contra-prova depois de (a1): L1 parado, L3 estável, nenhum `AutoSave2` novo no log depois do boot
(o log tinha 43).
