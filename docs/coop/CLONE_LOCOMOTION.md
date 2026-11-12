# Clone gira mas não anda: o caminho stick -> deslocamento, a `CJumpSkill` presa e a queda

Estático + leitura ao vivo **só leitura** de `/proc/<pid>/mem` (sessão de 12/11 15:47, pid 506628, h1 =
`0x493D5EA0`, clone = `0x49E24050`; o processo fechou durante a análise, "window closed"). Disassembly por
`work/tools/re/who.py -d`, vtables lidas direto do `work/EBOOT.elf`. Nada foi escrito no processo, nada
foi morto/reiniciado. Endereços de guest, `r3` = this, big-endian.
Complementa `CLONE_RUN.md`, `CLONE_SPAWN_INIT.md`, `CLONE_SKILLS.md`, `CLONE_MOTION.md`.

Legenda: **[código]** = li a instrução / o dado; **[medido]** = lido da memória do jogo rodando;
**[palpite]** = hipótese, sempre com a leitura que decide.

---

## 0. Resumo

1. **`0x8DEE38` é a vtable de `CJumpSkill`** (id 385, Create 0x6BE12C, ctor 0x18FFD4, `vf5` 0x198CAC,
   `vf6` 0x198BE0, `vf8` 0x19C7A4, `vf18` 0x19D2F4) [código: `symbols.json` + vtable no ELF]. É o pulo **e
   a queda**: a `CHeroGunSkill` cria ela no estado 7 (`func_0016D36C`, `385/218`).
2. **O clone não está "parado girando" no fim: ele caiu pelo mundo** [medido]: `z = -9320`
   (h1 em `z = 14`), velocidade do controle `(10, -145, -5623)`, `GROUND_OBJECT (+0x390) = 0`,
   `PREVIOUS_GROUND (+0x3D0) = 0x43C1E070` (o mesmo chão do h1), cadeia `gun > CJumpSkill`, `A8 = 1`,
   `FROZEN = 0`. O `stream_leash` do `coop.c` só mede distância em XY, então nunca o traz de volta.
3. **Por que entra na `CJumpSkill` e não sai [código]:** todo quadro a gun roda `func_001636E0`:
   se o estado atual é "de chão" (máscara `0x20177F`: estados 0,1,2,3,4,5,6,8,9,10,12,13,21) e o raio de
   chão do componente `obj+0x380` não acha chão há mais que a tolerância (`func_0013FD98`), ela chama o
   próprio `vf41` (0x170AC0), que põe **estado 7 = queda**. Só volta ao chão quando o raio de chão acerta de
   novo. Abaixo do mapa o raio (`+75 .. -50` cm em torno do pé) nunca acerta: fica em queda para sempre.
4. **Por que, no chão, só gira [código no mecanismo, palpite na causa]:** a corrida **não usa root
   motion**; a velocidade vem do **clipe** da faixa ativa (`func_000478D8` lê `run+0xEC`; se for 0, sai
   pelo caminho de velocidade zero em 0x47AF0). O ctor da `CBalancedRunSkill` (0x4601C) deixa
   `ranges = 0`, `+0xEC = 0`, `+0xF4 = 0`. Faixas, clipes e animações chegam **na criação da skill**, pelo
   sistema de traits/opções do manager (`func_002F69F4 -> func_002F67E0 -> func_003A3830`). O giro
   (`func_004B04AC`/`func_0034B4B0`, filtro de heading) não depende de clipe, então roda. Bate com
   "gira, sem animação, sem efeito". O herói 1 recebe a configuração de skills por bytecode do registro
   (`SET_ROOT_SKILL` com `lr = 0xFC0A8`, dentro do interpretador `func_000FB9C8`: [medido no log]); o clone
   **nunca rodou esse bytecode** (`coop.c` cria a raiz com `func_002F6C38` direto e não chama
   `func_001B0BCC`). [palpite forte: falta trait/opção no manager do clone; leitura L1 decide]
5. (a) câmera, (b) gates contra o "herói global"/PLAYABLE, (c) root motion: seção 5. Nenhum gate de
   identidade no caminho; câmera do clone = view padrão `[0xA32EB8]` porque ninguém registra view no pad 1.
