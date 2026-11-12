# Clone: o que o spawn de verdade faz e o `func_001B2494` não faz

Estático. Só leitura do `EBOOT.elf` (BCUS98125 01.00) com `work/tools/re/who.py -d` e o índice em
`work/runs/re`. **Nada foi rodado, nenhum processo tocado.** Código liftado não é copiado aqui:
só endereço e paráfrase curta. Endereços de guest, `r3` = this, `r4..` = argumentos, big-endian.
Complementa `HERO_LOADER.md`, `CLONE_SKILLS.md` e `CLONE_PROBLEMS.md`.

Legenda: **[código]** = li a instrução; **[palpite]** = hipótese, sempre com leitura que confirma;
**[lacuna]** = não achei.

---

## 0. Resumo

1. **`obj+0x5C` é o índice do objeto no container de instância do `CProxySite`.** Quem grava é
   `func_002A06C8` (`stw r22,0x5C(r3)` em 0x2A0834, logo depois do `func_001B23A8`), com o índice da
   entrada de placement. O `CLo::CLo` (0x1B0BF0) inicia com `-1`. Na destruição, `CLo::vf19`
   (0x1B1794) usa ele para zerar o slot: `func_0029FD28([[obj+0x18]+0x1C], obj)` faz
   `container.objs[obj+0x5C] = 0` e `obj+0x5C = -1`. **[código]**
   **O clone tem que ficar com `-1`.** Ele compartilha o grupo `X` do herói 1; se você copiar o `0`,
   destruir o clone apaga o slot do herói 1 no container do site.
2. **`obj+0x5A` é a trava do UNSPAWN**, `obj+0x5B` é padding. `func_001B1AC8` (implementação de
   `CLo::UNSPAWN`, 66 chamadores) só age se `+0x5A == 0`, marca `+0x5A = 1` em cada objeto da
   subárvore e chama o `vf19` dele. O ctor zera `+0x58/+0x59/+0x5A`, mas **nunca escreve `+0x5B`**,
   e nenhum código de `CLo` lê esse byte. O `0xC4` do clone é lixo do heap, o `0` do herói 1 é
   sorte. Ignore. **[código]**
3. **O que falta mesmo é a pós-inicialização do container** (`func_0029F7F4`, tail de
   `func_0029FE10`). Para cada objeto spawnado pelo site ela roda: **(a)** `func_001B0BCC(obj)`, que é
   o init de script do registro (bytecode de `[data+0x2C]+4` + evento 1972 na instância de script),
   **(b)** o `vf9` do objeto (`CHero::vf9` 0x14D03C), e depois **(c)** os "links" por instância do
   arquivo de proxy (`func_002A1FC0`, outro bytecode + classe de script extra). O `func_001B2494` não
   faz nenhum dos três. **[código]** O `SET_ROOT_SKILL` com `lr = 0xFC0A8` sai de dentro do
   `func_000FB9C8`, o interpretador desse bytecode (0xFC0A4 é o `bctrl` dele). **[código]**
   Se é o (a) ou o (c) que dá a skill, só o log diz (seção 6, D-ORDEM).
4. **O `FROZEN` do clone não é "nasce assim e pronto".** O `CStep::CStep` grava `FROZEN = 1`
   (0x3449C8). Quem descongela é o componente de ativação por zona em `obj+0x380` (vtable
   0x8DD3C0). Ele é ligado no `CStep::vf17` (entrar no mundo), que chama `vt_008DD3C0::vf5`
   (0x140C28): isso grava a zona **da posição atual** em `obj+0x44C` e recalcula o estado em
   `obj+0x43C`. O clone entra no mundo em ~0 (a posição padrão do registro), antes do `set_pos`:
   fica com a zona errada. **[código]**
   O descongelar de verdade é `func_00342A78`, que faz mais coisas além do byte: religa o
   controlador de `obj+0xF4`, registra em `0x9BD900`, põe o nó `obj+0x4F0` na lista
   `0xA0A540+0x1D0`, chama `func_001CCA78(obj+0x14F0)`. **O `coop.c` hoje só escreve o byte**
   (`give_clone_skills`), então tudo isso fica de fora. **[código]**
   **[palpite]**: é por isso que o clone ticka e tem velocidade zero (o controlador `obj+0xF4`
   continua desligado). Confirmar com D-ATIV.
5. Física, colisão, listas de classe e listas de update são **iguais nos dois caminhos**:
   `CLo::vf16 -> ... -> CSo::vf16` (thunk de física em `obj+0x130`), `CLo::vf6` (listas por classe em
   `0xA26C80`), `func_001B0610 -> CSo::vf8 -> CStep::vf17` (arrays `0xA331CC`/`0xA331F4` e a
   ativação). O `func_001B2494` já chama `vf6` + `func_001B0610` (flag = 1). **[código]**

---

