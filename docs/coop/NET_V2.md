# Co-op em rede v2: cada um na sua casa

Estático. Lidos: `work/port/coop.c`, `work/port/coop_net.{h,c}`, `work/port/tests/coop_net_test.c`,
`work/coop-{pc,rog,stream}.sh`, `docs/coop/{NET,CLONE_MOTION,CLONE_TELEPORT,CLONE_RUN,CLONE_LOCOMOTION,CLONE_PROBLEMS}.md`
e `~/tools/ps3recomp-infamous/libs/input/cellPad.c`. **Nada foi compilado, rodado nem tocado.**

Legenda: **[code]** = li no código do port ou num doc que cita disassembly/lift; **[guess]** = hipótese,
com a leitura que confirma; **[gap]** = não sei.

---

## 0. Resumo

1. O modo net de hoje empurra o clone com um **stick sintético calculado a partir da velocidade remota**,
   numa câmera local **estimada** só enquanto o jogador local corre. Não manda botões, então o clone não
   pula, não usa poder e não sobe parede; a correção é um `set_pos` seco depois de 8 m de erro. Daí o lag e o
   teleporte. **[code]**
2. Decisão: **dois mundos independentes, avatar remoto = o mesmo clone jogável do modo stream**, com uma única
   diferença: a **porta 1 do pad passa a ser alimentada pela rede** (dentro do `cellPad.c`), não por um
   controle físico. As skills do clone recebem botões e sticks de verdade (pulo, poder, escalada saem
   sozinhos), e um laço de correção por estado (posição, heading, chão) puxa o clone para onde o remoto está.
   É **input-driven, state-corrected**: nenhum dos dois puros funciona aqui (seção 2.2).
3. Transporte: **Tailscale** (já usado), com o amigo convidado para a tailnet e ACL que só libera a porta UDP
   do jogo. O app passa a ter papéis **host/join** (o host responde para o endereço de origem que aprendeu) e
   socket dual-stack. Reserva: relay UDP na VM da Oracle que já existe. Hole punching próprio: não.
4. Pacote v2: mesmo magic, `version = 2`, 96 B fixos para estado (com histórico de 4 quadros de entrada) e um
   tipo `EVENT` confiável (ack no próprio estado) para morte, respawn, troca de mundo, cutscene, troca de poder.
5. Divergência aceita: inimigos, civis, trânsito, missões, XP, karma, fragmentos — **tudo é de cada mundo**.
   O que precisa bater: posição/estado do avatar remoto e "estamos no mesmo mapa e fora de cutscene".
   Fora disso o clone some.
6. Primeiro passo (M1): porta 1 virtual no `cellPad.c` + modo net reivindicando a porta 1 igual ao stream,
   ainda com o pacote v1 (que já tem `stick_x/y` e `buttons`, hoje mandados vazios). Seção 8.

---

## 1. O que está quebrado ou fraco hoje

### 1.1 Lado de quem publica (`coop.c`, `publish_local`, linhas 472-486)

| # | Problema | Efeito | Tag |
|---|---|---|---|
| P1 | `heading = atan2f(vy, vx)` (482) | parado, `heading = 0` (aponta para +x do mundo); andando, é o rumo do movimento, não para onde o Cole olha (strafe, mira, recuo) | [code] |
| P2 | velocidade = diferença de posição em janelas de 50 ms (478) | degrau de até 50 ms, velocidade velha num pulo/parada; ruído em 60 Hz | [code] |
| P3 | `stick_x/y` = stick cru do pad 0 (483-484), relativo à câmera **do remetente** | o receptor não usa; se usasse, correria na direção errada sempre que as câmeras diferem (CLONE_MOTION §5) | [code] |
| P4 | `buttons`, `anim_clip`, `anim_time_ms`, `flags`, `hero_id` nunca preenchidos | o lado de lá não sabe de pulo, poder, queda, morte, cutscene | [code] |
| P5 | nada é mandado quando o mundo é refeito (`on_hero_ctor` -> `coop_world_reset`, 53-61, 450-455) | o remoto continua mostrando o clone onde o outro estava; o clone local só renasce 30 s depois (495) | [code] |

### 1.2 Lado de quem recebe (`clone_motion` 277-311, `puppet_tick` 488-575)