6. **Correção** (seção 6): (F1) dar ao clone os traits/opções do h1 **antes** de criar a raiz (ou rodar
   `func_001B0BCC(clone)`), (F2) recuperar queda no leash (Z + chão + `CStep::vf59` snap),
   (F3) observadores para fechar o porquê de o raio perder o chão ao começar a correr.

---

## 1. `CJumpSkill` (vtable 0x8DEE38) [código]

| Item | Valor |
|---|---|
| Classe | `CJumpSkill`, id 385, tamanho 0x410 |
| Quem cria no herói | `func_0016D36C` (troca de estado da gun), caso 7: `func_0027A9DC(dono+0x514)`, `func_002F6C24(gun, 385, 218)`, guarda referência em `gun+0x4A4` |
| `vf5` (start) 0x198CAC | chama `func_00140CD0(dono+0x380)`: `C4++` no componente de chão/ativação (estado 5 = "não congelar"). Medido no clone: `C4 = 1`, estado `+0x43C = 5` |
| `vf6` (stop) 0x198BE0 | `func_00140C04`: `C4--` |
| Membros de script | `JUMP_STATE +0x118`, `FALL_STATE +0x120` (set 0x192394), `gravity +0x60`, `BASE_VELOCITY +0x210`, `jump_flags +0x13C` |

### 1.1 Quem põe o estado 7 [código]

Varredura de todo `bl 0x16D36C` com `li r4,7` antes:

| Chamador | Quando |
|---|---|
| `CHeroGunSkill::vf41` 0x170AC0 (2x) | **perdeu o chão**: grava `gun+0x494 = 0x40000`, rumo em `gun+0x4BC`, estado 7. Chamado por `func_001636E0` (abaixo) |
| `func_001706C0` (`CHeroGunSkill::jump`, e via `func_00170990` quando o pulo é pedido) | pulo de verdade (botão / script) |
| `func_00174EB8` @0x1757F4 | transição do laço de estados da gun (um dos casos do switch de `gun+0x71C`) |

`func_001636E0(gun)` (início de cada volta do laço de `func_00174EB8`, que o `CHeroGunSkill::vf8`
chama todo quadro):

```
bit = 1 << gun+0x71C
se estado <= 21 e (bit & 0x20177F):                     ; estados "no chão"
    se func_0013FD98(dono+0x380): gun.vf41()            ; -> estado 7
senão se bit & (bits 13,14): pergunta à filha (vcall 11 -> vcall 1) e, se sim, gun.vf41()
```

`func_0013FD98(sub)`: devolve 1 só se `sub+0x10` (chão atual) é 0 **e** `agora [0x9BFC74] >
sub+0x90 + tolerância` (`sub+0x90` = último quadro com chão, gravado em 0x141390; a tolerância vem de
`[0x93DC0C..0x93DC1C]`, outra se `dono+0x7B4 == 2`).

### 1.2 Mapa dos estados da gun (`gun+0x71C`) [código: tabela de salto em 0x16DC3C]

| Estado | Filha criada |
|---|---|
| 0 | `CBalancedIdleSkill` 363/181 (`func_002F6B40` + start) |
| 1 | `CStumbleCowerSkill` 384/183 |
| 2 | **`CBalancedRunSkill` 382/82** (corrida) |
| 7 | **`CJumpSkill` 385/218** (pulo/queda) |
| 9 | `CRollSkill` 370/223 |
| 8, 10 | `CAnimSkill` 352/222, 352/224 |
| 12 | `CFendGroundSkill` 412/226 |
| 13 | `CParkourSwitchSkill` 421/212 |
| 15 | `CAttackSkill` 364/197 |
| 16 | `CStunSkill` 396/16 |
| 20 | `CScriptSkill` 351/43 |

A amostragem do coordenador (2987/2993 em `gun > 8DEE38`, 5 em `8D5E80`, 1 em idle) é exatamente: idle ->
corrida (estado 2) por poucos quadros -> perdeu o chão -> 7 e nunca mais 0/2.

---

