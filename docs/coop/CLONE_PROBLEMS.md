# Clone do Cole: por que bugam quando chegam perto, e o que dá pra fazer

Análise estática do `EBOOT.elf` (BCUS98125 01.00) + leitura de `work/port/coop.c`.
**Nada foi rodado.** Endereços são de guest. Código liftado não é copiado aqui: só
endereço de função e paráfrase curta.

Legenda de confiança:

- **[código]** = li a instrução (disassembly de `EBOOT.elf` / `who.py -d`).
- **[coop.c]** = li o código do próprio port (`work/port/coop.c`).
- **[palpite]** = hipótese sem prova; sempre vem com um teste.

Convenção PPU como nos outros docs: `r3` = this, `r4..` = argumentos, tudo big-endian.

---

## 0. Resumo (leia isso se tiver pressa)

1. **A causa mais provável do "teleporte" é o nosso próprio `puppet_tick`, não o motor do jogo.**
   Quando o jogador remoto está a menos de 200 unidades (2 m) do herói local, o
   `coop.c` ignora a posição remota e crava o clone em `hero.x + 200, hero.y`.
   É um teleporte deliberado de até ~4 m, a 10 Hz, que segue o herói local.
   Isso bate exatamente com "bugam e teleportam quando chegam perto". **[coop.c]**
   A guarda foi escrita para o fantoche NPC ("o solver travou o jogo") e nunca foi
   reavaliada para o modo clone.
2. **A hipótese (b) está errada pelo código:** o clone **não** usa o controle do
   jogador local. O slot de pad de todo `CPo` nasce apontando para `0xA065F0`, e essa
   estrutura **nunca é alimentada** com dados do `cellPadGetData` (só os pads 0 e 1
   são). `0xA065F0` é o pad "ocioso". **[código]** Ressalva: se o script do herói
   também rodar no clone e ele reivindicar o pad 0, o herói 1 perderia o controle; o
   usuário não relatou isso, então é improvável. **[palpite]**, teste na seção 6.
3. **Hipótese (a) (colisão):** não existe nenhum setter tipo `COLLIDABLE` /
   `set_COLLISION*` em nenhuma classe. A colisão de um `CStep` é: (i) um corpo físico
   em `obj+0x138` + itens de forma em `obj+0x170/0x174`, registrados em listas do mundo,
   e (ii) consultas de movimento que cada `CStep` monta com um filtro (`CStep::vf54`,
   0x3432E0). Os botões que existem estão na seção 3. **[código]** O que **não** sei é
   qual camada/peso decide "personagem empurra personagem" **[palpite]**.
4. **Hipótese (c):** nada que li itera "o CHero mais próximo" nem consome a lista
   `PLAYABLE`. Tudo lê o **global** `[0xA011A4]` (126 funções) = herói 1. O clone é
   invisível para IA, câmera, HUD e missões. Efeito colateral real: dano do clone não
   conta "do herói" (seção 5). **[código]**

Ordem recomendada de correção (detalhe na seção 6):

| # | Correção | Custo | Risco |
|---|---|---|---|
| 1 | Tirar a guarda de 2 m no modo clone (editar `coop.c`) | 1 linha | baixo (pode voltar o travamento antigo) |
| 2 | Logar o bloco de diagnóstico da seção 7 antes de mexer em física | baixo | nenhum |
| 3 | `REMOVE_ALL_PHYS` (0x4DC3CC) no clone | 1 chamada | médio |
| 4 | `clone+0x377 = 1` (consultas do clone sem máscara) | 1 escrita | médio |
| 5 | `IGNORE_OBJECT` cruzado herói 1 <-> clone (0x346974) | 2 chamadas | médio-alto |
| 6 | Garantir pad ocioso / limpar skills do clone (0x290054, 0x342140) | 1-2 chamadas | baixo / médio |

---

## 1. A guarda do coop.c (causa mais provável) **[coop.c]**

Trecho de `puppet_tick` (ramo `g_recv_on`):

- calcula `dx, dy` = remoto − herói local;
- se `dx² + dy² < 200²`, faz `p[0] = hero.x + 200; p[1] = hero.y` (o `z` continua o do remoto);
- chama `set_pos` no clone com esse `p`.

Consequências:

- Dentro do círculo de 2 m o clone **deixa de seguir o remoto** e passa a seguir o
  herói local, parado 2 m a leste dele. Ao cruzar a borda do círculo, o clone salta
  entre "posição do remoto" e "hero + (200, 0)" (até ~4 m de salto por tick).
- O `z` vem do remoto mas `x,y` vêm do herói local: se os dois estão em alturas
  diferentes, o clone fica no ar ou enterrado.
- O ângulo (`g_yaw`) é calculado pela distância andada entre ticks (>30 unidades):
  com o clone saltando, o yaw gira sem parar.
- Sem rede (`!g_recv_on`) o clone fica sempre em `hero.x + 400`.

A guarda nasceu do fantoche NPC (comentário no código: dois colisores no mesmo
ponto travaram o jogo). Para o clone **não foi medido** se isso acontece.

Como confirmar em 30 s sem tocar em física: rodar com a guarda comentada **e** com os
dois jogadores a 1 m de distância parados. Se o clone ficar firme em cima do remoto
(sem teleporte), a causa era a guarda; o que sobrar é física (seções 3 e 6).

---

## 2. Controle e skills do clone

### 2.1 Como o pad chega ao objeto **[código]**

| Fato | Endereço / offset |
|---|---|
| Tabela de pads: base `0xA058D0`, passo `0x690`. `[0]=0xA058D0`, `[1]=0xA05F60`, `[2]=0xA065F0` | `func_0018C2D8` (0x18C2D8), `func_00189A04` |
| Só os pads 0 e 1 recebem `cellPadGetData` (duas chamadas a `func_0018B724`) | 0x18C37C, 0x18C388; nenhum outro chamador |
| O pad 2 (`0xA065F0`) só é **zerado** (reinicialização de conexão) | `func_0018CBD8` (0x18CCB0 `+3360`), nenhum escritor de dados |
| `CPo::CPo` (0x290110): `obj+0x2B0` = sub-objeto de controle, **`obj+0x2B4` = 0xA065F0**, `obj+0x2BC` (joyid) = -1, `obj+0x2B8` (elo PLAYABLE) = 0 | 0x290148 chama `func_00189A04`; 0x29017C grava -1 |
| `CPo::get_JOYSTICK` (0x28FC0C) cria `CJoyStickThunk` com `*(obj+0x2B4)`; se vier 0, usa `0xA065F0` | 0x28FC1C, 0x18A0F0 |
| **Reivindicar o pad** é `CPo::vf79` (0x290054, "set joyid"): solta o pad antigo e põe `&obj+0x2B0` no **slot 0** da pilha de donos do pad novo (`func_0018A1C0`) | 0x2900B4, 0x2900E4 |
| A pilha de donos de um pad fica em `pad+0x610` (ponteiro p/ 7 palavras); o dono ativo é o topo não nulo; vence quem está no slot mais alto. `func_0018A11C` põe `dono+4 = pad` e devolve o dono anterior para `0xA065F0` | 0x18A11C-0x18A1BC; `pad+0x600` = dono ativo |
| `CPo::vf19` (sai do mundo) faz `set_PLAYABLE(false)` e `vf79(-1)` | 0x28FAA8 |
| Quem lê o pad nas skills: `CPoleSkill`, `CJumpSkill`, `CHeroGunSkill`, `CBalancedIdleSkill`, `CEdgeSkill`, `CBarSkill`... sempre via `root->+0x2B4` | ver `lwz ...,692(` nessas funções |
| `CHero::vf83` (0x14D968, tick do herói) lê `obj+0x2B4` para o pause (`func_0018932C`) | 0x14DA1C |

Conclusão **[código]**: um `CHero` recém criado tem `+0x2B4 = 0xA065F0` (pad ocioso,
sem dados). Ele só passa a obedecer o controle 1 se algo chamar `vf79(obj, 0)`. O
`FEASIBILITY.md` seção 3 dizia "nulo = padrão (palpite: pad combinado)": o padrão
**existe**, mas **é ocioso**, não combinado. `CWidget::vf80`, `CPicker::vf83` e
`func_000868E4` também o leem (UI vê pad vazio).

### 2.2 O que ainda pode fazer o clone mexer sozinho **[palpite]**

