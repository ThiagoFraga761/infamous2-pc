# Como o jogo monta um objeto de nível e como nascer um segundo CHero

Análise estática do `EBOOT.elf` (BCUS98125 01.00), feita com `work/tools/re/who.py`
e o índice em `work/runs/re`. **Nada foi rodado.** Endereços são de guest.

Legenda: **[código]** = li a instrução/dado; **[palpite]** = hipótese sem prova.
Não há código liftado copiado aqui, só endereços de função e paráfrase curta.

## Resumo (o que muda em relação ao que a gente achava)

1. **O construtor do `CHero` ESCREVE o global do herói.** PROBE.md e FEASIBILITY.md
   diziam o contrário (o índice só enxerga escrita por base conhecida). O global é
   `[0xA011A4]` (campo +4 da struct em `0xA011A0`), uma referência fraca. **[código]**
2. **Um segundo `CHero` rouba o global.** Quem construir por último vira "o herói"
   para as centenas de leitores do `0xA011A4`. Tem que restaurar na mão (receita no fim).
3. O jogo cria qualquer objeto por **id de classe lido do registro de dados**:
   `func_000AA718(data, heap)` → `info[id].Create(heap)`. Com `heap = 0` cai num
   alocador comum. O objeto de nível é montado por `func_001B23A8`; a casca pronta
   para chamar de fora é `func_001B2494(data, X, Y)`.
4. As propriedades **não** são aplicadas por uma lista de `set_*` externa: cada
   classe tem uma `vf16` que lê o registro de dados (`obj+0x14`) e copia/ajusta o
   objeto. As `set_*` de script (PLAYABLE etc.) vêm depois, do script do nível.
   Para clonar o Cole basta **reaproveitar o mesmo ponteiro de dados** do primeiro herói.

---

## 1. Fábrica genérica por id de classe [código]

### Tabela de class-infos

- Ponteiro da tabela: slot `0x93B630` (alcançado via TOC, `r30 = 0x943630`, disp `-0x8000`)
  contém `0x91C514`.
- `info(id) = 0x91C514 + id * 0x48`. Conferido: id 11 → `0x91C82C`, id 9 → `0x91C79C`
  (casa com o que o `gen_symbols.py` achou).
- Campos do info (stride 0x48):

| off | conteúdo | exemplo CHero |
|---|---|---|
| +0x00 | info do pai | `0x91C754` (CStep) |
| +0x04 | id | 11 |
| +0x08 | último id da subárvore | 11 |
| +0x0C | ponteiro para o registro de nome/tipo | `0x9265AC` |
| +0x10 | OPD do `Create` | `0x965490` → `0x6BCEE4` |
| +0x14 | OPD do `Destroy` | `0x95F6F8` → `0x49150` |
| +0x40 | flags (palpite: 0x1000000 = instanciável) | `0x1000000` |
| +0x44 | tamanho do objeto | `0x2BC0` |

A chamada indireta do `Create` aparece **uma vez só** no jogo todo: dentro de
`func_000AA718`. Achei por varredura de padrão
(`lwz info,0x10(...)` → `lwz func,0(opd)` → `bctrl`), não por busca textual.

### Cadeia de criação

```
func_000AA784(data, ctx)          ; wrapper: r4 = ctx[+0xC] (= heap), r5 = ctx[+4]; tail-call
  func_000AA718(data, heap)       ; id = data[0]; info = tabela[id*0x48]; chama info+0x10(heap)
    CHero::Create 0x6BCEE4        ; heap!=0 -> func_000AE198(heap,0x2BC0,16); senão func_0048B94C({0x2BC0,16})
      CHero::CHero 0x14E914
```

`data[0]` (primeira palavra do registro de dados) é o **id de classe**. É o único
campo que a fábrica lê. O `data` é um struct tipado por classe (`SHeroData` para o
herói, nome em 0x982040) com refcount em `data+4`.

### O que é o "heap" (r3 do Create)

- `func_000AE198(arena, size, align)` é um alocador de **arena linear**: `arena` aponta
  para `{cursor, limite}` (2 palavras). Alinha o cursor, avança, e se estourar cai em
  `func_0048B94C`. **[código]**
