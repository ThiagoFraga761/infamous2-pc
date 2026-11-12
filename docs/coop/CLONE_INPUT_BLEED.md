# Ações que saem nos dois Coles: o que o código descarta, o que sobra e a receita

Sintoma (Thiago, 12/11/2026, com print): "algumas coisas, quando faz, os 2 fazem ao mesmo tempo". Exemplo:
o anel de choque/carga em volta do Cole aparece nos dois. A movimentação é independente.

Fontes: leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, `work/runs/re/{symbols,index}.json`,
varredura de slots de TOC com `/tmp/cpow/elf.py`), `work/port/coop.c` e
`~/tools/ps3recomp-infamous/libs/input/cellPad.c`. Scripts de leitura em `/tmp/bleed/dis.py`.
**O jogo não estava rodando** (`pgrep MyGameRecomp` vazio), então nada aqui é medido. Nada foi escrito,
morto ou recompilado; `coop.c` não foi tocado.

Marcas: **[code]** = li a instrução/dado; **[measured]** = lido na memória do jogo; **[guess]** = hipótese,
sempre com a leitura que decide.

---

## 0. Resumo

1. **O disparo de poder em C++ é por dono e não vaza.** `func_001638BC` (chamada de `CHeroGunSkill::vf8` via
   `func_00172BBC`, e de `func_001705B4`) percorre os 9 botões da tabela `0x6EE700..0x6EE724`, pega o
   poder do botão no loadout global `S+0x1C0+4*btn`, testa o botão no pad **do dono da skill**
   (`[[skill+0x1C]+0x2B4]`, vcall #0) e só então chama o handler `skill+0x91C+4*powerk`. **[code]**
   Nenhuma função da faixa da gun e dos handlers (0x150000..0x180000) lê o global `0xA011A4` nem o pad 0
   (varredura de TOC das 129 leitoras do global e das 67 do pad 0). **[code]** O host também separa as
   portas (`PS3RECOMP_PAD_FIRST_PORT`, teclado só se funde na porta 0). **[code]** Ou seja: um aperto no
   pad de P1 não faz a gun de P2 disparar por esse caminho, nem o contrário.
2. **O que sobra é o script.** O handler manda o evento 2083/2084/2085 para o `CLo` do poder
   (`func_00049544`), e o resto (clip, partícula, raio, anel) é bytecode. O script tem um nativo que
   devolve **o herói global**: id **0x9AF**, OPD `0x95EC48`, `func_004C223C` -> `func_00050510`
   (`lwz r3, [0xA011A4]`), que grava uma ref fraca a `[0xA011A4]` no slot de saída. **[code]** Qualquer
   script do container do P2 (`CLo` de poder, script de instância do H2, `CStimulus`/`CLoList`/`CWorld`
   duplicados) que pede "o herói" por esse nativo recebe o **H1**. Há também o nativo **0xA07**
   (`func_004BA0FC` -> `func_0004D5F0`): zona sob a posição do herói global. **[code]**
3. **O jogo mantém a pilha de VMs de script em execução**: `func_000FC878` (laço do interpretador,
   `r3 = vm`) faz `func_00076AE0(0x9BF760, vm)` na entrada e `func_00076B08(0x9BF760)` na saída; a pilha é
   `{data = [0x9BF770], count = [0x9BF774]}` e o `self` da VM é `[vm+4]` (`func_000FA748`). **[code]**
   Então, dentro de um nativo, dá para saber **qual objeto de script** está perguntando, sem pilha nossa.
   É isso que torna a correção F1 barata.
4. **Estado compartilhado que espelha "estado", não "ação"** (os dois sentidos, sem aperto nenhum):
   pontos pesados `CURRENT_HEAVY_MAGIC_POINTS` = `S+0x38` (`CHero::get/set` 0x149B44/0x14AE18), combo
   e ultra de melee em bits de `S` (`func_00124CA8(S, 64)` em `CHero::set_CURRENT_MELEE_COMBO`), loadout
   `S+0x1C0..`, e a cor do raio vem do herói global (`func_0014B654` lê `[0xA011A4]+0x2BB0..0x2BB3`).
   **[code]** Se o "anel" do print for um indicador de carga (iônico/ultra), ele aparece nos dois por isso,
   não por input.
5. **Direção do espelho: não medida.** Pelo código, o mais provável é **P2 -> P1** em ações cujo script usa
   o nativo 0x9AF (o `CLo` do P2 age sobre o H1) e **P1 -> P2** só se algum script fora do container do P2
   guardou o H2 durante a janela do spawn, quando o global era o H2. **[guess]** A seção 3 (O0) decide
   em um teste de 2 minutos.

---

## 1. O que o código descarta **[code]**

### 1.1 Host

`cellPad.c`: cada controle SDL vai para a porta `k + off`, com `off = 1` sob
`PS3RECOMP_PAD_FIRST_PORT=1`; teclado e mouse só se fundem na porta 0 (`pad_merge`, `pad_poll_keys`).
Nada copia botões de uma porta para outra. Com o movimento independente, os sticks já provam que P1 e P2
chegam em `0xA058D0` e `0xA05F60` separados.

### 1.2 Seleção e disparo de poder

`func_001638BC(skill, r4)`:

| Passo | Instrução | O que é |
|---|---|---|
| botão | `r28 = 0x6EE700 .. 0x6EE724` (9 entradas) | índice do botão |
| poder | `lwzx r31, S, (btn*4 + 0x1C0)` (0x163930) | loadout **global** `S+0x1C0` |
| pad | `r11 = [skill+0x1C]; r29 = [r11+0x2B4]` (0x1638D0, 0x163904) | pad **do dono** |
| aperto | `pad->vcall#0(func_00155360(btn), f1)` (0x16396C) | botão do dono |
| handler | `[skill + 0x91C + 4*powerk]` (0x16397C..0x16398C) e `vcall#4` | tabela da gun do dono |

Leitores do pad 0 por slot de TOC (67 funções): câmera (`CCmInterpolated::vf44`), roda de poderes
(`CRadialMenu::vf2/vf3/vf75/vf76`), `CPo::get_VIEW`, `CPo::vf79`, `CView::set_joyid`, nativos de vibração
(`func_0004D268..0004D4F4` -> `func_002D1xxx`), o fallback de vibração do `CAnimation::vf19`. Nenhum na
faixa 0x150000..0x180000. Consequência lateral: só o pad 0 abre a roda de poderes, e o loadout é um só.

Os ajudantes `func_001895EC/00189638/00189684/001896D0` somam contadores dos dois pads (`+0x640`,
`+0x648`, `+0x64C`, `+0x650`) quando recebem `joyid = -1`. Quem passa `-1` é IA (`func_00162A64` <-
`func_000683CC`). Não é caminho de poder.

### 1.3 Nossos ganchos

| Gancho | Pode espelhar? |
|---|---|
| `on_power_sync` 0x162D38 | não: só pula o sync da gun do H2 (CLONE_POWERS §3) |
| `on_owned_by` G1 0x1B023C | não dispara nada; só faz dano/bala do H2 contar como "do herói" (inclusive em `CHero::vf49`, 0x14BC4C/0x14BDB0, quando o H1 é atingido pelo H2) |
| G6 barra/poste | troca o global por uma chamada só; se o script rodar nessa janela, o nativo 0x9AF devolve H2 (sentido contrário, janela de uma chamada) |
| `on_pair_push` 0x101A88 | não: só derruba os 4 pares de tint do C2 |
| `on_claim_pad` 0x290054 | não: impede o H2 de tomar o pad 0 |

---

## 2. O que sobra: script e estado global

### 2.1 Caminho do evento **[code]**

`handler vf5/vf6/vf8` -> `func_00049544(r3 = [h+0x28] (CLo), r4 = 2083..2085, r7 = h+0x3C)` ->
`func_00049340`: pega a instância `[CLo+0x10]`, confere o handler (`func_003236CC(inst, id, 21)`), tira
uma VM do pool `0xB2DA20`, `func_000FA748(vm, CLo)` (`self = [vm+4]`), `func_00100BEC` ->
`func_001007A4`/`func_00100318` -> `func_000FC878` (laço). Os argumentos do evento são `&dono` e
`&powerk` (CLONE_POWERS §1).

Com o spawn pelo site, o H2 tem os `CLo` dele (`[X+0x1C] = C2`, CLONE_SPAWN_INIT §1.1 passo 5): o
evento do P2 chega no `CLo` do C2. **[code no caminho; guess: a tabela do H2 não foi medida depois do R2]**

### 2.2 Onde o script vira "o herói global" **[code]**

| Nativo | Função | Faz |
|---|---|---|
| 0x9AF (OPD `0x95EC48`, tabela em `0x97ECAC`) | `func_004C223C` -> `func_00050510` | `*r4 = [0xA011A4]` com troca de ref fraca (`func_004A38E0`/`func_004A3770`) |
| 0xA07 (OPD `0x95E390`, tabela em `0x97F1E8`) | `func_004BA0FC` -> `func_0004D5F0` | zona de `CXo::get_pos([0xA011A4])` em `0xA01300` |

O nativo 0x9AF ignora o `r3` de entrada (sobrescreve com `[toc] = 0x9BF61C`). Quem pergunta só se sabe
pela pilha de VMs (§0.3).

### 2.3 Hipóteses, com o que cada uma prevê

| # | Mecanismo | Sentido | Prevê no O0 |
|---|---|---|---|
| H-A | script do container do P2 pede o herói pelo 0x9AF e anima/dispara no H1 (`hero.GUN.TRIGGER_POWER`, clip, efeito) | P2 -> P1 | P2 aperta: 1 evento com dono H2; nativo 0x9AF com `self` no C2; `TRIGGER_POWER`/efeito no H1 |
| H-B | script fora do C2 (nível, missão, os 4 `CWorld`/22 `CStimulus` duplicados) guardou o H2 na janela do spawn (global = H2 durante todo o `func_00158998`) e age sobre ele | P1 -> P2 | nativo 0x9AF chamado com `t_in_spawn` e `self` fora do C2; depois, P1 aperta e algo dispara no H2 sem evento com dono H2 |
| H-C | efeito do `CLo` acende objetos dos dois containers (busca por nome/classe, lista global) | os dois | 1 evento, `trigger`/`IS_ACTIVE` em objetos do C1 **e** do C2 |
| H-D | estado global de carga (`S+0x38`, bits de combo/ultra) desenhado por herói | os dois, sem aperto | anel aparece nos dois sem nenhum evento 2083..2085 |
| H-E | reação de vítima: a onda de P1 acerta o H2 (ou a de P2 acerta o H1) e ele toca a reação de choque | quem estiver perto | evento só do atacante; `CHero::vf49` do outro herói no mesmo quadro |

---

## 3. Receita, em ordem

Tudo no padrão do `coop.c`: thread do jogo, `*x` salvo/restaurado. **Cada endereço novo vai para
`PROBES` em `work/tools/ppu_native_entries.py` e pede relift**; os que rodam o corpo pelo `coop_call_addr`
também precisam de um `case` em `port/main.cpp`.

### O0. Observadores (devolvem 0) — fazer primeiro

| # | Endereço | Filtro | Logar |
|---|---|---|---|
| O1 | 0x00049544 `func_00049544` | só `r4` em 2083..2085 | `r3` e mundo dele, dono `[[r7]]`, powerk `[[r7+4]]`, `lr` |
| O2 | 0x004C223C nativo 0x9AF | sempre (contar; logar com limite) | `self` da VM do topo, vtable e mundo dele, `t_in_spawn`, `[0xA011A4]` |
| O3 | 0x004DCB90 `TRIGGER_POWER`, 0x004DCB4C `FIRE_CURRENT_POWER`, 0x004DCB28 `UNTRIGGER_CURRENT_POWER` | sempre | dono da gun `[r3+0x1C]`, `self` da VM, `[r4]` |
| O4 | 0x004E3B8C `CParticleSystem.trigger`, 0x004566C0 `CLightningWrap.IS_ACTIVE` (set) | objetos de C1/C2 | `r3`, mundo, `self` da VM |
| O5 | 0x0014BB94 `CHero::vf49` (dano recebido) | `r3` é H1 ou H2 | quem, `lr` |

```c
/* docs/coop/CLONE_INPUT_BLEED.md O0. Read-only: every hook returns 0. */
#define VMSTK_DATA 0x9BF770u   /* func_00076AE0/76B08 on 0x9BF760: running script VMs {data, count} */
#define VMSTK_N    0x9BF774u
static uint32_t script_self(void)
{
    uint32_t n = rd32(VMSTK_N), data = rd32(VMSTK_DATA);
    if (!n || n > 64 || !ok(data + 4 * (n - 1), 4)) return 0;
    uint32_t vm = rd32(data + 4 * (n - 1));
    return ok(vm, 8) ? rd32(vm + 4) : 0;
}
/* 2 = the clone's world (H2, an object of its container, or parented under one), 1 = hero 1's, 0 = other */
static int world_of(uint32_t o)
{
    for (int i = 0; i < 8 && ok(o, 0x60); i++) {
        if (g_puppet_ref && o == g_puppet_ref) return 2;
        if (o == g_hero) return 1;
        uint32_t x = rd32(o + 0x18);
        if (ok(x, 0x20)) {
            uint32_t c = rd32(x + 0x1C);
            if (g_site_c2 && c == g_site_c2) return 2;
            if (g_hero && c == rd32(rd32(g_hero + 0x18) + 0x1C)) return 1;
        }
        o = rd32(o + 0x1C);                       /* parent */
    }
    return 0;
}
static const char* W[3] = { "lvl", "P1", "P2" };
static int obs_event(ppu_context* x)
{
    uint32_t id = (uint32_t)x->gpr[4];
    if (id < 2083 || id > 2085 || !g_puppet_ref) return 0;
    uint32_t o = (uint32_t)x->gpr[3], a = (uint32_t)x->gpr[7];
    uint32_t own = ok(a, 8) && ok(rd32(a), 4) ? rd32(rd32(a)) : 0, pk = ok(a, 8) && ok(rd32(a + 4), 4) ? rd32(rd32(a + 4)) : 0;
    fprintf(stderr, "[bleed] ev %u to 0x%08X(%s) owner 0x%08X(%s) powerk %d lr=0x%08X\n",
            id, o, W[world_of(o)], own, W[world_of(own)], (int)pk, (uint32_t)x->lr);
    return 0;
}
static uint32_t g_hero_asks[3];
static int obs_hero_native(ppu_context* x)
{
    if (!g_hero) return 0;
    uint32_t s = script_self(); int w = world_of(s);
    if (g_hero_asks[w]++ < 40 || t_in_spawn)
        fprintf(stderr, "[bleed] script asks the hero: self 0x%08X vt 0x%08X (%s) spawn %d global 0x%08X\n",
                s, ok(s, 4) ? rd32(s) : 0, W[w], t_in_spawn, rd32(0xA011A4u));
    return 0;
}
static int obs_gun_call(ppu_context* x)
{
    uint32_t sk = (uint32_t)x->gpr[3], own = ok(sk, 0x20) ? rd32(sk + 0x1C) : 0, s = script_self();
    if (!g_puppet_ref) return 0;
    fprintf(stderr, "[bleed] gun call lr=0x%08X gun of 0x%08X(%s) by self 0x%08X(%s)\n",
            (uint32_t)x->lr, own, W[world_of(own)], s, W[world_of(s)]);
    return 0;
}
static int obs_fx(ppu_context* x)
{
    uint32_t o = (uint32_t)x->gpr[3]; int w = world_of(o);
    if (!g_puppet_ref || !w) return 0;
    uint32_t s = script_self();
    fprintf(stderr, "[bleed] fx 0x%08X vt 0x%08X (%s) by self 0x%08X(%s)\n", o, rd32(o), W[w], s, W[world_of(s)]);
    return 0;
}
static int obs_damage(ppu_context* x)
{
    uint32_t h = (uint32_t)x->gpr[3];
    if (g_puppet_ref && (h == g_hero || h == g_puppet_ref))
        fprintf(stderr, "[bleed] damage to %s lr=0x%08X\n", h == g_hero ? "P1" : "P2", (uint32_t)x->lr);
    return 0;
}
/* coop_register, under PS3RECOMP_COOP_BLEED=1 (0x49544 is hot: the id test comes first):
 *   ppu_native_register(0x00049544u, obs_event);    ppu_native_register(0x004C223Cu, obs_hero_native);
 *   ppu_native_register(0x004DCB90u, obs_gun_call); ppu_native_register(0x004DCB4Cu, obs_gun_call);
 *   ppu_native_register(0x004DCB28u, obs_gun_call); ppu_native_register(0x004E3B8Cu, obs_fx);
 *   ppu_native_register(0x004566C0u, obs_fx);       ppu_native_register(0x0014BB94u, obs_damage); */
```

`world_of` usa `obj+0x18 = X` e `[X+0x1C] = container` (CLONE_SPAWN_INIT §1.1 passo 5, §2.1) e `obj+0x1C`
= pai. **[code]** `g_hero`, `g_puppet_ref`, `g_site_c2`, `t_in_spawn` e `rd32`/`ok` já existem no
`coop.c`; o bloco vai depois de `make_site_clone`.

**Teste** (os dois parados, a 3 m um do outro, depois a 15 m): P1 faz a ação que espelha, 5 s parado; P2
faz a mesma. Leitura:

| O que o log mostra | Mecanismo | Ir para |
|---|---|---|
| um `ev` com dono P2, depois `script asks the hero ... (P2)` e `gun call`/`fx` no **P1** | H-A | F1 |
| `script asks ... spawn 1` com `self` `lvl`/`P1` no spawn; P1 aperta e sai `fx`/`gun call` no **P2** sem `ev` com dono P2 | H-B | F1 + F2 |
| um `ev`, `fx` em objetos **P1 e P2** pelo mesmo `self` | H-C | F3 |
| anel nos dois sem nenhum `ev` | H-D | F4 |
| um `ev` do atacante e `damage to` o outro no mesmo segundo; some a 15 m | H-E | F5 |
| `ev` com dono P1 **e** P2 no mesmo aperto | contraria §1.2 | conferir `[H2+0x2B4]` e `[H1+0x2B4]` (devem ser 0xA05F60 / 0xA058D0) |

### F1. "O herói" do script = o herói do mundo de quem pergunta (provável para H-A e H-B)

Gancho no nativo 0x9AF: quando o `self` da VM do topo é do mundo do P2, roda o nativo com o global
trocado para o H2 (mesma técnica do G6: escrita crua, uma chamada, sem listas fracas no global; o nativo
faz a troca de ref fraca no slot de saída dele mesmo).

```c
/* CLONE_INPUT_BLEED.md F1: script native 0x9AF (func_004C223C) hands the caller's own hero.
 * main.cpp coop_call_addr: case 0x004C223Cu: func_004C223C(c); break;   PROBES: 0x004C223C */
static __thread int t_hero_native;
static uint32_t g_hero_redirects;
static int on_get_hero(ppu_context* x)
{
    uint32_t cl = g_puppet_ref, h1 = rd32(0xA011A4u);
    if (t_hero_native || !cl || h1 != g_hero || world_of(script_self()) != 2) return 0;
    uint64_t lr = x->lr;
    wr32(0xA011A4u, cl);
    t_hero_native = 1; coop_call_addr(x, 0x004C223Cu); t_hero_native = 0;
    wr32(0xA011A4u, h1);
    x->lr = lr;
    g_hero_redirects++;
    return 1;
}
```

Mesma coisa para o nativo 0xA07 (`0x004BA0FC`, zona do herói) se o O2 mostrar o script do P2 chamando os
dois. Aceite: repetir o teste do O0; a ação de P2 só sai no P2, e `g_hero_redirects` sobe quando P2 age.
Risco: script do P2 que **guardou** o H1 antes do gancho continua com ele até perguntar de novo; por isso
o gancho tem que estar ativo antes do spawn (registro no `coop_register`, como os outros).

### F2. Janela do spawn (só se o O2 mostrar `spawn 1` com `self` fora do P2)

Durante `func_00158998` o global é o H2 (o ctor do `CHero` o toma, `make_site_clone` só devolve no fim),
e nesse momento `g_puppet_ref` e `g_site_c2` ainda são 0, então o `world_of` não reconhece o C2. Regra
segura para a janela: com `t_in_spawn` ligado e `[0xA011A4] != g_hero`, se `world_of(self) == 1` (mundo
do P1), rodar o nativo com o global = `g_hero`; qualquer outro `self` (o C2 novo, que dá 0) segue vendo o
H2, que é o global da janela. Script de nível (`0`) que pergunte nessa janela continua levando o H2: o O2
mostra se existe; se existir, guardar a vtable dele e tratar por vtable.

### F3. Efeito que acende nos dois containers (H-C)

Depende de como o `CLo` acha o efeito. Com o O4 mostrando o `self` e o objeto do C1 acendido pelo `CLo`
do C2, procurar no O4 o `lr` e, nele, o nativo de busca (nome/classe/lista). Correção do mesmo molde do
F1: no nativo de busca, filtrar o resultado pelo `world_of(self)`. Não dá para escrever antes de ver qual é.

### F4. Estado de carga compartilhado (H-D)

Se o anel for indicador de carga: `CHero::get_CURRENT_HEAVY_MAGIC_POINTS` 0x149B44 e
`CHero::set_CURRENT_HEAVY_MAGIC_POINTS` 0x14AE18 recebem o herói em `r3` e leem/gravam `S+0x38`.
Gancho: `r3 == g_puppet_ref` -> ler/gravar um inteiro do P2 (getter: `x->gpr[3] = g_p2_heavy; return 1`;
setter: `g_p2_heavy = (int32_t)x->gpr[4]; return 1`, sem `Persist_MarkDirty`). **[code nos dois acessores;
guess que não há leitor direto de `S+0x38` fora deles]** — conferir com `who.py` por leitores de
`[0x9F7658]` antes. O combo de melee (`func_00124CA8(S, 64)`, `func_0014AAC4`, `func_0014ABF4`) é bit de
desbloqueio, não estado por luta; não mexer.

### F5. Reação de vítima (H-E)

Não é bug de co-op: é a onda de um acertando o outro. Se o Thiago quiser imunidade entre os dois: em
`CHero::vf49` (0x14BB94), quando `r3` é H1 ou H2 e a origem do dano é o outro herói, devolver sem rodar.
O G1 já faz o dano do P2 contar como "do herói", e `CHero::vf49` testa `IS_DAMAGE_FROM_HERO` em 0x14BC4C e
0x14BDB0, então o H1 já pode estar ignorando o P2; o contrário (onda do P1 no H2) não passa por G1.
**[code nas chamadas; guess no efeito]**

---

## 4. Riscos

- **F1 em scripts de nível**: missão que pergunta o herói recebe H1, como hoje (só `self` do mundo do P2 é
  redirecionado). Gatilhos de missão continuam no P1.
- **Troca crua do global**: mesma janela do G6, uma chamada de nativo. Se o H1 morrer dentro dela o valor
  restaurado é velho; desprezível.
- **Pilha de VMs**: `count > 64` ou ponteiro inválido -> `self = 0` -> mundo 0 -> nada redirecionado
  (falha fechada).
- **Objetos sem `X` de container** (criados por script depois do spawn): `world_of` sobe pelo pai
  (`+0x1C`) até 8 níveis; se o pai for o H2 entra no P2, senão fica como nível.

## 5. Confiança

| Afirmação | Marca |
|---|---|
| host separa as portas; teclado só na 0 | code |
| `func_001638BC`: loadout global, pad do dono, handler da gun do dono | code |
| nenhuma leitora do global/pad 0 por TOC em 0x150000..0x180000 | code (limite: base em registrador não aparece) |
| nativo 0x9AF = herói global com ref fraca; 0xA07 = zona dele | code |
| pilha de VMs em `0x9BF760+0x10`, `self = [vm+4]` | code |
| `CURRENT_HEAVY_MAGIC_POINTS` em `S+0x38`; cor do raio pelo herói global | code |
| H2 com `CLo` próprios após o spawn pelo site | code no caminho, não medido |
| qual mecanismo produz o anel do print e em que sentido | guess (O0 decide) |
