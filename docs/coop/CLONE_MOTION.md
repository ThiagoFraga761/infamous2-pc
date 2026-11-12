# Clone se mexendo como o Cole remoto: entrada sintética vs. cópia de animação

Estático. Só leitura do `EBOOT.elf` (BCUS98125 01.00) com `work/tools/re/who.py -d`,
`work/runs/re/{symbols,index}.json` e o lift (`work/src/recomp/`, não copiado
aqui: só endereços e paráfrase). **Nada foi rodado, nenhum processo tocado.** Endereços
são de guest (PPU). Complementa `PUPPET_APPEARANCE.md` (animação), `HERO_LOADER.md`
(clone) e `FEASIBILITY.md` §3 (pad).

Legenda: **[código]** = li no disassembly/lift; **[tabela]** = lido de dado estático do ELF;
**[palpite]** = hipótese; **[não li]** = existe mas não abri.

## 0. Resumo

1. **O elo que faltava está resolvido [código]: `CPo+0x2B0` é um objeto-elo de controle
   embutido, `+0x2B4` é o ponteiro do pad dentro dele e `+0x2BC` é o `joyid`
   (-1 = nenhum).** Quem liga/desliga é `CPo::vf79` (0x290054). O ctor do `CPo`
   (0x290110) deixa `+0x2B4 = 0xA065F0` (pad nulo) e `joyid = -1`. Logo o clone, hoje,
   lê o **pad nulo**: stick 0, nenhum botão. Por isso fica em pose padrão.
2. **0xA065F0 não é um pad "combinado": é um pad nulo [código].** Mesmo
   tipo de struct, mas com vtable `0x8DEDF0` (métodos que devolvem 0.0) e nunca é
   atualizado por `func_0018B724`. Isso corrige o palpite de FEASIBILITY §3.2.
3. **Entrada do herói: três consumidores no EBOOT, o resto é script.** Em C++ o stick
   (`pad+4`, `pad+8`) é lido por `CPoleSkill::vf8` (0x220544), `CHeroDashSkill::vf5`
   (0x1551E4), uma rotina de voo/planeio (0x10BE4C) e a câmera; os getters de script
   (`CJoyStickThunk`, 0x189A40..) têm **zero chamadores nativos**. A corrida no chão, o
   pulo, a mira etc. são **skills em script** (`CScriptSkill`, id 351, só tem a casca;
   `CBalancedRunSkill` é a corda-bamba/equilíbrio, não a corrida). O script não está no
   EBOOT, então **o caminho exato stick -> velocidade -> clipe da corrida não é legível
   daqui** [não li; script vem do pacote do nível].
4. **Plano recomendado: dar ao clone um pad sintético** (cópia do struct do pad 1, ou o
   próprio pad 1 alimentado pelo runtime) e deixar o script do clone andar sozinho,
   corrigindo só o drift com `set_pos`. Custo na rede: **+6 a +10 bytes** por pacote.
5. **Plano B: copiar o estado de animação** (clipe + tempo + velocidade por skill). Custo:
   ~15 bytes por `CAnimation` ativa; briga com as skills do próprio clone, que continuam
   rodando. Só vale como fallback ou para o corpo superior (mira).
6. **Direção é relativa à câmera [código]**: `CHeroDashSkill::vf5` calcula o ângulo do
   stick relativo a um vetor da `VIEW` do dono. O stick remoto tem de ser reexpresso na
   câmera local (seção 5). É a pegadinha mais provável do plano A.

## 1. Da entrada física ao stick do herói

### 1.1 Cadeia [código]

```
cellPadGetInfo2 / cellPadGetData      (stubs 0x6E9990 / 0x6E9950)
  func_0018C2D8                        1x por frame; chama func_0018B724 para 0xA058D0 e 0xA05F60
    func_0018B724(pad, info)           atualiza UM pad (porta em pad+0x20)
      func_001893C0(pad, info)         "pad utilizável?"
      cellPadGetData(porta, buf)       buf: len em +0 (u32), button[] u16 a partir de +4
      func_0018AE6C x2                 stick esquerdo e direito -> floats no pad
      func_00189414, func_0018945C     máscara de botões, carimbos de tempo
CPo::get_JOYSTICK (0x28FC0C)           aloca CJoyStickThunk (0x18 B) com ptr = *(CPo+0x2B4)
  getters/método do thunk              lêem o pad (seção 1.3)
```