## 2. Estado medido (pausado, 12/11 ~15:50) [medido]

| Campo | h1 `0x493D5EA0` | clone `0x49E24050` |
|---|---|---|
| `+0x90` pos | (-55305, -12110, **14.0**) | (-55208, -12454, **-9320.6**) |
| `ctrl=[+0xF4]` vel `+0x10` | 0 | (10.0, -145.5, **-5623.3**) |
| `A8` / `FROZEN` / pai | 1 / 0 / 0 | 1 / 0 / 0 |
| chão `+0x390` / anterior `+0x3D0` | `0x43C1E070` / `0x43C1E070` | **0** / `0x43C1E070` |
| componente `+0x380`: estado `+0x43C`, `C0`, `C1`, `C4`, zona `+0x44C` | 4, 1, 1, 0, 15 | **5**, **0**, 0, **1**, **14** |
| índice em `0xA331E0` (`+0x384`) | 0 | 17 (os dois são ticados) |
| ticket do raio `sub+0x94` | 528799 | 528833 (o raio do clone **é** processado todo quadro) |
| juntas `[+0xF8]+0x70` (origem do raio) | = pos | = pos (coerente) |
| cadeia de skills | gun > `CBalancedIdleSkill` | gun > **`CJumpSkill`** |
| pad `+0x2B4` / joyid | (pausa: pad nulo) / 0 | (pausa: pad nulo) / 1 |

Log `play_run4.log` [medido]: parado 4 s em (-55105,-12110) depois do `give_clone_skills`; com o stick do
pad 1 em (-0.85,-0.52) andou para (-55070,-12135), depois (-55232,-12392), (-55049,-12539)...: **isso é
o desvio no ar da `CJumpSkill` durante a queda**, não corrida. O log não grava Z, por isso parecia
"parado girando".

---

## 3. Raio de chão: como o personagem acha o chão [código]

Componente embutido em `obj+0x380` (vtable `0x8DD3C0`; segunda vtable em `sub+8` = `0x8DD3EC`, que é o
callback do raio; ctor `func_0013FBCC`).

```
array 0xA331E0 (ptr, cnt +4, cap +0xC)  ->  vt_008DD3C0::vf2 0x140C64(sub)
    zona: sub+0xCC = func_0013F93C(sub) (se mudou, func_00140A68)
    v2 = func_003458B4(dono) = [dono+0xF8] + 0x70          ; posição da junta raiz
    func_00140170(sub, v2, r7 = 2, r8 = 4)
        segmento: v2 + (0,0,+[sub+0xA4]) .. v2 + (0,0,[sub+0xA0])   ; medido: (+75, -50) cm
        filtro: lista fixa de categorias + "ignorar corpo" = [dono+0x130+8] (o corpo do próprio dono)
        func_00284514([0xA332C0], flags 0x33, ..., callback = sub+8)   ; consulta assíncrona
resultado -> 0x624D90 -> vt_008DD3C0::vf4 0x1414C4(sub, ticket r4, ..., hit r7, ...)
    descarta se ticket < sub+0x94
    vt_008DD408::vf4 0x141254: sub+0x94 = ticket; se hit: func_00140F30(sub+0x10, hit)
        -> sub+0x10 = objeto de chão (ref fraca), sub+0x14.. = ponto/normal; senão sub+0x10 = 0 e
           sub+0x90 = max(agora, sub+0x90)
    se o chão mudou: sub+0xD0 = anterior; func_0013FA48 -> se sub+0xC0: func_00345710(dono, chão)
       (dono+0x1DE0 = apoio, vcall 37 = acordar)
```

- `sub+0xC0` (`C0`) liga o repasse do chão como "apoio" do solve (`func_0013FB70(sub, flag)`, chamado
  pela gun em 0x16DBAC (1) / 0x16DE10 (0) e por `func_0016C050` (0)). No clone está 0 porque ele está em
  queda; não é causa.
- O personagem **não tem colisão de piso pelo corpo**: o piso é só esse raio. Por isso, perdeu o raio,
  atravessa o chão em queda livre (a velocidade de -5623 cm/s é a de queda) [código no mecanismo,
  medido no efeito].

