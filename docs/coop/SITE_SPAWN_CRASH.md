# Travamento + SIGSEGV depois do spawn pelo site (run7, 12/11/2026)

Run: `/tmp/play_run7.log`, core `coredumpctl 1243235` (SIGSEGV 16:53:14), estado
`work/runs/freezes/play-20261112-165020/stall-1.state`. Análise só de leitura: lift + core.

## Resumo

O segundo spawn pelo site estoura uma **lista inline de capacidade fixa 4** num
gerenciador singleton (`0x009D66A0`, vt `0x008DBF38`). O `push_back` não confere limite.
As entradas 5..8 (as 4 do P2) sobrescrevem o cabeçalho do array vizinho em `+0x40`
(data/count/cap), que passa a apontar para o heap do P2 com count ≈ 1,24 bilhão. O update
por quadro percorre esse "array" (o travamento) e depois o `erase` desliza memória do P2
0x14 bytes para baixo e solta refcounts de lixo. O SIGSEGV em `func_005047F0` é só a
ponta final.

## Cadeia do crash

| passo | o quê | tag |
|---|---|---|
| `func_001DB544` 0x1DB6C4 | laço principal: `func_00102A54(r3 = [[toc-0x7CAC]-0x7F88] = 0x009D66A0)` | [code] + [measured] |
| `func_00102A54` | update por quadro do gerenciador. `this+0x40` é um array de registros de 0x14 bytes `{RefPtr obj; u32 slot; u8 rgba[4]; u8 ativo@+0xC; u32 tempo@+0x10}`. Registro com `+0xC != 0` e já expirado → `func_0061E5A0(this+0x40, i, 1)` | [code] |
| `func_0061E5A0` | `erase(i, n)` do array de 0x14: desliza os elementos e, quando o refcount (`obj+4`) chega a 0, chama `func_00049150(obj)` | [code] |
| `func_00049150` | `if (p) p->vtbl[0xC/4]()` (release/destroy virtual) | [code] |
| final | "vtable" de lixo → OPD com código `0x10200` (`_init`) → `func_005047F0` (`__do_global_ctors_aux`: anda para trás numa tabela de OPDs até achar -1) com r2 de lixo → lê `0xD048FFFC` | fault [measured], início do passeio [guess] |

O log mostra isso antes do segfault: `[null-call] ... lr=0x00049188 r3=41330310`,
`GSTACK chain: func_0061E5A0+0x124 func_00102A54+0xF0 func_001DB544+0x188`, depois
dezenas de null-read/null-write em `func_0061E5A0`/`func_00049150` [measured].

## O gerenciador `0x009D66A0` (no core) [measured]

Construtor `func_001019F8` [code]:
```
this+0x10: data = this+0x20, count(+0x14) = 0     ; inline, 0x20..0x3F = 4 slots de 8 bytes
this+0x40: data = 0, count = 0, cap(+0x48) = 5, +0x4C = 0
this+0x50 = 0; this+0xCC/+0xD0 = 0; this+0xD4 = 0
```
`push_back` = `func_00101A88(this, a, b)` [code]: `e = data + count*8; count++;
e = {a, b}` mais weak-add (`func_004A3770(a+8, &e.a)`, `(b+8, &e.b)`). **Não confere
capacidade.** Único chamador: `func_0004B4D4` ← `func_004B7808`, um thunk nativo de script
(entrada na tabela de nativos `0x980134`, id `0xB13`, OPD `0x95DEB0`) que lê `{a, b}` dos
argumentos [code]/[measured].

Estado no core:
```
+0x10 data 0x009D66C0 (inline)  count 8     <- capacidade 4
 [0] 49447570/49448230  [1] 494484A0/49449160  [2] 494493D0/4944A090  [3] 4944A300/4944AFC0   herói 1
 [4] 4A07C530/4A07D1F0  [5] 4A07D460/4A07E120  [6] 4A07E390/4A07F050  [7] 4A07F2C0/4A439800   P2 (estouro)
+0x40 data 0x4A07C530  count 0x4A07D460  cap 0x4A07E120  ...   <- = entradas [4] e [5]
+0x50..+0x5F = entradas [6] e [7]
```
As 8 entradas são exatamente os objetos de **índice 611..618** nas listas dos dois
containers (C1 `0x49388580`, C2 `0x4A413BB0`, 679 objetos cada): `a` = vt `0x008F0358`,
`b` = vt `0x008E7EF8` (os dois estão no histograma do site) [measured]. Os objetos `a` do
P2 hoje começam com `0x41330310`, que é o antigo `+0x14` deles: o `erase` deslizou a
memória 0x14 bytes para baixo [measured].