| # | Problema | Efeito | Tag |
|---|---|---|---|
| R1 | direção do stick = ângulo da velocidade remota menos `g_cam_off`, e `g_cam_off` só calibra quando o **herói local** corre com stick > 0,6 e velocidade > 200 u/s (290-294); antes da primeira calibração vale 0 | jogador local parado girando a câmera = clone remoto corre torto, o erro cresce até o snap; é o "vai e volta" | [code] |
| R2 | magnitude = `velocidade / 700`, piso 0,2 (306); erro entra como `v + 3*e` só em xy | imitar velocidade integra o erro; nunca converge sem snap. `z` é ignorado: remoto no telhado, clone na rua, erro xy pequeno, sem snap | [code] |
| R3 | o clone lê um **shadow pad** (`0x5A000000`, 264-272) que só recebe stick (310); `+0x1C` (máscara), `+0xF4` (quadro anterior) e `+0xFC..` (carimbos de subida) nunca são escritos, então `IS_BUTTON_PRESSED` nunca dispara | clone sem pulo, sem poder, sem ação contextual | [code] (layout em CLONE_MOTION §1.3) |
| R4 | snap só se erro xy > 800 u (553), checado a cada 100 ms (`g_puppet_gap_ns`, 160/519), e é só `set_pos` (564) + `set_HEADING` se andou 30 u (558-569) | falta `CStep::vf24` e `SNAP_TO_GROUND`, que o `place_clone` (337-349) já faz no modo stream; velocidade, chão anterior e filtro de orientação ficam velhos -> pop e giro errado (CLONE_TELEPORT §0.3) | [code] |
| R5 | heading do clone = rumo do deslocamento + `g_yaw_off` (561) | o `heading` do pacote nem é lido | [code] |
| R6 | silêncio > 2 s: `have = 0`, stick 0 (299-310) | clone fica parado no meio da rua; não some | [code] |
| R7 | estado interpolado 100 ms atrás com atraso fixo (`COOP_NET_INTERP_DELAY_MS`, coop_net.h:27) | na internet, jitter > 100 ms = extrapolação constante; abaixo de 30 ms de jitter, 100 ms é atraso desperdiçado | [code] |
| R8 | campos discretos (botões) saem do snapshot mais próximo da interpolação (coop_net.c:413) | se botões passarem por esse caminho, chegam 100 ms atrasados e toques curtos entre dois snapshots somem | [code] |
| R9 | `puppet_tick` está no gancho de `get_pos` (0xDF64C, linha 608) e o código assume "1x por quadro" | se o get_pos roda várias vezes por quadro, o histórico de 8 amostras do `clone_motion` cobre menos de 50 ms e a calibração não roda | [guess]: contar chamadas por quadro com o contador do `[coop stats]` |

### 1.3 `coop_net.c`

| # | Problema | Tag |
|---|---|---|
| N1 | só IPv4 (`AF_INET`, 306/334): não serve para IPv6 direto nem para o endereço `fd7a:` do Tailscale | [code] |
| N2 | destino fixo por variável de ambiente; `recvfrom(..., NULL, NULL)` (241) aceita pacote de qualquer origem e nunca responde para a origem | [code] |
| N3 | sem id de sessão: reinício do outro lado é inferido por silêncio + regressão de seq (190) | [code] |
| N4 | Fletcher-16 pega corrupção, não autentica (ok dentro do WireGuard do Tailscale, não ok em IPv6 direto) | [code] |
| N5 | sem canal confiável: morte/respawn/troca de mundo num pacote perdido somem | [code] |
| N6 | lançadores com IPs fixos e portas cruzadas 47000/47001 (`coop-pc.sh`, `coop-rog.sh`) | [code] |

### 1.4 Docs desatualizados

- CLONE_TELEPORT §0.5 fala em snap a 150 u; o código está em 800 u (`coop.c:553`). [code]
- `coop.c:171-219` (`coop_pkt`, `net_send`, `net_recv`) é código morto: nenhuma thread os cria. [code]

---

## 2. Arquitetura

### 2.1 Decisão

Cada jogo roda o próprio mundo, com o próprio save. Em cada mundo existe:

- o herói local (porta 0, câmera local, HUD, missões);
- **um clone CHero do outro jogador**, montado exatamente pelo caminho que já funciona no stream
  (`make_clone` -> `give_clone_skills`: `place_clone` + zone update + unfreeze + init script + raiz
  `CHeroGunSkill`; `on_power_sync` e `on_claim_pad` ligados; `claim_pad1`). [code]

A única peça nova no mundo: **a porta 1 do `cellPad` é um pad virtual alimentado pela rede**. Para o jogo é
igual a um segundo controle, e é isso que o modo stream já provou que funciona. Por cima, um laço de
correção (seção 2.4) mexe no stick injetado e, em último caso, faz snap.