### 3.1 Por que o raio parou de acertar quando o clone começou a correr: **aberto**

O pedido do raio é idêntico para os dois heróis exceto a origem e o corpo ignorado [código]. Com o
processo encerrado não deu para pegar o quadro da transição. Hipóteses, cada uma com a leitura que decide
(observadores O1..O3 da seção 6.3):

| # | Hipótese | Evidência | Decide |
|---|---|---|---|
| H1 | O clone foi posto em `h1 + 200 cm` em X **na Z do h1**; se ali o piso fica > 50 cm abaixo (beirada, degrau, água), ou a colisão daquela zona não está carregada, o primeiro passo sai do alcance do raio | zona do clone 14 vs h1 15 [medido] | O1: `hit == 0` já no primeiro quadro da corrida, com origem válida |
| H2 | A corrida sem clipe (seção 4) manda a gun para um estado/velocidade que tira o pé do chão (ex.: `func_0021D5B4` tipo 2 -> `gun.vf44`) | `run+0xEC == 0` provável | O2: estado `gun+0x71C` e `gun+0x494` no quadro do `vf41` |
| H3 | Pulo pedido pelo pad 1 (`func_0018932C` / `func_00170990`) | o pad 1 é real; "apertou agora" depende de carimbos `+0xFC` | O2: `gun+0x494 == 0x40000` -> veio do `vf41` (perdeu chão), não do botão |

---

## 4. Do stick até a posição: onde a translação morre no chão [código]

Cadeia completa já está em `CLONE_RUN.md` §1-2; o que importa aqui:

1. `func_0016C38C` (gun): ângulo do stick por `func_0018A824(pad, view)`, magnitude `pad+0xC`.
2. `func_000478D8(run, f1 = magnitude, f2 = ...)`: se `run+0x54 > 1` escolhe a faixa por `f2`; depois
   **se `run+0xEC == 0` (sem registro de clipe) vai para 0x47AF0 = velocidade zero**. Com clipe, a
   velocidade sai de `func_0001E444(clip, ...)` e da tabela do clipe (`clip+0x7C`).
3. `func_00047C80`: `run+0x100 = velocidade desejada`. Sem clipe = 0. O giro (`func_004B04AC`,
   `func_0034B4B0`) roda igual: **gira e não anda.**
4. `CBalancedRunSkill::vf18` 0x46110 -> `func_0034E094(struct{anim = 0, accel = run+0x48, vel =
   run+0x100}, 1, ctrl)`: sem root motion. Logo, sem clipe não há fonte de translação nenhuma.

Defaults do ctor `0x4601C`: `+0x40 MIN_SPEED = 25.0`, `+0x48 max_acceleration = 1750.0` (`[0x939E3C]`),
`+0xE8 INPUT_SCALE = -1.0`, `+0xDC = -1`, vetor de faixas `+0x50` vazio, `+0xE4/+0xEC/+0xF0/+0xF4 = 0`.

### 4.1 De onde vêm faixas/clipes/animações das skills [código]

`func_002F6C24` / `func_002F6B40` -> `func_002F69F4(mgr, skill, arg, n, extras)`:
`skill+0x1C = mgr+0x30` (dono), `+0x20 = arg`, `+0x14 = mgr`; `func_002F4A88(mgr, trait(arg))`;
**`func_002F67E0(mgr, skill)`**, que monta a lista de provedores e chama
**`func_003A3830(lista, traits = mgr+0x3C, dono, skill)`**: para cada provedor, pega as tabelas de opção
(entradas de 20 B) e aplica as que casam com a classe da skill e os traits (`func_003A2F08`).

