# Clone do Cole: o que `set_pos` faz de verdade, qual é o teleporte "oficial" e como seguir sem brigar com o jogo

Análise estática do `EBOOT.elf` (BCUS98125 01.00), via `who.py -d` e leitura de `work/port/coop.c`.
**Nada foi rodado.** Endereços são de guest. Código liftado não é copiado: só endereço e paráfrase.

Legenda:

- **[código]** = li a instrução (disassembly).
- **[coop.c]** = li o código do port.
- **[palpite]** = hipótese; sempre vem com um teste na seção 7.

Convenção PPU: `r3` = this/obj, `r4..` = argumentos inteiros/ponteiros, `v2`, `v3` = vetores (1º e 2º
argumento vetorial), `f1` = 1º float. Vetor no `ppu_context`: `vr[n]` guarda os 16 bytes em ordem de
memória, ou seja, **cada lane é um float big-endian** (lane 0 = bytes 0..3 = x). É exatamente o que o
`puppet_tick` faz com `tp->vr[2]`.

---

## 0. Resumo (leia isso se tiver pressa)

1. **`set_pos` é só "mover a transformação".** Ele soma um delta em `obj+0x90`, manda o objeto
   recalcular as matrizes das juntas, copia essas matrizes para as formas de colisão e
   avisa o corpo. **Não zera velocidade, não solta o objeto de chão, não reinicia o filtro
   de orientação do `CStep`, não toca nas skills.** **[código]**
2. **O teleporte "de verdade" do jogo** (o que o script chama quando faz warp, respawn,
   etc.) é `CXo::MATCH_POSITION_AND_ROTATION` (0x4E1DF4) = `set_pos` + `set_EULER` + **método
   virtual 24** (`vf24`, "fui teletransportado"). No `CHero` o `vf24` é `CStep::vf24` (0x34B918) **mais
   `RESET_SKILLS`** (0x342140). Existe a versão sem o reset: `CHero::MATCH_POS_AND_ROT_NO_SKILL_RESET`
   (0x4DD074 -> 0x14A868). **[código]**
3. **O que o `vf24` faz e o `set_pos` não faz**: zera `VELOCITY` e `ANGULAR_VELOCITY`, solta
   `PREVIOUS_GROUND_OBJECT` (`obj+0x450`), limpa uma referência fraca em `obj+0x534`, reinicia o estado
   de orientação do `CStep` (`obj+0x334`, matriz em `obj+0x2D0`) e invalida dois ids em `obj+0x120/0x124`.
   Chamar só `set_pos` + `set_HEADING` num `CHero` com skills ativas deixa esse estado velho:
   é a causa mais plausível de "glitch" no instante da correção. **[código]** nos efeitos, **[palpite]** no
   quanto cada um pesa.
4. **Não achei nenhum lugar onde um passo de física "puxe o personagem de volta"** depois do
   `set_pos`: as formas de colisão do `CStep` são *derivadas* das matrizes das juntas
   (função 0x27FF68), não há posição física separada. O que briga com o `set_pos` são **as skills de
   locomoção do próprio clone** (stick da shadow pad + root motion), não o solver. **[código]** para a
   derivação, **[palpite]** para "o resto não briga".
5. **O pop atual vem do desenho da correção, não do `set_pos` em si**: com a shadow pad o clone
   anda sozinho, e a cada 100 ms, se o erro passa de 150 unidades (1,5 m), o `puppet_tick` dá um
   `set_pos` seco no meio de uma animação de corrida. Isso é um salto de até 1,5 m + velocidade e orientação
   velhas. **[coop.c]**
6. **Receita de snap (uma chamada lógica):** `set_pos` -> `set_HEADING` -> `CStep::vf24` (0x34B918, `r3 = obj`) -> (opcional) `SNAP_TO_GROUND` (0x4DC1C4).
   **Seguimento contínuo:** não teleportar; fechar a malha pelo *stick* da shadow pad usando o erro de posição
   (seção 5).

---

## 1. O que `set_pos` faz, passo a passo **[código]**

`CXo::set_pos` (0x46C884): `r3 = obj`, `v2 = posição de mundo (x, y, z, w)`. Retorno: nada.