```
casa A                                             casa B
pad físico ─► cellPad porta 0 ─► herói A           pad físico ─► cellPad porta 0 ─► herói B
     │                                                  │
     └─ amostra porta 0 + câmera A + estado de A ─UDP──►│ fila de entrada ─► rotação de câmera B
                                                        │   + correção por estado ─► cellPad porta 1 ─► clone de A
                                                        │
   clone de B ◄─ cellPad porta 1 ◄─ correção ◄─ fila ◄─UDP── amostra porta 0 + câmera B + estado de B
```

### 2.2 Por que híbrido

| Opção | O que faz | Por que não sozinha |
|---|---|---|
| Lockstep / só entrada | manda só o pad; os dois mundos simulam igual | os mundos **não são iguais**: NPCs, trânsito, colisão, root motion e câmera divergem no primeiro segundo; sem correção o clone se perde em ~1 s [guess, óbvio pela física] |
| Só estado (fantoche) | `set_pos` todo quadro | já testado: pose congelada deslizando, skills do clone brigam com o teleporte (CLONE_TELEPORT §4.1) [code] |
| Copiar animação (plano B) | clipe + tempo por `CAnimation` | as skills do clone trocam o clipe de volta no quadro seguinte; perde mistura; não move (CLONE_MOTION §6) [code] |
| **Entrada + correção** | o clone faz as próprias ações com a entrada remota; o estado remoto só corrige | é a combinação que o stream já valida para a entrada; a correção é o que falta |

Consequência aceita: os poderes do clone **rodam no mundo local** (um raio do clone acerta inimigos locais).
O dano do clone não conta como "do herói" (`CDamageRec::get_IS_DAMAGE_FROM_HERO` 0xC8590 compara com o
global) e a IA não enxerga o clone (CLONE_PROBLEMS §5), então ele ajuda, não ganha XP e não apanha. [code]

### 2.3 O que vai no fio e a que taxa

| Dado | Origem no remetente | Uso no receptor | Taxa | Tag |
|---|---|---|---|---|
| botões (u16 `CELL_PAD_CTRL_*`) | `s_host_state[0].buttons` no `cellPad.c` (pad + teclado já mesclados, 491-512/600-620) | porta 1 virtual, sem interpolação | todo quadro, histórico de 4 | [code] |
| stick esquerdo em **mundo** (2 x i8) | `s_host_state[0].analog_lx/ly` girado pelo yaw da câmera de A | girado de volta pelo yaw da view do clone, somado à correção | idem | [code] na fonte; rotação seção 2.5 |
| stick direito cru (2 x i8), L2/R2 (2 x u8) | `s_host_state[0]` | porta 1 | idem | [code]; efeito do stick direito no clone [gap] |
| yaw/pitch da câmera (2 x u16) | `view+0x70` da view do pad 0 | rotação do stick; mira (M5) | idem | [guess] layout, seção 2.5 |
| posição (3 x f32) | `obj+0x90` | alvo da correção | 60 Hz, interpolada | [code] |
| velocidade (3 x i16, cm/s) | diferença de posição filtrada (EMA 4 quadros), não janela de 50 ms | predição do alvo | 60 Hz | [code] |
| heading (u16) | matriz do objeto, não a velocidade | snap e reconciliação | 60 Hz | [guess]: `obj+0x60..0x8C` linhas da matriz, posição em `+0x90` com `w = 1.0` em `+0x9C` (o `rdpos(o,3) == 1.0f` do `pick_puppet` confirma o `w`); conferir lendo |
| no chão / no ar | `obj+0x390` (objeto de chão) != 0 | regras de snap em z | 60 Hz | [code] (CLONE_ANIMATION §R1, CLONE_LIVE_DIFF) |
| skill ativa (u16 class id) + clipe (u32) + tempo (u16) | `mgr+0x34` -> filha `+0x24`; `anim+0x74/+0x60/+0x8C` (CLONE_MOTION §6) | **só diagnóstico**: medir se o clone faz a mesma coisa; nunca aplicar | 60 Hz | [code] nos offsets |
| vida / energia (2 x u8) | [gap] offsets | HUD do parceiro (opcional) | 10 Hz basta | [gap] |
| eventos (morte, respawn, mundo, cutscene, poder, fast travel) | ganchos existentes + novos | ações e esconder/mostrar o clone | confiável, sob demanda | seção 4.3 |

