# Clone troca para `CBalancedRunSkill` mas não sai do lugar: como o stick vira deslocamento

Estático. Só leitura do `EBOOT.elf` (BCUS98125 01.00) com `work/tools/re/who.py -d`, `symbols.json`,
`index.json` e leitura das vtables direto do ELF. **Nada foi rodado, nenhum processo tocado.** Endereços
de guest (PPU), `r3` = this, big-endian. Código liftado não copiado: só endereço e paráfrase.
Complementa `CLONE_SKILLS.md`, `CLONE_MOTION.md`, `CLONE_TELEPORT.md`, `HERO_LOADER.md`.

Legenda: **[código]** = li a instrução/o dado; **[palpite]** = hipótese (sempre com leitura que testa);
**[lacuna]** = não achei / não abri.

---

## 0. Resumo

1. **Correção de doc antigo [código]:** `CBalancedRunSkill` **é** a locomoção de chão do herói (filha da
   `CHeroGunSkill`), não a corda-bamba. O stick é lido em `func_0016C38C`, chamada só por
   `CHeroGunSkill::vf8` (0x1768B8). `CLONE_MOTION.md` §3 e `CLONE_SKILLS.md` §2.3 estão errados nisso.
2. **A corrida é velocidade explícita, não root motion [código].** A gun skill calcula uma velocidade
   desejada (stick + `VIEW` + clipe), entrega para `func_00047C80(run, ...)`, que **grava em
   `run+0x100`**. O `vf18` da run skill (0x46110) passa essa velocidade para o integrador de personagem
   `func_0034E094` **sem `CAnimation`** (campo `+4` da struct = 0). O idle (`CAnimSkill::vf18` 0x2F4504) é
   o contrário: passa o `CAnimation` e usa **root motion** (`func_0001F140`).
3. **Quem integra é o controlador do `CXoSolve` (`obj+0xF4`), não um character controller de física
   [código].** Cadeia por quadro: nó embutido `obj+0xA0` na lista de solve -> `CSo::vf33` -> modelo
   `func_00032C50` -> `CSo::vf41` -> `CXoSolve::vf41` -> **só se `obj+0xA8 == 1`** -> `controle.vf3`
   (0x4669E0) -> `CStep::vf34` (0x34F0C4) -> `vf18` das skills (raiz -> folha) -> `func_0034E094`, que
   escreve o novo estado no controle, e o `vf3` copia para `obj+0x90` (posição), `obj+0x80` (rotação) e
   `ctrl+0x10/+0x20` (velocidades).
4. **Suspeito nº 1 [código na mecânica, palpite que é o caso]: estado de solve `obj+0xA8` do clone
   ficou em 0 (ou -1).** Ao entrar no mundo, `CXoSolve::vf17` põe o objeto em estado 1 **só se o
   controle não está em repouso**; um `CHero` recém nascido tem velocidade zero, então cai em 0. Com 0, o
   `vf41` não chama o controle, o `vf18` da run nunca roda, a velocidade fica zero e ele continua "em
   repouso": um laço fechado. Bate exatamente com o medido (velocidade toda zero, `+0x90` parado, skills
   trocando normalmente). **Correção: `CSo::vf37` (0x30D880), `r3 = clone`, `r4 = 1`.**
5. `obj+0x5C = -1` e `obj+0x5B = 0xC4` **não são causa [código]**: `+0x5C` é o índice do objeto no
   contêiner do site (só usado para limpar o slot ao sair do mundo); `+0x5B` não tem leitor no caminho de
   `CLo`/`CXo`/`CSo`/`CStep`.

---

## 1. Do stick até a velocidade desejada (`func_0016C38C`) [código]

Assinatura: `r3 = CHeroGunSkill`, `r4 = flags`, `r5 = CBalancedRunSkill` (a filha ativa). Só `CHeroGunSkill::vf8`
chama. Em ordem:

| Passo | O que faz | Fonte |
|---|---|---|
| 1 | `dono = gun+0x1C`; `view = CPo::get_VIEW(dono)` (0x28FFD0) | [código] |
| 2 | `pad = dono+0x2B4` | [código] |
| 3 | rumo atual = `func_005DA930(f1 = dono+0xB4, f2 = dono+0xB0)` (linha 0 da matriz de mundo) | [código] |
| 4 | ângulo do stick em relação à view = `func_0018A824(pad, view)` (lê `pad+4`, `pad+8` e `view+0x70`) | [código] |
| 5 | magnitude = `pad+0xC`; se `gun+0x90C != 0`, limita a `*(gun+0x90C)+0x24` | [código] |
| 6 | `pad.vf10` (0x18ABC0, lê o histórico em `pad+0x240..`) com `f1 = [0x93E5F8]` | [código]; semântica [palpite] |
| 7 | `func_000478D8(run, f1 = magnitude, f2 = passo 6, r6/r7 = saídas)`: escolhe a faixa (`ADD_RANGE`) e a velocidade a partir do **clipe** de corrida (`run+0xEC`, `func_0001E444`) | [código] |
| 8 | rumo-alvo: flag 0x8 -> direção até `*(gun+0x730)`; 0x10 -> yaw da view (`func_0043FD40`); 0x20 -> `dono+0x334`; senão o ângulo do passo 4 | [código] |
| 9 | `func_00163C88`, `func_00255B18`, `func_0013FAE4(dono+0x380)` (objeto de chão: `dono+0x390`, senão `dono+0x3D0`), `get_pos`, `get_VELOCITY`, `func_00166310(run)` | [código] |
| 10 | `func_0021D5B4(...)` preenche uma struct de saída em `sp+0x130`: `+0x00` = tipo, `+0x20` = **velocidade desejada** | [código] no layout, [palpite] na semântica |
| 11 | tipo == 2 -> `gun.vf44(run, ...)` (outra ação, não corre); senão **`func_00047C80(run, r4 = 0x6EE970 ou 0x6EE9A0, f1 = f2 = rumo-alvo, v2 = velocidade desejada, v3 = 0)`** | [código] |

### 1.1 `func_00047C80` (a "atualização da corrida") [código]

- `run+0x100 = v2` (velocidade desejada), `run+0x110 = v3` (sempre 0 vindo daqui).
- Velocidade relativa: `get_VELOCITY(dono)` menos a do chão (`func_001404F0(dono+0x390)` se houver chão).
- `max(|v2.xy|, |v_rel.xy|) <= run+0x40` (`MIN_SPEED`) e há faixa (`run+0xE4`, com `+0x10 != -1`) ->
  `func_00047244(run, 0)` (clipe parado); senão `func_00047244(run, 1)` (clipe de corrida).
- Com `run+0xDC == 1` e `run+0xF4` (o `CAnimation` de corrida) não nulo: `func_0002526C(anim, f1 = run+0xE8
  INPUT_SCALE, v2 = velocidade desejada levada ao espaço local)`. Isso **só escolhe os pesos de mistura**
  do clipe pela velocidade (`func_00024BB8` + `func_0001FA90`); não move nada.
- Giro: `func_004B04AC` + `func_0034B4B0(dono)` (filtro de orientação `dono+0x334`/`+0x2D0`);
  `func_00046CDC(run+0xA0, ...)` e `func_00045E6C(run+0xD0, f1)` (animações de equilíbrio/olhar).
- **Não escreve velocidade nem posição.** Só deixa a meta em `run+0x100`.

`CBalancedRunSkill::vf8` (tick do manager) é `CSkill::vf5` = `blr` [código: slot 8 da vtable 0x8D5E80]. A
run skill não faz nada no tick do manager; quem a move é a gun skill (acima) e o `vf18` (abaixo).

---

## 2. Da velocidade desejada até `obj+0x90` [código]

