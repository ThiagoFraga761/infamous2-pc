# Clone sem poderes: tabela de handlers, sync de poderes, efeitos e leitores do herói global

Leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, `work/runs/re/{symbols,index}.json`, vtables
lidas direto do ELF) e leitura **só de leitura** de `/proc/786589/mem` (run `/tmp/play_run5.log`,
h1 = `0x493D5EA0`, clone = `0x49E3A880`, guest base `0x7F1F00000000`). Nada foi escrito no processo, nada
foi morto; `coop.c` e o build não foram tocados. Scripts de leitura em `/tmp/cpow/` (`lib.py`, `elf.py`,
`globalreaders.txt`).

Marcas: **[code]** = li a instrução/dado; **[measured]** = lido na memória do jogo rodando; **[guess]** =
hipótese, sempre com a leitura que decide.

---

## 0. Resumo

1. **A tabela de poderes do clone já está cheia.** Com o init de script (`func_001B0BCC`) rodando no
   `give_clone_skills`, a `CHeroGunSkill` do clone (`0x4A1F2F30`) tem **45 handlers**, os mesmos 45
   índices de poder do h1, objetos próprios (vtables iguais, `+0x4` = gun do clone, `+0x8` = clone,
   `+0x14` = classe de slot igual à do h1). **[measured]** Quem grava é `SET_POWER_HANDLER` (0x4DC9EC ->
   `func_001691F8`), que **não sobrescreve** slot já ocupado (`if [skill+0x91C+4p] != 0: return`). **[code]**
2. **Mas os handlers mandam o evento para os objetos do h1.** `handler+0x28` é a referência fraca do
   `CLo` de script do poder; nos 37 handlers com essa referência (vtables 0x8DE010/0x8DDF10/0x8DDF58), o
   valor do clone é **o mesmo `CLo` do h1** (filhos do h1, índices 382..422 do container `C1`).
   Também apontam para objetos do h1: `gun+0x718` (`STRAFE_CAMERA`, `CCmSnipe` idx 338), `gun+0xCF8`
   (`CProxySite` idx 283), `gun+0xC14` (`CUno` idx 594), `handler[88]+0x30` (`CCmSnipe` 0x49413B60),
   `handler[50]+0x30` (0x49413810). **[measured]** Motivo: o bytecode de init recebe `r4 = obj+0x18 = X`
   (`CProxyFile` 0x4938EFC0), e o clone herdou o `X` do h1, cujo `+0x1C` é o container do h1. **[code +
   measured]**
3. **O caminho C++ do poder é por dono, não global.** Handlers leem pad em `[[h+8]+0x2B4]`, energia em
   `func_00149AE0(dono, powerk)` / `func_0014BF4C(dono, powerk)`, a gun lê `dono+0x2B4` e
   `CPo::get_VIEW(dono)`. O evento (`func_00049544`) leva 2 argumentos: `&handler.dono (+8)` e
   `&handler.powerk (+0x10)`. **[code + measured: `handler+0x3C/+0x40` = `handler+8` / `handler+0x10`]**
   O que o `CLo` faz com isso é bytecode de script, não lido. **[lacuna]**
4. **Os efeitos são do container do site, nunca criados por poder.** 159 `CParticleSystem` e 8
   `CLightningWrap` são filhos diretos do h1 (mais 7 `CLightningWrap` debaixo de `CSo` do mesmo
   container); os `CLo` de poder são folhas (`CLo` tem 0x60 B, sem filhos). **[measured]** O clone tem 5
   filhos: 3 `CAnimation`, `CAnimBlendStrafe`, `CAnimBlendBar`. Nenhum efeito. **[measured]**
5. **O sync 0x162D38 não é estado do clone.** Ele só reconcilia o loadout **do save** (`S+0x1C0..0x1F8`,
   global) com a tabela da skill e grava o cache `+0xA9C`, que **só ele lê**. **[code: `--disp 0xa9c`]** O
   loadout é lido direto de `S` pela gun e pelo `CHeroPowersManager` (slot 10 em 0x16B4B0 e 0x33F998).
   **[code]** Pular o sync no clone não tira nada dele: o h1 mantém `S` coerente e os dois usam o mesmo
   loadout. Com a tabela do clone igual à do h1, o sync do clone seria um no-op; a briga só acontecia com
   a tabela vazia. **[code + measured]**
