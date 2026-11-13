# Poderes próprios do P2 (gelo do Kuo, fogo do Nix)

Leitura estática do `EBOOT.elf` (`work/tools/re/who.py -d`, tabelas lidas direto do ELF) e do arquivo
`STATE` do save (formato aberto, big-endian). Implementação em `work/port/coop.c` (bloco
`P2_POWERS.md`), chave `[coop] p2_powers`, variável `PS3RECOMP_COOP_P2_POWERS`.

Marcas: **[code]** = li a instrução/dado; **[measured]** = lido no save ou no log do jogo rodando;
**[guess]** = hipótese.

---

## 0. Resumo

1. **Não existe "pacote" como objeto.** Cada poder (`powerk` = índice do enum de munição em `0x9833FC`)
   tem uma palavra de flags em `S+0x40+4*p` (`S = 0x9F7620`) e um **lado de karma** fixo na tabela
   estática `0x6EDAF8[p]` (rodata). "Gelo" = os poderes do lado herói (4..6), "fogo" = os do lado infame
   (0..2). **[code]**
2. **O karma escolhe na hora de consultar, não grava nada.** `func_001251C0(S, p)` ("disponível") pede as
   flags (`func_00124B38`) e, se o poder não está forçado, compara o lado do poder com o nível do karma
   atual (`S+0x20`, float) em `func_00125074`. **[code]**
3. **Duas flags de tempo de execução mandam nos predicados C++:** `0x8` = ligado (todo predicado com
   `raw = 0` devolve 1 antes de olhar karma), `0x10` = desligado. O script do menu de poderes tem um teste a
   mais que elas não satisfazem (§5). O serializador do save grava as flags com máscara `0x27`: **0x8 e
   0x10 nunca vão para o arquivo.** **[code]**
4. **O que o P2 ganha:** enquanto `S` está com o loadout do P2 (o `lo_use` que já existia: a gun do P2 e
   o menu de poderes do P2), `S` também está com as flags do P2: o lado do pacote com `0xF`, o outro lado
   com `0x10`, o resto como as do P1, e a faixa de karma do P2 cobre o lado dele. Loadout inicial do P2 = o do P1 com o poder elemental do pacote nos
   slots do mesmo grupo.
5. **Save:** gancho novo no serializador (`0x12591C`): ele sempre roda com o loadout, as flags e o karma
   do P1. Provado no buffer do save com `S` no P2 e no arquivo `STATE` antes/depois (§5).
6. **Medido:** P2 com fogo dispara o FirebirdDash no R2 enquanto o P1 dispara o raio; o menu do P2 ainda
   mostra o padrão da classe no lugar de Firepool/Firebird (não fechado).

---

## 1. O que está em `S` **[code + measured]**

`S = 0x9F7620` (TOC `[0x9405BC]`, CLONE_AUTOSAVE 1.1). O serializador `func_0012591C(r3 = S+0x20, r4 =
writer)` escreve, nesta ordem (offset no arquivo `STATE` = offset em `S` - 0x1C):

| `S+` | Arquivo | Conteúdo | Save de teste (`_0`) |
|---|---|---|---|
| — | 0x000 | versão, constante 82 | 82 |
| 0x20 | 0x004 | float: **karma atual** (passa por `func_001C1F80`) | 2562,2 |
| 0x24 | 0x008 | float: karma mínimo já alcançado **[guess no nome]** | -500,5 |
| 0x28 | 0x00C | float: karma máximo já alcançado **[guess no nome]** | 2576,0 |
| 0x2C..0x3C | 0x010..0x020 | 5 ints (dois transformados por `func_001C1FC8/1C2010`) | |
| **0x40 + 4p** | **0x024 + 4p** | **flags do poder p**, p = 0..95, gravadas `& 0x27` | ver §3 |
| **0x1C0 + 4i** | **0x1A4 + 4i** | **loadout**: 15 slots (`-1` = vazio) + 1 palavra | `50 56 - - - 11 26 - - - 8 43 - - -` |
| 0x5E0.. | | lista de pares (≤ 999), floats `0x5F0`... | |

Leitores do loadout: CLONE_POWERS §3 (`func_0016B368`, `func_0033F614`, `func_00162D38`...).

### 1.1 Flags do poder (`S+0x40+4p`) **[code]**