```
lista de solve (grupo 0)             base 0xA33290: ptr 0xA33294, count 0xA33298, cap 0xA332A0
  nó obj+0xA0 (+0xA4 = índice, +0xA8 = estado)
    slot 2 do nó -> CSo::vf33 (0x30B810)
      se obj+0x1D8 != 0 -> vf45 (não li)                          [lacuna]
      senão se modelo obj+0x190: func_00032C50(modelo)
        se modelo+0x66C != 0: espera job SPU (índice byte em modelo+0x610, tabela 0xA93900) e NÃO resolve
        senão: (modelo+0x618 = dono).vf41
          CSo::vf41 (0x30D444) -> CXoSolve::vf41 (0x469C84)
            se ctrl = obj+0xF4 != 0 E obj+0xA8 == 1:
              ctrl.vf3 (0x4669E0):
                dono.vf34 = CStep::vf34 (0x34F0C4)
                  se FROZEN (obj+0x375) != 0 ou pai (obj+0x1C) != 0: integra "solto" (0x467168, 0x466BA8), sem skills
                  senão func_002F5CA0(mgr): vf18 de cada skill, da raiz (+0x34) pela cadeia +0x24, até alguém devolver != 1
                    CHeroGunSkill::vf18 (0x164320): devolve 1 (segue) salvo gun+0x71C == 17
                    CBalancedRunSkill::vf18 (0x46110): struct {dono, anim=0, accel=run+0x48, vel=run+0x100, ang=run+0x110, ...}
                                                       -> func_0034E094(struct, 1, ctrl); devolve 0
                    CAnimSkill::vf18 (0x2F4504, idle): struct com anim = skill+0x3C -> root motion em 0x34E094
                  se ninguém tratou: func_0034E094 padrão (struct sem anim)
                copia ctrl+0x40 -> ctrl+0x10 (vel), ctrl+0x50 -> ctrl+0x20 (ang),
                      obj+0x90 = ctrl+0x60 - (obj+0x14)+0x80, obj+0x80 = ctrl+0x70
            vf42 (matrizes das juntas)
    func_0046A304: reavalia o estado (seção 3)
```

- `func_0034E094` (0x1030 B): soma root motion do `CAnimation` (se `struct+4 != 0`, `func_0001F140`, levado
  ao mundo pela matriz `dono+0x2D0`) à velocidade da struct, trata chão (`dono+0x390`), aceleração
  (`struct+0xC` = `run+0x48 max_acceleration` para a corrida), e grava no controle por
  `func_00468DB8`/`func_00468068`. [código nas chamadas, palpite no detalhe interno]
- O controle (`func_005FD5F4` -> ctor 0x466A84, 0x80 B, vtable 0x8F2D68) é criado em `CPo::vf16`
  (0x290C20) para todo `CPo`, inclusive o clone (o bloco de velocidade existe, o usuário leu). Layout:
  `+0` vtable, `+4` dono, `+8` 0, `+0x10` vel, `+0x20` vel angular, `+0x30` byte "nunca dormir",
  `+0x40/+0x50` vel novas, `+0x60` posição nova, `+0x70` quaternion novo. [código]
- `CStep::vf83` (o tick medido, 0x34CFFC) **não move o personagem** pelo que li: ele só lê
  velocidades (`func_0034CEDC`), faz `MASTER_SPEED` da animação e chão. O `0x34A240` que ele chama
  percorre um vetor em `obj+0x1240` (passo 0x70), não aplica root motion ao `+0x90`. Isso corrige
  `CLONE_TELEPORT.md` §4 item (b). [código nas chamadas; o que 0x34A240 faz por dentro: lacuna]

**Por isso os contadores atuais não provam nada sobre o movimento**: `CHero::vf83` e
`CSkillManager::vf5` rodam em listas separadas (`0xA331CC`, `0xA331F4`). O movimento roda numa
**terceira** lista (solve, `0xA33290`) e só no estado 1.

---

## 3. A máquina de estado do solve (`obj+0xA0..0xA8`) [código]

| `obj+0xA8` | Significado | Efeito |
|---|---|---|
| -1 | fora da lista de solve | nó não é ticado; nem modelo/animação nem movimento |
| 0 | na lista, "só animado" | `CSo::vf33` roda o modelo, mas `CXoSolve::vf41` **pula o controle**: nenhuma skill `vf18`, nenhuma integração |
| 1 | ativo | controle integra; `vf18` das skills roda |

- Setter: `CSo::vf36` (0x30B7C8, `r3 = obj, r4 = estado`) -> `CXoSolve::vf36` (0x4697F8) ->
  `func_00186E54(obj+0xA0, grupo 0, estado)`: grava `+0xA8`, entra/sai da lista em `0xA33290`, índice em
  `+0xA4`. (O `func_0030B72C` antes dele mexe no corpo `obj+0x130` conforme o estado.)
- **Acordar** (só sobe): `CSo::vf37` (0x30D880, `r3 = obj, r4 = nível`): se `+0xA8 < nível` e o objeto
  está no mundo, chama `vf36(nível)` e propaga aos filhos. `CXoSolve::vf10` (0x46A094, `r3 = obj`) =
  `vf37(1)` se há controle. `set_VELOCITY` (`CXoSolve::vf30`) acorda com 1 **só se o vetor passa do
  limiar `[0x949A00]`**; com vetor ~0 só grava zero.