| Passo | Endereço | O que acontece |
|---|---|---|
| 1 | 0x46C8B0 | lê o byte `obj+0x64` (tem pai?) e `obj+0x1C` (ponteiro do pai). Com pai, pega a matriz da junta do pai em `*(pai+0xF8) + ((obj+0x60)+1)*64` (64 B, 4 linhas); sem pai, usa identidade |
| 2 | 0x46C974 | `get_pos(obj)` (0x46B568) devolve a posição **atual de mundo** em `v2` |
| 3 | 0x46C97C | `delta = nova - atual` (`vsubfp`, as 4 lanes, **incluindo w**) |
| 4 | 0x46C984 | `func_0046C748(0, matriz do pai, delta)`: leva o delta de mundo para o espaço local do pai (só rotação, w mascarado). Sem pai, delta fica igual |
| 5 | 0x46C998 | `obj+0x90 += delta` (`vaddfp`). **Posição local = vec4 em `obj+0x90`** |
| 6 | 0x46C9B4 | chama o **virtual 23** do objeto (`obj->vtable+0x5C`): para `CHero` é `CSo::vf23` (0x30D3DC) |

Consequências:

- Para um clone sem pai, `obj+0x90` passa a valer exatamente a posição pedida (se `w` pedido = `w` atual).
  Passe `w = 1.0` como o `coop.c` já faz; `w` diferente do atual acumula na lane w.
- Ele é **relativo ao `get_pos`**: se o `get_pos` devolver algo diferente de `obj+0x90` (pai
  ativo, por exemplo), o resultado ainda é consistente, porque o delta é aplicado em espaço local.

### 1.1 Cadeia do virtual 23 (`CSo::vf23`, 0x30D3DC) **[código]**

1. `CXoSolve::vf23` (0x46940C) -> **virtual 38** (`CSo::vf38`, 0x30F694) -> `CXoSolve::vf38` (0x46944C) -> virtual 42
   (0x46BB94, recalcula as matrizes das juntas a partir de pos/quat) -> virtual 72 (0x312DEC) -> percorre a lista de
   filhos em `obj+0x110` chamando o virtual 4 de cada um. **[palpite]** no detalhe de cada slot; **[código]** na cadeia de chamadas.
2. Se o byte `obj+0x59 != 0` (objeto **no mundo**): `func_0027FF68(obj+0x130)` copia as matrizes das juntas
   para as **formas de colisão**: pega o array em `*(thunk+4)` (contagem `u16` em `+0xA`, itens de 64 B a partir
   de `+0x10`) e, para cada item `i`, copia a matriz de junta `idx[i]` (lista de índices em `SSoData+0xBC`, base das
   matrizes em `obj+0xF8`, `(idx+1)*64`). Também grava `thunk+0x18 = obj+0xF0` (carimbo de quadro).
3. Cauda: `func_0030C060(obj)`: se `*(obj+0x138)` (corpo) ainda aponta de volta para `obj+0x130`, chama
   `func_0027DD3C(corpo)`. Essa função só age se **`corpo+4 == 6`**: zera `corpo+0x78`, reenfileira o corpo na lista do mundo
   (`func_0027DC2C` -> `func_0027DA84`) e chama o virtual 37 do dono com `r4 = 1`. **[código]** O que o
   "6" significa (tipo cinemático? ativo?) **[palpite]**; leia `corpo+4` do clone (seção 7, L5).

**Resposta à hipótese do enunciado:** não é "só o visual". O `set_pos` move a matriz das
juntas **e** as formas de colisão **e** reenfileira o corpo, desde que `obj+0x59 != 0`. Fora do mundo
(`+0x59 == 0`), só a transformação muda, e as formas ficam velhas até o objeto entrar. Se `corpo+4 != 6`
o reenfileiramento do corpo não roda: nesse caso o corpo fica na lista antiga e a consulta
espacial pode ver o clone no lugar antigo. **[palpite]**, teste L5/L6.

### 1.2 `set_HEADING` (0x46EE28) **[código]**