- `func_001893C0` [código]: devolve 1 se `info.port_status[porta]` tem bit0
  (conectado) **e não** tem bit1 (mudança de atribuição) **e** `info.system_info` bit0
  (interceptado) é 0. Se devolver 0, `func_0018A590` zera stick/botões do pad e
  `cellPadGetData` **nem é chamado** naquele frame.
- Com `len <= 7` o pad não é atualizado. `len > 19` liga a leitura de pressão dos botões
  (`pad+0x2E`), `len > 23` a de sensor (`pad+0xB0`) [código]. Usar `len = 24` ao simular.
- Bytes de stick (0..255, centro ~127,5), em `CellPadData` (`len` em `buf+0`, `button[i]`
  em `buf+4+2*i`, valor no byte baixo do u16): esq X = `button[6]` (`buf+0x10`),
  esq Y = `button[7]` (`buf+0x12`), dir X = `button[4]` (`buf+0x0C`), dir Y = `button[5]`
  (`buf+0x0E`). [código para os deslocamentos: o lift lê os bytes 0x141/0x143/0x13D/0x13F
  do buffer local que começa em 0x130(r1); os nomes `button[n]` são a convenção do SDK,
  [palpite] consistente com a tabela de botões em 1.2, que usa `button[2]` e `button[3]`]
- Conversão do raw [código + tabela]: `x = raw/127,5 - 1` e `y = 1 - raw/127,5` (constantes
  `0x93EDD0`, `0x93EDD8`, `0x93ED5C`). **Y positivo = para cima**, X positivo = direita.
  Depois `func_0018AE6C` aplica zona morta e correção de portão quadrado (tabela em
  0x96F1B0: pares (1,0) (0,1) (0,7;0,7) (0,7;-0,7); constantes 0,35 em 0x93EDEC e 0,2 em
  0x93EDF4). A forma exata do shaping **[não decodifiquei]**; para um pad sintético basta
  escrever o valor **já pós-shaping** (|v| <= 1).

### 1.2 Botões [tabela 0x96F200, 16 entradas x 16 bytes, contagem 16 em 0xA06614]

Entrada: `{bit lógico, índice no buf, máscara no u16, índice de pressão}`. A máscara lógica
vai para `pad+0x1C`. Mapeamento (nomes de botão pela convenção do SDK do PS3,
[palpite] sobre o nome, [tabela] sobre os números):

| bit | buf[idx] & máscara | botão | pressão idx |
|---|---|---|---|
| 0x0001 | [2]&0x10 | cima | 10 |
| 0x0002 | [2]&0x40 | baixo | 11 |
| 0x0004 | [2]&0x80 | esquerda | 9 |
| 0x0008 | [2]&0x20 | direita | 8 |
| 0x0010 | [3]&0x10 | triângulo | 12 |
| 0x0020 | [3]&0x40 | X | 14 |
| 0x0040 | [3]&0x80 | quadrado | 15 |
| 0x0080 | [3]&0x20 | círculo | 13 |
| 0x0100 | [3]&0x04 | L1 | 16 |
| 0x0200 | [3]&0x01 | L2 | 18 |
| 0x0400 | [3]&0x08 | R1 | 17 |
| 0x0800 | [3]&0x02 | R2 | 19 |
| 0x1000 | [2]&0x08 | start | - |
| 0x2000 | [2]&0x01 | select | - |
| 0x4000 | [2]&0x02 | L3 | - |
| 0x8000 | [2]&0x04 | R3 | - |

Depois, `func_00189414` [código] faz OR de máscaras de grupo de dois globais
(`0x9BFF38`, `0x9BFF3C`, mais bits fixos 0x08000000/0x10000000) se algum bit do
grupo estiver ligado. Para os 16 bits acima não muda nada.

### 1.3 Layout do pad (stride 0x690; porta 0 = 0xA058D0, porta 1 = 0xA05F60, nulo = 0xA065F0)