Taxa: 60 Hz de estado com histórico de 4 quadros de entrada (um pacote perdido não perde um toque). Parado ou
pausado: 1 Hz de keepalive (já existe). Total ~5,8 KB/s de payload por sentido, ~11 KB/s com IP/UDP/WireGuard. [code nos tamanhos]

### 2.4 Correção (receptor, todo quadro, na thread do jogo)

Alvo `T` = estado remoto interpolado no atraso adaptativo (2.6) + `v * atraso_de_entrada`, porque a entrada
é aplicada com menos atraso que o estado. Erro `e = T - clone`.

1. **Stick final** = `stick_remoto_local + clamp(Kp * e_xy / R, -1, 1)`, `Kp = 1`, `R = 300 u`, saturando em 1.
   Zona morta `|e_xy| < 40 u` com stick remoto zero = stick zero. Tira o piso de 0,2 de hoje. [guess nos números; CLONE_TELEPORT §5.2]
2. **Snap suave** não existe; **snap duro** com a receita completa, a mesma do `place_clone` mais heading:
   `set_pos` -> `set_HEADING` -> `CStep::vf24` (0x34B918) -> `SNAP_TO_GROUND` (0x4DC1C4) se o remoto está no
   chão. [code] (CLONE_TELEPORT §5.1)
3. Quando snap:
   - `|e_xy| > 800 u`, ou
   - `|e_xy| > 250 u` por mais de 1,5 s seguidos, ou
   - remoto no chão há 1 s e `|e_z| > 300 u` (clone preso embaixo ou em cima), ou
   - evento `RESPAWN` / `FAST_TRAVEL` / fim de cutscene (posição vem no evento).
   Depois do snap, 500 ms sem novo snap (histerese). [guess nos limiares]
4. Heading: só no snap. Entre snaps quem gira é a skill pelo stick. [code] (CLONE_TELEPORT §5.1)
5. A distância mínima de 2 m do herói local (PROBE) não se aplica ao clone (CLONE_PROBLEMS correção 1). [code]

A correção é uma função pura `(estado remoto, estado do clone, yaw local, dt) -> (stick, snap?)` em arquivo
próprio (`work/port/coop_follow.c`), testável sem o jogo (seção 7).

### 2.5 Câmera: ler a view, não calibrar

- O ângulo do stick é medido contra `view+0x70` por `func_0018A824(pad, view)`. [code] (CLONE_RUN §1 passo 4)
- A view do clone com `joyid = 1` é `[PAD1 + 0x67C]`; se 0, a padrão `[0xA32EB8]` = câmera local. [code] (CLONE_LOCOMOTION §(a))
- A view do herói local é `[PAD0 + 0x67C]` (ou a padrão). [code]

Então os dois lados leem o mesmo tipo de dado, sem chamar guest:

```
yaw_cam = atan2f(rdf(view + 0x74), rdf(view + 0x70))         // [guess]: +0x70 é um vetor 3D da direção da câmera
remetente: s_world = R(+yaw_cam_A) * s_cru
receptor:  s_local = R(-yaw_cam_view_do_clone) * s_world
```

Isso substitui o `g_cam_off` (R1). Antes de codar, uma leitura de 1 linha por segundo de `view+0x70..+0x7C`
girando a câmera parado confirma quais componentes giram e o sinal (`g_stick_flip` some se o sinal for
resolvido aqui). Se `+0x70` não for direção, cair para `func_0043FD40(view)` (yaw da view, retorno em f1), que
é chamada de guest no ponto limpo. [code] que existe; [gap] no corpo.

Sticks em host são u8 com centro 128 e y para baixo positivo (`pad_sdl_axis_to_u8`); a rotação trabalha em
float `((v-128)/127, -(v-128)/127)` e volta. [code]

### 2.6 Atraso adaptativo e fila de entrada

- **Estado**: atraso de render = `clamp(2 * jitter_p95 + 1000/taxa, 50, 250) ms`, com jitter medido no próprio
  min-filter de offset que já existe (`arr - ts - offset`). Muda no máximo 2 ms por quadro para não dar degrau.
- **Entrada**: fila separada, ordenada pelo `input_frame` do remetente; toca 1 quadro por quadro local com
  alvo de 2 quadros em buffer. Fila vazia: repete o último quadro, mas solta botões depois de 100 ms
  (nada fica preso apertado). Fila com > 6: descarta os mais velhos **guardando o OR das subidas**, para não
  perder um pulo. Toda subida de botão fica no pad virtual por no mínimo 2 quadros do jogo (o "foi apertado"
  do pad é janela de carimbo, `pad.vf0` 0x18AA30). [code] no vf0; [guess] nos tamanhos.