`r3 = obj`, **`f1` = ângulo (float, radianos)**. Monta uma rotação com `func_004A6D24` (segundo ângulo,
`f2`, fixo em 0.0 pela constante em 0x949944), compõe com a rotação do pai (`func_0046E804`), grava o quaternion
em `obj+0x80` e chama o virtual 23 de novo (mesma cadeia acima). Rotação em torno do eixo vertical (z).
Onde o "zero" aponta: **[palpite]**, por isso o `PS3RECOMP_COOP_YAW_DEG` do port.
`set_EULER` (0x46F014) pega `v2 = (rx, ry, rz)` em **radianos** (`set_EULER_DEGREES` 0x46F0F4 multiplica por
0.017453 = constante em 0x9499C8). A ordem dos eixos do `set_EULER` é **[palpite]** (provável z = yaw).

---

## 2. Quem é o teleporte "de verdade" **[código]** (uso real em missão: **[palpite]**)

| Função | Endereço | Assinatura (registradores) | O que faz |
|---|---|---|---|
| `CXo::set_pos` | 0x46C884 | `r3=obj, v2=pos` | só move a transformação (seção 1) |
| `CXo::set_HEADING` | 0x46EE28 | `r3=obj, f1=yaw rad` | só gira |
| **`CXo::MATCH_POSITION_AND_ROTATION`** | **0x4E1DF4** | `r3=obj, r4=ptr guest` para 32 B: `+0x00` vec4 pos, `+0x10` vec4 euler (rad). Carrega com `lvx` -> **ptr alinhado em 16** | tail para `func_0046F064(obj, v2=pos, v3=euler)` = `set_pos` + `set_EULER` + se `get_IS_IN_WORLD(obj)`: **virtual 24** |
| `CHero::vf24` | 0x14B370 (slot 24 de `CHero`) | `r3=obj` | `CStep::vf24` + `RESET_SKILLS` (0x342140) |
| `CStep::vf24` | 0x34B918 | `r3=obj` | o "reset de teleporte" (seção 3) |
| **`CHero::MATCH_POS_AND_ROT_NO_SKILL_RESET`** | **0x4DD074** | `r3=obj, r4=ptr` (mesmo struct de 32 B) | tail para `func_0014A868(obj, v2=pos, v3=euler)` = `set_pos` + `set_EULER` + se no mundo, **`CStep::vf24` chamado direto** (sem `RESET_SKILLS`) |
| `CSo::SNAP_TO_GROUND` | 0x4DC1C4 | `r3=obj` | virtual 59 = `CStep::vf59` (0x3458C4), seção 6 |
| `CStep::TELEPORT` | 0x4DEA70 | `r3=obj, r4=ptr args, r5=máscara de quais args vieram` | **não move nada direto**: cria/ativa uma **skill `CTeleportSkill` (classe 405)** no `CSkillManager` (`obj+0x378`) via `func_002FB82C`. Args em `r4`: `+0x00` vec4 destino, `+0x10` int (padrão -1; vai para `skill+0xD0`), `+0x14` float (padrão 0; `skill+0xD4`), `+0x18` int, `+0x1C` ref de objeto (quadro de referência), `+0x20` byte (`skill+0xE5`). Bits de `r5`: 0x1 pos, 0x2, 0x4, 0x8, 0x10, 0x20 (bit ausente = valor padrão) |
| `CTeleportSkill` (405) | vf5 0x37D284, vf6 0x37D178 | skill | no fim (`vf6`) faz `set_pos(owner, destino convertido por func_0046F3F4)` + `func_001B0610(owner)`; usa `5DA930` e `34B4B0` (pedaços do `vf24`). É teleporte **com animação / tempo de viagem** (`TRAVEL_TIME`, `DELAY_AFTER_TELEPORT`), usado por `CFollowHeroTactic.TELEPORT_TARGET` (companheiro que alcança o herói) |
| `CHeroTeleportSkill` | `SET_TARGET_POSITION` 0x4D93D8 | `r3=skill, v2=alvo` -> grava `skill+0x40` | **[palpite]**: é o *poder/dash* de teletransporte do herói (a skill ticka em `vf8` 0x1524D0 e move por `func_00024AD4`, sem `set_pos`). **Não é warp**; não usar |
| `CStep::MOVE_TO` | 0x4DEDCC | `r3=obj, r4=ptr args` | monta skill de ir até o ponto (`func_002FBD24`), anda com animação |