| Bit | Quem escreve | Quem lê | Sentido |
|---|---|---|---|
| `0x1` | `func_00129538` (set/clear) <- `func_0004C018` <- nativo de script `0x4B81CC` | `func_00124E40` | condição 1 de 3 **[guess: lado de karma atingido]**; `func_00124B38` devolve sem ela se o lado do poder está fora de `[nível(S+0x24), nível(S+0x28)]` (exceto com o DLC, abaixo) |
| `0x2` | `func_001294D0` <- `func_0004B654` <- `0x4B8188` | `func_00124DE4` | condição 2 de 3 **[guess: história liberou]** |
| `0x4` | `func_00129468` <- `func_0004BFE4` <- `0x4B8144` | `func_00124D88` | condição 3 de 3 **[guess: comprado com XP]** |
| `0x7` | | `func_00124CA8(S, p, raw)` | **dono** = os três bits |
| `0x8` | `func_001293D0` (tri-estado) <- `func_0004BD14` <- `0x4B80C4` | todos os predicados com `raw = 0` | **ligado à força** (devolve 1 antes de tudo) |
| `0x10` | idem | idem | **desligado à força** |
| `0x20` | `func_00129140` (quando o bit 0 acende) | | "novo" **[guess]** |

Todas as escritas passam por `func_00129140(S, p, novo)`: grava, chama `func_00128F44` (reconcilia o
loadout) e, se mudou algo em `0x27`, `Persist_MarkDirty`. Os nativos `0x4B7F60..0x4B825C` recebem
`(args[0] = p, args[1] = valor)` do script com o objeto `0x9BF61C`. **Quais missões chamam esses nativos
(a transferência Kuo/Nix da história): não achado ainda** (é bytecode de script, não lido).

### 1.2 O lado de karma: `0x6EDAF8[p]` e o nível **[code]**

`func_00124AA0(f1)` converte um karma em nível pela tabela de pares `0x6EDCA0`:

| Nível | 0 | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|---|
| karma | -3200..-2500 | -2500..-1000 | -1000..-1 | -1..1 (ou fora da tabela) | 1..1000 | 1000..2500 | 2500..3200 |

`func_00125074(S, p)`: `req = 0x6EDAF8[p]`, `cur = nível(S+0x20)`; `req == 3` -> 1; `req <= 2` (infame)
-> `cur <= req`; `req >= 4` (herói) -> `cur >= req`. Antes, se `[S+0x8F0] > 34` e `func_003A477C(0xA95750,
5)` (byte `[0xA95750+0x30+5]`, direito/DLC), o teste muda (`func_003A477C(..., 6)`); o mesmo par em
`func_00124B38` pula o corte por `S+0x24/0x28`. **[code; sentido do DLC: guess]**

`func_001251C0(S, p)` = `0x8` -> 1; `0x10` -> 0; `(f & 7) == 7` -> `func_00125074`; senão 0.

### 1.3 Onde a disponibilidade é checada

| Momento | Função | Lê |
|---|---|---|
| sync de poderes da gun (P1; pulado no clone) | `func_00162D38` -> `func_001251C0` por slot; slot indisponível sai do loadout (`func_00128C74`) | flags + karma |
| mudança de flag | `func_00129140` -> `func_00128F44` -> `func_001251C0` | idem |
| disparo | **nenhuma checagem de desbloqueio**: a gun usa o powerk do slot e o handler da tabela `gun+0x91C` (CLONE_POWERS §1) | loadout |
| menu de poderes (690/691) | script; nativos de leitura `0x4B8034` (`func_00124B38`), `0x4B825C`, `0x4C04C` (`func_00124CA8`), `0x4C088`, `0x4B540`, `0x4B57C`... **qual o menu usa: não rastreado** | flags |

---

## 2. Os pacotes **[code: tabela; measured: nomes do enum]**

Enum em `0x9833FC` (um `char*` por powerk). Grupos de 10: bolt 0..9, blast 10..19, granada 20..29,
foguete 30..39, R2 40..49; 50+ não têm lado (todos 3).

| Lado | powerk (nível exigido) |
|---|---|
| **gelo / herói** (4..6) | 2 AutoBolt (6), 3 FatBolt (5), 13 FloatBlast (5), **16 IceBlast** (6), 24 JavelinGrenade (4), **26 IceGrenade** (5), 33 RedirectRocket (4), **37 IceRocket** (6), 40 Shield (6), **43 IceJump** (5), **44 IceHellspout** (4) |
| **fogo / infame** (0..2) | 4 BonusBolt (1), 6 WideBolt (0), 15 PunchBlast (1), 18 SmokeBlast (0), 22 DoubleGrenade (2), **27 FirepoolGrenade** (1), 35 DrunkenRocket (0), 36 BoloRocket (2), **45 FirebirdDash** (1), 46 SpawnSwarmer (0), 47 GroupDrain (2) |
| os dois (3) | o resto |