- O `CStep` constrói um `CSkillManager` vazio no ctor (0x344D08 -> `func_002F7994`,
  guardado em `obj+0x378`). **A árvore de skills não é montada por código**:
  `CStep::SET_ROOT_SKILL` (0x4DB6A4 -> `func_003421F8`) só tem um chamador, o método de
  script. Ou seja, o clone tem skills **se e somente se o script do herói rodar nele**
  (`CLo::vf16` carrega o script de `data+0x2C`, e o `data` é o mesmo registro do herói 1).
  **Não sei se roda.**
- Manager: `+0x28` = id da skill raiz (-1 = nenhuma), `+0x34` = primeira skill filha
  (0 = nenhuma). **[código]** (`func_002F4B5C`, `func_00342140`).
- `CHero::vf9` (0x14D03C -> 0x14CF28) chama `func_00342140` (= `RESET_SKILLS`) e
  `func_0034398C` (ajusta CMovementSkill 386 / CHeroGunSkill 383). **[código]**
  Então o init do herói limpa skills e deixa o script reconstruí-las.
- Mesmo com skills e pad ocioso: o stick é 0, não há botão, o clone fica em idle. O
  único jeito de ele "se mexer" é root motion de animação ou gravidade/ground.

---

## 3. Colisão: o que existe de verdade

### 3.1 Não existe flag simples **[código]**

Procurei em todos os membros de script (`who.py -s`) por COLLID/SOLID/BLOCK/PUSH/
PASS_THROUGH/INTANGIBLE/NOCLIP/IMMOVABLE/IGNORE. Resultado:

- **Nada** com nome de colisão em `CPo`, `CSo`, `CStep`, `CHero`.
- `CSo::IS_GHOST` (0x30F2BC / get 0x69B784) **não** é colisão: grava um bit em
  `obj+0x118`, zera os `HANDLE_DAMAGE_TYPES` do thunk de física (`func_0027EC68`) e
  marca as luzes/forma como sujas (`func_000F303C`). É o "fantasma" do editor UGC.
  Não usar.
- `CStep::IGNORE_OBJECT` (set 0x346974, referência fraca em `obj+0x1DF0`) é lido por
  `CEdgeSkill::vf6`, `CPoleSkill::vf6`, `CBarSkill::vf6`, `CBarHangSkill::vf6`,
  `CSconceSkill::vf6` e, o que interessa, por `CStep::vf54` (abaixo).
- `CStep::SET_OBS_IGNORE` (0x4E857C) grava outra referência fraca em `obj+0x534`
  (obstáculo de **path**, não de física). `PUSH_STEP_IGNORE` (0x4DAC7C) empilha em
  `obj+0x14F0`. Nenhum dos dois eu consegui amarrar a colisão de personagem.

### 3.2 Onde a colisão mora **[código]**

Tudo é do `CSo` (o `CStep`/`CHero` herdam):

| Offset em `obj` | Conteúdo |
|---|---|
| `+0x130` | "thunk de física" (sub-objeto de `CSo`); ctor/inicialização em `func_0027E93C` (chamada pela `CSo::vf16`, 0x31180C) |
| `+0x130` (thunk `+0x0`) | ponteiro p/ `SSoData` |
| `+0x138` (thunk `+0x8`) | **corpo físico principal**; word 0 do corpo aponta de volta para o thunk. É o que as consultas enxergam |
| `+0x140` (thunk `+0x10`) | dword: byte baixo = `HANDLE_PHYS_KINDS` (obj+0x143), bits 8..31 = `HANDLE_DAMAGE_TYPES` |
| `+0x158` (thunk `+0x28`) | `weight_class` (byte); `CSo::set_weight_class` (0x6AC168 -> `func_0027FCE8`) grava bits no `corpo+8` e re-registra o corpo (`func_0027DC2C` escolhe uma "kind" 0..7 e reenfileira o corpo numa de 8 listas do mundo, base `0xA26C80`, `func_0027DA84`) |
| `+0x170` / `+0x174` (thunk `+0x40/+0x44`) | array de **itens de forma** (32 B cada) e contagem. Cada item tem um byte `+0x11` = "removido" |
| `+0x194` | lista de contatos (`CONTACT_POINT_COUNT` lê `+4` dela) |

Métodos de script que mexem nisso (todos recebem `r3 = obj`, ignoram args extras):