| Offset | Tipo | Conteúdo | Status |
|---|---|---|---|
| +0x00 | ptr | vtable: 0x8DEDB8 nas portas (setada em 0x18CCD8); 0x8DEDF0 no nulo (ctor `func_001892D4`) | código |
| +0x04 | f32 | stick esq X (-1..1, direita +) | código (`CPoleSkill` lê `pad+4`) |
| +0x08 | f32 | stick esq Y (-1..1, cima +) | código (idem `pad+8`) |
| +0x0C | f32 | magnitude esq pós zona morta (0..1) | código (saída 3 de `func_0018AE6C`) |
| +0x10 / +0x14 / +0x18 | f32 | stick dir X / Y / magnitude | código |
| +0x1C | u32 | máscara de botões (tabela 1.2), já sem os suprimidos | código |
| +0x20 | u32 | número da porta (argumento de `cellPadGetData`) | código |
| +0x24 | u8 | pad utilizável (resultado de `func_001893C0`) | código |
| +0x28 | u32 | carimbo de tick (de `[0x9BFC94]`) enquanto a porta está conectada | código |
| +0x2D | u8 | modo pressão ligado: se 1, o loop de botões grava pressão em +0xB4 | código (quem liga: não li) |
| +0x2E | u8 | `device_capability` bit1 | código |
| +0xB0 | u8 | `device_capability` bit0 | código |
| +0xB4..+0xF3 | 16 x f32 | pressão por botão lógico, `byte * (1/255)` | código |
| +0xF4 | u32 | máscara do quadro anterior | código |
| +0xF8 | u32 | máscara "suprimida até soltar"; `+0x1C = mask & ~(+0xF8 & mask)` | código |
| +0xFC + 4*i | 32 x s32 | carimbo de tick da última subida do bit i; `-14400` = nunca | código |
| +0x17C u8, +0x180 s32, +0x184 s32 | | parâmetros da janela do "foi apertado" (lidos por `vf0`) | código (leitura); origem não li |
| +0x198, +0x199 | u8 | último raw do centro esq X/Y | código |
| +0x240, +0x244.. | | histórico do giroscópio (8 B por entrada, 30 entradas) | código (`func_00189584`) |
| +0x600 | ptr | nó dono atual (um `CPo+0x2B0`) | código |
| +0x610 / +0x614 | ptr / 7 | vetor de 7 slots de nó e contagem | código |
| +0x648..+0x650 | u32 | contadores | código (leitura); semântica não li |
| +0x67C | ptr | `VIEW` do pad (câmera) | código (`func_001895E4`) |

Métodos virtuais do pad (vtable 0x8DEDB8) [código nos endereços, palpite no nome]:
`#0` 0x18AA30 devolve a máscara dos botões cujo carimbo está dentro da janela (é o
"apertou agora"); `#1` 0x189514 consome (grava -14400); `#2` 0x189CA0 devolve a pressão
(1.0 se a máscara está em `+0x1C` e não há pressão); `#4` 0x18AC60 roll; `#5` 0x18AB70
pitch. No pad nulo, `#2/#4/#5` = 0x189310 (devolve 0.0).

### 1.4 Thunk de script [código]

`CJoyStickThunk` (id 348, vtable 0x931E00, 0x18 B): `+0x14` = ponteiro do pad.
Cada `get_JOYSTICK` aloca um novo (`ObjectAlloc_48BA90`, 24 B). Getters sem nome nos
símbolos: `0x189A40..0x189A7C` leem `pad+4, +8, +0xC, +0x10, +0x14, +0x18` (os seis
floats, nomes dos membros desconhecidos [palpite: X/Y/mag de cada stick]).
`IS_BUTTON_DOWN` (0x4D8B68) = `pad+0x1C & arg` (0x189AC0). `IS_BUTTON_PRESSED` (0x4E20AC) =
`func_0018932C`: chama `vf0` e depois `vf1` do pad (consome). `U_BUTTON` (0x4E20EC) =
`vf2`. `rad` (0x4E1DB8) = `func_0018A824(pad, vetor)`: ângulo do stick contra um vetor
[código na forma; unidade e sinal: palpite, radianos].

## 2. Como o dono liga ao pad: `joyid`, elo `+0x2B0`, `VIEW`