Todos os nomes `Ice*` estão no lado herói e os `Fire*` no infame. Quais dos outros são "do Kuo" ou "do
Nix" na história e quais são só melhorias de karma do raio: **não dá para separar pelo código lido**; o
mod trata o lado inteiro como o pacote.

---

## 3. O save de teste **[measured: `gamedata/.../BCUS98125_INFAMOUS2_0/STATE`]**

Karma 2562 (nível 6, herói). Gelo: IceGrenade/IceJump/IceHellspout `0x07`, IceBlast `0x03`, IceRocket
`0x00`. Fogo: Firepool/FirebirdDash/Swarmer/GroupDrain `0x00`; os infames de raio `0x21`. Loadout
`50 SniperBolt, 56 Tornado | 11 BasicBlast, 26 IceGrenade | 8 BasicBolt, 43 IceJump`. Ou seja: o P1 deste
save já é "gelo"; fogo é o lado que ele nunca teve.

---

## 4. Implementação (`coop.c`)

- **Escolha** (`PS3RECOMP_COOP_P2_POWERS` / `[coop] p2_powers`, sob `[mods] coop_characters`): `auto`
  (padrão) = `p2_char` começando com `kuo` -> gelo, com `nix` -> fogo, senão o do P1; `cole` = o do P1;
  `ice`; `fire`. Precisa do loadout por jogador do menu2 (`PS3RECOMP_COOP_MENU2_LOADOUT`, ligado por
  padrão).
- **Flags e karma**: `lo_use(2)` guarda as 48 palavras do P1 e escreve as do P2 (`p2pow_flags`: o lado do
  pacote com `0xF` = dono + ligado, o outro com `0x10` e sem os bits de dono); a faixa de karma `S+0x24/0x28`
  do P2 vai até a ponta do lado dele (-3200 fogo, 3200 gelo). `lo_use(1)` põe as do P1 de volta. O que **o
  jogo** mudou enquanto as do P2 estavam lá (desbloqueio da história, marca de "novo", karma) vai para as do
  P1 (log `the game changed ... kept for P1`).
- **Karma atual (`S+0x20`) não é trocado.** Testado com o karma do P2 na ponta do lado dele: o script do
  menu de poderes passou a reescrever o loadout do P2 (Firepool -> 25 BasicGrenade, Firebird -> 41
  TkThrow, slot 4 -> 36 BoloRocket "Míssil Navalha") e o R2 deixou de disparar o Firebird
  (`runs/coopui_p2powers_162020_58994`). De bônus o Cole do P2 ganhava a aura vermelha de infame. Tirado.
- **Loadout inicial do P2** (`p2pow_loadout`, uma vez, da cópia do P1). Classe de botão de cada poder =
  `[gun+0x91C+4p]+0x14` (medido: bolts 10, blasts 5, granadas 6, foguetes 4, grupo R2 40..43/45 = 11,
  IceHellspout 1). Um slot só troca por poder da mesma classe: neutro -> o elemental nomeado do pacote
  (gelo 16/26/37/43/44, fogo 27/45); do lado oposto -> qualquer poder do pacote dessa classe, senão um
  neutro que o P1 tem. Neste save: fogo `50 56 | 11 27 | 8 45`, gelo `50 56 | 16 26 | 8 43` (o P1 já é
  gelo). O script do menu, ao abrir com o gelo, trocou o 16 IceBlast de volta pelo 11 e pôs 33
  RedirectRocket no slot 4 (§5).
- **Save**: `PROBES` ganhou `0x0012591C` (relift só do `ppu_recomp_000.cpp`); `on_save_serialize` faz
  `lo_use(1)`, roda o corpo e devolve `S` ao dono em repouso. Cobre também o loadout do P2 que já ficava
  em `S` com o menu do P2 aberto (vazamento que existia antes deste mod). Log por save: `save serialized
  from P1's loadout and flags (sum ...)`.