---

## 3. Transporte pela internet

Casa do Thiago: IPv4 em CGNAT (port forward impossível), IPv6 com entrada possível, TCP v6 incerto, MTU v6 do
provedor com buraco negro (1280 resolve). Rede do amigo: desconhecida. Pacotes daqui têm 96 B, então MTU não pesa.

| Opção | Funciona com CGNAT dos dois lados? | Latência | Setup do amigo | Risco |
|---|---|---|---|---|
| **Tailscale** | sim: tenta direto (STUN + hole punch); se os dois NATs forem duros, cai no DERP | direto = rota normal; DERP soma o desvio até o relay (há DERP em São Paulo [guess]: `tailscale netcheck` mostra) | instalar o app, aceitar convite, 2 min | já usado aqui; depende do serviço |
| Relay UDP próprio (VM Oracle 136.248.92.19) | sim, sempre (os dois saem para a VM) | soma ida e volta até a VM; local da VM [gap] | só o IP da VM e um código de sessão | VM e firewall da VM para manter; precisa autenticar (N4) |
| UDP hole punching próprio (rendezvous na VM) | depende do tipo de NAT do CGNAT, não testado | direto quando dá | nenhum | reinventa o que o Tailscale já faz melhor (porta preditiva, fallback) |
| IPv6 direto | só se o amigo tiver IPv6 e o firewall dele aceitar UDP depois de saída simultânea | melhor possível | trocar IPv6 por mensagem; muda quando o prefixo muda | precisa autenticação (N4); metade das redes de amigo não terá v6 [guess] |

**Recomendação: Tailscale.** Setup do amigo:

1. Thiago convida o amigo para a tailnet (painel do Tailscale -> Users -> Invite). Melhor que "compartilhar
   máquina": no compartilhamento o dispositivo compartilhado não abre conexão para o amigo, e o modelo de hoje
   manda para IP fixo dos dois lados. [guess] no comportamento do sharing; com host/join (abaixo) o sharing
   também passa a servir.
2. ACL: o amigo só alcança `fedora:47000/udp` (e o Thiago alcança o amigo na mesma porta). Nada mais da
   tailnet fica visível para ele.
3. O amigo roda `coop-join.sh fedora` (nome MagicDNS) e pronto. `tailscale ping fedora` diz se é direto ou DERP.

Mudanças no `coop_net` que valem para qualquer transporte (M0):

- **Host/join**: o host faz bind numa porta e não precisa saber o outro; o join manda para `host:porta`; o host
  aprende o endereço de origem do primeiro `HELLO` válido da sessão e responde só para ele. Pacote de outra
  origem: contado em `rejected_src` e descartado. Origem mudou com o mesmo `session_id` (roaming, troca de
  rota no Tailscale): aceita e atualiza.
- **Dual-stack**: `AF_INET6` com `IPV6_V6ONLY = 0`, `getaddrinfo` para nomes (MagicDNS), IPv4 mapeado em v6.
- Nada de TCP.

Reserva, se o Tailscale não servir para algum amigo: relay UDP na VM da Oracle (~150 linhas de C, um socket,
tabela `session_id -> dois endereços`, HMAC no pacote; seção 4.4).

---

## 4. Pacote v2

### 4.1 Versão

- Mesmo magic `0x54454E43` ("CNET") e mesmo offset do byte de versão (4) que a v1. Um v1 recebendo v2 já
  devolve `COOP_NET_E_VERSION` (coop_net.c:110) [code]; o v2 recebendo v1 conta em `peer_old_version` e loga uma
  vez "o outro lado é v1, atualize". Sem compatibilidade cruzada: os dois lados rodam o mesmo build.
- `HELLO` leva um `build_id` (hash do EBOOT + hash de `coop_net.c`); diferente = recusa a sessão com motivo.
- Tamanho validado por tipo (estado 96, evento 96, hello 64); qualquer outro = `E_SIZE`.

### 4.2 Cabeçalho comum (24 B, little-endian)

| Off | Tipo | Campo |
|---|---|---|
| 0 | u32 | magic `0x54454E43` |
| 4 | u8 | version = 2 |
| 5 | u8 | type: 1 STATE, 2 EVENT, 3 HELLO, 4 HELLO_ACK, 5 BYE |
| 6 | u16 | echo_delay_ms |
| 8 | u32 | session_id (aleatório por execução; muda = o outro reiniciou: limpa buffers) |
| 12 | u32 | seq (por tipo STATE; EVENT tem a própria) |
| 16 | u32 | ts_ms do remetente |
| 20 | u32 | echo_ts_ms |