| Provedor | De onde | Clone |
|---|---|---|
| `dono+0x31C` -> `CStep::vf94` 0x343178 | tabela do **registro** `[obj+0x14]+0x26C` (se `D+0x270 != 0`) e lista do objeto `[obj+0x1D0]` (contagem `+0x14`, cada `[+0x10][i] + 0x60`) | registro é o **mesmo** do h1; `obj+0x1D0` não sei (L1) |
| `mgr+0x50` (ptr), `mgr+0x54` (contagem, máx. 4) | `PUSH_OPTIONS_FOR_TRAITS` (script, 0x4E17A0 -> `func_002F6564`, objeto com refcount em `+0`) | **[palpite] vazio**: só script empurra |
| traits `mgr+0x3C` (ptr), `+0x40` (contagem), `+0x48` (capacidade) | `ADD_TRAIT` (script, 0x4E174C -> `func_002F4A88`) e alguns nativos (a própria gun em 0x16D36C/0x16281C) | **[palpite] faltam os do script** |

O h1 recebeu raiz e (provavelmente) traits/opções do bytecode de init do registro (`func_001B0BCC ->
func_001B0B10 -> func_000FB9C8`, `lr 0xFC0A8` [medido no log `SET_ROOT_4DB6A4`]). O clone pulou isso.

---

## 5. Respostas pontuais

**(a) Câmera do stick [código].** `func_0016C38C` usa `CPo::get_VIEW(dono)` (0x28FFD0):
`joyid = dono+0x2BC` (-1 conta como 0) -> `func_001895E4(0xA058D0 + joyid*0x690)` = `pad+0x67C`; se 0,
**`[0xA32EB8]`** (view padrão). `pad+0x67C` só é escrito por `CView::set_joyid` (0x43E250 ->
`func_00189EB0`). O clone tem `joyid = 1` (o `claim_pad1`), então usa `pad1+0x67C`; sem view com joyid 1
é 0 e cai na view padrão. Não usa `0xA011A4`. [palpite: `[0xA32EB8]` é a câmera do jogador; L1 lê
`u32(0xA065DC)`, `u32(0xA05F4C)` e `u32(0xA32EB8)`]. Câmera errada só mudaria a direção, nunca zeraria a
velocidade.

**(b) Gates de identidade [código por ausência].** Nos `-d` de `func_0016C38C`, `func_00047C80`,
`func_000478D8`, `0x46110`, `func_0034E094`, `func_001636E0`, `func_00174EB8`, `CHeroGunSkill::vf8`,
`func_0016D36C`, `0x170AC0`, `CStep::vf34`, `ctrl.vf3` 0x4669E0, `CXoSolve::vf41` 0x469C84: nenhuma
leitura de `0xA011A4`, `0xA112B0`, `+0x2B8` ou `+0x2BC` (o único uso de joyid é o `get_VIEW`). Os gates
reais são `A8 == 1`, `FROZEN`, pai e o chão (seção 1.1). [ressalva: globais lidos por base+deslocamento
podem escapar do grep; a varredura do `CLONE_SKILLS.md` §5 chegou ao mesmo resultado]

**(c) Root motion [código].** Corrida: velocidade explícita (`anim = 0` na struct do `vf18`), escolhida
pelo clipe. Idle: root motion (`CAnimSkill::vf18` 0x2F4504, `anim = skill+0x3C`). Então "sem animação"
não tira a translação da corrida diretamente; o que tira é **o mesmo dado que falta para animar**: o
registro de clipe da faixa (`run+0xEC`). O grafo de animação do clone é o dele mesmo: cada `CAnimSkill`
cria seu `CAnimation` como filho do dono (`CAnimSkill::vf5` 0x2FDCE4, `CLONE_SKILLS.md` §3.2); a corrida
guarda o dela em `run+0xF4`.

**(d)** seção 1.

---

## 6. Receita de correção

Tudo no ponto limpo do `puppet_tick`, thread do jogo, `*c` salvo e restaurado a cada chamada (padrão do
`make_clone`). Cada função nova precisa de um `coop_call_*` em `main.cpp` (ligação C++), como
`coop_call_zone_update`.

### 6.0 L1, leitura antes de mexer (script da seção 7)

Com o clone parado e depois com o stick do pad 1 empurrado. Decide F1:

- `mgr+0x40` (nº de traits) e a lista `[mgr+0x3C]`, `mgr+0x54` (nº de opções) e `[mgr+0x50]`,
  `[obj+0x1D0]` e `[[obj+0x1D0]+0x14]`, nos dois heróis.