- `CSo::REMOVE_ALL_PHYS` (0x4DC3CC): chama `func_0027E650(obj+0x130)`, que percorre o
  array e chama `func_0027DFDC` em cada item (marca `+0x11 = 1` e, se o objeto está no
  mundo [`obj+0x59 != 0`], desenfileira da lista do mundo).
- `CSo::REMOVE_PHYS(id)` (0x4DC3F8 -> 0x30D050), `ADD_PHYS(id)` (0x4DC424 -> 0x30D0AC).
- `CSo::set_HANDLE_PHYS_KINDS` (0x6AC138 -> `func_0027D598`, byte baixo do dword `+0x140`).

`CSo::vf23` (0x30D3DC) é o "me mexi": chama `CXoSolve::vf23`, copia as matrizes de
junta para os itens de forma (`func_0027FF68`) e avisa o corpo (`func_0030C060`).
`CXo::set_pos` (0x46C884) soma o delta em `obj+0x90` e chama essa `vf23` (slot 23).
**Ele não mexe em velocidade nem em estado de chão** (não vi escrita). **[código]**

### 3.3 O filtro das consultas de movimento: `CStep::vf54` (0x3432E0) **[código]**

`vf54(this, query)` monta a lista de filtros da consulta de colisão que as skills de
locomoção fazem em nome do objeto. Quem chama o slot 54 por vtable: `CJumpSkill`
(vf2, vf3, vf5, vf40, set_FALL_STATE), `CMatchMarkerSkill::vf8`,
`CGrappleGameHeroSkill`, `CBarHangSkill`, `CNpcSkill::vf21/vf44`,
`CMoveToPointTactic`, `CShotgunChargeTactic`, `CAwarenessManager`. Ou seja: **só tem
consulta de colisão de personagem se houver skill**.

O que o filtro faz:

1. Entrada tipo 11 fixa; **tipo 7 = "ignorar este corpo"**, com o corpo `*(IGNORE_OBJECT)+0x138`
   (0x3433AC..0x3433F4); tipo 5 vindo de `*(obj+0x1CAC)+0x1338` (0x343598).
2. Entrada tipo 14 = **máscara de camada** (um byte): 253 (0xFD, camada bit 1 fora)
   por padrão; 255 se `[0x9BFC74]` (contador de quadro) estiver à frente de
   `obj+0x1324`; 244 / 176 / 128 conforme timers em `obj+0x1320..0x1328`; e
   `ori 0x2` na máscara se o byte `obj+0x1E3C != 0`.
3. **Se o byte `obj+0x377` (assinado) for > 0, a máscara da consulta vira 0**
   (0x3435E4..0x343610): o objeto não colide com nada. `CFrozenSkill` incrementa esse
   byte ao começar (0x15EC8) e decrementa ao terminar (0x1427C). É o "congelado".

O que eu **não** sei: o que o bit 1 da máscara representa (camada de personagens?),
se a camada de um corpo vem de `weight_class` (o setter guarda 6 bits dele no corpo),
e se o empurrão personagem-personagem passa por essas consultas ou por outro sistema.
**[palpite]**. Teste barato: logar `obj+0x158` (weight_class) e `*(obj+0x138)+8` do
herói 1, do clone e de uns 3 NPCs (seção 7) e ver se herói e NPC têm o mesmo valor.

### 3.4 Avoid de path **[código]**

`CMovementSkill.AVOID_OTHERS` (+0x90) e `OTHERS_AVOID_ME` (+0x91) existem, mas são
da skill de **path de NPC**; o herói não usa `CMovementSkill`. Não são o problema.

---

## 4. Teleportes: o que o `set_pos` faz com o resto **[código]**

- `set_pos(obj, pos)` calcula `delta = pos − get_pos(obj)` e soma em `obj+0x90`,
  depois chama `vf23` (seção 3.2). Para objeto sem pai, é igual a escrever `pos`.
- Não zera `VELOCITY`, não toca `IS_ON_GROUND` (`obj+0x390`), `GROUND_OBJECT`
  (`obj+0x390`) nem `PREVIOUS_GROUND_OBJECT` (`obj+0x450`).