### 4.3 STATE (96 B)

| Off | Tipo | Campo |
|---|---|---|
| 24 | f32 x3 | x, y, z |
| 36 | i16 x3 | vx, vy, vz (cm/s; satura em ±32767) |
| 42 | u16 | heading (2π/65536) |
| 44 | u16 | cam_yaw (2π/65536) |
| 46 | i16 | cam_pitch (π/65536) |
| 48 | u16 | input_frame do quadro mais novo |
| 50 | 4 x 8 B | quadros `input_frame`, `-1`, `-2`, `-3`: `u16 buttons, i8 world_lx, i8 world_ly, i8 rx, i8 ry, u8 l2, u8 r2` |
| 82 | u8 | flags: 0x01 AIRBORNE, 0x02 DEAD, 0x04 CUTSCENE, 0x08 LOADING, 0x10 MENU/PAUSE, 0x20 CLONE_HIDDEN |
| 83 | u8 | health (0..254, 255 = desconhecido) |
| 84 | u16 | world_epoch (sobe a cada CHero novo do herói local) |
| 86 | u16 | skill_class (diagnóstico) |
| 88 | u32 | anim_clip (diagnóstico) |
| 92 | u16 | event_ack: maior `ev_seq` contíguo recebido do outro |
| 94 | u16 | Fletcher-16 de 0..93 |

60 Hz x 96 B = 5,76 KB/s. Os 4 quadros de entrada cobrem 3 pacotes perdidos seguidos.

### 4.4 EVENT (96 B), confiável

Corpo a partir de 24: `u16 ev_seq_first`, `u8 count (1..4)`, `u8 pad`, então até 4 eventos de 16 B
`{u8 type, u8 a8, u16 a16, f32 x, f32 y, f32 z}`, Fletcher-16 em 94.

- Reenvia todos os não confirmados a cada 100 ms até o `event_ack` do STATE cobrir; janela de 16; entrega em
  ordem, exatamente uma vez.
- Tipos: `DEATH`, `RESPAWN(pos)`, `FAST_TRAVEL(pos)`, `WORLD(epoch, região)`, `CUTSCENE_BEGIN`, `CUTSCENE_END(pos)`,
  `POWER_SELECT(slot, id)`, `MISSION(id, passo)` (só informativo, HUD/log), `PING_MARK(pos)`.
- Autenticação opcional (só relay / IPv6 direto): 8 B de SipHash-2-4 com chave combinada, no lugar dos últimos
  8 B de reservado; com Tailscale fica desligada (o WireGuard já autentica).

### 4.5 HELLO / HELLO_ACK (64 B)

`build_id u64`, `proto_caps u32`, `name[16]`, `region u16`, `world_epoch u16`. 2 Hz até o ACK; sem ACK em 10 s,
o join desiste e loga "host não responde (Tailscale? porta?)".

---

## 5. Divergência de mundo aceita

| Coisa | Política | Por quê |
|---|---|---|
| inimigos, civis, trânsito, destruição | cada mundo o seu | sincronizar NPC é outro projeto; a IA nem enxerga o clone [code] |
| poderes do clone | rodam no mundo local e afetam NPCs locais | sai de graça com a entrada; o dano não credita o herói [code] |
| missões, XP, karma, fragmentos | de cada save | dois saves independentes |
| hora do dia, clima, região do mapa | **precisa bater para mostrar o clone** | clone em região diferente fica no lugar errado ou cai do mapa |
| cutscene / loading / menu | clone escondido nos dois lados enquanto qualquer um estiver nisso | posição sem sentido; script da cutscene mexe no herói global |
| morte | clone some no `DEATH`, reaparece no `RESPAWN` (snap com receita completa) | o mundo local não deve rodar morte no clone |

Plano mínimo:

1. Os dois começam do **mesmo save** copiado (mesma missão, mesma região). O launcher lembra disso.
2. Jogo livre lado a lado; missão é de cada um (quem faz, faz no próprio mundo; o outro vê o parceiro lutando
   contra o ar ou contra a cópia local dos mesmos inimigos).
3. `region` diferente no HELLO/`WORLD` = clone escondido e aviso na tela/log.
4. Esconder o clone: estacionar fora do mapa jogável com snap e congelar (`FROZEN` +0x375 = 1 pelo caminho do
   jogo) ou `UNSPAWN` `func_001B1AC8` e refazer depois. [code] que as funções existem; [gap] em qual é seguro
   repetir; começar pelo estacionar.