## 1. O caminho real, passo a passo

`CHeroSite` (id 204) -> `func_00158998(out, site)`: escolhe a variante (`[site+0xA8]`, tabela em
`[[site+0x14]+0x98]`, 16 B por item, palavra `+4`) e chama `func_002A2B78(out, site, variante, 0,
-1)`. **[código]** O `CHeroSite::vf9` (0x158B18) só recalcula a skin em `site+0xA8`. O job que chama
`func_00158998` (`func_0036680C`, de `vt_008E7AF8::vf2`) solta a referência do container e avança
o estado do job. **Nada específico de herói depois do spawn.** **[código]**

### 1.1 `func_002A2B78(out, site, r5, r6, r7)` **[código]**

| # | O que faz | Clone (`1B2494`) |
|---|---|---|
| 1 | `file = func_000AAFB4([0x9C0100], [[site+0x14]+8])` | não tem arquivo |
| 2 | `ctx` 16 B zerado; `ctx[4] = W = func_0029FAFC([site+0x18]) = [[grupo_do_site+0x1C]+0x10]` | `ctx[4] = data[+8]` (outra coisa, ver 2.3) |
| 3 | container `C` de 0x40 B (heap 0 -> `func_0048B94C`), `func_002A0170(C, file, W)` | não existe |
| 4 | `func_0029F614(C, site)`: põe `C` na lista do site (`site+0xA0/+0xA4`, elos `C+0x38/+0x3C`, `C+0x34 = site`) | não |
| 5 | para cada registro de grupo (20 B) do arquivo: `func_002A0548` cria o grupo e `func_002A1398(C, grupo, i)` grava `grupo+0x1C = C`, `grupo+0x20 = i`, anexa em `C+0x14` | o clone reaproveita o `X` do herói 1 |
| 6 | `vf21` do site (transformação dele) | não |
| 7 | flag = 2 (ou 0 se `[site+0x60] == -1` e `func_004A5FB0` disser não) | flag = 1 |
| 8 | para cada entrada de placement `i`: `func_002A06C8(C, flag, [site+0x1C], [site+0x60], xf, i, ctx)` | `func_001B23A8` uma vez |
| 9 | `func_002A04A0(C, ctx)`: solta a ref de criação de cada grupo | não |
| 10 | `func_0029FE10(C)`: para cada objeto, `vf6`, e `func_001B0610` se a entrada não tem o bit `0x80` do byte `+0xA`; depois `func_0029FA68(grupo)` por grupo; **tail em `func_0029F7F4(C)`** | `vf6` + `func_001B0610` só |
| 11 | `func_0029F7F4(C)`: `func_001B0BCC(obj)` + **vcall 9** por objeto; depois os links `func_002A1FC0` | **falta** |
| 12 | se `r7 != -1`: `func_00310594(raiz, 1, &r7)` (o `CHeroSite` passa `-1`, então pula) | n/a |
| 13 | `func_002A2134([[C+0x14]+0], [site+0x14]+0x90)` (primeiro grupo, dados do site) | já feito pro `X` |

### 1.2 `func_002A06C8(C, flag, Ypai, junta, xf, i, ctx)` **[código]**

- `e = [[C+0xC]+0x10] + i*0x44` (entrada de placement), `X = [C+0x14][s16(e+4)]`.
- Pai: `Y = [C+0x24][s16(e+6)]` se `e+6 >= 0`, senão `Y = r5 = [site+0x1C]`.
- Se `flag & 2`, **não tem pai** e `data[0]` (o id do asset, `0x23B` para o Cole) está em 564..799:
  a entrada é **copiada e transformada pela matriz do site** (`func_004A7B7C`) num rascunho estático
  em `0xA11940`, e `rascunho+8` (hword) recebe `[site+0x60]`. É isso que põe o herói 1 na posição do
  site **antes** da `vf16`.
- `ctx[0] = entrada` (real ou rascunho); `obj = func_001B23A8([[e]], X, Y, ctx, flag & 1)`. Como
  `flag` é 2 ou 0, **`flag & 1 = 0`**: `vf6`/`func_001B0610` ficam para o `func_0029FE10`.
- `obj+0x5C = i`; `C.objs[C+0x28++] = obj` (sem checar capacidade; a capacidade é o número de
  entradas do arquivo, alocada em `func_002A0170`).

### 1.3 O que `func_001B2494(data, X, Y)` monta no lugar **[código]**

Entrada em pilha zerada por `func_0029F3E8` (`-1` em `+4`, `+6`, `+8`, `+0xB`, `+0xC`, `0x3F00` no
meio da palavra `+8`). Se `data[0]` está em 564..799 (Cole está): `e+8` (hword) = `data+0x36`,
`e+0x10..0x18` = `data+0x60..0x68`, `e+0x1C..0x28` = `data+0x50..0x5C`, `e+0x2C..0x34` =
`data+0x40..0x48`. Ou seja, **a transformação padrão do registro**, sem site. `ctx = {e, data[+8],
0, 0}`, `flag = 1`.