Conclusão: **o warp de script é `MATCH_POSITION_AND_ROTATION` (virtual 24) ou a variante `NO_SKILL_RESET` para `CHero`.**
`CStep::TELEPORT` é o teleporte animado de IA. `RESPAWN_CHECKPOINT` é propriedade de `CMission` (script), não
achei função nativa que posicione o herói: os chamadores nativos de `func_0046F064` são
`0x2CB200, 0x366D00, 0x399A0C, 0x3BC24C` e o wrapper 0x4E1DF4 (entrada de script, sem chamador nativo); o resto vem de script. **[palpite]** sobre
respawn/checkpoint usarem `MATCH_POSITION_AND_ROTATION`.

---

## 3. `CStep::vf24` (0x34B918): o que ele reinicia **[código]** (significado **[palpite]**)

Em ordem, com `r3 = obj`:

1. `CSo::vf24` (0x314B2C): `CXo::vf23` (vazio) e, a menos que o byte global `[0xA08F94]` seja diferente de zero
   (aí chama `func_00314668`), `func_0002EE50(*(obj+0x190))` e `func_000A7F94(*(obj+0x1BC))` se não nulos
   (notifica dois sub-objetos); cauda `func_0030ABF4`: **`obj+0x120 = -1` e `obj+0x124 = -1`** (ids de cache invalidados,
   **[palpite]** cache de contato/sala).
2. Lê a **primeira linha da matriz em `obj+0xB0`** (lanes 0 e 1) e chama `func_005DA930(f1 = lane 1, f2 = lane 0)`.
   **[palpite]**: calcula o ângulo de orientação atual (é um `atan2`/quantização).
3. `func_0034B4B0(obj)`: se o byte `obj+0x330 == 0`, grava o ângulo em `obj+0x334` e **reconstrói uma
   matriz de rotação em `obj+0x2D0..0x30F`** a partir de `obj+0x33C`. **[palpite]**: é o filtro de suavização da
   orientação do personagem; sem este reset ele devolve a orientação *antiga* depois do teleporte.
4. `func_0027AA94(obj+0x4F0)`: solta a referência fraca em `obj+0x534` (a mesma de `SET_OBS_IGNORE`) e limpa `obj+0x514`.
5. `func_00140E8C(obj+0x380)`: solta a referência fraca em **`obj+0x450` = `PREVIOUS_GROUND_OBJECT`**, grava
   `obj+0x448 = -1` e `obj+0x44C = func_0013F93C(...)`, termina em `func_00140A68`. **[palpite]** no resto.
6. **virtual 30 com `v2 = 0`**: `CSo::vf30` (0x30C11C) -> `CXoSolve::vf30` (0x46DD20) = **`set_VELOCITY` (mundo)**. Escreve o
   vetor (convertido para o espaço local do pai por `func_0046C748`) em `*(obj+0xF4) + 0x10`. Vetor abaixo de um limiar
   `[0x949A00]` é gravado como zero; acima, chama o virtual 37 e grava. Termina em `func_0030C060` (avisa o corpo).
7. **virtual 31 com `v2 = 0`**: `CSo::vf31` (0x30C0B4) -> `CXoSolve::vf31` (0x46D6BC) = `set_ANGULAR_VELOCITY`, grava em
   `*(obj+0xF4) + 0x20`.

`obj+0xF4` é o bloco de movimento (criado sob demanda por `func_005FD5F4`); `+0x10` = velocidade linear, `+0x20` = angular.
`CXo::get_VELOCITY` = 0x46B728 lê de lá.

**`CHero::vf24` ainda chama `RESET_SKILLS` (0x342140)**, que esvazia a árvore de skills (`mgr = *(obj+0x378)`: `+0x28`
= skill raiz, `+0x34` = primeira filha; ver CLONE_PROBLEMS seção 2.2). O `CHero::vf9` (init) usa a mesma função e
depois o script reconstrói a árvore. **Para o clone isso é perigoso**: se o script do herói não reconstruir a árvore
no clone, o clone fica sem locomoção (parado, sem reagir à shadow pad). Por isso a receita usa `CStep::vf24` direto
(0x34B918) ou `NO_SKILL_RESET`, **não** o virtual 24 do `CHero`. **[palpite]** sobre "reconstrói ou não": teste L8.

---

## 4. Como o controlador reage a ser deslocado por script