- **`set_pos` acorda só até 0** (`CSo::vf38` chama `vf37(obj, 0)`): os `set_pos` do `coop.c` não
  tiram o clone do 0.
- **Entrar no mundo** (`CXoSolve::vf17`, 0x46A11C): controle não está em repouso -> 1. Em repouso ->
  sem pai ativo (`vf32`), classe de id 6..153 (`CHero` = 11) com modelo/esqueleto -> **0**; sem nada -> -1.
- **A cada tick** (`func_0046A304`, depois do `vf41`): controle fora do repouso -> 1. Em repouso
  (`ctrl.vf2`: `|vel|` e `|ang|` abaixo de `[0x949868]`/`[0x949870]` e `ctrl+0x30 == 0`) -> mesmo critério do
  `vf17` (0 ou -1), salvo se `vf32` devolver um nó de pai/apoio ativo (`CStep::vf32` 0x342BF4: objeto em
  `obj+0x1DE0`, senão o pai).

Consequência [código]: um personagem parado cai em 0 e **nada no caminho stick -> gun -> run o acorda**
(nenhum `vf37`/`vf10`/`vf36`/`set_VELOCITY` na árvore de chamadas de `CHero::vf83` e `CHeroGunSkill::vf8` até
5 níveis, varrido no `index.json`; os achados são em skills de borda/poste via `func_00345710`, ou
em som). O que acorda o herói 1 quando ele volta a correr: **[lacuna]**. Hipóteses [palpite]: o root
motion/gravidade do idle mantém velocidade residual acima do limiar, então o herói 1 quase nunca
"dorme"; ou o script do nível dá `VELOCITY`/`MATCH_POSITION_AND_ROTATION` no spawn. O clone, nascido
parado por `func_001B2494`, entra em 0 e nunca sai.

---

## 4. Condições que podem estar falsas no clone, com leitura e correção

Leitura em `/proc/<pid>/mem` como em `CLONE_SKILLS.md` §7 (`vm_base + ea`, big-endian). `h` = objeto,
`run` = skill ativa com vtable 0x8D5E80 (`*(mgr+0x34)` = gun, `*(gun+0x24)` = run, `mgr = *(h+0x378)`),
`ctrl = *(h+0xF4)`, `mdl = *(h+0x190)`, `pad = *(h+0x2B4)`. "Herói 1" = valor esperado no herói local
**correndo**.