6. **Leitores do global no caminho de poder**: poucos, e um só é "do poder" de verdade (handler 0x8DDFA0
   do poder 41). O resto é atribuição de dano (`func_001B023C(x, [0xA011A4])`), escudo, arco de raio por
   quadro, parkour. Tabela e ganchos na seção 4.

Conclusão: o que falta para P2 disparar **com os efeitos dele** não é a tabela. São os **objetos de
poder e de efeito próprios** (`CLo` de poder, partículas, `CLightningWrap`), que só o spawn do site
cria. Recomendação: **R2 do CLONE_ANIMATION** (segundo herói via `func_00158998`). Depois, os ganchos de
troca do global da seção 4.

---

## 1. Estado medido agora **[measured]**

| Leitura | h1 | clone |
|---|---|---|
| gun (`[[h+0x378]+0x34]`) | `0x4949F5F0` vt 0x8DE430 | `0x4A1F2F30` vt 0x8DE430 |
| handlers em `gun+0x91C` | 45 | 45 (mesmos índices: 1-8, 11-18, 21-28, 31-37, 40-47, 50, 53, 54, 56, 59, 88) |
| `+0x28` dos handlers com ref | 21 `CLo` distintos do h1 | **os mesmos** (37/37 no `C1`) |
| `gun+0x130 / +0xB04` | `0x69377` / `0x8D62` | iguais (constantes) |
| `gun+0x718 / +0xCF8 / +0xC14` | objetos do h1 | **os mesmos objetos do h1** |
| `gun+0xC00` `CHeroPowersManager` | `0x49BFCDE0` (dono h1) | `0x4A47CD60` (dono clone, `+0x24` = view `0x49291680`) |
| `gun+0xA9C` cache do sync | 5 (= `S+0x9284`) | `-1` (sync pulado) |
| `gun+0x910` `CURRENT_POWERK` | -1 | -1 |
| `gun+0x71C` estado | 0 (idle) | 14, folha `CBarSkill` arg 201 (pendurado numa barra, `z = 92`, chão `0x454FA870`) |
| `h+0x110` filhos | 518 | 5 (3 `CAnimation`, `CAnimBlendStrafe`, `CAnimBlendBar`) |
| `h+0x1420` piscar | `0x493760F0` | `0x4A424020` (próprio) |
| `h+0x18` `X` / `h+0x5C` | `0x4938EFC0` / 0 | `0x4938EFC0` / -1 |
| `S+0x1C0` slots | `32 38 -1 -1 -1 11 1A -1 -1 -1 8 2B -1 -1 -1` | (global) |
| view do pad (`pad+0x67C`) | pad0 `0x49291680` | pad1 **0** -> padrão `[0xA32EB8]` = `0x49291680` |
| `0xA011A4` | h1 | |

Layout do handler (76 B, ctor `func_00155470`, preenchido por `func_001691F8`) **[code + measured]**:

| Campo | Conteúdo |
|---|---|
| `+0x0` | vtable: 0x8DE010 (35 poderes), 0x8DDF10 (88, mira com câmera), 0x8DDF58 (50), 0x8DDFA0 (41); 7 entradas com vtable 0x8DE0D8 têm outro layout |
| `+0x4` / `+0x8` / `+0xC` | gun / dono (`[gun+0x1C]`) / `gun+0xB20` (vf2 0x1553B0) |
| `+0x10` / `+0x14` | powerk / classe de slot (o que `func_001624E4` devolve) |
| `+0x1C` / `+0x20` | r10 / f1 do `SET_POWER_HANDLER` |
| `+0x28` | **ref fraca** ao `CLo` do poder (lista de fracos do alvo) |
| `+0x2C` | r7 (-1 = sem gate de `gun+0xB20`) |
| `+0x30` | **ref fraca** secundária (câmera `CCmSnipe` no 88) |
| `+0x3C/+0x40` | argumentos do evento: `&+8`, `&+0x10` |
| `+0x48` | objeto devolvido pelo evento 2083 (contado por referência) |