`CXo::vf16` (0x469900) copia de `ctx[0]`: `obj+0x60 = s16(e+8)`, `obj+0x70 <- e+0x2C`,
`obj+0x80 <- e+0x1C`, `obj+0x90 <- e+0x10` (16 B cada, por isso as janelas se sobrepõem em 4 B).
**[código]** `obj+0x60` é a **junta do pai** (`CXo::get_pos` usa `[pai+0xF8] + (obj+0x60+1)*64`
quando `obj+0x64 != 0` e há pai). Sem pai não importa. **[código]**

---

## 2. Campo a campo

### 2.1 `obj+0x5C` = índice no container do site **[código]**

| Quem | Faz |
|---|---|
| `CLo::CLo` 0x1B0C90 | `= -1` |
| `func_002A06C8` 0x2A0834 | `= índice da entrada` (e `C.objs[i] = obj`) |
| `CLo::vf19` 0x1B1818 | se `>= 0`: `func_0029FD28([[obj+0x18]+0x1C], obj)` |
| `func_0029FD28` | `C.objs[obj+0x5C] = 0`, `obj+0x5C = -1` |

Valor esperado: herói 1 = `0` (primeira entrada do arquivo do herói), clone = `0xFFFFFFFF`.
**Deixe `-1`.** Não tente pôr o clone no container: a capacidade do array `C+0x24` é fixa (= número
de entradas do arquivo) e o `append` não confere, então estoura o array. **[código]**
Consequência: `UNSPAWN_ALL`, `CURRENT_INSTANCES` e o recarregar-skin do `CHeroSite` não enxergam o
clone. **Antes de descarregar o nível ou trocar skin, destrua o clone você mesmo** com
`func_001B1AC8(r3 = clone)` (o `UNSPAWN` do jogo), com `[0xA011A4] == h1`. **[código no caminho,
palpite que é necessário]**

### 2.2 `obj+0x58..0x5B` **[código]**

| Off | Significado | Escritor |
|---|---|---|
| `+0x58` | ligado na lista do pai/mundo | `func_0020FA28` (via `func_001B1E4C`) |
| `+0x59` | no mundo | `CLo::vf17` |
| `+0x5A` | **UNSPAWN em andamento** | `func_001B1AC8` grava 1 antes do `vf19` |
| `+0x5B` | padding, sem escritor nem leitor em `CLo` | — |

Esperado nos dois heróis: `+0x58 = 1`, `+0x59 = 1`, `+0x5A = 0`. O `+0x5B` pode ter qualquer valor.

### 2.3 `ctx[4]` diferente nos dois caminhos **[código no valor, palpite no efeito]**

Site: `W = [[X+0x1C]+0x10]` (o "mundo" do container, `func_002A0170` grava em `C+0x10`). Clone:
`data[+8]`. Na cadeia `vf16` que li (`CLo`, `CXo`, `CSo` e as sub-inits `func_0027E93C`,
`func_00031BC8`, `func_001300A4`, `func_00099E90`, `func_000EE0BC`, `func_00245000`) só são lidos
`ctx[0]` (entrada), `ctx[8]` (`func_001300A4`) e `ctx[0xC]` (heap). **Ninguém que eu li usa
`ctx[4]`.** Ele vai como `r5` para o `Create` (`func_000AA784`), e o `CHero::Create` ignora.
Baixo risco. Se quiser igualar, chame `func_001B23A8` direto (seção 4, opção B).

### 2.4 Componente de ativação em `obj+0x380` (vtable 0x8DD3C0) **[código]**

Ctor `func_0013FBCC` (dentro do `CStep::CStep`). Ele também guarda o chão: `obj+0x390`
(`GROUND_OBJECT`, `sub+0x10`) e `obj+0x450` (`PREVIOUS_GROUND_OBJECT`, `sub+0xD0`).

| Off no objeto (sub+) | Conteúdo | Inicial |
|---|---|---|
| `+0x380` (`+0x00`) | vtable `0x8DD3C0` | |
| `+0x384` (`+0x04`) | índice no array `0xA331E0` (contagem `0xA331E4`, capacidade `0xA331EC`); `-1` = fora | |
| `+0x38C` (`+0x0C`) | dono (`CStep*`) | |
| `+0x430` (`+0xB0`) | assinante dos eventos 62/63 (`func_002F3128` assina, `func_002F2A08` cancela) | |
| `+0x43C` (`+0xBC`) | **estado** 0..5 | 0 |
| `+0x440` (`+0xC0`) | byte | 1 |
| `+0x444` (`+0xC4`) | contador "forçar inativo" (> 0 dá estado 5) | 0 |
| `+0x448` (`+0xC8`) | zona A | -1 |
| `+0x44C` (`+0xCC`) | zona B | -1 |