| # | Condição | Ler | Herói 1 (esperado) | Se falhar no clone: correção | Status |
|---|---|---|---|---|---|
| C1 | estado de solve ativo | `s32(h+0xA8)` | 1 | `CSo::vf37` 0x30D880, `r3 = clone`, `r4 = 1` (ou `CXoSolve::vf10` 0x46A094, `r3 = clone`). Chamar **todo quadro em que o stick do clone != 0** (sai na hora se já é 1) | código na mecânica; ser a causa: palpite forte |
| C2 | nó na lista de solve | `i = s32(h+0xA4)`; `u32(u32(0xA33294)+4*i) == h+0xA0`; `u32(0xA33298)` = contagem | `i >= 0` e bate | o mesmo `vf37(1)` insere (via `func_00186E54`) | código |
| C3 | controle existe e é o simples | `ctrl != 0`, `u32(ctrl) == 0x8F2D68`, `u32(ctrl+4) == h`, `u32(ctrl+8) == 0` | assim | se `ctrl == 0`: `CXoSolve::vf30` com vetor não nulo cria (`func_005FD5F4`); não esperado | código |
| C4 | controle está sendo aplicado | `v4(ctrl+0x60)` vs `v4(h+0x90)` (diferença = `v4(u32(h+0x14)+0x80)`), `v4(ctrl+0x40)` | `+0x60` acompanha a posição a cada quadro | se `+0x60` fica parado/zero: o `vf3` não roda -> C1/C2/C6/C7 | código |
| C5 | não congelado | `u8(h+0x375)` | 0 | gravar 0 (já feito) | código; medido 0 |
| C6 | sem pai | `u32(h+0x1C)` | 0 (o `make_clone` passa `h1+0x1C` como pai) | se != 0, `CStep::vf34` integra sem skills: spawnar com pai 0 ou soltar do pai | código |
| C7 | caminho do modelo | `u32(h+0x1D8)` == 0; `mdl != 0`; `u32(mdl+0x618) == h`; `u8(mdl+0x66C)` | 0; !=0; bate; 0 na maior parte dos quadros | se `+0x66C` fica != 0 sempre: job SPU de pose travado (`mdl+0x610` byte = índice); se `+0x1D8 != 0`: caminho `vf45` não lido | código; o `vf45`: lacuna |
| C8 | velocidade desejada chega na run | `v4(run+0x100)` com o stick do clone empurrado | xy != 0, módulo da ordem da corrida | se 0: falha antes da run (C9..C12). Se != 0 e C4 parado: é C1 | código |
| C9 | faixas e clipe da corrida | `s32(run+0x54)` (nº de faixas, máx 2), `p = u32(run+0x50)`, `s32(p+0x10)`/`s32(p+0x14)` (ids de animação), `u32(run+0xE4)` (faixa atual), `u32(run+0xEC)` (registro do clipe), `u32(run+0xF4)` (`CAnimation` de corrida) | >= 1; ids != -1; não nulos | faixa vazia ou `+0xEC == 0` -> `func_000478D8` não acha velocidade do clipe. As faixas vêm de `ADD_RANGE` (0x4E70B0) ou das notificações `IDLE/RUN/BALANCE/LOOK_AT_ANIMATION` (0x46254), ou seja, **dado/script**. Copiar os ids do herói 1 escrevendo pelos setters de script não tem atalho nativo; comparar primeiro | código; diferença entre os dois: palpite |
| C10 | parâmetros da run | `f32(run+0x40)` MIN_SPEED, `f32(run+0x48)` max_acceleration, `f32(run+0xE8)` INPUT_SCALE, `s32(run+0xDC)` | iguais ao h1; `+0xDC == 1` correndo | `max_acceleration == 0` impede a velocidade de crescer [palpite sobre o uso em 0x34E094] | código nos offsets |
| C11 | stick no pad do clone | `f32(pad+4)`, `f32(pad+8)`, `f32(pad+0xC)` | magnitude > 0 | stream: porta 1 tem de ser atualizada pelo runtime (`pad+0x24 == 1`) | código; medido `pad1+8 = 1.0` |
| C12 | view | `u32(pad+0x67C)` e `u32(0xA32EB8)` | um dos dois != 0 | `get_VIEW` cai em `[0xA32EB8]` se `pad+0x67C == 0` (joyid 1 = `0xA05F60+0x67C`); só fica errado se os dois forem 0 | código |
| C13 | chão | `u32(h+0x390)` (objeto de chão), `u32(h+0x3D0)` | != 0 parado no chão | sem chão a velocidade é integrada como queda; `SNAP_TO_GROUND` 0x4DC1C4 `r3 = clone` | código nos offsets, efeito: palpite |
| C14 | resultado do planejador | não dá para ler da memória (é pilha) | tipo != 2 | se o `func_0021D5B4` devolve 2, a gun chama `vf44` e a run não recebe velocidade | lacuna |
| C15 | `obj+0x5C`, `+0x5A`, `+0x5B` | `s32(h+0x5C)`, `u8(h+0x5A)`, `u8(h+0x5B)` | 0 / 0 / 0 | **nada a fazer**: `+0x5C` só é usado por `func_0029FD28` (de `CLo::vf19`, sair do mundo) para limpar o slot do site e é gravado por `func_002A06C8` (0x2A0834); `-1` = "não veio de site". `+0x5A != 0` bloquearia criar animação (`func_0030B454`), mas é 0 nos dois. `+0x5B` sem leitor achado | código |

### 4.1 Script de leitura (só leitura, não mexe no processo)