Eventos (`func_00049544(r3 = [h+0x28], r4 = id, r5 = 0, r6 = 2, r7 = h+0x3C, r8 = 0)`) **[code]**:
`vf5` 0x1566E0 -> 2083; `vf6` 0x155A20 -> 2084; `vf8` 0x155944 -> 2085 (depois de
`func_00149AE0(dono, powerk)`; com `+0x44` setado chama `func_0014BF4C(dono, powerk)`).

---

## 2. Quem preenche a tabela **[code + measured]**

- `CHeroGunSkill::SET_POWER_HANDLER` 0x4DC9EC monta os argumentos do vetor de script e chama
  `func_001691F8(r3 = skill, r4 = powerk, r5, r6 = ref, r7, r9 = ref2, r10, f1)`. Só ele grava
  `skill+0x91C+4p` (único chamador: `SET_POWER_HANDLER`).
- No clone, quem disparou as chamadas foi o script do registro rodado por `func_001B0BCC` (log linhas
  2981-2984: `SET_ROOT_SKILL lr=0xFC0A8` no clone) **e** a raiz que o `coop.c` aplica em seguida: depois
  disso a tabela tem 45. **[measured]** Como o init rodou **antes** da raiz existir (`root 0x00000000
  pending 383/0xB4` no log), os `SET_POWER_HANDLER` não saem do bytecode de init direto: saem de algum
  evento posterior do script da instância (`obj+0x10`) ou do start da gun. **[guess]** O observador P0.1
  fecha isso.
- As referências são resolvidas pelo `X` passado ao interpretador (`func_000FB9C8(code, obj, X, 0)`): com
  `X` do h1, índice de container vira objeto do h1. **[code: CLONE_SPAWN_INIT §2.6 + measured: `[X+0x1C] =
  C1 = 0x49388550`, 679 objs, `C1.objs[383] = CLo` do poder 1]**

---

## 3. O sync de poderes 0x162D38 e "estado de poder próprio"

O que ele faz está em CLONE_AUTOSAVE §2.1. O que importa aqui:

| Peça | Onde mora | Por herói? |
|---|---|---|
| handlers, powerk ativo `+0x910`, estado `+0x71C`, `CHeroPowersManager +0xC00`, `+0x48` do handler | na gun / no handler | **sim** (medido: objetos próprios) |
| energia | `func_00149AE0/0014BF4C(dono, powerk)` | sim **[code: sem global]** |
| loadout (`S+0x1C0..0x1F8`), desbloqueios (`func_001251C0(S, p)`) | save global `S = 0x9F7620` | **não**, compartilhado por desenho |
| cache `+0xA9C` | gun | só `func_00162D38` lê **[code]** |

Leitores de `S` no caminho de poder **[code]**: `func_0016B368` (de `CHeroGunSkill::vf8`) lê
`S+0x1E8` (slot 10) em 0x16B4B0; `func_0033F614` (`CHeroPowersManager::vf5`) lê `S+0x1E8` em 0x33F998;
`LPOWERK_FROM_BTNK` -> `func_001664B0`.

Então:

- **Manter o pulo do sync no clone (`on_power_sync`) está certo e basta.** O clone não perde nada, porque
  nada lê o cache dele e o loadout que ele usa é o do `S`, mantido pelo sync do h1.
- Se quiser que o clone sincronize sozinho (por exemplo, para sobreviver sem o h1), troque o pulo por
  "pula se a tabela não bate com a do h1". Sem divergência o sync não muda slot nenhum, não chama
  `128C74` nem `127EDC`, e não há laço de autosave:

```c
/* coop.c: substitui on_power_sync */
static int on_power_sync(ppu_context* x)
{
    uint32_t cl = g_puppet_ref, sk = (uint32_t)x->gpr[3];
    if (!cl || !g_hero) return 0;
    uint32_t m = rd32(cl + 0x378);
    if (!m || sk != rd32(m + 0x34)) return 0;                 /* not the clone's gun: game code */
    uint32_t g1 = rd32(rd32(g_hero + 0x378) + 0x34);
    if (!g1) return 1;
    for (uint32_t p = 0; p < 96; p++) {                       /* same answer as func_001624E4 */
        uint32_t a = rd32(g1 + 0x91C + 4 * p), b = rd32(sk + 0x91C + 4 * p);
        int32_t sa = a ? (int32_t)rd32(a + 0x14) : -1, sb = b ? (int32_t)rd32(b + 0x14) : -1;
        if (sa != sb) return 1;                               /* diverges: skip, it would rewrite S */
    }
    return 0;                                                 /* equivalent: let it run, it is a no-op */
}
```

- **Loadout separado para P2** (P2 com outros poderes nos botões) não é barato: exige trocar `S+0x1C0` por
  um array do clone em todo leitor (os três acima mais `func_00162D38`, `func_000F0020`,
  `func_00128F44`). Fora do escopo; anotado.

---

## 4. Leitores do herói global e do pad 0 no caminho de poder/mira/projétil

Varredura de `data_refs`/`reads` por 0xA011A4 (129 funções; lista em `/tmp/cpow/globalreaders.txt`) e
por 0xA05800..0xA06800 (pad). Limite: só pega acesso por slot de TOC; código que recebe o herói em
registrador, ou script que lê a variável do herói, não aparece. **[code]**

### 4.1 Técnica: troca curta do global (para o hook nativo)

```c
/* coop.c. Run the lifted body with 0xA011A4 = subject, then put h1 back. */
static __thread int t_swap;
static int swap_call(ppu_context* x, uint32_t subject, void (*body)(ppu_context*))
{
    if (t_swap || !g_puppet_ref || subject != g_puppet_ref) return 0;   /* nested entry or not P2: lifted runs */
    uint32_t old = rd32(0xA011A4u);
    wr32(0xA011A4u, subject);              /* raw write: NOT func_004A3770/38E0, nothing keeps it */
    t_swap = 1; body(x); t_swap = 0;
    wr32(0xA011A4u, old);
    return 1;                              /* body already ran on this ctx: skip the outer lifted one */
}
```

`body` é um `coop_call_*` novo em `main.cpp` (`func_X(c); COOP_DRAIN(c);`). O `PPU_NATIVE_HOOK` da
entrada chama o hook de novo quando `body` entra: o `t_swap` faz ele devolver 0, e o corpo liftado roda.
**[code: `PPU_NATIVE_HOOK` = `if (s_nat && s_nat(ctx)) return;`, ppu_native_entries.py:137]** Cada
endereço vai para `PROBES` em `tools/ppu_native_entries.py` e precisa de relift, igual ao 0x162D38.
Risco: outra thread lendo `0xA011A4` durante a janela. **[guess]** que é só a thread do jogo.

### 4.2 Tabela

