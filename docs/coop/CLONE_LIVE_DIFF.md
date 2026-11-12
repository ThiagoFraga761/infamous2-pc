# Clone x herói 1 ao vivo: diff de memória (`/tmp/herodiff.py`)

Leitura **só de memória** (`/proc/<pid>/mem` aberto `O_RDONLY`) do processo `MyGameRecomp` (pid 506628),
em 12/11/2026 15:50-15:52. Nada foi escrito no jogo, nenhum processo foi parado ou reiniciado, `coop.c`
não foi editado. Herói 1 = `0x493D5EA0` (`[0xA011A4]` batia), clone = `0x49E24050` (os dois com vtable
`0x8DD9F8` CHero), endereços tirados do `/tmp/play_run4.log`.

Saídas brutas: `/tmp/herodiff_snap.txt` e `/tmp/herodiff_snap.json`.

Legenda: **[medido]** = li o valor nesta sessão; **[palpite]** = interpretação, com o teste que confirma.

---

## 0. Resumo

1. **O clone está caindo, 93 m abaixo do chão [medido].** `pos.z` (`+0x98`) = **-9320.6** no clone contra
   14.03 no herói 1 (o herói anda entre 11 e 17 no log). A velocidade do controle (`ctrl+0x10`/`+0x40`) do
   clone é **(10.0, -145.5, -5623.3)**, a do herói 1 é ~0. Sem chão (`+0x390 = 0`), skill ativa
   **`CJumpSkill`** em vez de `CBalancedIdleSkill`. No ar a gun skill só deixa girar: é o "gira no lugar e
   não corre". A causa da queda não está provada; o suspeito é a ativação de zona (item 4).
2. O estado de solve **não** é a causa nesta foto: `+0xA8 = 1` nos dois [medido] (C1 do `CLONE_RUN.md` está
   resolvido pelo wake do `coop.c`).
3. O clone não tem um conjunto de objetos ligados que o herói 1 tem (`CParticleSystem`, `CAnimation`,
   `CStimulus`, `CSo`, `CUno`, `CFill`...). Explica bem "sem efeitos". Bate com os links do site
   (`0x2A1FC0`), que o caminho de spawn do clone não roda (`CLONE_SPAWN_INIT.md`).
4. **A amostragem de 60 s não gerou dado.** O jogo ficou **pausado** quase o tempo todo (189 de 200 janelas
   de 2 s após o spawn com `vf83 0` nos dois heróis). Depois o mundo recarregou (`CHero ctor again:
   0x4A243D40, new world`; o clone não foi recriado) e a janela fechou às 15:52:15. O script caiu na
   última leitura. **Nada se mexia, então não sai lista de "muda no herói 1 e fica parado no clone".**
   O script foi corrigido para parar limpo e salvar o parcial (seção 5).

---

## 1. Suspeitos ordenados pelo quanto explicam "não anda / sem animação"