- **Física não "devolve" a posição.** A posição do `CStep` vive em `obj+0x90`; as formas de colisão são cópias
  das matrizes de junta (seção 1.1). Não achei escrita de volta do corpo para `obj+0x90` na cadeia `set_pos`/`vf23`/`vf24`.
  Caveat: não li o consumidor das listas de corpos do mundo (base `0xA26C80`), então um empurrão do solver
  contra outro corpo (clone dentro do herói) segue **[palpite]**.
- **Quem pode brigar**: (a) as skills de locomoção do clone (lêem a shadow pad e andam); (b) o root motion da animação
  (`func_0034A240`, chamada por `CStep::vf83` 0x34CFFC a cada quadro, mexe nas matrizes das juntas e na posição); (c) o
  filtro de orientação (`obj+0x334`, `obj+0x2D0`); (d) o chão: `CGroundSkill` consulta o chão a partir da posição atual a cada quadro.
  Nenhum guarda "posição do quadro anterior" que eu tenha visto, então um `set_pos` isolado **não** é desfeito no quadro seguinte,
  mas o *estado* (velocidade, objeto de chão anterior, orientação filtrada) fica inconsistente por alguns quadros. **[palpite]**
- **Existe "reset de velocidade/acordar"?** Sim, são os virtuais 30/31 com vetor zero e `func_0030C060` (que reenfileira o corpo
  quando `corpo+4 == 6`). Tudo isso vem embutido no `CStep::vf24`; não há chamada separada de "wake" no `set_pos`.
- **A velocidade do `CXo` é saída, não entrada, para personagem** (**[palpite]**): escrever `VELOCITY` num `CStep` com skills
  provavelmente é sobrescrito pela skill no quadro seguinte (quem integra o movimento é a skill/root motion). Não é um
  canal de controle confiável. O canal de controle do herói é o **pad** (`pad+4/+8` = stick, `pad+0xC` = magnitude no port),
  que a shadow pad já usa.

### 4.1 Por que o clone "desliza em pose congelada" / "teleporta perto" (estado atual do port) **[coop.c]**

- Modo clone: `clone_motion` escreve o stick a cada quadro (60 Hz); o clone anda de verdade com animação.
- `puppet_tick` (100 ms): se `|alvo - clone| >= 150` faz `set_pos` + `set_HEADING` secos. O `set_pos` desloca as matrizes
  das juntas **durante uma animação de corrida** sem zerar velocidade nem objeto de chão; o root motion continua no
  quadro seguinte a partir da pose antiga, e a orientação filtrada ainda aponta para o rumo antigo: dá pop e rotação
  errada.
- A velocidade do alvo é calculada sobre um histórico de ~100 ms; com pacotes de 16 ms e jitter de rede o stick oscila e o
  erro cresce, então a correção de 150 u dispara repetidamente (o "vai e volta" perto do jogador local: o erro também
  inclui o desvio de câmera `g_cam_off`, que só calibra quando o herói local anda).
- A guarda de 2 m já não existe no modo clone (`!g_clone_mode`), então "teleportar perto" agora é a correção de 150 u + o
  estado velho, não o antigo `hero.x + 200`.

---

## 5. Receitas

### 5.1 Colocar um `CHero` em posição + heading numa chamada lógica (snap)

Três chamadas, sempre na thread do jogo, no ponto limpo do laço (mesmo padrão do `coop.c`: salvar `*c`, preencher, chamar, restaurar `*c`),
**e só se o objeto já está no mundo** (`get_IS_IN_WORLD` 0x1B016C, `r3 = obj`, retorna byte em `r3`):

```
1. set_pos          0x46C884   r3 = clone, vr[2] = (x, y, z, 1.0)   lanes big-endian
2. set_HEADING      0x46EE28   r3 = clone, fpr[1] = yaw (radianos)
3. CStep::vf24      0x34B918   r3 = clone                          (nada mais)
```

Alternativa de uma chamada com *wrapper* só do `CHero`: `func_0014A868` (0x14A868), `r3 = clone, vr[2] = pos, vr[3] = euler (rx, ry, rz) radianos`:
faz exatamente 1 + (set_EULER no lugar de set_HEADING) + 3. Ou a entrada de script `CHero::MATCH_POS_AND_ROT_NO_SKILL_RESET` (0x4DD074),
`r4` = ponteiro guest alinhado em 16 para `{ vec4 pos; vec4 euler }` (use um scratch guest como o `SHADOW_PAD`).
Todas precisam de um `coop_call_*` em `main.cpp` (as funções liftadas têm ligação C++), como o `coop_call_set_pos`.