```python
import struct, sys
pid = int(sys.argv[1]); hs = [int(a, 16) for a in sys.argv[2:4]]; base = None
for l in open(f"/proc/{pid}/maps"):
    a, b = l.split()[0].split("-")
    if int(b, 16) - int(a, 16) == 0x100010000: base = int(a, 16); break
m = open(f"/proc/{pid}/mem", "rb", 0)
def rb(ea, n): m.seek(base + ea); return m.read(n)
u8 = lambda ea: rb(ea, 1)[0]
u32 = lambda ea: struct.unpack(">I", rb(ea, 4))[0]
s32 = lambda ea: struct.unpack(">i", rb(ea, 4))[0]
f32 = lambda ea: struct.unpack(">f", rb(ea, 4))[0]
v4 = lambda ea: struct.unpack(">4f", rb(ea, 16))
lst, cnt = u32(0xA33294), u32(0xA33298)
for tag, h in zip(("hero1", "clone"), hs):
    ctrl, mdl, pad, mgr = u32(h+0xF4), u32(h+0x190), u32(h+0x2B4), u32(h+0x378)
    i = s32(h+0xA4)
    print(tag, f"{h:08X} A8={s32(h+0xA8)} A4={i} inlist={i>=0 and i<cnt and u32(lst+4*i)==h+0xA0} "
          f"parent={u32(h+0x1C):08X} frozen={u8(h+0x375)} 1D8={u32(h+0x1D8):08X} 5C={s32(h+0x5C)} 5A/5B={u8(h+0x5A)}/{u8(h+0x5B)}")
    print("  ctrl", f"{ctrl:08X}", ctrl and f"vt={u32(ctrl):08X} own={u32(ctrl+4):08X} +8={u32(ctrl+8)} +30={u8(ctrl+0x30)} "
          f"vel={v4(ctrl+0x10)} new={v4(ctrl+0x40)} pos={v4(ctrl+0x60)} obj90={v4(h+0x90)}")
    print("  mdl", f"{mdl:08X}", mdl and f"own={u32(mdl+0x618):08X} 66C={u8(mdl+0x66C)} job={u8(mdl+0x610)}")
    print("  pad", f"{pad:08X} stick=({f32(pad+4):.2f},{f32(pad+8):.2f}) mag={f32(pad+0xC):.2f} view={u32(pad+0x67C):08X} dflt={u32(0xA32EB8):08X}")
    print("  ground", f"{u32(h+0x390):08X} {u32(h+0x3D0):08X}")
    gun = u32(mgr+0x34); run = gun and u32(gun+0x24)
    if run and u32(run) == 0x8D5E80:
        n, p = s32(run+0x54), u32(run+0x50)
        print("  run", f"{run:08X} want={v4(run+0x100)} DC={s32(run+0xDC)} ranges={n} "
              f"ids={[s32(p+32*k+0x10) for k in range(max(0,min(n,2)))]} E4={u32(run+0xE4):08X} EC={u32(run+0xEC):08X} "
              f"F4={u32(run+0xF4):08X} MIN={f32(run+0x40):.1f} ACC={f32(run+0x48):.1f} IS={f32(run+0xE8):.2f}")
    else:
        print("  run: filha atual não é CBalancedRunSkill", gun and f"{u32(gun+0x24):08X}")
```

Rodar com o stick do clone empurrado (stream: controle 2; net/mirror: shadow pad). Interpretação direta:
`A8 = 0` no clone com `want` != 0 confirma o suspeito nº 1.

---

## 5. Observadores sem efeito para provar a cadeia (para pôr no `coop.c`, retornando 0)

Contar por segundo, separando `r3 == hero1` / `r3 == clone` (ou o dono, onde indicado):

| Endereço | Função | `r3` | Esperado no clone com C1 quebrado |
|---|---|---|---|
| 0x469C84 | `CXoSolve::vf41` | objeto | roda (estado 0 também entra) |
| 0x4669E0 | `ctrl.vf3` | controle (dono em `+4`) | **0 chamadas** |
| 0x34F0C4 | `CStep::vf34` | objeto | **0 chamadas** |
| 0x46110 | `CBalancedRunSkill::vf18` | skill (dono em `+0x1C`) | **0 chamadas** |
| 0x47C80 | atualização da corrida | skill (dono em `+0x1C`) | roda (a skill troca) |
| 0x30D880 | `CSo::vf37` (acordar) | objeto, `r4` = nível | quem acorda o herói 1 aparece aqui (fecha a lacuna da seção 3) |

---

## 6. Correção proposta (ordem)

1. Ler a seção 4.1 (C1, C4, C8). Se `clone+0xA8 != 1` e `run+0x100` != 0: é o estado de solve.
2. No ponto limpo do laço (thread do jogo, contexto salvo/restaurado como em `make_clone`), **depois** de
   `give_clone_skills`: chamar `CSo::vf37` (0x30D880) com `r3 = clone`, `r4 = 1`. Precisa de um
   `coop_call_*` novo em `main.cpp` (ligação C++), como os outros.