[código] Tudo em `CPo` (herdado por `CStep`/`CHero`).

| Offset | Conteúdo |
|---|---|
| `+0x2B0` | objeto-elo embutido (inicializado por `func_00189A04`, chamada no ctor 0x290148): `+0` vtable 0x8DEE28, `+4` ptr do pad |
| `+0x2B4` | **ponteiro do pad** (default 0xA065F0). Todo leitor C++ e o `get_JOYSTICK` leem daqui |
| `+0x2B8` | próximo da lista PLAYABLE |
| `+0x2BC` | `joyid` (s32, -1 = nenhum). Membro de script com offset 700, sem setter próprio |

- `CPo::vf79` (0x290054, `r3=this, r4=novo joyid`): se `joyid` mudou, desliga do pad
  antigo com `func_0018A1C0(pad[velho], 0, 0)`, grava `+0x2BC`, e liga ao novo com
  `func_0018A1C0(pad[novo], 0, this+0x2B0)`. Pad = `0xA058D0 + joyid*1680`.
- `func_0018A1C0(pad, slot, nó)`: `pad.slots[slot] = nó` (vetor em `pad+0x610`, 7 slots) e
  chama `func_0018A11C`, que **solta o dono atual** (`dono.nó+4 = 0xA065F0`) e
  elege o **último slot não nulo** (varre de 6 a 0) como dono: `pad+0x600 = nó` e
  `nó+4 = pad`. Ou seja: vários objetos podem reivindicar o mesmo pad, só o do slot mais alto
  recebe; os outros caem no pad nulo.
- `CPo::vf19` (saída do mundo, 0x28FAA8) usa o vcall 79, provavelmente `vf79(-1)`
  [palpite, é o que a assinatura sugere].
- `CPo::get_VIEW` (0x28FFD0): `joyid == -1` conta como 0; devolve `pad[joyid]+0x67C` ou,
  se nulo, o global `[0xA32EB8]` (view padrão). **Para o clone com `joyid = -1` a view é a
  do pad 0 = câmera local.** [código]
- Nada em `CHero::CHero`/`CStep::vf16` seta `joyid` [código, já dito em HERO_LOADER §2].
  O herói original recebe `joyid` do script do nível [palpite]; o clone não passou
  por esse script.

## 3. Quem consome o stick (e por que o clone anda parado) [código]

Leitores C++ confirmados do `+0x2B4` do **dono da skill** (`skill+0x1C`) seguidos de
`lfs pad+4 / pad+8`:

- `CPoleSkill::vf8` (0x220544, em 0x220728): lê `root+0x2B4` e usa `pad+4`, `pad+8`.
- `CHeroDashSkill::vf5` (0x1551E4): `get_VIEW(root)`, `root+0x2B4`, `func_0018A824(pad, view)`
  (ângulo do stick relativo ao vetor `view+0x70`), depois `func_0043FD40(view)` (yaw
  da view); escreve direção/velocidade em `skill+0x60/0x74`.
- Rotina 0x10BE4C (voo/planeio, perto de `CFlySkill`/`CGlideSkill`): `pad+4`, `pad+8`,
  `pad+0xC` viram velocidade angular.
- Câmera `CCmInterpolated::vf44` (0x8D888) lê **diretamente** 0xA058D0: a câmera segue o
  pad 0, não o dono. Câmera não é problema do clone.
- Mais leitores de `+0x2B4` (jogo: `CJumpSkill::vf28` 0x18EAF8, `CHeroGunSkill::vf8`
  0x1768B8, `CBarSkill::vf8`, `CBarHangSkill::vf8`, `CFendGroundSkill::vf8`,
  `CHeroShield::vf32/vf34`) aparecem no índice; vários usam `+0x2B4` para campo
  próprio de outra classe, **não conferi um a um** [não li].