O que o gerenciador faz: por par, chama `a->vf[0x12C/4]` / `vf[0x130/4]` e `func_0010186C`,
que aplica uma cor RGBA (padrão `0x825A..FF`) ao `b` com fade por tempo. Provavelmente
são widgets de HUD que piscam/tingem, 4 por herói [guess].

Travamento: o laço em `0x102AEC` itera `count = 0x4A07D460` registros de 0x14 a partir de
`0x4A07C530` (≈1,24e9 iterações, dá várias voltas no espaço de 32 bits), então o quadro
para ("no frame for 2500 ms") até um registro de lixo cair no `erase` [code]; o tempo é
[measured] (stall às 16:53:14, crash no mesmo segundo).

## O que NÃO resolve

- **Despawnar 611..618 via `func_001B1AC8` sozinho.** O estouro já aconteceu dentro do
  spawn. Ao morrer, os objetos zeram os weak slots, ou seja, `+0x40..+0x5C` do
  gerenciador, e `count` continua 8. Então `func_00102A54` chama `vf76` em `a = 0` [code].
- Mexer no weak global `0xA011A4`: não tem relação.

## Correção

### A (recomendada): guard no push_back
Acrescente `0x00101A88` em `tools/ppu_native_entries.py` (hoje ele não tem
`PPU_NATIVE_HOOK`) e faça o re-lift. Depois, em `coop.c`:
```c
/* SITE_SPAWN_CRASH.md: 0x9D66A0's pair list is inline with 4 slots and push_back has no
 * bound; the clone's 4 pairs would overwrite the +0x40 array header. Drop them. */
static uint32_t g_pairs_dropped;
static int on_pair_push(ppu_context* x)
{
    uint32_t t = (uint32_t)x->gpr[3];
    if (rd32(t + 0x10) != t + 0x20 || rd32(t + 0x14) < 4) return 0;   /* only the full inline list */
    g_pairs_dropped++;
    fprintf(stderr, "[coop] pair list 0x%08X full: dropped a=0x%08X b=0x%08X lr=0x%08X\n",
            t, (uint32_t)x->gpr[4], (uint32_t)x->gpr[5], (uint32_t)x->lr);
    return 1;   /* void function: no weak refs taken, nothing written */
}
/* ... */ ppu_native_register(0x00101A88u, on_pair_push);
```
Vale para qualquer instância da classe e para registros adiados (script rodando depois do
spawn). Os pares do P2 só ficam sem o tint/flash do gerenciador. Os objetos 611..618 do
C2 continuam vivos e sem weak ref no gerenciador, então podem ser despawnados depois sem
risco, se forem um HUD duplicado.

### B (sem re-lift): snapshot/restore em `make_site_clone`
```c
uint8_t snap[0x50]; memcpy(snap, vm_base + 0x9D66B0u, 0x50);           /* +0x10..+0x5F, antes do spawn */
/* ... coop_call_addr(c, 0x00158998u) ... */
uint32_t n = rd32(0x9D66B4u);
for (uint32_t i = 4; i < n && i < 8; i++) {                             /* tirar os weak refs do P2 */
    uint32_t s = 0x9D66C0u + 8 * i, a = rd32(s), b = rd32(s + 4);
    if (a) { saved = *c; c->gpr[3] = a + 8; c->gpr[4] = s;     coop_call_weak_remove(c); *c = saved; }
    if (b) { saved = *c; c->gpr[3] = b + 8; c->gpr[4] = s + 4; coop_call_weak_remove(c); *c = saved; }
}
memcpy(vm_base + 0x9D66B0u, snap, 0x50);                                 /* count 4 e cabeçalho +0x40 de volta */
```
A ordem importa: weak-remove **antes** do restore. `func_004A38E0` só mexe no cabeçalho
weak do objeto (`obj+8`/nós do pool), não no slot [code: `func_004A3770`]. Isso só cobre
registros feitos dentro de `func_00158998` (que é o caso do run7, [guess] pelo timing).
Se o script registrar mais tarde, estoura de novo, e por isso a opção A é a preferida.

### Verificação
Depois do spawn, logar `rd32(0x9D66B4)` (tem que ser 4) e `rd32(0x9D66E4)` (count do
array de 0x14: tem que ser pequeno; o ctor reserva cap 5, e o valor normal em jogo não foi medido). Com A, conferir que aparecem 4 linhas
"pair list ... dropped" por spawn do P2.