5. Pausa do lado de lá não pausa o daqui.

Fora do escopo: sincronizar inimigos ou missão compartilhada (exigiria autoridade de um dos dois sobre NPCs).

---

## 6. Marcos

| Marco | Entrega | Pronto quando |
|---|---|---|
| **M0** rede | `coop_net` host/join, dual-stack, `session_id`, checagem de origem; `coop-host.sh` / `coop-join.sh <host>` no lugar de `coop-pc.sh`/`coop-rog.sh`; apagar `coop_pkt` morto | testes 7.1 passam; PC e ROG ligam pelo nome MagicDNS |
| **M1** porta 1 virtual | seção 8 | no modo net o clone pula, sobe parede e usa poder quando o remoto aperta |
| **M2** câmera | yaw por `view+0x70` nos dois lados; fim do `g_cam_off` e do `g_stick_flip` | girar a câmera local parado não desvia o clone |
| **M3** correção | `coop_follow.c` (2.4) + snap completo + atraso adaptativo | em 5 min de jogo livre: erro p95 < 150 u, snaps < 1/min sem fast travel |
| **M4** pacote v2 + eventos | seção 4; `world_epoch`, morte/respawn/cutscene/fast travel | morrer, renascer e fazer fast travel não deixam clone perdido |
| **M5** mira e HUD | mira do clone pela câmera remota (CLONE_RUN passo 8: alvo em `gun+0x730` com flag 0x8 [code]; escrever lá o ponto de mira remoto [guess]); vida do parceiro | raio do clone sai para onde o remoto mira |
| **M6** amigo | ACL do Tailscale, instrução de 1 página, build Windows do launcher | amigo de fora entra sem ajuda remota |

---

## 7. Plano de teste

### 7.1 Harness (`work/port/tests/coop_net_test.c`, `run_coop_net_test.sh`, `-DCOOP_NET_TEST`)

Novos casos, mesmo estilo (`CHECK`, endpoint offline + `coop_net_test_inject`, loopback real):

1. **v2 ida e volta**: STATE/EVENT/HELLO; quantização de heading < 1e-4 rad, velocidade ±1 cm/s, saturação em
   ±32767; NaN/Inf recusados.
2. **Versão**: pacote v1 válido num receptor v2 = `peer_old_version++` e `E_VERSION`; tamanho errado por tipo = `E_SIZE`.
3. **Sessão**: `session_id` novo no meio da sequência limpa ring e fila de entrada sem precisar de 2 s de silêncio.
4. **Entrada sob perda**: 600 quadros com toques de 1 quadro a cada 7; perdas de 20% e rajadas de 3 seguidos:
   **zero subida perdida**; rajada de 4: perda contada, nunca botão preso > 100 ms.
5. **Eventos**: 200 eventos, 30% de perda, reordenação de 0..80 ms: todos entregues, em ordem, uma vez cada.
6. **Atraso adaptativo**: jitter 0..10 ms converge para <= 50 ms; jitter 0..80 ms sobe para <= 200 ms sem
   o tempo de render andar para trás (estende o teste "lossy link").
7. **Host/join em loopback**: join manda HELLO, host responde para a origem; um terceiro socket na mesma porta
   do host é recusado (`rejected_src`); origem trocando com mesmo `session_id` é aceita. Repetir em `::1`.
8. **Rotação de stick** (função pura): `local(world(s, yawA), yawA) == s` dentro de 1 LSB para 10 000 pares
   aleatórios; câmeras a 90° levam "frente" de A para "direita" de B.
9. **Correção** (`coop_follow.c`, função pura com um modelo de personagem: vel. máx. 800 u/s, aceleração
   finita, giro limitado): seguir um caminho gravado com 100 ms de atraso e jitter 0..30 ms -> erro p95 < 150 u
   e zero snap; caminho com teleporte de 20 m -> exatamente 1 snap; remoto no telhado (`dz = 600`) parado ->
   1 snap depois de 1 s.

O runner passa a compilar também `coop_follow.c`. Nenhum teste precisa do jogo.

### 7.2 No jogo (PC + ROG, depois com o amigo)

- Ligar por `coop-host.sh` / `coop-join.sh`. O `[coop stats]` de 2 s (coop.c:507-518) ganha: atraso de render,
  tamanho da fila de entrada, snaps, erro p50/p95 em xy e z, `peer_old_version`, `rejected_src`, direto/DERP.
- Roteiro fixo de 5 min: andar, correr, pular, subir parede, poder básico, girar câmera parado, fast travel,
  morrer, cutscene curta.