- `vf5` (0x140C28, chamada **só** pelo `CStep::vf17`): `C8 = -1`, `CC = func_0013F93C(sub)` =
  `func_0015D000([0xA01300], CXo::get_pos(dono), 1)` = **zona sob a posição de agora**. Depois
  `func_00140A68`.
- `func_00140A68`: se `C4 > 0` -> 5; senão, com `C8 = -1`, estado = **4** se `CC == -1` ou o bit
  `CC` estiver ligado no mapa de bits de `[0xA01300]` (`func_0015CD20`), senão **3**.
- `func_00140764(sub, novo)`: "ativo" = estado `<= 3`. Se a atividade muda: `ativo -> inativo` chama
  `func_003423BC(dono)` (**congela**) e põe `sub` no array `0xA331E0`; `inativo -> ativo` chama
  `vt_008DD388::vf7` (0x1406E0) + `func_00342A78(dono)` (**descongela**) e tira do array. Também
  assina/cancela os eventos 62/63 conforme as faixas 1..3 / 2..4.
- `vf8` (0x140D00): eventos 62/63 com zona `[func_0029FAFC(...)+0x52]`; se bater com `C8`/`CC`,
  troca o estado (63 com `CC` em estado 4 -> 3 = acorda).
- `vf6` (de `CStep::vf18`, sair do mundo) -> estado 0; `vf7` (de `CStep::vf24`).

**[palpite]** sobre o herói 1: ele entra no mundo durante o carregamento, com a zona ainda marcada,
vai para 4 (sem efeito, já está `FROZEN`), e o evento 63 da zona dele leva para 3: aí o
`func_00342A78` roda completo. O clone entra com o mundo já pronto, em ~0: `CC = -1` ou a zona da
origem -> estado 4, e nenhum evento casa mais. Fica congelado de verdade. Se der estado 3 (`0 -> 3`,
os dois "ativos"), também não descongela. Nos dois casos o byte continua 1, que é o que vocês viram.

### 2.5 Congelar e descongelar **[código]**

`func_00342A78(obj)` (descongela; só age se `obj+0x375 != 0`):
`+0x375 = 0`; se `c = [obj+0xF4]` e `[c+8] == 0`: `func_004667CC(c, 1)` (`c+0x30 = 1` e vcall 37 no
dono de `c`); vcall 90 do objeto; se der falso: `func_002636CC([0xA0A540], obj+0x4F0)` (anexa na
lista `0xA0A540+0x1D0`) e `func_001CCA78(obj+0x14F0)`; no fim `func_00042D24([0x9BD900], obj)`.

`func_003423BC(obj)` (congela; só age se `+0x375 == 0`): `+0x375 = 1`, vcalls 26 e 27,
`func_004667CC([obj+0xF4], 0)`, vcall 90, `func_00042B60`, `func_00263720`, `func_001CC924`,
`func_0027AA94`.

`obj+0xF4` é criado em `CPo::vf16` (`func_005FD5F4`, 0x290D00) e mexido pelas `CXoSolve::vf26/27/30/31`.
**[palpite]**: é o controlador de movimento/solver. Desligado, as skills calculam mas o corpo não
anda. `0x9BD900` é o mesmo registro que `CSo::vf17/vf18/set_TAG` usam (`func_0030B2C4`).
`0xA0A540+0x1D0` também recebe `CChopper::vf17` e `CVehicle::set_STATE`. **[palpite]**: são listas
de percepção/obstáculo dinâmico. Não fui atrás.

### 2.6 Init de script do registro: `func_001B0BCC` **[código]**

```
func_001B0BCC(obj):
  h = [[obj+0x14]+0x2C]           ; holder de script do registro (o mesmo que CLo::vf16 usa)
  se h == 0: volta
  func_001B0B10(obj, r4 = [obj+0x18] (X), r5 = [h+4])
func_001B0B10(obj, arg, code):
  se code: func_000FB9C8(code, obj, arg, 0)      ; bytecode de init: chamadas de membro com args constantes
  se [obj+0x10] (instância de script, criada pela CLo::vf16):
     func_00049544(obj, 1972, 0,0,0,0)           ; manda o evento 1972 para os handlers do script
     se func_001B0A58([[obj+0x10]+0x10]) (classe só trata 1972): func_00049748(obj) (solta a instância)
```

O jogo faz a mesma coisa nos spawns em tempo de execução: `func_0002048C` (`1B2494`, `1B0B10(obj, 0,
code)`, vcall 9, idem nos filhos de `obj+0x60`) e `func_002A5C6C` (`1B2494`, `vf5(obj,0,0)` =
`CXo::vf5` = soltar do pai, `1B0B10`, vcall 9). A diferença do site é `r4 = X` em vez de 0.
**[código]**