- Se o clone tiver skills, a próxima consulta de chão parte da posição nova; se o ponto
  cair sobre o corpo do herói 1 (clone parado a 2 m dele, ou em cima), o chão do
  clone pode ser o herói 1. **[palpite]**
- Granularidade de 100 ms: o clone anda a 10 Hz. É feio, mas não é "bug de proximidade".
  O hook (`func_000DF64C`) roda ~60 Hz; `PS3RECOMP_COOP_GAP_MS=16` é possível mas
  **não** foi medido contra o travamento antigo. **[palpite]**

---

## 5. O que o jogo lê de "o herói" e o que um segundo CHero perturba

### 5.1 Global do herói **[código]**

`[0xA011A4]` (referência fraca, escrita só por `CHero::CHero`, 0x14E914, e pelo
tratador 0x14C81C) é lida por **126 funções**. Não achei laço que percorra vários
`CHero` nem "herói mais próximo": todas leem o global (herói 1 depois do
`make_clone` restaurar). Agrupando por área (endereço de função):

| Área | Exemplos | Efeito com o clone |
|---|---|---|
| Câmera / volumes | `CCameraDriver` (0x86444), `CCameraVolume` (0x77CB0), `CPointOfInterestVolume` (0x291368, 0x2916CC) | ignoram o clone; câmera segue o herói 1 |
| IA de inimigos | `CAwarenessManager::vf7` (0x44810), `CNpcSkill::vf21` (0x1F4C9C), `CNpc::vf50` (0x1DD008), `CReactToHeroTactic::vf6` (0x1FC77C), `CFollowHeroTactic::vf5/vf6`, `CZombieTactic::vf5`, `CFetchPedTactic::vf8`, `CPedMeleeTactic` (0x200100) | inimigos nunca miram o clone |
| Dano / crédito | `CDamageRec::get_IS_DAMAGE_FROM_HERO` (0xC8590): compara a origem do dano com o global via `func_001B023C` | **dano causado pelo clone não conta "do herói"** (XP, karma, kill) |
| Projéteis | `CBullet::vf18` (0x73310), `CAmmo::vf54/vf78` | projétil do clone não é "do herói" |
| Escudo / poderes | `CHeroShield::vf34` (0x48A0C), `CGravityZone` (0x13A9E4, 0x13AEC8) | só herói 1 |
| Parkour | `CLedge::vf76` (0x624A8), `CEdgeSkill::vf5` (0x214408), `CPoleSkill::vf2` (0x221274) | só herói 1 |
| Missão / mundo | `CMissionStart` (0x1D6AB8), `CMusicManager` (0x1DA80C), `Collectibles_SetCollected` (0x982E8), `CBlastShardManager::vf21`, `CRailwayCar::vf75`, `CVehicle::vf51`, `CMonitor::vf82`, `CCrumbs::vf23` | só herói 1 |
| Grupo de NPCs | `func_00345088` (vtable 0x8E6D80 slot 2): percorre uma lista e compara com o global | só herói 1 |

HUD: `CDamageMeter.hero` e `CMagicMeter.hero` (off 0x320) guardam o herói como
propriedade própria, não pelo global (`HERO_LOADER.md` seção 4).

### 5.2 Lista PLAYABLE (`0xA112B0`) **[código]**

Só `CPo::get_PLAYABLE` (0x28F8EC), `set_PLAYABLE` (0x28F92C) e `func_0028F9EC` a
referenciam pela tabela de TOC. **Nenhum consumidor encontrado.** O clone nasce fora
da lista (nada na criação liga). Efeito: zero. Não ligar `PLAYABLE` sem necessidade.

### 5.3 Janela perigosa no `make_clone` **[código]**

`CHero::CHero` troca o global para o clone **no fim do ctor**; `func_001B2494` ainda roda
depois disso `vf16`, `vf6` e a entrada no mundo (`vf8` -> `CStep::vf17`, `CHero::vf9`...).
O `make_clone` só restaura o global **depois** disso tudo. Qualquer sistema que leia e
**guarde** `[0xA011A4]` durante a janela (táticas, escudo, HUD) fica com o clone.
Leitores normais releem a cada uso e não são afetados. Teste: logar o global e
`hero1+0x2BC` antes/depois do spawn (seção 7).

---

## 6. Correções ranqueadas