- Rede ruim sem root e sem mexer na máquina: variável `PS3RECOMP_COOP_NET_SIM="loss=10,delay=60,jitter=30"` que
  usa o mesmo hook de drop do teste no envio, mais uma fila com atraso. (`tc netem` também serve, mas é o Thiago
  quem roda, se quiser.)
- Só leitura antes do M2: `view+0x70..+0x7C` dos dois pads e da view padrão, 1 linha/s, girando a câmera parado.

---

## 8. Primeiro passo (M1): porta 1 alimentada pela rede

Sem mudar o pacote: a v1 já tem `stick_x/y` (i8) e `buttons` (u16), hoje mandados vazios (P4). [code]

1. `libs/input/cellPad.c` (`~/tools/ps3recomp-infamous`): duas funções exportadas.
   - `void cellPad_host_peek(int port, uint16_t* btns, uint8_t* lx, uint8_t* ly, uint8_t* rx, uint8_t* ry)`:
     lê `s_host_state[port]` depois do `pad_poll_backend`, para o remetente pegar o pad + teclado mesclados.
   - `void cellPad_remote_set(int port, uint16_t btns, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint32_t now_ms)`:
     guarda num estado próprio; `pad_poll_backend` aplica com `pad_apply` em `s_host_state[port]` **depois** do
     SDL e marca `connected = 1`, `s_data_fresh[port] = 1`. Sem chamada há 500 ms: `connected = 0` (porta solta,
     nada fica apertado). Com isso o `cellPadGetInfo2` já anuncia a porta 1 conectada (laço de 1145). [code]
2. `coop.c`:
   - `publish_local`: `buttons` e `stick_x/y` de `cellPad_host_peek(0, ...)` (stick ainda cru, em câmera de A).
   - modo net igual ao stream na criação: chamar `claim_pad1` também quando `g_mode == 2` (linha 498) e **não**
     criar shadow pad (linha 525); `clone_motion` deixa de escrever no shadow pad e passa a chamar
     `cellPad_remote_set(1, ...)` com botões remotos e stick = remoto cru + correção de hoje (o termo `3*e`),
     mantendo o `g_cam_off` só até o M2.
   - Botões **não** saem do `coop_net_remote` interpolado (R8): ler o pacote mais novo direto (função nova
     `coop_net_latest_h`, sem atraso), com a regra de 2 quadros mínimos por subida (2.6).
3. Teste: unidade para `coop_net_latest_h` no harness; no jogo, PC + ROG, o remoto aperta X e quadrado e o clone
   pula e usa o poder do lado de cá. Se andar torto, é o R1, esperado até o M2.

Risco conhecido: a porta 1 também é onde um segundo controle físico cairia. No modo net a injeção vence (é
aplicada depois do SDL); se alguém plugar um segundo pad, ele é ignorado na porta 1. [code] na ordem do
`pad_poll_backend`.

### 8.1 Estado (12/11/2026): M1 implementado, não testado no jogo

- Fork `libs/input/cellPad.c`: `cellPad_remote_set` / `cellPad_remote_clear` / `cellPad_host_peek`. Porta alimentada
  é aplicada depois do SDL a cada varredura; relatório com mais de 500 ms vira neutro e a porta continua conectada
  (não "desconecta"). A captura do menu do port não zera porta alimentada.
- Pacote: **versão 2 = 72 B** (v1 + `rstick_x/y`, `cam_yaw` u16, `input_seq`); o pacote de 96 B da seção 4 passa a ser
  a versão 3. Botões: OR dos frames publicados entre dois envios (remetente) e OR dos pacotes aceitos entre duas
  leituras (`coop_net_latest`, receptor).
- Câmera: conferido no lift. `func_0018A824` = `atan2(-sx, sy) + atan2(view+0x74, view+0x70)` (via `func_005DA930`,
  o mesmo usado para o heading `atan2(obj+0xB4, obj+0xB0)`); `func_0043FD40` usa o mesmo vetor (ramo normal).
  O log `[coop net] cam check` mede o erro stick->mundo contra a velocidade do herói local.
- `work/port/coop_follow.{h,c}` (puro, testado) + `work/port/coop_netplay.c` (lado do jogo). Snap: `set_pos` ->
  `set_HEADING` (mapa de sinal/offset medido no primeiro snap) -> `CStep::vf24` -> `SNAP_TO_GROUND` se o remoto está
  no chão. `PS3RECOMP_COOP_NET_PAD=0` volta ao shadow pad antigo.