`FROZEN` é membro de script de **campo direto** (`kind 0x2 off=0x375`, sem setter). Se o script
mexer nele, mexe no byte e não roda o `func_00342A78`. **[código no tipo do membro; palpite que
o script do herói faz isso]**

### 2.7 Links por instância: `func_002A1FC0` **[código]**

No `func_0029F7F4`, depois do laço de objetos: `F = [C+0xC]`, `n = [F+0x1C]`, registros de 8 B em
`[F+0x18]`: `s16 iObj`, `s16 iGrupo`, `u32 p`, com `p -> {u32 classe, u32 code}`. Para cada um:

```
func_002A1FC0(r3 = C.objs[iObj], r4 = C.grupos[iGrupo], r5 = [p+4] (code), r6 = [p+0] (classe))
  se code: func_000FB9C8(code, obj, grupo, 0)
  se classe: func_00323938 cria outra instância de script com self = obj, func_0004983C empilha em obj+0x10,
             manda 1972 se a classe trata, e solta se só trata 1972
```

**[palpite]**: é o "script do nível" ligado ao herói (o que o brief chama assim). O clone não tem
registro próprio. Para replicar, use o registro cujo `iObj` é o índice do herói 1 (`h1+0x5C`).

### 2.8 `vf9` **[código]**

Slot 9 da vtable do `CHero` (0x8DD9F8) = `CHero::vf9` 0x14D03C: `CStep::vf9` (0x34BA1C ->
`CSo::vf9` e cia.) + `func_0014A3A4`, e o reset do herói `func_0014CF28` (`RESET_SKILLS`
`func_00342140`, `func_0034398C`...). No site roda **depois** do init de script do mesmo objeto. Como
o `SET_ROOT_SKILL` só agenda (`func_002F4B5C`, evento no quadro), o `RESET_SKILLS` do `vf9` ainda vê o
manager sem raiz e não faz nada. Mantenha essa ordem.

---

## 3. O que já é igual (não precisa refazer) **[código]**

| Registro | Onde | Clone já tem? |
|---|---|---|
| `obj+0x14/0x18/0x1C`, lista do pai/mundo (`[Y+0x110]` ou `W+0xEC`) | `func_001B1E4C` | sim |
| Propriedades do registro, instância de script em `obj+0x10`, thunk de física `obj+0x130` | `vf16` | sim |
| Listas por classe e por `data+0x10` em `0xA26C80` (elos `obj+0x38/0x3C` e `obj+0x28/0x2C`) | `CLo::vf6` | sim |
| Entrar no mundo, `0xA331CC` (`obj+0x314`), `0xA331F4` (`mgr+0x1C`), ativação `obj+0x380` | `func_001B0610 -> CSo::vf8 -> CStep::vf17` | sim, **mas com a zona de ~0** |
| Corpo nas 8 listas do mundo (`0xA26C80`) | `CSo::vf17` | sim |
| Grupo (`func_0029FA68`, `func_002A2134`) | por grupo | o `X` é do herói 1, já foi feito |

Navegação/grade espacial própria não aparece nesse caminho. O que é posicional é a ativação (2.4)
e o broadphase do corpo, que o `CXo::set_pos -> vf23 -> CSo::vf23` atualiza. **[código]**

---

## 4. Sequência para completar o clone

Tudo na thread do jogo, no ponto limpo do `puppet_tick`, com `*c` salvo e restaurado a cada chamada
(padrão `make_clone`). Cada função liftada nova precisa de um `coop_call_*` em `main.cpp`
(`work/port`, não mexi). Os que faltam: `func_001B0BCC`, `func_00140C28`, `func_00342A78`,
`func_0014D03C` (ou vcall 9), `func_002A1FC0`, `func_001B1AC8` (destruir).

Opção A (mínima, mantém o `1B2494`):