Todas as chamadas seguem o padrão do `coop.c`: **no contexto real da thread do jogo,
dentro de `puppet_tick`, salvando e restaurando `*c`**, uma vez, depois que o clone
estiver no mundo (>= 1 s após o spawn). Precisam de um wrapper `coop_call_*` em
`main.cpp` (a função liftada tem ligação C++), igual aos de `set_pos`/`spawn`.
Eu não mexi em `work/port`.

### Correção 1: tirar a guarda de 2 m no modo clone  (custo mínimo)

- Edição em `puppet_tick`: envolver o `if (dx*dx+dy*dy < 200.0f*200.0f)` em
  `if (!g_clone_mode)`. Com o clone, deixar o `p` remoto passar direto.
- Teste: dois jogadores, um parado e o outro andando em círculo a 1 m. Esperado: clone
  acompanha sem salto de 2-4 m. Se o jogo travar (laço `lwarx/stwcx`), a causa é o
  empurrão físico: ir para a correção 3.
- Aceite: nenhum salto de posição do clone > distância real percorrida pelo remoto.

### Correção 2: diagnóstico antes de física

Bloco de leituras da seção 7. Sem isso as correções 3-6 são chute.

### Correção 3: remover as formas físicas do clone

- Chamada: `func_004DC3CC` (`CSo::REMOVE_ALL_PHYS`), `r3 = clone`, `r4/r5` ignorados.
  Equivalente interno: `func_0027E650`, `r3 = clone + 0x130`.
- Efeito **[código]**: cada item do array `clone+0x170` (contagem em `clone+0x174`) ganha
  `+0x11 = 1` e sai das listas do mundo. **[palpite]**: o corpo principal (`clone+0x138`)
  pode continuar registrado; se for ele que empurra, essa correção não basta.
- Teste: logar `clone+0x174` e o byte `+0x11` de cada item antes/depois; depois andar o
  herói 1 para dentro do clone. Antes: empurra/trava. Depois: atravessa (ou continua
  empurrando, e então o corpo `+0x138` é o culpado).
- Risco: o clone perde o hitbox (não toma dano de inimigo, que não o enxerga mesmo, e
  não bloqueia projétil). Reversível: `ADD_PHYS` (0x4DC424) por id.

### Correção 4: consultas do clone sem máscara

- Escrita: `u8 [clone + 0x377] = 1` (byte). Efeito **[código]**: `CStep::vf54` passa a
  devolver máscara 0 (nenhuma colisão) para as consultas do clone (só afeta o que o
  clone consulta, **não** o que o herói 1 consulta contra o corpo do clone).
- Reverter: `= 0`. Não confundir com `FROZEN` (`obj+0x375`, flag de script).
- Útil só se o clone tiver skills (seção 2.2). Se não tem, não faz nada.
- Risco: sem máscara o clone não acha chão; como `set_pos` fixa `z` toda hora,
  deve ser irrelevante. **[palpite]**

### Correção 5: `IGNORE_OBJECT` cruzado

- `func_00346974(r3 = herói1, r4 = clone)` e `func_00346974(r3 = clone, r4 = herói1)`.
  Efeito **[código]**: nas próximas consultas de cada um, o filtro tipo 7 ignora o corpo
  `*(outro)+0x138`, e a chamada termina em `func_0030D364` (reaplica o filtro).
- Risco alto no lado do **herói 1**: `IGNORE_OBJECT` é usado pelas skills de parkour
  (Edge/Pole/Bar/BarHang/Sconce, offsets 0x21203C, 0x2219AC, 0x228058, 0x2281B8,
  0x238808) e o script do jogo pode sobrescrever. Usar só se 3 e 4 não resolverem.
- Teste: andar o herói 1 em cima do clone e subir um ledge perto dele; ver se o
  parkour ainda funciona.

### Correção 6: garantir que o clone não tem input nem skills

- Pad: ler `clone+0x2BC` e `clone+0x2B4`. Esperado: `0xFFFFFFFF` e `0x00A065F0`.
  Se `+0x2BC != -1`: chamar o virtual `CPo::vf79` (função 0x290054) com `r3 = clone`,
  `r4 = -1` (sai da pilha de donos e devolve o pad ocioso); **escrever só `+0x2B4` não
  basta**: `func_0018A11C` o sobrescreve na próxima reivindicação.