- `func_0048B94C({size, align})` é o alocador comum (devolve 0 se size == 0; senão
  `func_0048B8EC`, que escolhe `func_005ECDCC` para align <= 0x10 ou `func_005ECCF8`).
  `CHero::Create` com `r3 == 0` pula a arena e vai direto nele. **[código]**
- **Para objetos de nível o heap é 0.** Nos dois caminhos que li
  (`func_001B2494`: ctx = `{ptr, data[+8], 0, 0}`; `func_002A2B78`: ctx todo zerado
  antes de usar), `ctx[+0xC] == 0`. Ou seja, **não existe global de heap para o
  herói**: `Create(0)` é o caminho normal. **[código]** Quem passa arena de verdade
  são outros chamadores (cenas/UGC), não precisei deles. **[palpite]**

## 2. Dado do nível → objeto → propriedades

### Registro de colocação (placement) [código]

O arquivo de proxy (`CProxyFile`, lido por `func_000AAFB4`) guarda uma lista de
entradas de **0x44 bytes** (inicializada por `func_0029F3E8`: tudo zero, `-1` em
+4, +6, +8, +0xB, +0xC). Campos usados:

| off | uso |
|---|---|
| +0x00 | ponteiro → holder do registro de dados (o `data` com `[0]` = id) |
| +0x04 / +0x06 | índices de pai/ligação (hword, -1 = nenhum) |
| +0x08 | hword → vai para `obj+0x60` (`CXo::vf16`) |
| +0x10 | vec4 → `obj+0x90` (posição) |
| +0x1C | vec4 → `obj+0x80` |
| +0x2C | vec4 → `obj+0x70` |

(`CXo::vf16` = 0x469900 copia esses 3 vetores; `CHero+0x90` é a posição medida
no PROBE, bate.) O `CXo::set_pos` do jogo grava no mesmo lugar.

### Pipeline de um objeto [código]

`func_001B23A8(data, X, Y, ctx, flag)` devolve o objeto:

1. `obj = func_000AA784(data, ctx)` (seção 1). Se 0, aborta.
2. `func_001B1E4C(obj, data, X, Y, ctx)`: guarda campos, liga o objeto e chama
   `vf16`:
   - `obj+0x14` = `data` (refcount via `func_001B2614` / `func_001B2624`)
   - `obj+0x18` = `X`, grupo dono (também refcount em `X+4`)
   - `obj+0x1C` = `Y`, objeto pai (cru)
   - `func_001B04FC(obj)` acha a lista onde o objeto entra: `[Y+0x110]` se tem pai
     (é a lista de filhos que `CSo::vf8` percorre), senão `func_0029FAFC(X) + 0xEC`
   - `func_0020FA28(lista, obj)`: lista duplamente encadeada (cabeça +0, cauda +4,
     contagem +8; links do nó em `obj+0x20/+0x24`), põe `obj+0x58 = 1`
   - `vf16(obj, ctx)` (slot 16, vtable offset 0x40): **aqui as propriedades são lidas**
3. Se `flag != 0`: `vf6` (slot 6, `CLo::vf6` 0x1B15FC) e `func_001B0610(obj)`.
   Se `flag == 0` (caminho de site), quem chama entra no mundo depois
   (`func_0029FE10` → `func_001B0610`).

### As propriedades: `vf16` de cada nível da hierarquia [código]

Para o `CHero` a vtable (0x8DD9F8) slot 16 é `CStep::vf16` (0x34C36C). Ela:
- chama `CPo::vf16` (0x290C20) → `CSo::vf16` (0x311754) → ... → `CXo::vf16`
  (0x469900) → `CLo::vf16` (0x1B118C). **[código só nas pontas: CStep→CPo,
  CPo→CSo, CXo→CLo; o meio CSo→CXoSolve→CXo não li]**
- `CLo::vf16` lê `data = [obj+0x14]`, `[data+0x2C]` e carrega o **script** do
  objeto (`func_00323788`), guardando em `obj+0x10`.