| # | Chamada | Registradores | Por quê |
|---|---|---|---|
| 0 | `func_001B2494` | `r3 = D = [h1+0x14]`, `r4 = X = [h1+0x18]`, `r5 = Y = [h1+0x1C]` | já existe |
| 1 | `func_004A38E0`; escreve `[0xA011A4] = h1`; `func_004A3770` | `r3 = h2+8, r4 = 0xA011A4`; `r3 = h1+8, r4 = 0xA011A4` | já existe. Ver nota N1 |
| 2 | **não** escrever `h2+0x5C`; **não** escrever `h2+0x375` | — | 2.1, 2.5 |
| 3 | `CXo::set_pos` 0x46C884 + `set_HEADING` 0x46EE28 | `r3 = h2`, `v2 = {x,y,z,1.0}`; `r3 = h2`, `f1 = yaw` | pôr no lugar **antes** da ativação |
| 4 | `func_00140C28` (`vt_008DD3C0::vf5`) | `r3 = h2 + 0x380` | recalcula a zona (`+0x44C`) e o estado (`+0x43C`); se for `4 -> 3`, ele mesmo chama o descongelar completo |
| 5 | se `u8(h2+0x375) != 0`: `func_00342A78` | `r3 = h2` | descongelar completo (caso `0 -> 3` ou zona ainda inativa) |
| 6 | `func_001B0BCC` | `r3 = h2` | init de script do registro (bytecode + evento 1972). Com os guardas G1/G2 ligados |
| 7 | vcall 9 = `func_0014D03C` | `r3 = h2` | confira antes que `[[u32(h2)+0x24]] == 0x14D03C` (OPD) |
| 8 | esperar 2 quadros, ler D-SKILL | — | `SET_ROOT_SKILL` só agenda |
| 9 | se ainda sem raiz: link do herói 1 com `func_002A1FC0` | `r3 = h2`, `r4 = X`, `r5 = [p+4]`, `r6 = [p+0]` do registro com `iObj == h1+0x5C` (2.7) | o "script do nível" |
| 10 | se ainda sem raiz: o `give_clone_skills` de hoje, **sem** a escrita do byte `+0x375` | `r3 = mgr2, r4 = 383, r5 = 0xB4` | último recurso |
| 11 | pad: shadow ou `CPo::vf79(h2, 1)` como hoje | | depois do 6, porque o script pode mexer |

Opção B (mais fiel, mais trabalho): chamar `func_001B23A8(D, X, Y, ctx, 0)` direto com uma entrada
de placement sua em memória de guest livre (o `coop.c` já usa `0x5A000000` para o pad sombra; use
outra área). Monte com `func_0029F3E8(e)` e depois `e+0 = &holder` (`holder = D`), `e+0x10 <- pos`,
`e+0x1C <- h1+0x80`, `e+0x2C <- h1+0x70`, `ctx = {e, W = [[X+0x1C]+0x10], 0, 0}`. Depois `vf6`
(`func_001B15FC`, `r3 = h2`), restaurar o global, `func_001B0610(h2)` e os passos 6..11. Assim o
clone já entra no mundo na posição certa e os passos 3..5 viram conferência. Cuidado com as
janelas de 16 B sobrepostas do `CXo::vf16` (1.3): só funciona limpo se `h1+0x9C == h1+0x80` e
`h1+0x8C == h1+0x70` (ler antes). **[palpite]**

Guardas no passo 6 (e no 9), observadores `ppu_native_register` que **devolvem 1 (pula)** quando
`r3 == h2` e uma flag "init do clone" está ligada:

- **G1** `CPo::vf79` 0x290054 (reivindicar pad): se `r4 == 0`, o script tomaria o pad 0 do herói 1.
- **G2** `CPo::set_PLAYABLE` 0x28F92C: sem consumidor (`CLONE_PROBLEMS.md` 5.2), não precisa.
- Logue também `SET_ROOT_SKILL` 0x4DB6A4 / 0x3421F8 / 0x2F4B5C (já existem no `coop.c`).

**N1** (global do herói durante o passo 6) **[palpite]**: no site, quando o init de script roda, o
global já aponta para o herói novo (o ctor trocou e ninguém devolveu). No clone ele aponta para o
h1. Se o script do herói testar "sou o herói?" pelo global, pode pular a montagem. Primeiro tente
com o global no h1 (mais seguro). Se o D-SKILL não mostrar raiz pendente, repita só o passo 6 com
`[0xA011A4] = h2` (mesma troca fraca do passo 1, ao contrário) e devolva logo depois.

---

## 5. Leituras ao vivo (só leitura, `/proc/<pid>/mem`)