| # | Campo | Herói 1 | Clone | Leitura |
|---|---|---|---|---|
| 1 | `+0x98` pos.z, `ctrl(+0xF4)+0x68` | `14.03` | **`-9320.61`** | caiu 93 m abaixo do herói; `stream_leash` do `coop.c` só mede **xy**, então não traz de volta [medido; o leash: código] |
| 1 | `ctrl+0x10..0x18` vel, `ctrl+0x40..0x48` vel nova | `(0, 0, 0.0004)` | **`(10.0, -145.49, -5623.28)`** | queda livre congelada pela pausa [medido] |
| 1 | `+0x390` objeto de chão | `0x43C1E070` (CSo) | **`0`** | sem contato com o chão [medido] |
| 1 | `+0x1DE0` apoio (`CStep::vf32`) | `0x43C1E070` | **`0`** | idem [medido] |
| 1 | `+0x514/+0x518/+0x528` | `43C1E070 / 43C1E330 / 43C1E070` | `0 / 0 / 0` | bloco de contato com o chão [palpite: contato] |
| 1 | `+0x520/+0x524`, `+0x1568` | `1 / 305`, `305` | `-1 / -1`, `-1` | id de superfície/material do chão (305 nos dois do h1) [palpite] |
| 1 | `+0x51C` | `0x00050000` | `0` | flags de contato [palpite] |
| 1 | skill filha `*(gun+0x24)` | `0x494A1F70` **CBalancedIdleSkill** | `0x49E20000` **CJumpSkill** | no ar; a `CBalancedRunSkill` (locomoção de chão) nunca é escolhida [medido] |
| 1 | `gun+0x71C` | `0` | `7` | estado da gun skill (17 para o `vf18`; 7 = ar?) [medido; semântica: palpite] |
| 2 | `mgr(+0x378)+0x28/+0x2C` | `-1 / -1` | **`0x17F (383) / 0xB4`** | o `SET_ROOT_SKILL` agendado (o mesmo `383/0xB4` do log `SCHED_3421F8`) **continua pendente**, mesmo com a raiz `CHeroGunSkill` criada (`mgr+0x34 = 0x49D2CC30`). Ou o manager não consome, ou alguém agenda de novo [medido; causa: palpite] |
| 3 | `+0x384` idx em `0xA331E0` | `0` | `17` | clone registrado na tabela de ativação [medido] |
| 3 | `+0x43C` estado da ativação | `4` | `5` | estado diferente [medido] |
| 3 | `+0x444 / +0x448 / +0x44C` (C4/C8/CC) | `0 / 15 / 15` | `1 / -1 / 14` | **zona 14 contra 15**; C8 = -1. Hipótese: a zona do clone não está carregada/ativa, sem colisão por baixo, e ele cai [palpite forte; testar em §4] |
| 3 | `+0x14F4`, `+0x196C` | `0`, `0` | `17`, `17` | o mesmo 17 do `+0x384` em outros dois lugares [medido] |
| 4 | `+0x30` | `0x495503A0` **CParticleSystem** | `0` | sem efeitos [medido] |
| 4 | `+0x1420` | `0x493760F0` **CAnimation** | `0` | animação extra que falta no clone [medido] |
| 4 | `+0x110 / +0x114 / +0x118` | CSo / **CStimulus** / CSo | `0 / 0 / 0` | anexos [medido] |
| 4 | `+0x4C`, `+0x184`, `+0x1338` | ptr de heap | `0` | sem vtable conhecida no alvo [medido] |
| 4 | `+0x1F20` | CMeleeComboMeter | `0` | |
| 4 | `+0x2560` | CProxySite | `0` | |
| 4 | `+0x25A8`, `+0x2610` | CUno | `0` | |
| 4 | `+0x2604/+0x2608/+0x260C` | CFill (3) | `0` | |
| 4 | `+0x2BB4` | CCameraVolume | `0` | |
| 4 | `+0x1F24..0x1F30`, `+0x2548..0x25A4`, `+0x2774..0x281C` | ints pequenos (1, 2, 4, 8, 0x23, 0x28, 0x33, 0x64...) | `0` | blocos de configuração que o herói 1 recebeu e o clone não: parece dado de script/link [palpite] |
| 5 | bloco `+0xBD0..+0x1220` (e trechos de `+0x3A0..0x7FF`) | `0` | floats não nulos (619 palavras no CHero inteiro são "só o clone tem float"; 70 são o contrário) | **o contrário**: o clone tem dado onde o herói 1 tem zero. Também `+0x840..0x94C` (duas cópias iguais, passo 0xA0, de palavras como `34D70000`/`B4CFC3D2`) e lixo em `ctrl+0x0C = 0x81`, `ctrl+0x31..0x33 = 25 4B 48`, `ctrl+0x34 = 0x00B2D254`. Ou é estado de queda/ragdoll/IK, ou é memória do heap não zerada no `CHero::Create` do clone [palpite; testar em §4] |
| 6 | `+0x374` (byte `+0x376`) | `00` | `F0` | `FROZEN` (`+0x375`) = 0 nos dois [medido] |
| 6 | `+0x5C` | `0` | `-1` | inofensivo (`CLONE_RUN.md` §0.5) |
| 6 | `+0x2BC` joy id | `0` | `1` | esperado |
| 6 | `model(+0x190)+0x610` (byte) | `00` | `FF` | só importa com `+0x66C != 0`; o byte `+0x66C` é 0 nos dois [medido] |

**Iguais, ou diferentes mas normais [medido]:** `+0x14/+0x18` (D, X), `+0x1C = 0` (sem pai: C6 ok),
`+0x58..0x5B`, `+0xA8 = 1`, `+0x1D8 = 0`, `+0x2B4` pad (`0xA065F0` nos dois: o mesmo objeto de pad),
`+0x380` vtable da ativação, `+0x38C` dono, `+0x3D0 = 0x43C1E070` **nos dois** (o clone conhece o chão
do herói 1, mas não está nele; idem `+0x450` no clone), `ctrl` vtable `0x8F2D68`, `ctrl+8 = 0`,
`ctrl+0x30` byte 1. `+0xA4` = 391 contra 1 (é só o índice na lista de solve). `+0x20..0x2C` apontam
para vizinhos de lista diferentes (CPatrolLoc/CMapBorders/CXo/CWarp contra CNpc): normal.

---

## 2. Como os itens se ligam [palpite, ordenado]