- `CStep::vf16` copia `ROOT_SCALE` de `data+0x250` via `CStep::set_ROOT_SCALE`
  (0x34C1A4), percorre a lista em `[obj+0x190]+0x638` (itens com classe de id
  330..336, guardados em `obj+0x7E0`) e termina com `CSo::set_LIGHT_AS_CHARACTER(1)`.

Ou seja: o "carregador de propriedades" é o conjunto das `vf16`, todas lendo
`obj+0x14`. O tamanho de `SHeroData` e os campos exatos não mapeei. **[lacuna]**

`PLAYABLE`, controle (`obj+0x2B4`), poderes e afins **não** são setados por nenhuma
`vf16` que li. Provavelmente vêm do script do nível (`CLo::vf16` carrega o script
e ele chama os setters de membro: `set_PLAYABLE` 0x28F92C etc.). **[palpite]**

### Quem spawna o herói de verdade [código]

`CHeroSite` (id 204, ctor 0x1588AC, vtable 0x8DE0F8, filha de `CProxySiteBase`):
`func_00158998(out, site)` escolhe o arquivo pela variante/skin do site
(`[site+0xA8]`, tabela em `[siteData+0x98]`, 16 bytes por item) e chama o spawn
genérico de `CProxySite`, `func_002A2B78`. Esse spawn:

1. acha o arquivo (`func_000AAFB4`), cria um container de instância de 0x40 bytes
   (`AE198(0,64,16)` → alocador comum);
2. para cada entrada de 0x44 bytes cria o objeto com `func_002A0548` (usa
   `func_000AA784` e guarda `data` em `obj+0x14`, o grupo em `obj+0x18`, flags
   `obj+0x30..0x33`) e registra com `func_002A1398`;
3. chama `vf21` do site (copia a transformação do site), faz `func_002A06C8` por
   entrada (que chama `func_001B23A8` e grava o índice em `obj+0x5C`);
4. `func_0029FE10` entra todo mundo no mundo (`func_001B0610`).

Chamadores de `func_00158998`: `func_0036680C` e `func_0036C388` (entradas de
vtables `0x8E7AF8` e `0x8E7B40`, sem nome; são o recarregar-skin).

## 3. Registro no mundo e nas listas de update

[código] salvo onde marcado.

- **Lista de filhos/grupo** (seção 2, passo 2): feita por `func_001B1E4C`.
- **Entrar no mundo**: `func_001B0610(obj)` → se `obj+0x58 != 0`, reposiciona na lista
  (`func_0020FCFC`) e, se o pai está no mundo, chama `vf8` (slot 8).
  Para `CSo` (inclui `CHero`) é `CSo::vf8` (0x30DA68): se `obj+0x59 == 0` chama
  `vf17` (slot 17, offset 0x44); desce pelos filhos em `obj+0x110`; no sentido oposto
  chama `vf18` (slot 18, offset 0x48).
- **Lista global de update**: `CStep::vf17` (0x34BACC, também usada pelo `CHero`)
  empilha o endereço `obj+0x314` no array global **`0xA331CC`** (contador em
  `0xA331D0`, capacidade em `0xA331D8`) se `obj+0x318 < 0` (ainda não registrado), e
  guarda o índice em `obj+0x318`. `CStep::vf18` (0x346760) remove. Dezenas de outras
  classes (`CAnimJolt::vf17`, `CBomb::vf17`...) usam o mesmo array: ele é a lista de
  "tudo que atualiza", não é específico de herói. **Não achei o laço que consome o
  array** (lê por base de TOC diferente). **[lacuna]**
- `CStep::vf17` também chama `CSo::vf17`, `func_002F4238([obj+0x378])`,
  `vt_008DD3C0::vf5(obj+0x380)` e liga o ping (`SPingTarget_SetEnabled(obj+0x320)`).
- **Lista PLAYABLE (0xA112B0)**: `CPo::set_PLAYABLE(obj, true)` (0x28F92C) faz
  `obj+0x2B8 = [0xA112B0]; [0xA112B0] = obj` (insere na frente). `false` remove
  (`func_00650814`/`func_0065085C`). `get_PLAYABLE` (0x28F8EC) percorre a lista
  procurando o objeto (offset do link 696 = 0x2B8). `CPo::vf19` (0x28FAA8, saída do
  mundo) chama `set_PLAYABLE(false)`. **Nada na criação liga PLAYABLE**: o objeto
  novo nasce fora da lista. Ninguém lê essa lista no índice.