3. Repetir a chamada **a cada quadro em que o stick do clone tem magnitude > 0** (custo: 1 comparação
   quando já está em 1). Motivo: parado, o `func_0046A304` derruba o clone para 0 de novo e nada na corrida
   o acorda (seção 3). [palpite: o herói 1 tem outra fonte de acordar que o clone pode não ter]
4. Não usar `set_VELOCITY` como "chute" para acordar: com valor acima do limiar acorda, mas o `vf18` da run
   sobrescreve e o primeiro quadro sai com um tranco. `vf37(1)` é o caminho limpo.
5. Se C1 estiver certo e ainda não andar: C9 (faixas/clipe da corrida) e C6 (pai) são os próximos.

---

## 7. Tabela de confiança

| Afirmação | Status |
|---|---|
| `CBalancedRunSkill` é a locomoção de chão, alimentada por `func_0016C38C` da `CHeroGunSkill` | código |
| Stick -> ângulo por `func_0018A824(pad, view)`, magnitude `pad+0xC`, velocidade do clipe por `func_000478D8` | código |
| Velocidade desejada em `run+0x100`; corrida sem root motion; idle com root motion | código |
| `CBalancedRunSkill::vf8` é vazio | código (vtable) |
| Integração: nó `obj+0xA0` -> `CSo::vf33` -> modelo -> `vf41` -> `ctrl.vf3` -> `CStep::vf34` -> `vf18` -> `0x34E094` | código |
| `vf41` exige `obj+0xA8 == 1` e `obj+0xF4 != 0` | código |
| Lista de solve em `0xA33290` (ptr `+4`, contagem `+8`, capacidade `+0x10`), grupo 0 | código (conta de endereço sobre `[0x93EC54] = 0xA26C80`) |
| Laço que consome a lista de solve | lacuna |
| Entrar no mundo parado dá estado 0 para um `CHero` | código |
| `set_pos` acorda só até 0 | código (`CSo::vf38` -> `vf37(0)`) |
| O clone está em 0 | **palpite forte, não medido** (C1) |
| O que acorda o herói 1 | lacuna |
| `+0x5C`/`+0x5B` não influem | código (leitores achados por varredura de `lwz/lbz 0x5C/0x5A/0x5B` no ELF inteiro) |
| `vf45` (`obj+0x1D8 != 0`) | lacuna |
| Semântica interna de `func_0021D5B4` e `func_0034E094` | palpite |

## Apêndice. Endereços citados

| Endereço | O que é |
|---|---|
| 0x1768B8 / 0x16C38C | `CHeroGunSkill::vf8` / stick -> velocidade desejada |
| 0x478D8 / 0x47C80 / 0x47244 / 0x4779C | run: velocidade do clipe / atualização / troca de clipe / troca de faixa |
| 0x46110 / 0x47BF4 / 0x4E70B0 / 0x46254 | run `vf18` / `vf5` / `ADD_RANGE` / notificação das animações |
| 0x2F4504 | `CAnimSkill::vf18` (idle, root motion) |
| 0x2F5CA0 | manager: `vf18` raiz -> folha |
| 0x34F0C4 / 0x34E094 | `CStep::vf34` / integrador de personagem |
| 0x5FD5F4 / 0x466A84 / 0x8F2D68 | cria controle / ctor / vtable (vf2 0x466AEC repouso, vf3 0x4669E0 aplica) |
| 0x30B810 / 0x32C50 / 0x30D444 / 0x469C84 | `CSo::vf33` / atualização do modelo / `CSo::vf41` / `CXoSolve::vf41` |
| 0x30B7C8 / 0x4697F8 / 0x186E54 | `CSo::vf36` / `CXoSolve::vf36` / estado + lista |
| 0x30D880 / 0x469758 / 0x46A094 | `CSo::vf37` / `CXoSolve::vf37` / `CXoSolve::vf10` (acordar) |
| 0x46A11C / 0x46A304 / 0x342BF4 | `CXoSolve::vf17` / reavaliação por tick / `CStep::vf32` |
| 0x28FFD0 / 0x18A824 / 0x18ABC0 | `get_VIEW` / ângulo do stick / `pad.vf10` |
| 0x2A0834 / 0x29FD28 | grava / limpa `obj+0x5C` |