- Corrida (quando a filha for `0x8D5E80`): `run+0x54` (faixas), `run+0xE4`, `run+0xEC`, `run+0xF4`.
  Esperado: h1 com faixas >= 1 e `+0xEC != 0`; **clone com 0** confirma a seção 4.

### 6.1 F1: dar ao clone a configuração de skills do h1

**F1a (barata, nativa).** Em `give_clone_skills`, **antes** do `func_002F6C38`:

| # | Chamada | Registradores | Nota |
|---|---|---|---|
| 1 | para cada `t` em `[mgr1+0x3C][0..mgr1+0x40)` que não está no clone: `func_002F4A88` | `r3 = mgr2`, `r4 = t` (s32) | é o `ADD_TRAIT`; ignora duplicado sozinho (`func_0063829C`) e trata 21/22 chamando `func_0030D364(dono)` |
| 2 | para cada `o` em `[mgr1+0x50][0..mgr1+0x54)`: `func_002F6564` | `r3 = mgr2`, `r4 = o` | é o `PUSH_OPTIONS_FOR_TRAITS`; incrementa o refcount de `o` (`o+0`), então compartilhar o objeto com o h1 é seguro pelo código; máx. 4 |
| 3 | só então `func_002F6C38` | `r3 = mgr2`, `r4 = 383`, `r5 = 0xB4` | como hoje; **não** deixar `mgr2+0x28/+0x2C` com 0x17F/0xB4 depois (hoje ficam [medido]): gravar -1/-1 após a chamada |
| 3' | se a raiz já existe: `func_00342140` (`RESET_SKILLS`) | `r3 = clone` | recria a raiz com os traits novos; as filhas (idle/corrida/pulo) são recriadas a cada troca de estado pelo `func_0016D36C`, então pegam os dados novos sozinhas |

Se L1 mostrar que `obj+0x1D0` também difere, copiar não é seguro (é lista do objeto); aí ir para F1b.

**F1b (fiel).** `CLONE_SPAWN_INIT.md` §4 passos 6-7: `func_001B0BCC` (`r3 = clone`) e depois `vcall 9`
(`CHero::vf9` 0x14D03C, `r3 = clone`), com o guarda G1 (observador em `CPo::vf79` 0x290054 que devolve 1
quando `r3 == clone && r4 == 0`) ligado durante a chamada, e sem o `func_002F6C38` manual (o bytecode
agenda a raiz sozinho). Ler L1 de novo 2 quadros depois.

### 6.2 F2: nunca deixar o clone em queda infinita

Hoje `stream_leash` compara só `dx, dy`. Trocar por [código nos campos, palpite nos limiares]:

```
caiu   = rdpos(cl,2) < rdpos(hero,2) - 800.0f
semchao = rd32(cl + 0x390) == 0            ; GROUND_OBJECT
longe  = dx*dx + dy*dy > leash*leash
if (longe || caiu || (semchao por > 1500 ms)) {
    set_pos(cl, hero + (200, 0, +50, 1))   ; func_0046C884, r3 = cl, v2 = pos
    CStep::vf59 0x3458C4, r3 = cl          ; = SNAP_TO_GROUND (vcall 59 do CSo::SNAP_TO_GROUND 0x4DC1C4)
}
```

Com o pé de novo a < 50 cm do piso, o raio acerta, `func_001636E0` deixa de pedir queda e a
`CJumpSkill` termina pelo caminho normal. **Não** zerar `C4` nem escrever o componente `+0x380` à mão: o
`vf6` da `CJumpSkill` faz o `C4--`.

Também no spawn: o `give_clone_skills` põe o clone em `h1 + (200, 0, 0)`; somar `+50` em Z e chamar o
`vf59` logo depois do `set_pos` (e de novo depois do `func_00140C28`).

### 6.3 F3: observadores para fechar a seção 3.1 (retornam 0, filtrar pelo clone)