## 4. Global do herói: o ESCRITOR [código]

`CHero::CHero` (0x14E914), no fim (0x14EADC..0x14EB3C):

```
slot  = 0xA011A4   ; base 0xA011A0 via slot de TOC 0x93DED8, campo +4
antigo = [slot]
se antigo != this:
    se antigo != 0: func_004A38E0(antigo+8, &slot)   ; tira o slot da lista fraca do herói antigo
    [slot] = this
    func_004A3770(this+8, &slot)                      ; registra o slot na lista fraca do novo
```

- `obj+8` é a cabeça de uma lista de referências fracas; `func_004A3770` (add) e
  `func_004A38E0` (remove) usam um pool de nós em `0xAE0664`.
- `func_0014C81C` (via `func_0014C8C4` / `func_0014C8D4`, sem chamador direto) é o
  tratador: evento 1 com id `0xFFFF` zera `[0xA011A4]` e reseta um vec4 em `0xA011D0`
  (constante em `0x763ED0`); evento 0 com `0xFFFF` só tira o slot da lista.
- Leitores de `[0xA011A4]` vistos: `CFollowHeroTactic::vf5/vf6`, `CReactToHeroTactic::vf6`,
  `CHeroShield::vf34`, `CAwarenessManager::vf7`, `CLedge::vf76`, `func_000649E8`,
  `func_00067FF0`, `func_00068288`, e mais (o índice lista dezenas). Também
  `func_00149A40/74/94` e `func_0014B654` leem a struct `0xA011A0` (getters de herói).
- Comprovado que **não** é `[0x9BFC74]` (contador de frames, já descartado no PROBE).

Consequência: **o segundo `CHero` vira "o herói" no instante em que o construtor roda.**
Também: se o segundo for destruído, o tratador zera o global (evento 1/`0xFFFF`); só vale
se o evento for do herói certo. **[palpite]**

Medidores de HUD guardam o herói como propriedade própria (`CDamageMeter.hero` e
`CMagicMeter.hero`, off 0x320), não pelo global. **[código, tabela de membros]**

## 5. Passo a passo para instanciar o segundo CHero

Premissas: rodar **na thread principal, em ponto limpo do laço** (o PROBE mostrou que
chamar o jogo de outra thread ou de dentro de getter trava em `lwarx/stwcx`; use o
contexto real da thread, salvo e restaurado). Os endereços abaixo são as funções
liftadas já existentes (`func_XXXXXXXX`); **não precisa de patch no lift além dos
ganchos de chamada**.

1. **Pegar os dados do herói 1** (ponteiro de guest `H1`, o mesmo que o coop.c já
   observa no ctor):
   - `D  = u32be(H1 + 0x14)`   ; registro de dados, `D[0] == 11`
   - `X  = u32be(H1 + 0x18)`   ; grupo dono (refcounted)
   - `Y  = u32be(H1 + 0x1C)`   ; pai (provavelmente 0 para herói solto) **[palpite]**
   Confirme `u32be(D) == 11` antes de seguir; se não for, aborte (falha fechada).
2. **Guardar o global**: `G = u32be(0xA011A4)` (deve ser `H1`).
3. **Criar**: `H2 = func_001B2494(D, X, Y)`. (Internamente: `AA784` → `Create(0)` →
   `CHero::CHero`; `1B1E4C` liga `obj+0x14/0x18/0x1C` e chama `vf16`; como
   `flag = 1`, ainda roda `vf6` e `func_001B0610`, ou seja, **já entra no mundo**.)
   `H2` volta em r3. Posição nasce em zero (a entrada de colocação é a de
   `func_0029F3E8`).
4. **Restaurar o global** (o construtor trocou para `H2`):
   ```
   func_004A38E0(H2 + 8, 0xA011A4)    ; tira o slot da lista fraca de H2
   u32be(0xA011A4) := H1
   func_004A3770(H1 + 8, 0xA011A4)    ; recoloca o slot na lista fraca de H1
   ```
   (É exatamente o que o ctor faz, ao contrário.) Fazer 3 e 4 sem yield no meio.