| # | Endereço do gancho | Quem lê o global e para quê | Sujeito (como saber que é P2) | Substituição |
|---|---|---|---|---|
| G1 | **0x1B023C** `func_001B023C(r3 = x, r4 = h)` | "x pertence a h" (sobe a cadeia por vcall #14). 10 chamadores. Passam `[0xA011A4]` (vi o `lwz r4, [0xA011A4]` antes do `bl`): `CBullet::vf18` 0x73310, `CAmmo::vf54` 0x73558, `CAmmo::vf78` 0x7457C, `func_00072D34` (`CBullet::vf33`), `CDamageRec::get_IS_DAMAGE_FROM_HERO` 0xC8590 (`[rec+0x64]`). Leem o global mas não conferi o registrador: `func_000482A4/0x488D0` (área do `CHeroShield`), `func_001D9FE8` (música). Não leem o global: `func_000C8564`, `CLo::IS_DAMAGE_ANCESTOR` 0x4E14E4 (script passa o `h`) **[code]** | `r4 == [0xA011A4]` | rodar o liftado; se `r3 == 0` e `g_puppet_ref`: rodar de novo com `r4 = clone`; devolver 1. Dano/bala/munição de P2 contam como "do herói" (XP, karma, missão, reação de NPC). Sem troca de global |
| G2 | **0x15795C** (`vt_008DDFA0::vf8`), **0x157B3C** (vf5), **0x157B34** (vf6), **0x155FE0** (vf13), **0x1568AC** (vf16) | handler do **poder 41** (classe 0x8DDFA0, família TK/arremesso 0x391xxx..0x393xxx): `func_00391650` compara objetos com `[hero]+0x390` (chão); `func_00391E80` 0x391F58 e `func_003924B0` 0x3929A8 comparam com o herói / o chão dele **[code]**; papel exato do poder 41 **[guess]** | `[r3+8]` (dono do handler) | `swap_call(x, rd32(r3+8), coop_call_<vf>)` |
| G3 | **0x48A0C** `CHeroShield::vf34` | lê `[0xA011A4]` e chama `CHero::get_RETICLE_SIDE` 0x14D2C0 nele: escudo de P2 orienta pelo retículo do h1 **[code]** | dono do escudo: `[r3+0x1C]` **[guess]**, conferir no P0.4 | `swap_call` |
| G4 | **0xF691C** (chama `func_000F0020` e `func_000F1E1C`, de `func_000F6F50` <- laço principal 0x1DB544) | sistema por quadro de alvos/arco: `F0020` faz gate `get_slot([hero].gun, powerk) != 10` (tabelas iguais = mesmo resultado, inofensivo); `F1E1C` guarda o herói em `r21` em 0xF1FB8 (exclusão do próprio atirador?) **[guess]** | por pedido, não por chamada: sem sujeito no registrador | **não enganchar ainda**. P0.3 mostra se raio de P2 acerta P2 ou ignora o h1 |
| G5 | `func_0014B654` (de `func_000C73CC`) | lê `[hero]+0x2BB3/0x2BB0` (flags de FX de dreno) **[code]** | desconhecido | baixo; depois de ver o dreno de P2 |
| G6 | **0x22A174** `CBarSkill::vf5`, **0x228A68** vf8 (-> `func_00225168` 0x2251D0); **0x221DC0** `CPoleSkill::vf5`, **0x2218E0** vf6, **0x2218D8** (-> `func_00221274` 0x2213B0/0x221678); `CEdgeSkill` `func_00214408` 0x21442C | pad e identidade de `[0xA011A4]`. **O clone está numa barra agora** (`CBarSkill` arg 201) obedecendo o pad do h1 **[measured + code]** | `[r3+0x1C]` (dono da skill) | `swap_call` em cada vf |
| — | pad 0 direto | nenhum no caminho de poder. Handlers e gun leem `dono+0x2B4` (0x155810, 0x156128, 0x157724, 0x176B14). `CAnimation::vf19` só cai no pad 0 se o dono não for de pad (vcall #11 falso) **[code]** | | nada |
| — | mira | `CPo::get_VIEW(dono)`: joyid 1 -> `pad1+0x67C = 0` -> view padrão = a câmera do h1 **[measured]**. P2 mira na direção da câmera única. O handler 88 (0x8DDF10, `vf5` 0x156830 usa `get_VIEW`, `+0x30` = `CCmSnipe` **do h1**) e `gun+0x718 STRAFE_CAMERA` (`CCmSnipe` do h1) vão puxar a câmera de P1 quando P2 mirar com precisão **[guess no efeito]** | `[r3+8]` | tela única: bloquear o 88 para P2 (`hook 0x156830`: `return [r3+8] == clone`, devolve sem rodar) até ter câmera de P2 |

Fora do caminho de poder (IA, missão, música, UGC): o resto das 129 funções. Não mexer.

---

## 5. Receita, em ordem

Tudo no ponto limpo do `puppet_tick`, thread do jogo, `*c` salvo e restaurado (padrão `make_clone`).

### P0. Observadores (devolvem 0; filtrar por clone/h1)

| # | Endereço | Logar | Fecha |
|---|---|---|---|
| P0.1 | 0x4DC9EC `SET_POWER_HANDLER` | `[r3+0x1C]` (dono), `lr`, `backtrace()`, `r4[0]` powerk, refs `r4[2]`/`r4[3]` com vtable e `[ref+0x1C]` | quem chama depois do init (§2) |
| P0.2 | 0x49544 `func_00049544` | só se `r4` em {2083, 2084, 2085}: `r3`, `[[r7]]` (dono), `[[r7+4]]` (powerk) | se o botão de P2 chega no handler do clone |
| P0.3 | 0x73268 ctor `CBullet`; 0x4566C0 `CLightningWrap::set_IS_ACTIVE` | `r3`, `lr`; depois do ctor, a cadeia de `[b+0x1C]` | de quem é a bala de P2 e qual raio acende |
| P0.4 | 0x48A0C `CHeroShield::vf34` | `r3`, `[r3+0x1C]`, `[r3+0x2B0]` | sujeito do G3 |

Teste: P2 aperta R1 (raio) com o clone parado. Se P0.2 mostra 2083 com dono = clone e P0.3 mostra um
`CLightningWrap` filho do **h1** acendendo: confirma o §0.2 e vai para P2.

### P1. Sync de poderes

Manter `on_power_sync` (pulo). Opcional: a versão por equivalência do §3. Nenhuma das duas reabre o laço
de autosave.

### P2. Objetos de poder próprios: R2 (recomendado)

Fazer o R2 do CLONE_ANIMATION §3 (`func_00158998(r3 = out, r4 = site)`, `site = [C1+0x34] =
0x43320CD0`, vtable 0x8DE0F8, lista do site com 1 container hoje, `[site+0xA8] = 0`). Todas as funções
estão liftadas (`func_00158998` em ppu_recomp_005, `func_002A2B78`/`func_0029F950` em 001, `func_001B1AC8`
em 000). Mudanças do lado de poder:

1. Não chamar `func_001B0BCC` nem `func_002F6C38` à mão para o H2: o `func_0029F7F4` do site roda o init,
   e a raiz `383/0xB4` sai agendada pelo script. Se depois de 2 quadros `mgr+0x34` ainda for 0 com
   `mgr+0x28 = 383`, aplicar `func_002F6C38(r3 = mgr, r4 = 383, r5 = 0xB4)` como hoje.
2. `on_power_sync` passa a comparar com a gun do H2 (`g_puppet_ref = H2`).
3. Aceite **[medir]**:
   - `C2 = [out]`, `[C2+0x28] == 679`, `H2 = [[C2+0x24]]`;
   - para todo handler do H2 com `+0x28`: `[h+0x28]` está em `C2.objs` e `[[h+0x28]+0x1C] == H2`;
   - `gun2+0x718/+0xCF8/+0xC14` em `C2.objs`;
   - `H2+0x110` com 513 filhos, 159 `CParticleSystem`;
   - `[0xA011A4] == h1`, `pad0+0x600 == h1+0x2B0`.
4. Singletons do passo R2.7 (HUD/câmera): tirar o mínimo. Os `CCmSnipe`/`CCameraVolume` do H2 ficam,
   porque os handlers de mira precisam deles; o efeito na câmera única é o risco do §4 "mira".

### P2b. Plano B, mantendo o clone atual (experimento barato, efeito parcial)

Só redireciona o **destino do evento**; os efeitos continuam os do h1, a menos que o script do `CLo`
use o argumento 0 (o dono). Serve para provar ou derrubar essa hipótese.

Para cada `CLo` distinto `L` nos handlers do clone (21 hoje):

1. `N = func_001B2494(r3 = [L+0x14] (registro), r4 = [clone+0x18] (X), r5 = clone)`, com `t_in_spawn`
   ligado (não é `CHero`, mas o caminho é o mesmo do `make_clone`);
2. `func_001B0BCC(r3 = N)` (init do registro do `CLo`);
3. em cada handler `h` do clone com `[h+0x28] == L`: `func_004A38E0(r3 = L+8, r4 = h+0x28)`;
   `wr32(h+0x28, N)`; `func_004A3770(r3 = N+8, r4 = h+0x28)` (a mesma troca de ref fraca do
   `func_001691F8` 0x169324..0x169350);
4. guardar os `N` para o teardown (`func_001B1AC8(r3 = N)` antes de soltar o clone).

Teste: P0.3. Se o raio de P2 sai do corpo de P2, o `CLo` usa o dono do evento e o P2b basta para o raio.
Se sai do h1, só o R2 resolve.

### P3. Ganchos do global, depois do P2

Na ordem: **G1** (atribuição de dano, sem troca de global, risco baixo), **G6** (barra/poste: o clone já
fica preso), **G2** (poder 41), **G3** (escudo, depois do P0.4), bloqueio do **88** enquanto houver
câmera única. G4/G5 só com evidência do P0.3.

Código do G1:

```c
static __thread int t_own;
static int on_owned_by(ppu_context* x)          /* 0x1B023C: r3 = x, r4 = h -> r3 = 1 if x belongs to h */
{
    uint32_t cl = g_puppet_ref, h = (uint32_t)x->gpr[4];
    if (t_own || !cl || !x->gpr[3] || h != rd32(0xA011A4u)) return 0;
    ppu_context in = *x;
    t_own = 1; coop_call_owned_by(x); t_own = 0;          /* main.cpp: func_001B023C(c); COOP_DRAIN(c); */
    if ((uint32_t)x->gpr[3]) return 1;
    uint64_t lr = x->lr; *x = in; x->gpr[4] = cl;
    t_own = 1; coop_call_owned_by(x); t_own = 0;
    x->lr = lr;
    return 1;
}
```

`func_001B023C` é folha nos registradores não voláteis (só salva `r31`), então rodar duas vezes no mesmo
`ctx` é seguro. **[code]**

---

## 6. Riscos

- **R2**: os 679 objetos a mais e o script do herói em dobro (CLONE_ANIMATION §3, riscos). Heap: não medi.
- **Script do `CLo` que lê o herói global por conta própria**: não aparece na varredura de TOC. Pior, o
  evento 2083 devolve um objeto guardado em `handler+0x48` (contado por referência), então o script deve
  seguir **assíncrono**, fora de qualquer janela de `swap_call`. **[guess]** Com R2 isso só importa se o
  script usar a variável global do herói em vez do pai ou do argumento. P0.3 mostra.
- **Câmera única**: mira de precisão de P2 (88, `STRAFE_CAMERA`) usa câmera do container. Com R2, uma
  `CCmSnipe` do H2 ativa disputa a câmera com o h1.
- **G1** faz tudo de P2 contar como do herói, inclusive gatilhos de missão por dano. Em co-op é o
  esperado.
- **Troca crua do global**: se o h1 morrer durante a janela, o valor restaurado é velho. Janela de uma
  chamada; desprezível.

---

## 7. Confiança

| Afirmação | Marca |
|---|---|
| clone com 45 handlers próprios, mesmos índices e `+0x14` do h1 | measured |
| `+0x28` dos handlers do clone = `CLo` do h1 (37/37 no `C1`); `+0x718/+0xCF8/+0xC14` do h1 | measured |
| causa: `X` herdado do h1 no init (`func_000FB9C8(code, obj, X)`) | code + measured |
| `func_001691F8` não sobrescreve slot ocupado; `+0x28/+0x30` são refs fracas | code |
| handler: pad, energia e evento usam o dono `+8`; argumentos do evento = `&dono`, `&powerk` | code + measured |
| eventos 2083/2084/2085 em vf5/vf6/vf8 do 0x8DE010 | code |
| efeitos são filhos do container do site; `CLo` de poder são folhas | measured |
| o que o script do `CLo` faz com o evento | lacuna (P0.2/P0.3) |
| `+0xA9C` só lido pelo sync; loadout e desbloqueio vêm de `S` | code |
| sync do clone com tabela igual é no-op | code (raciocínio sobre §2.1 do CLONE_AUTOSAVE) |
| quem chama `SET_POWER_HANDLER` depois do init | guess (P0.1) |
| G1..G6: acesso ao global | code; papel do poder 41, sujeito do escudo, G4: guess |
| view de P2 = câmera do h1 | measured |
| clone pendurado numa `CBarSkill` obedecendo o pad do h1 | measured (estado) + code (leitor) |