Mesmo mapeamento do `CLONE_SKILLS.md` §7 (`vm_base` = mapeamento de tamanho `0x100010000`).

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
s16 = lambda ea: struct.unpack(">h", rb(ea, 2))[0]
u8  = lambda ea: rb(ea, 1)[0]
f32 = lambda ea: struct.unpack(">f", rb(ea, 4))[0]
for nome, h in (("h1", h1), ("h2", h2)):
    D, X, Y = u32(h + 0x14), u32(h + 0x18), u32(h + 0x1C)
    C = u32(X + 0x1C)
    print(f"{nome} {h:08X} vt={u32(h):08X} D={D:08X} X={X:08X} Y={Y:08X} C={C:08X} W={u32(C+0x10):08X}")
    print(f"  +58..5B={u8(h+0x58)} {u8(h+0x59)} {u8(h+0x5A)} {u8(h+0x5B):02X}  +5C={s32(h+0x5C)}  +60={s32(h+0x60)}  +64={u8(h+0x64)}")
    i = s32(h + 0x5C)
    if i >= 0: print(f"  C.objs[{i}]={u32(u32(C+0x24)+4*i):08X} (deve ser {h:08X})  C.count={u32(C+0x28)}")
    print(f"  script inst +10={u32(h+0x10):08X} classe={u32(u32(h+0x10)+0x10) if u32(h+0x10) else 0:08X}  holder [D+2C]={u32(D+0x2C):08X} code={u32(u32(D+0x2C)+4) if u32(D+0x2C) else 0:08X}")
    print(f"  FROZEN={u8(h+0x375)} +377={u8(h+0x377)}  ativ: vt={u32(h+0x380):08X} idxA331E0={s32(h+0x384)} dono={u32(h+0x38C):08X} "
          f"estado={s32(h+0x43C)} C4={s32(h+0x444)} C8={s32(h+0x448)} CC={s32(h+0x44C)}")
    c = u32(h + 0xF4)
    print(f"  ctrl +F4={c:08X}" + (f" c+8={u32(c+8):08X} c+30={u8(c+0x30)}" if c else ""))
    print(f"  no4F0 +4F0={u32(h+0x4F0):08X} +4F4={u32(h+0x4F4):08X} +4F8={u32(h+0x4F8):08X}")
    mgr = u32(h + 0x378)
    print(f"  mgr={mgr:08X} pend={s32(mgr+0x28)}/{s32(mgr+0x2C)} raiz={u32(mgr+0x34):08X} dono={u32(mgr+0x30):08X}")
    print(f"  pad +2B4={u32(h+0x2B4):08X} joyid={s32(h+0x2BC)}  pos=({f32(h+0x90):.0f},{f32(h+0x94):.0f},{f32(h+0x98):.0f}) w9C={f32(h+0x9C):.3f}")
    print(f"  janelas vf16: +9C==+80? {rb(h+0x9C,4)==rb(h+0x80,4)}  +8C==+70? {rb(h+0x8C,4)==rb(h+0x70,4)}")
print("lista 0xA0A540+0x1D0 cabeça/cauda", f"{u32(0xA0A540+0x1D0):08X} {u32(0xA0A540+0x1D4):08X}")
print("A331E0 count", u32(0xA331E4), " global herói", f"{u32(0xA011A4):08X}", " dono pad0", f"{u32(0xA058D0+0x600):08X}")
# links do arquivo do herói 1 (2.7)
C = u32(u32(h1 + 0x18) + 0x1C); F = u32(C + 0xC); n = u32(F + 0x1C); r = u32(F + 0x18)
for k in range(min(n, 64)):
    io, ig, p = s16(r + 8*k), s16(r + 8*k + 2), u32(r + 8*k + 4)
    if p: print(f"link {k}: iObj={io} iGrupo={ig} classe={u32(p):08X} code={u32(p+4):08X}" + ("  <- h1" if io == s32(h1+0x5C) else ""))