5. **Posicionar**: `CXo::set_pos` (0x46C884) em `H2` com a posição desejada (vec4 big
   endian, w = 1.0) e `CXo::set_HEADING` (0x46EE28). Eles gravam em `obj+0x90`.
6. **Controle**: `H2` tem slot de pad em `obj+0x2B4` (`CPo::get_JOYSTICK` 0x28FC0C, nulo
   usa o pad padrão `0xA065F0`). Pad do jogador 2: ver FEASIBILITY seção 3 (a estrutura
   `0xA05F60` já é lida por frame). **Não testado.**
7. **PLAYABLE**: se for preciso, `CPo::set_PLAYABLE(H2, 1)` (0x28F92C), mesma regra do
   jogo (insere em `0xA112B0`).
8. **Destruição**: pelo caminho do jogo (`CPo::vf19` / `CLo::Destroy` 0x49150), nunca por
   `free`; e antes de destruir `H2` conferir que `[0xA011A4] == H1` (ou o tratador
   `0x14C81C` pode zerar o global do herói certo).

### Alternativa mais barata (sem mexer no global)

Se só for preciso um Cole visual: `CNpc` (id 9, `info 0x91C79C`, ctor 0x1E0900, Create
0x6BD01C) criado com o **mesmo caminho** (`func_001B2494`) mas com o registro de dados
de um NPC, e a pose copiada por `CDoppelganger`. Não mexe em `0xA011A4`. **[palpite]**

## 6. O que é lido e o que é palpite (tabela)

| Afirmação | Status |
|---|---|
| `info(id) = 0x91C514 + id*0x48`; +0x10 Create, +0x14 Destroy, +0x44 tamanho | código |
| Único `bctrl` de Create é `func_000AA718`; `data[0]` é o id | código |
| `AE198` = arena `{cursor,limite}`; `Create(0)` usa alocador comum | código |
| Heap = 0 para objetos de nível (caminhos 1B2494 e 2A2B78) | código (dois caminhos; outros não li) |
| `obj+0x14 data`, `+0x18 grupo`, `+0x1C pai`, `+0x58 ligado`, `+0x59 no mundo`, `+0x5C índice`, `+0x60 hword` | código |
| Entrada de placement de 0x44 bytes, vecs em +0x10/+0x1C/+0x2C | código |
| `vf16` lê propriedades de `obj+0x14` (CStep, CXo, CLo) | código |
| Meio da cadeia vf16 (CSo→CXoSolve→CXo) | não li |
| `PLAYABLE`/pad vêm do script do nível | palpite |
| `CHero::CHero` grava `[0xA011A4]` com ref fraca | **código** |
| `0xA331CC` é a lista global de update; consumidor | escrita lida; consumidor não achado |
| Receita do passo 4 restaura o global sem efeito colateral | palpite (espelha o ctor) |
| `Y = [H1+0x1C]` é 0 | palpite |
| Segundo herói anda e responde ao pad 2 | não testado |

## 7. Riscos conhecidos

- Código que lê `0xA011A4` durante o próprio spawn de `H2` (ex.: táticas criadas na
  `vf16`) vê `H2` como herói. Pode bindar táticas de `H2` a `H2` (ótimo) ou deixar
  referência errada em algo de `H1` (não verificado).
- Tudo que assume um único `CHero` (câmera, HUD de poderes, `CHeroSite`,
  `CurrentSkin`) segue olhando `H1`. A câmera não foi lida.
- `H2` compartilha `D` (refcount sobe em `D+4`): editar o dado via `H2` muda o de `H1`.
  Para variação (skin, escala) clone `D` primeiro. Tamanho de `SHeroData` desconhecido.
- A `vf16` do `CHero` pode depender do contexto `ctx[0]` (placement). Em `func_001B2494`
  ele é a entrada zerada; o `CHero` do nível vem de um `CHeroSite` com entrada real.
  Se faltar algo (modelo, esqueleto), usar o spawn do site (`func_00158998`) com um
  segundo `CHeroSite` em vez de `func_001B2494`. **[palpite]**