**Corrida, pulo, mira no chão: não estão no EBOOT** [código para a ausência]. Evidência:
`CPo::get_JOYSTICK` e os seis getters do thunk têm 0 chamadores nativos; `CScriptSkill`
só tem a casca (`ROOT_OBJECT`, `APPLY`, `RETRACT`...); `CMovementSkill` (campos
`MAX_MOVE_SPEED`, `MOVE_ANIMATION`...) é de NPC; `CBalancedRunSkill` (0x4601C,
`RUN_ANIMATION`, `INPUT_SCALE` +0xE8) é a travessia equilibrada. O
herói expõe ao script: `GROUND_VELOCITY` (get 0x6ABD04), `GROUND_ANGULAR_VELOCITY` (0x6ABCB4),
`TARGET_HEADING` (set 0x6ABDAC, campo +0x334), `SPIN_ACCEL_RATIO` (set 0x3419FC),
`SET_ROOT_SKILL` (0x4DB6A4), `RESET_SKILLS` (0x4DB680), `VELOCITY`, `HEADING`. A hipótese
de trabalho **[palpite]**: o script da corrida lê `self.JOYSTICK`, rotaciona o stick pela
`VIEW`, escolhe clipe/velocidade e grava velocidade e `TARGET_HEADING`.

**Por que o clone fica em pose padrão e desliza [palpite, testável em X1/X3]**: (a) o
`+0x2B4` dele é o pad nulo, então o script dele, se roda, sempre vê stick 0 e escolhe idle; (b)
a `set_pos` por quadro sobrescreve qualquer velocidade; (c) pode ser que a árvore de skills
do clone nem tenha skill raiz (o script que faz `SET_ROOT_SKILL` pode não ter rodado).

## 4. Plano A: pad sintético

### 4.1 A1, o mais barato: o clone usa o pad 1 e o runtime alimenta a porta 1

1. Rodar `CPo::vf79` (0x290054) com `r3 = clone`, `r4 = 1`, **no ponto limpo do laço**
   (mesma regra do `set_pos`: contexto real da thread). Resultado esperado: `clone+0x2BC = 1`,
   `clone+0x2B4 = 0xA05F60`, `pad1+0x600 = clone+0x2B0`.
2. O runtime precisa dizer que a porta 1 está **conectada** em `cellPadGetInfo2`
   (`port_status[1]` bit0, `now_connect >= 2`) e devolver em `cellPadGetData(1)` um
   `CellPadData` com `len = 24`, botões em `button[2]`, `button[3]` e sticks em
   `button[4..7]` (dir X/Y, esq X/Y) preenchidos com
   o que veio da rede. `func_0018B724` faz o resto: zona morta, máscara, carimbos, pressão.
   Gancho possível sem tocar o fork: `ppu_native_register` nos stubs 0x6E9990 /
   0x6E9950 [palpite, não confirmei que stubs de import aceitam o mesmo registro que as
   funções do jogo; confirmar]. **Não li como o runtime trata a porta 1** [não li].
3. Vantagem: todo o código nativo do pad (inclusive "apertou agora") roda de verdade.
   Teste grátis: um **segundo controle físico** na porta 1 já exercita o passo 1 sem rede.
4. Risco: se o runtime já mapeia o teclado/controle local na porta 1, o clone passa a ser
   controlado por ele. E `joyid = 1` é visto pelo jogo como "jogador 2": `get_VIEW` do clone
   passa a ser `pad1+0x67C` (provavelmente nulo -> view padrão 0xA32EB8) [palpite].

### 4.2 A2: pad "sombra" (struct de guest preenchido pelo port), sem tocar no runtime

1. Alocar 0x690 B de guest (por `func_000AE198`/`ObjectAlloc_48BA90`, ou região fixa
   reservada) e copiar byte a byte `0xA05F60..+0x690` **uma vez**, como molde
   (traz vtable, parâmetros `+0x17C/0x180/0x184`, tabela de slots). Depois: `+0x600 = 0`,
   `+0x20 = 1`, `+0x24 = 1`. [palpite: o molde com o resto zerado basta; testar]
2. Gravar `clone+0x2B4 = sombra` **direto** (não chamar `vf79`: o clone mantém
   `joyid = -1`, view = a do pad 0, nenhum slot é mexido). Persiste: só
   `func_0018A11C` reescreve `+0x2B4`, e só para quem é dono de um pad.