```

Observação: `0xA0A540` e `0x9BD900` são o **valor** carregado do slot de TOC (`lwz r3, slot`
direto em `r3`), ou seja, o endereço do objeto. A cabeça da lista é `u32(0xA0A540+0x1D0)`. O nó
tem os elos em `nó+4` (próximo) e `nó+8` (anterior) (`func_002636CC`). **[código]**

| ID | Ler | Esperado no h1 | Clone antes | Clone depois do passo |
|---|---|---|---|---|
| **D-BASE** | `+0x14/+0x18/+0x1C` | `D`, `X`, `Y` | iguais ao h1 | — |
| **D-5C** | `+0x5C`, `C.objs[h1+0x5C]` | `0`, `== h1` | `-1` | continua `-1` (sempre) |
| **D-5A** | `+0x58/+0x59/+0x5A` | `1/1/0` | `1/1/0`; `+0x5B` qualquer | — |
| **D-ATIV** | `+0x43C`, `+0x44C`, `+0x384`, `+0x375` | estado `3` (ou 1/2), `CC >= 0`, `idx = -1`, `FROZEN = 0` | palpite: `4`, `CC = -1`, `idx >= 0`, `FROZEN = 1` (ou 0 pelo `coop.c`) | passo 4: `3`, `CC` igual ao do h1 se perto, `idx = -1`; passo 5: `FROZEN = 0` |
| **D-CTRL** | `c = [+0xF4]`, `c+0x30`, `c+8` | `c != 0`, `c+0x30 = 1` | palpite: `c+0x30 = 0` | `1` depois do 4/5. **Se for este o caso, é a causa da velocidade zero** |
| **D-4F0** | `+0x4F0..0x4F8` | encadeado (não nulo, ou é a cabeça/cauda da lista) | zero | encadeado |
| **D-SCRIPT** | `+0x10`, classe, `[D+0x2C]`, `code` | inst != 0 (ou já solta) | igual ao h1 | depois do 6, `+0x10` pode virar `[inst+0xC]` se a classe só trata 1972 (igual o h1) |
| **D-SKILL** | `mgr+0x28/+0x2C`, `mgr+0x34` | raiz `CHeroGunSkill` | `-1/-1`, 0 | após 6 (+2 quadros): `383 / 0xB4` pendente ou raiz criada. Se não, ir ao 9 |
| **D-PAD** | `+0x2B4`, `+0x2BC`, `[0xA058D0+0x600]` | pad 0, `0`, `h1+0x2B0` | shadow / `-1` | **inalterado** depois do 6 (senão o G1 falhou) |
| **D-GLOBAL** | `[0xA011A4]` | `h1` | — | `h1` no fim de cada passo |
| **D-JANELA** | `+0x9C == +0x80`, `+0x8C == +0x70` | só importa para a opção B | | |

### D-ORDEM: quem dá a skill ao herói 1 (observador, sem efeito)

Registre observadores que só logam (`return 0`) e filtram por `r3 == g_hero`:

- `0x1B0BCC` / `0x1B0B10` (init de script do registro), `0x2A1FC0` (link), `0x14D03C` (`vf9`),
  `0x140C28` (ativação), `0x342A78` / `0x3423BC` (descongela/congela), mais os que já existem em
  `0x4DB6A4`, `0x3421F8`, `0x2F4B5C`.
- A ordem no log diz se o `SET_ROOT_SKILL` (lr 0xFC0A8) vem depois do `1B0BCC` do h1 ou depois do
  `2A1FC0` dele. No `func_0029F7F4`, todos os `1B0BCC`/`vf9` vêm antes de todos os links. Para
  separar sem ambiguidade, faça `backtrace()` dentro do observador do `0x4DB6A4` (o `coop.c` já faz
  isso no `on_hero_create`): o frame do host mostra `func_001B0B10` ou `func_002A1FC0`.
- O mesmo log mostra se o h1 passa por `3423BC -> 342A78` (o palpite do 2.4) e quando.

---

## 6. Tabela de confiança

| Afirmação | Status |
|---|---|
| `obj+0x5C` = índice no container (`func_002A06C8`), `-1` no ctor, zerado no `CLo::vf19 -> func_0029FD28` | código |
| `X+0x1C` = container, `C+0x24` objetos, `C+0x14` grupos, `C+0xC` arquivo, `C+0x10` mundo | código (`func_002A1398`, `func_002A0170`, `func_0029FAFC`) |
| Array `C+0x24` sem checagem de capacidade | código |
| `obj+0x5A` = trava do UNSPAWN (`func_001B1AC8`); `+0x5B` sem escritor em `CLo` | código (índice por deslocamento; escrita por `stw` em +0x58 não aparece no `CLo`) |
| Site: `func_0029FE10 -> func_0029F7F4`: `1B0BCC` + vcall 9 por objeto, depois links `2A1FC0` | código |
| `func_001B2494` não roda `1B0BCC`, `vf9` nem links | código |
| `1B0B10`: bytecode via `FB9C8` + evento 1972 + solta instância se só trata 1972 | código |
| `lr 0xFC0A8` está dentro do `FB9C8` | código |
| `SET_ROOT_SKILL` do h1 vem do `1B0BCC` ou do link | palpite (D-ORDEM) |
| `CStep::CStep` grava `FROZEN = 1`; ativação em `obj+0x380` congela/descongela por zona | código |
| Zona da ativação é lida da posição no `CStep::vf17` | código |
| Clone fica com zona errada por entrar no mundo em ~0 | palpite forte (D-ATIV) |
| `func_00342A78` faz mais que o byte (`obj+0xF4`, `0x9BD900`, `0xA0A540`, `obj+0x14F0`) | código |
| Controlador `obj+0xF4` desligado = velocidade zero | palpite (D-CTRL) |
| `ctx[4]` diferente é inofensivo | palpite (nenhum leitor achado na cadeia `vf16`) |
| Física, listas por classe, arrays de update iguais nos dois caminhos | código |
| Script do herói pode reivindicar pad 0 | palpite (G1 cobre) |
| N1: o script testa o global do herói | palpite |

## 7. Lacunas

1. Conteúdo do bytecode `[[D+0x2C]+4]` e do link do h1 (dados do disco, não do EBOOT). O formato
   do `FB9C8`: opcode no byte 0 da palavra alinhada (14, 19, 23, 24, 26, 0x9A/0x9B...), membro em
   `op+4`, OPD do setter em `[[op+4]+4]`. Não decodifiquei.
2. O nome do evento 1972 (passa por `func_004CFC34`; palpite: "criado").
3. O que é exatamente `[0xA01300]` (mapa de bits de zonas), `0x9BD900` e `0xA0A540+0x1D0`.
4. Se `func_00042D24` é idempotente (o `CSo::vf17` também chama via `func_0030B2C4`). Se não for,
   o passo 5 pode registrar o clone duas vezes em `0x9BD900`. Compare a contagem antes/depois.