| Endereço | `r3` | Logar | Responde |
|---|---|---|---|
| 0x140170 (pedido do raio) | `sub = clone+0x380` | `vr[2]` (origem), `[sub+0xA0]`, `[sub+0xA4]` | origem/segmento no quadro em que perde o chão |
| 0x141254 (resultado) | `sub` | `r4` ticket, `r7` (hit; 0 = errou), `[r7+0x20]` se != 0 | O1: errou com origem boa = H1 |
| 0x170AC0 (`gun.vf41`) | gun do clone | `gun+0x71C` (estado antes), `[sub+0x10]`, `[sub+0x90]`, `[0x9BFC74]`, pos e `ctrl+0x10` | O2: de qual estado caiu |
| 0x1706C0 (pulo) | gun do clone | lr, `r4` | O3: se é pulo pedido (H3) |
| 0x16D36C | gun do clone | `r4` (estado novo), lr | sequência 0 -> 2 -> 7 |

Registrar em `coop_register` junto dos outros; filtrar com `rd32(r3+0x1C) == g_puppet_ref` (skill) ou
`r3 == g_puppet_ref + 0x380` (componente).

---

## 7. Leitura ao vivo (só leitura)

O `vm_base` desta build **não** tem tamanho `0x100010000`: achar casando os bytes do EBOOT em `0x10230`,
como em `/tmp/guestmem.py`.

```python
import struct, sys
pid = int(sys.argv[1]); H = [int(a, 16) for a in sys.argv[2:4]]
d = open('/home/th/Documentos/ps3infamou/work/EBOOT.elf', 'rb').read()
ph = struct.unpack('>Q', d[0x20:0x28])[0]; sz, n = struct.unpack('>HH', d[0x36:0x3a])
for i in range(n):
    t, fl, off, va, pa, fs, ms, al = struct.unpack('>IIQQQQQQ', d[ph+i*sz:ph+i*sz+56])
    if t == 1 and va <= 0x10230 < va + fs: code = d[off+0x10230-va:off+0x10230-va+32]
m = open(f'/proc/{pid}/mem', 'rb', 0); base = None
for l in open(f'/proc/{pid}/maps'):
    a, b = [int(x, 16) for x in l.split()[0].split('-')]
    if b - a >= 1 << 30:
        try: m.seek(a + 0x10230); x = m.read(32)
        except Exception: continue
        if x == code: base = a; break
rb = lambda ea, k: (m.seek(base + ea), m.read(k))[1]
u8 = lambda ea: rb(ea, 1)[0]
u32 = lambda ea: struct.unpack('>I', rb(ea, 4))[0]
s32 = lambda ea: struct.unpack('>i', rb(ea, 4))[0]
f32 = lambda ea: struct.unpack('>f', rb(ea, 4))[0]
v4 = lambda ea: tuple(round(x, 1) for x in struct.unpack('>4f', rb(ea, 16)))
print('views pad0/pad1/default', hex(u32(0xA058D0+0x67C)), hex(u32(0xA05F60+0x67C)), hex(u32(0xA32EB8)), 'now', u32(0x9BFC74))
for tag, h in zip(('h1', 'cl'), H):
    mg, s = u32(h+0x378), h+0x380
    g = u32(mg+0x34); c = u32(g+0x24) if g else 0
    print(tag, hex(h), 'pos', v4(h+0x90), 'vel', v4(u32(h+0xF4)+0x10), 'A8', s32(h+0xA8))
    print('  ground', hex(u32(h+0x390)), 'prev', hex(u32(h+0x3D0)), 'C0', u8(s+0xC0), 'C4', s32(s+0xC4),
          'st', s32(s+0xBC), 'zone', s32(s+0xCC), 't90', s32(s+0x90), 'q94', s32(s+0x94), 'ray', v4(s+0xA0))
    nt, no = s32(mg+0x40), s32(mg+0x54)
    print('  traits', nt, [s32(u32(mg+0x3C)+4*i) for i in range(min(nt, 32))])
    print('  options', no, [hex(u32(u32(mg+0x50)+4*i)) for i in range(min(no, 4))])
    o = u32(h+0x1D0); print('  obj+1D0', hex(o), o and s32(o+0x14))
    print('  gun', hex(g), 'state', g and s32(g+0x71C), 'fl494', g and hex(u32(g+0x494)), 'child', hex(c), c and hex(u32(c)))
    if c and u32(c) == 0x8D5E80:
        print('  run ranges', s32(c+0x54), 'E4', hex(u32(c+0xE4)), 'EC', hex(u32(c+0xEC)), 'F4', hex(u32(c+0xF4)),
              'want', v4(c+0x100), 'MIN', f32(c+0x40), 'ACC', f32(c+0x48), 'IS', f32(c+0xE8))
```