- **Teste** `PS3RECOMP_COOP_TEST_SAVE=1`: com o menu de poderes do P2 segurando `S`, (a) roda
  `func_001261A8(T, S+0x20)`, que enche o buffer do save (`T+8`, os bytes do arquivo `STATE`) como o
  próximo save faria, e compara com o P1; (b) pede um autosave (`func_00127EDC(S, 1)`) e segura `S` no P2
  até ele serializar (30 s no máximo).
- Log por jogador do powerk em uso depois de cada tick da gun (`P1 power 8 BasicBolt (side either)`),
  pela mesma regra do `get_CURRENT_POWERK` (`gun+0x908/0x90C/0x910`).

## 5. Resultado (13/11, `CASES=p2powers work/tests/coop_ui_test.sh`, cópia do save, tela dividida)

| Execução | O que mostrou |
|---|---|
| fogo, `runs/coopui_p2powers_162511_100663` (código final) | P2 R2 -> **45 FirebirdDash** (2x, P2 andou 294..387 cm na investida); P1 L1+R1 -> 8 BasicBolt, inclusive no mesmo instante em que o P2 fazia o Firebird; serialização direta com `S` no P2: karma, 48/48 flags e 15/15 slots do P1; arquivo `STATE` do save: karma, flags e loadout iguais antes/depois; sem crash |
| fogo, `runs/coopui_p2powers_155956_506148`, `_160608_563583`, `_161756_38801` | mesmo resultado (Firebird no R2; P1 no bolt) |
| gelo, `runs/coopui_p2powers_162248_80917` (com o karma atual trocado, versão anterior; o P1 deste save já tem karma 2562, nível 6, então para o gelo a diferença é nula) | P2 L1+TRIANGLE -> **33 RedirectRocket** (lado herói, que o P1 não tem: flags 0x00 no save); o menu do P2 pôs 33 no slot 4 sozinho e trocou o 16 IceBlast de volta por 11; P1 no bolt; save igual |
| fogo com karma atual trocado, `runs/coopui_p2powers_162020_58994` | ver §4: o menu reescreve o loadout; descartado |

Prints (engine shot; cada pasta tem as duas metades alternadas):
- menu do P2 com fogo: `runs/coopui_p2powers_162511_100663/menu_p2/` — "Raio Alfa / Explosão Alfa /
  **Granada Alfa** / (triângulo vazio) / **Pulso Cinético** / Vórtex Iônico";
- menu do P1 no mesmo save: `runs/coopui_p2powers_161756_38801/menu_p1/` — "... / **Granada de Gelo** /
  **Lançamento de Gelo** / Vórtex Iônico": os menus já são diferentes por jogador;
- com o karma atual trocado, o menu do P2 mostrava "**Míssil Navalha**" (36, foguete infame):
  `runs/coopui_p2powers_162020_58994/menu_p2/`;
- os dois disparando juntos: `runs/coopui_p2powers_162511_100663/both_fire/`.

**O que não fecha:** o menu de poderes **não mostra** Firepool/Firebird (nem aceita o IceBlast) no P2 (mostra o padrão da
classe, "Granada Alfa"/"Pulso Cinético") embora o slot tenha 27/45 e o R2 dispare o Firebird. O menu é
script; ele recusa esses dois por algum teste que nem `0xF` nas flags nem a faixa de karma satisfazem, e
que o 36 e o 33 (foguetes de lado, também 0x00 no save do P1) passam. Palpite **[guess]**: o portão da
transferência Kuo/Nix (flag de missão ou `CHeroGunSkill::SET_POWER_FLAGS_FOR_POWERK`, por gun, que o
script da história liga). Não achado ainda.

### 5.1 Achado vs. não existe

| Item | Estado |
|---|---|
| campo de "pacote gelo/fogo" no save | **não existe**: é o lado de karma por poder (tabela estática) + flags por poder |
| onde o karma escolhe | achado: `func_00125074` (karma atual) e `func_00124B38` (faixa `S+0x24/0x28`) |
| layout de `S` (flags, slots, karma) | achado (§1) |
| checagem ao equipar | achado: `func_00162D38`/`func_00128F44` -> `func_001251C0` |
| checagem ao disparar | **não existe** no C++ (a gun usa o slot + handler); o script decide o powerk por botão (`LPOWERK_FROM_BTNK` é nativo de script) |
| missão que faz a transferência Kuo/Nix, e o teste do menu que recusa 27/45 | não achado ainda (bytecode de script) |