1. O clone fica sem chão. Pela ativação de zona (item 3: zona 14, estado 5, na tabela `0xA331E0`) ou por
   entrar no mundo sem a colisão em volta. Cai, a gun skill troca para `CJumpSkill`, e no ar o stick só
   gira. **Isso explica "gira mas não anda" sozinho**, mesmo com `+0xA8 = 1`.
2. O `stream_leash` (`coop.c`) compara só `dx, dy`. Um clone que cai bem embaixo do herói nunca passa do
   leash e fica caindo para sempre. Quando o leash dispara, ele põe `z = z do herói`, então o clone volta,
   cai de novo e as posições xy do log mudam (`clone (-55105,-12110)` etc.).
3. "Sem animação/efeitos": `+0x30` `CParticleSystem`, `+0x1420` `CAnimation`, `+0x114` `CStimulus` e os
   objetos de nível (`CFill`, `CUno`, `CProxySite`, `CCameraVolume`) vêm dos links do site
   (`func_0029F7F4` -> `0x2A1FC0`), que o clone não recebe. Parte do "sem animação" pode ser só o
   `CJumpSkill` parado em queda.
4. O `383/0xB4` pendente no manager é um efeito colateral a esclarecer. Não impede a raiz atual de rodar,
   já que a gun skill existe e troca filhas.

---

## 3. Limites desta leitura

- **Foto de jogo pausado.** O contador `vf83` dos dois heróis estava em 0. A velocidade e a posição são o
  último quadro antes da pausa. Por isso a amostragem não mostrou nada.
- Ponteiro de heap foi reconhecido por faixa (`0x40000000..0x4C000000`, alinhado) e vtable no alvo
  (`0x8D0000..0xB2E000`, nomes de `work/runs/re/symbols.json`). Um float como `0x416079C4` (14.03) cai na
  faixa: campo "ptr" sem vtable no alvo pode ser float.
- Subobjetos lidos com janela fixa (`ctrl` 0x80, `mgr` 0x80, `model` 0x700, pad 0x700, skill 0xA00, outros
  0x400, nível 2 0x100). Campos além da janela não entram.
- Pares de subobjetos de classes diferentes, ou com um lado nulo, só aparecem como linha de objeto. Não
  há diff campo a campo deles.

---

## 4. Leituras que fecham as hipóteses (só leitura)

| Testa | Como |
|---|---|
| queda | `sample` com o jogo **rodando**: `pos span` do clone em z grande e `ctrl+0x48` negativo = caindo. Comparar `+0x98` logo depois de um `stream_leash` (log "put back beside the hero") |
| zona | `+0x44C` (CC) do clone contra o do herói 1 com os dois lado a lado. Se o clone fica em 14 com o herói em 15, ler `[0xA01300]` (mapa de bits de zonas) para o bit 14 |
| chão | `+0x390` do clone logo após o leash: vira `0x43C1E070` por um quadro e cai para 0? |
| lixo de heap | `+0xBD0..0x1220` do clone **no quadro do ctor** (observador em `CHero ctor`): se já vem não zero, é alocação não zerada |
| pendente | `mgr+0x28` do clone ao longo do tempo: se nunca volta a -1, o manager do clone não consome o agendamento |

---

## 5. Ferramenta

```
python3 -I /tmp/herodiff.py <pid> auto auto snap            [--json out.json]
python3 -I /tmp/herodiff.py <pid> auto auto sample 60 20    [--json out.json]
python3 -I /tmp/herodiff.py <pid> 493D5EA0 49E24050 snap     (endereços explícitos)
```

- `auto` pega o último `hero 2 = 0x... global back to 0x...` do `/tmp/play_run4.log`. **Depois de um
  "new world" esse par fica velho**: passar os endereços na mão.
- `snap`: classes `equal`, `differs-plausible` (ponteiros próprios, floats, auto-relativos), `state-diff`
  (ints pequenos diferentes), `SUSPECT` (0/-1 de um lado e ponteiro/flag/código do outro), `suspect-float`
  (0 contra float, agrupado em faixas) e `OBJ` (subobjeto nulo de um lado ou de outra classe).
  Segue os ponteiros do CHero um nível, `ctrl`/`mgr`/`model`/pad, a cadeia de skills (`mgr+0x34`,
  `+0x24`) e os ponteiros com vtable dentro de cada skill (nível 2).
- `sample N hz`: conta as trocas por palavra nos mesmos objetos e lista "muda no herói 1, constante no
  clone" (>= 2% das amostras) e o contrário. Mostra também a variação de posição e do stick, o histograma
  de `+0xA8` e as cadeias de skill vistas. **Para limpo** se o processo sai, se `[0xA011A4]` muda ou se a
  vtable do clone muda, e avisa quando nada mudou (jogo pausado). Essa correção ainda não rodou contra o
  jogo vivo: o jogo fechou antes.