Uso: `python3 -I l1.py <pid> 493D5EA0 <clone>`. Ler com o clone parado, e de novo com o stick do pad 1
empurrado (a filha só vira `0x8D5E80` por alguns quadros antes da queda: rodar em laço a 50 Hz e imprimir
só quando `child == 0x8D5E80`).

---

## 8. Confiança

| Afirmação | Status |
|---|---|
| `0x8DEE38` = `CJumpSkill`; criada no estado 7 da gun (385/218) | código |
| Estado 7 vem de `gun.vf41` quando o raio de chão falta além da tolerância, em estado de chão | código |
| Clone caiu pelo mundo (z -9320, vz -5623, chão 0, cadeia gun > jump) | medido |
| Piso do personagem = raio `+75/-50` cm da junta raiz, assíncrono, callback em `sub+8` | código |
| Leash do `coop.c` ignora Z | código (`coop.c` `stream_leash`) |
| Corrida sem clipe (`run+0xEC == 0`) = velocidade zero, giro continua | código |
| Faixas/clipes chegam por traits/opções na criação da skill (`func_003A3830`) | código no mecanismo |
| Clone sem os traits/opções que o script dá ao h1 | **palpite forte** (L1) |
| Hero 1 configurado por bytecode do registro (`lr 0xFC0A8`) | medido (log) |
| Por que o raio perdeu o chão ao começar a correr | **aberto** (H1-H3, O1-O3) |
| Câmera do clone = `[0xA32EB8]` | código no caminho; valor de `pad1+0x67C`: não lido |
| Nenhum gate por `0xA011A4`/`0xA112B0`/joyid no caminho | código por ausência |
| Compartilhar objetos de opção entre managers é seguro | código no refcount; efeito colateral no h1: palpite |

## Apêndice. Endereços novos

| Endereço | O que é |
|---|---|
| 0x8DEE38 / 0x198CAC / 0x198BE0 / 0x19C7A4 / 0x19D2F4 | `CJumpSkill` vtable / vf5 / vf6 / vf8 / vf18 |
| 0x16DC3C | tabela de salto estado -> filha em `func_0016D36C` |
| 0x1636E0 / 0x13FD98 / 0x170AC0 | checagem de chão por quadro / "sem chão há muito" / `gun.vf41` -> estado 7 |
| 0x1706C0 / 0x170990 | pulo (`CHeroGunSkill::jump`) / pulo por entrada |
| 0x140C64 / 0x140170 / 0x284514 / [0xA332C0] | tick do componente / monta o raio / pede a consulta / sistema de consultas |
| 0x624D90 -> 0x1414C4 -> 0x141254 / 0x140F30 | callback do raio / grava chão `sub+0x10` |
| 0x140CD0 / 0x140C04 | `C4++` / `C4--` (start/stop da `CJumpSkill`) |
| 0x13FB70 / 0x13FA48 / 0x345710 | liga repasse do chão (`C0`) / repassa / `dono+0x1DE0 = apoio` |
| 0x3458B4 / 0x3458C4 | junta raiz `[obj+0xF8]+0x70` / `CStep::vf59` (snap ao chão) |
| 0x2F69F4 / 0x2F67E0 / 0x3A3830 / 0x343178 | liga skill / lista de provedores / aplica opções / `CStep::vf94` (opções do registro + `obj+0x1D0`) |
| 0x2F4A88 / 0x2F6564 / 0x4E174C / 0x4E17A0 | add trait / push options (nativo / script) |
| 0x4601C | ctor `CBalancedRunSkill` (defaults) |
| 0x43E250 / 0x189EB0 | `CView::set_joyid` / grava `pad+0x67C` |