3. A cada tick do port (mesmo ponto limpo; só escritas, nenhuma chamada de guest):
   - `sombra+0xF4 = sombra+0x1C` (anterior); `sombra+0x1C = máscara_nova`;
   - para cada bit i recém-ligado: `sombra+0xFC+4*i = rd32(0x9BFC94)` (o que
     `func_0018945C` faz); bit desligado não precisa de nada;
   - floats em `+4, +8, +0xC` (esq) e `+0x10, +0x14, +0x18` (dir), big-endian como o resto
     do guest; `+0xC = hypot(x,y)` limitado a 1.
   - pressão: `+0xB4 + 4*pi` com `pi` = índice lógico (0..15) do botão, para L2/R2 se o
     script lê `U_BUTTON`; senão 1.0/0.0 vem de `vf2` pela máscara.
4. Limite do A2: o comportamento "apertou agora" depende da janela
   (`sombra+0x17C/0x180/0x184` e do tick `[0x9BFC94]`, unidade desconhecida [palpite]).
   Se o pulo não disparar, o primeiro suspeito é o carimbo.

### 4.3 Reconciliação de posição (necessária nos dois)

Parar de dar `set_pos` por quadro no clone. Dar `set_pos` só se `|clone - alvo| > R`
(sugestão inicial R = 150 unidades, ~1,5 m se a unidade é cm, como o PROBE mediu), ou em
teleporte/queda/cutscene; entre uma e outra, interpolar para o alvo em ~100 ms
via a própria entrada. Mantém a regra do PROBE: **não deixar clone e herói local a < 2 m**
(solver travou o jogo). `set_HEADING` só no snap. [palpite sobre R e a janela]

## 5. Câmera: o stick remoto precisa ser reexpresso

Pelo `CHeroDashSkill::vf5`, o ângulo do stick é medido contra um vetor da `VIEW`
(`view+0x70`) e o yaw vem de `func_0043FD40(view)`. O clone usa a view local (`joyid = -1`
-> pad 0) **[código]**. Se o remoto mandar o stick cru, o clone corre numa direção diferente
sempre que as duas câmeras diferirem. Duas saídas:

- **S1 (mais barata, sem ler a view)**: o remetente manda o stick **em mundo**:
  `s_world = R(yaw_cam_remota) * s_cru`; o receptor calcula `s_local = R(-yaw_cam_local) *
  s_world`. O yaw da câmera sai de uma calibração: com o herói local correndo no
  chão, `yaw_cam = ângulo(velocidade horizontal) - ângulo(stick)`, usando `pad0+4/+8`
  e a velocidade (`CXo::get_VELOCITY` 0x46B728 ou delta de posição). [palpite, X2 mede]
- **S2**: ler `func_0043FD40(view)` direto no remetente e no receptor (retorno em f1;
  unidade a confirmar). Precisa chamar guest; só no ponto limpo. [não li o corpo]
- **S3**: não mandar stick; mandar posição e direção desejada em mundo (a velocidade
  já sai do delta de posições) e o receptor sintetiza o stick local. Tira a dependência
  das duas câmeras, mas perde o "mira/strafe" fino.

## 6. Plano B: ler e copiar o estado de animação

Detalhes de offsets em `PUPPET_APPEARANCE.md` §2.3 e §2.4. Reconferido agora [código]:

| Dado | Como ler |
|---|---|
| gerente de skills | `*(hero+0x378)`; skill raiz `*(mgr+0x34)`; filha `*(skill+0x24)` (PUPPET §2.3) |
| `CAnimation*` da skill | `*(skill+0x3C)` (`CAnimSkill::get_ANIMATION_OBJECT` 0x6AC640 = `lwz 0x3C`) |
| índice do clipe atual | `*(s32*)(anim+0x74)`; -1 = nenhum (`get_CURRENT_CLIP_OBJECT` 0x1E04C) |
| id do clipe | `*(*(*(*(anim+0x60) + 4*idx) + 0x14) + 0x10)` (`get_CURRENT_CLIP` 0x20FA0; -1 sem clipe) |
| tempo | `*(f32*)(*(anim+0x8C) + 0x28)`; 0.0 se `anim+0x8C == 0` (`get_CURRENT_TIME` 0x1E254) |
| velocidade | `*(f32*)(*(anim+0x8C) + 0x38)` (`get_CURRENT_SPEED` 0x21490) |
| velocidade mestre | `*(f32*)(anim+0x90)` |
| espelho | `*(u8*)(anim+0xAD)` |