- Se, ao contrário, quisermos que o **controle 2** mova o clone (fora do escopo atual):
  `vf79(r3 = clone, r4 = 1)` põe `&clone+0x2B0` no slot 0 de `0xA05F60` e grava
  `clone+0x2B4 = 0xA05F60`. Falta confirmar se o port entrega dados na porta 1.
- Skills: se `*(clone+0x378)+0x34 != 0`, o clone tem árvore de skills. Para zerá-la,
  chamar `func_00342140(r3 = clone)` (`CStep::RESET_SKILLS`, o mesmo reset que
  `CHero::vf9` faz no init). Risco: teardown de skill no meio do quadro; chamar no
  mesmo ponto limpo do laço.

### O que **não** fazer

- Não ligar `PLAYABLE` (sem consumidor; só adiciona risco de `vf19` mexer na lista).
- Não usar `IS_GHOST` (não é colisão).
- Não escrever só em `+0x2B4`.
- Não destruir o clone sem antes conferir `[0xA011A4] == herói1` (HERO_LOADER, seção 5).

---

## 7. Bloco de diagnóstico (só leitura, para logar em `puppet_tick` a cada ~1 s)

Para `h1` (herói 1) e `h2` (clone), com `rd32` do `coop.c`:

```
rd32(h+0x2B4)   // pad atual: 0xA058D0 = pad 0, 0xA05F60 = pad 1, 0xA065F0 = ocioso
rd32(h+0x2BC)   // joyid: 0xFFFFFFFF = nenhum
rd32(h+0x2B8)   // elo PLAYABLE (0 = fora da lista)
rd32(h+0x378)   // CSkillManager; depois rd32(mgr+0x28) = raiz (-1 = nenhuma), rd32(mgr+0x34) = filhos
rd32(h+0x138)   // corpo principal (0 = sem corpo)
rd32(h+0x170), rd32(h+0x174)   // array de formas e contagem
rd8 (h+0x158)   // weight_class
rd8 (h+0x143)   // HANDLE_PHYS_KINDS
rd8 (h+0x377)   // contador "congelado"
rd32(h+0x1DF0)  // IGNORE_OBJECT
rd32(h+0x390)   // objeto de chão (0 = no ar)
rd32(0xA058D0+0x600)  // dono ativo do pad 0; deve ser h1+0x2B0
rd32(0xA011A4)        // herói global; deve ser h1
```

Mais, uma vez, depois do spawn: o mesmo para 3 NPCs da lista `g_npc[]`, para comparar
`weight_class` e o corpo com o herói.

Como interpretar:

- `h2+0x2BC == 0` ou `rd32(0xA058D0+0x600) == h2+0x2B0`: o clone roubou o pad 0
  (hipótese (b) da brief seria verdadeira, e o herói 1 estaria sem controle).
- `h2+0x378 -> +0x34 != 0`: o clone tem skills (precisa da correção 6 ou 4).
- `h2+0x138 == 0`: o clone não tem corpo; então a colisão é só das formas.
- `h2+0x174 == 0`: nem formas; então a física **não** é a causa e sobra o item 1.
- `weight_class` igual entre herói e NPCs: personagens estão na mesma classe; o
  filtro 253 (sem bit 1) indica que o empurrão personagem-personagem não vem dessas
  consultas **[palpite]**.

---

## 8. Lacunas (o que ainda não sei)

1. Se o script do herói roda no clone e o que ele faz (skills, `joyid`, `PLAYABLE`,
   HUD). Responde o bloco da seção 7.
2. O significado dos bits da máscara de camada (253/255/244/176/128) e da `kind` 0..7
   do corpo (`func_0027DC2C`); em particular, qual valor é "personagem".
3. Se o corpo principal (`obj+0x138`) é retirado por `REMOVE_ALL_PHYS` ou só os itens.
4. Quem empurra de fato personagem contra personagem (consulta de skill, ground
   probe de `CStep`, ou solver de corpos). Não li o consumidor das listas do mundo
   (base `0xA26C80`).
5. Consumidor do array global de update `0xA331CC` (já era lacuna em HERO_LOADER).
6. Mapeamento da porta 1 no port (`PAD_*` do ps3recomp) para o caso do controle 2.