Ordem importa: `set_pos` e `set_HEADING` **antes** do `vf24`, porque o `vf24` lê a matriz em `obj+0xB0` (já atualizada pelas
duas) para reiniciar o filtro de orientação. **[código]** na ordem de leitura, **[palpite]** no efeito.

Se depois de uma dessas o clone perder a locomoção (stick da shadow pad não mexe mais): confirme com L8 se a árvore de skills foi
esvaziada. Se foi, é sinal de que o `vf24` virtual do `CHero` (com `RESET_SKILLS`) rodou por outro caminho; use só `0x34B918`.

### 5.2 Seguimento contínuo sem snap (o que eu faria)

1. **Nunca teleportar para erro pequeno ou médio.** Corrigir pelo stick: erro `e = alvo - clone` (em mundo, plano xy); direção
   do stick = `atan2(e) - g_cam_off` (já existe); magnitude = `clamp(|e| / R, 0.25, 1)` em vez de `velocidade_remota / 700`.
   Com o erro no laço, o clone alcança o remoto em vez de só imitar a velocidade dele (imitar a velocidade integra o erro e nunca converge).
2. **Alvo no passado**: usar a posição remota interpolada ~100 ms atrás (buffer de pacotes) mais velocidade estimada para
   prever; isso tira o jitter de pacote do stick.
3. **Zona morta**: `|e| < 40` u -> stick 0 (idle) em vez de ficar corrigindo.
4. **Snap** (5.1) só se `|e| > R_snap` (sugestão 800 u = 8 m, ~1 s de corrida do herói a ~800 u/s, valor medido no PROBE) ou se o clone
   está num estado em que a skill não segue o stick (queda, cutscene, interior diferente). **[palpite]** nos limiares.
5. **Puxão suave opcional** (se o stick não alcançar): a cada quadro, `set_pos(clone, clone + 0.1 * e_xy)` com `z` intocado
   (sem `vf24`). Cada chamada refaz a cadeia de matrizes/formas (seção 1.1), então teste o custo antes de ligar em 60 Hz. **[palpite]**
6. Rodar `set_pos`/snap a cada quadro **dentro do mesmo gancho** em que o stick é escrito (60 Hz, já é `puppet_tick`), não só a 100 ms: a
   granularidade de 100 ms é o que deixa o movimento serrilhado.

`VELOCITY` (virtual 30, 0x30C11C, `r3 = obj, v2 = vel mundo`) **não** é recomendado como canal de controle (seção 4).
`CStep::TELEPORT` e `CHeroTeleportSkill` também não: o primeiro tem tempo de viagem e animação, o segundo é um poder.

---

## 6. Chão e `z` depois do teleporte

- **O que roda sozinho**: o `vf24` só *solta* o objeto de chão anterior (`obj+0x450`). Quem repõe o chão é a skill de chão no quadro
  seguinte, **a partir do `z` que você gravou**. Não achei "grudar na navmesh" automático no `set_pos`. **[código]** no que o `vf24` faz,
  **[palpite]** no "o quadro seguinte repõe".
- **`CSo::SNAP_TO_GROUND`** (0x4DC1C4 -> virtual 59 = `CStep::vf59`, 0x3458C4, `r3 = obj`, sem outros argumentos): lança um raio com
  `func_00287224(mundo = [0xA332C0], origem = posição da junta raiz em *(obj+0xF8)+0x70, direção/alcance = constante vec4 em 0x6F1810 = (-500, 200, 0, 0))` e,
  se acertar, reescreve o `z` de `obj` com o `z` do ponto de impacto (via `set_pos`, com um offset em `*(obj+0x14)+0x260`).
  **[código]** nas constantes e na estrutura; **[palpite]** no significado das lanes (parece: 500 u para baixo, 200 u para cima, em centímetros).
  Retorno: nada visível; se o raio falha, **não move**.