Aplicar no clone (de PUPPET §2.4): `set_CURRENT_CLIP` 0x28388, `set_GOAL_CLIP` 0x28898,
`SEEK_TIME` -> `func_0001FF2C(anim, idClipe, tempo, fator)`, `set_MASTER_SPEED` 0x1FE34.

Problemas [código na estrutura, palpite no efeito]:

1. As skills do clone **continuam rodando** e vão trocar o clipe de volta no quadro
   seguinte. Seria preciso suspender a skill dona (via `RESET_SKILLS` 0x4DB680 ou
   zerando `ENABLED`) ou escrever depois do tick do clone.
2. Os ids de clipe são símbolos internados (ints). Entre dois processos da mesma carga
   devem coincidir [palpite]; E4 confirma.
3. Skills de mistura (`CAnimBlend*`) guardam o estado em vetor
   (`CURRENT_BLEND_FACTORS`, getter 0x2975C); copiar só id/tempo perde a mistura
   (andar/correr, mira).
4. Não mexe no movimento: o deslize continua, só que com a pose certa.

## 7. O que trafega por pacote (3)

Hoje: `coop_pkt` = 20 B (`magic u32`, `seq u32`, `x,y,z f32`) a ~60 Hz = ~1,2 KB/s.

| Plano | Extra por pacote | Total | Nota |
|---|---|---|---|
| A (entrada) | máscara de botões `u16` + 4 sticks `u8` (esq X/Y, dir X/Y) = **6 B** | 26 B (28 B alinhado) | suficiente para o script do herói |
| A + yaw da câmera (S1) | + `u16` (yaw quantizado em 65536 passos) = **+2 B** | 28 B | resolve a direção |
| A + heading | + `f32` (ou `u16`) = **+4 B (ou +2 B)** | 32 B | só para snap |
| A + gatilhos analógicos | + 2 x `u8` (L2, R2) = **+2 B** | 30 B | só se o script lê `U_BUTTON` |
| B (animação) | por `CAnimation` ativa: `skillClassId u16` + `clipId s32` + `tempo f32` + `vel f32` + `espelho u8` = **15 B** | 20 + 15*N | N = skills de animação ativas: **desconhecido**, >= 2 [palpite] -> ~50 B |
| B + mistura | + `f32` por fator de mistura | desconhecido | contagem não li |
| Pose bruta | 64 B x nº de juntas | 64*J | J não medido (E7 de PUPPET); com J = 100 seriam 6,4 KB/pacote, descartar |

Para A dá para mandar só quando muda + keepalive a 10 Hz: média bem abaixo de 1 KB/s.
O que não vai por entrada e precisa de evento próprio: dano/morte, troca de poder,
ação contextual (porta, escada) [palpite].

## 8. Experimentos no jogo rodando (ordem)

Todos no ponto limpo do laço, thread principal, **sem `pkill`/`kill`**. Os de leitura
primeiro. Registrar os endereços hexadecimais lidos, 1 linha por item.

- **X0 (sem jogo)** Ver como o runtime responde `cellPadGetInfo2/GetData` para a porta 1 e
  se `ppu_native_register` aceita 0x6E9950 / 0x6E9990. Decide A1 vs A2.
- **X1 (leitura)** Herói: `+0x2B0` (vtable esperada 0x8DEE28), `+0x2B4` (esperado 0xA058D0),
  `+0x2BC` (esperado 0). Clone: os mesmos (esperado 0xA065F0 e 0xFFFFFFFF). `pad0+0x600`
  (esperado = `hero+0x2B0`), `pad0+0x610/0x614`, `pad0+0x67C`, `[0xA32EB8]`. Confirma a
  seção 2 inteira.
- **X2 (leitura)** Com o herói local correndo: logar `pad0+4,+8,+0xC,+0x10,+0x14,+0x18`,
  `pad0+0x1C`, velocidade e heading do herói, a 10 Hz. Conferir: sinais (Y+ = cima), escala
  (|v| <= 1), mapa de bits (apertar X deve ligar 0x0020, quadrado 0x0040...), e o ângulo de
  calibração de câmera (seção 5, S1).