- **O `z` do remoto**: o mundo do jogo é um único sistema de coordenadas (a posição do herói bate com o `z` do chão nas duas máquinas se
  estiverem na mesma área). `z` diferente entre máquinas só deveria acontecer se as duas estão em instâncias diferentes (missão,
  interior, save diferente) **[palpite]**. Receita:
  1. Snap: `x, y` do remoto; `z = remoto.z + 20` (um pouco acima, para não nascer enterrado).
  2. Chamar `SNAP_TO_GROUND`. Se o `z` mudou, ok.
  3. Se o remoto está **longe do herói local** (a colisão do mundo não está carregada lá), o raio falha e o clone cai: não teleportar
     para além do raio de streaming; estacionar/ocultar o clone em vez disso. Limite real do streaming: **não medido**, ver L10.
  4. Enviar `z` do remoto e um id de área/instância no pacote (hoje o pacote só leva x, y, z): sem isso, o port não distingue "mesmo mundo, z
     diferente" de "mundo diferente".

---

## 7. Correções ranqueadas

| # | Correção | Custo | Risco | Valida com |
|---|---|---|---|---|
| 1 | Trocar o `set_pos` seco por **snap completo** (5.1: `set_pos` + `set_HEADING` + `0x34B918`) nos casos em que ele hoje roda | baixo (1 wrapper novo) | baixo | L1..L4 antes/depois |
| 2 | Fechar a malha no **stick** usando erro de posição (5.2 itens 1-3) e subir o limiar de snap de 150 u para ~800 u | médio | baixo (reversível por env) | pop deixa de aparecer; erro médio < 50 u |
| 3 | Rodar a lógica de seguimento a 60 Hz, alvo interpolado ~100 ms atrás | baixo | baixo | amostra L12 sem serrilhado |
| 4 | Após snap, `SNAP_TO_GROUND` quando o ponto está perto do herói local; fora disso, estacionar | médio | médio (raio falha) | L9, L10 |
| 5 | Mandar `z` + id de área no pacote e usar o `z` do remoto só dentro da mesma área | médio | baixo | duas máquinas, mesma e outra área |
| 6 | Puxão suave por `set_pos` (5.2 item 5) se o stick não convergir | baixo | médio (custo por quadro) | tempo de quadro |
| 7 | (último recurso) `MATCH_POS_AND_ROT_NO_SKILL_RESET` via ponteiro scratch | baixo | baixo | idêntico ao #1 |

**Não fazer**: chamar o virtual 24 do `CHero` (reseta a árvore de skills); `CStep::TELEPORT` (skill com animação e tempo de viagem);
`CHeroTeleportSkill`; escrever `VELOCITY`/`obj+0x90` na mão (pula a cadeia de matrizes/formas); `set_pos` em objeto fora do
mundo (`obj+0x59 == 0`, o port já espera 30 s por isso).

---

## 8. Leituras ao vivo (só leitura) para confirmar

Mapeamento: o processo mapeia o espaço de guest inteiro de forma plana (`VM_SIZE = 0x100010000`, `main.cpp:190`). Achar `vm_base`:
a linha de `/proc/<pid>/maps` cujo tamanho (fim - início) é `0x100010000`. Endereço guest `ea` está em `vm_base + ea`, **big-endian**.
Script de apoio (não mexe no processo; lê `/proc/<pid>/mem`):

```python
import struct, sys
pid = int(sys.argv[1]); base = None
for l in open(f"/proc/{pid}/maps"):
    a, b = l.split()[0].split("-")
    if int(b, 16) - int(a, 16) == 0x100010000: base = int(a, 16); break
m = open(f"/proc/{pid}/mem", "rb", 0)
def rb(ea, n): m.seek(base + ea); return m.read(n)
u32 = lambda ea: struct.unpack(">I", rb(ea, 4))[0]
f32 = lambda ea: struct.unpack(">f", rb(ea, 4))[0]
v4  = lambda ea: struct.unpack(">4f", rb(ea, 16))
```

`h1` = herói local, `h2` = clone (o `coop.c` loga os dois; `0xA011A4` guarda o herói global). Leituras:

| ID | Ler | Esperado / interpretação |
|---|---|---|
| L1 | `v4(h2+0x90)` e, no mesmo quadro, `v4(u32(h2+0xF8)+0x70)` (translação da junta 0) | iguais (ou o mesmo + offset fixo de pé): se **diferem** logo após um `set_pos`, as matrizes não foram refeitas |
| L2 | `u8(h2+0x59)` | `!= 0` no mundo. `0` = `set_pos` só mexeu na transformação |
| L3 | `p = u32(h2+0x134)`; `u16(p+0xA)` (nº de formas) e `v4(p+0x10+64*i+0x30)` (translação da forma i) | deve acompanhar L1 a cada `set_pos`. Se a forma fica no lugar antigo, o problema é a cópia 0x27FF68 |
| L4 | `u32(h2+0x130+0x18)` vs `u32(h2+0xF0)` | iguais depois da cópia (carimbo de quadro) |
| L5 | `b = u32(h2+0x138)`; `u32(b+4)` (tipo), `u8(b+0x78)`, `u32(b)` (deve ser `h2+0x130`) | tipo `== 6` -> o reenfileiramento do corpo roda no `set_pos`. Outro valor -> não roda |
| L6 | o mesmo L5 para `h1` e para 2 NPCs | comparar: se `h1` tem tipo 6 e o clone não, o clone é tratado como corpo diferente |
| L7 | `m = u32(h2+0xF4)`; `v4(m+0x10)` (vel linear), `v4(m+0x20)` (angular) | sem `vf24`, a velocidade fica com o valor da corrida logo após o snap; com `0x34B918` vai a zero |
| L8 | `mgr = u32(h2+0x378)`; `u32(mgr+0x28)` (raiz, `0xFFFFFFFF` = nenhuma), `u32(mgr+0x34)` (filhas) | antes/depois de um snap: se virar `-1/0`, `RESET_SKILLS` rodou (virtual 24 do `CHero`) |
| L9 | `u32(h2+0x450)`, `u32(h2+0x390)` | `PREVIOUS_GROUND_OBJECT` e objeto de chão: depois do snap o `0x450` deve ir a 0 e o `0x390` voltar em 1-2 quadros. Se o `0x390` fica 0 por > 5 quadros, o chão não achou colisão (seção 6.3) |
| L10 | `v4(h2+0x90)[2]` por 2 s depois de um snap longe do herói local | `z` caindo continuamente = sem colisão carregada lá |
| L11 | `f32(h2+0x334)`, `u8(h2+0x330)`, `v4(h2+0xB0)` | ângulo do filtro de orientação; depois de `set_HEADING` + `vf24` deve bater com `atan2(lane1, lane0)` da linha em `+0xB0` (pode ser `atan2` com sinal trocado) |
| L12 | amostrar `v4(h2+0x90)` a 120 Hz por 10 s correndo em linha reta | serrilhado de 100 ms = correção em passos; saltos > 100 u entre amostras = snaps; a distância entre saltos mede o passo real do `puppet_tick` |
| L13 | amostrar `v4(h1+0x90)` e `v4(h2+0x90)`, calcular `|h1-h2|` | quando `< 150`, o clone e o herói local estão perto: ver se L12 mostra o pop nesse intervalo (pista de que é o limiar, não o solver) |

Teste A/B mínimo (um jogador parado, o outro andando em círculo a 1 m): (1) baseline; (2) limiar de 150 u -> 800 u (só `coop.c`); (3) snap completo.
Critério: nenhum salto de `h2` maior que a distância que o remoto andou no intervalo (L12/L13).

---

## 9. Lacunas (o que ainda não sei)

1. O consumidor das listas de corpos do mundo (base `0xA26C80`) e o significado de `corpo+4 == 6`: define se o corpo do clone é
   reenfileirado pelo `set_pos` (L5).
2. Se o script do herói reconstrói a árvore de skills do clone depois de `RESET_SKILLS` (L8).
3. O significado exato de `func_005DA930` / `func_0034B4B0` / `obj+0x334` (suposto filtro de orientação) e de `obj+0x120/0x124` (L11).
4. Quem integra o movimento de um `CStep` por quadro (skill de chão vs root motion `func_0034A240`): não rastreei o laço completo.
5. Se `SNAP_TO_GROUND` usa `-500/+200` como deslocamentos de raio (constante em 0x6F1810) e qual é o offset de `data+0x260`.
6. Raio de streaming/colisão carregada em volta do herói local (L10).
7. Uso real de `MATCH_POSITION_AND_ROTATION` por scripts de respawn/checkpoint (chamador é script, não nativo).