- **X3 (observador)** `ppu_native_register(0x0028FC0C, ...)` retornando 0, só contando
  `r3` por segundo. Mostra se o clone chama `get_JOYSTICK` (script/skills dele rodam) e
  quão seguido o herói chama. Se o clone nunca chama: não há script/skill raiz nele, e o
  plano A sozinho não basta (precisa `SET_ROOT_SKILL`; ver X4).
- **X4 (leitura)** Varredura de skills do clone (PUPPET E1/E2): `*(clone+0x378)`,
  `mgr+0x34`, cadeia `+0x24`, `classId` por `vf4 -> +4`, `+0x3C`. Raiz nula = o clone
  nasceu sem árvore de skills; comparar com a do herói.
- **X5 (escrita mínima, A2)** Alocar sombra, `clone+0x2B4 = sombra`, parar o `set_pos` do
  clone, escrever stick esq Y = +1,0 e X = 0 por 3 s. Medir: posição do clone
  (se andou na direção da câmera local), clipe atual (X4), `get_JOYSTICK` do clone (X3).
  Se não anda mas chama o thunk: o script exige outro campo (ex.: `+0x1C`, view).
- **X6 (A2, botões)** Ligar o bit 0x0020 (X) por 100 ms com carimbo em `+0xFC+4*5`. Esperado:
  pulo. Se não pula: variar o carimbo (`[0x9BFC94]`, `-1`, `+1`) e checar `+0x17C/0x180/0x184`
  copiados do pad 1.
- **X7 (A1, opcional)** Segundo controle físico na porta 1 + `vf79(clone, 1)`. Se o clone
  anda e pula com o controle 2, o plano A está provado sem rede; o resto é transporte.
- **X8 (rede)** Enviar stick/botões/yaw a 60 Hz (26-30 B) e reconciliar posição (4.3).
  Medir erro de posição ao longo de 60 s correndo, pulando e atirando; contar `set_pos` de
  correção por minuto.
- **X9 (fallback B)** Só se X3-X6 falharem: copiar clipe/tempo/velocidade (seção 6) com a
  skill dona do clone suspensa.

## 9. Resumo de confiança

| Afirmação | Status |
|---|---|
| `CPo+0x2B0` elo, `+0x2B4` pad, `+0x2BC` joyid, `vf79` liga/desliga | código |
| 0xA065F0 é um pad nulo (vtable 0x8DEDF0), não "combinado" | código (vtable e ctor); que ninguém o escreve: código por ausência no índice |
| Layout do pad: floats +4..+0x18, máscara +0x1C, carimbos +0xFC, view +0x67C | código |
| Tabela de botões (16 entradas em 0x96F200) | tabela; nomes dos botões: palpite |
| Posições dos bytes de stick no `CellPadData` | código (posições), nomes do SDK: palpite |
| Skills C++ que leem o stick: Pole, HeroDash, voo/planeio | código |
| Corrida/pulo no chão são script, não C++ | código para "sem chamador nativo"; o script em si não li |
| Direção relativa à câmera (`view+0x70`, `func_0043FD40`) | código na forma; semântica do vetor: palpite |
| `joyid = -1` dá a view do pad 0 | código |
| O clone anda com stick sintético | **não testado** |
| Atribuir `+0x2B4` à mão sobrevive e não precisa de `vf79` | palpite (nenhum escritor concorrente achado) |
| O runtime entrega a porta 1 | **não li** |
| Tamanhos de pacote | contas sobre os campos acima; N e J desconhecidos |

## 10. Lacunas

- Corpo do script do herói (não está no EBOOT; vem do pacote do nível).
- Quem escreve `joyid` do herói original e quem chama `vf79` fora de `CPo::vf19`.
- Unidade do tick `[0x9BFC94]` e a janela exata do "apertou agora" (`func_0018AA30`).
- Shaping exato de `func_0018AE6C` (zona morta, portão).
- `func_0043FD40` e o vetor `view+0x70` (yaw da câmera).
- Se o clone tem script/skill raiz vivos (X3/X4 respondem).
- Tratamento da porta 1 pelo runtime.
