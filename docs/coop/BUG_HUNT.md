# Bug hunt do co-op — 12/11/2026

Revisão só leitura. Port em `bbbab5a`, fork em `4e62a60`. Fontes: `work/port/coop*.c`, `ui.cpp`,
`main.cpp`, `libs/input/cellPad.c` e `libs/video/cellGcmSys.c` do fork, os 52 logs
`work/runs/play-20261112-*.log` e `coredumpctl` de hoje. Nada foi compilado nem rodado.

Legenda: **[log]** = visto em log de hoje; **[code]** = leitura do código; **[palpite]** = sem prova.

## 0. Crashes de hoje (coredumpctl)

| Hora | Sinal | Frames do topo | Leitura |
|---|---|---|---|
| 16:53 | SIGSEGV | `func_005047F0` <- `00049150` <- `0061E5A0` <- `00102A54` <- `001DB544` (thread principal) | Mesma assinatura do SITE_SPAWN_CRASH.md (overflow da pair list de 0x9D66A0). `play-20261112-165020.log` termina num stall com essa pilha e não tem nenhuma linha `pair list`, então o build é anterior ao `on_pair_push`. **Corrigido.** |
| 09:00 | SIGABRT | `malloc(): unaligned tcache chunk detected` em `SDL_GetGlobalMouseState` <- `ImGui_ImplSDL2_NewFrame` <- `rsx_ui_frame` <- `rsx_vulkan_backend_present` <- `frame_clock` | Heap do host corrompido. Quem detecta não é quem corrompeu. Ver M8. |

## 1. Críticos

### C1. Sessão online sem autenticação: qualquer um pega o lugar do P2 e a sessão vira refletor de vídeo
`coop_session.c:544-585` (HELLO), `:1039-1046` (bind `in6addr_any` com dual-stack), `coop_video.c:956` (destino do vídeo).

- O host aceita HELLO de qualquer origem. O único filtro é o "busy" (`:559`), que só vale com
  `CR_CONNECTED` **e** tráfego nos últimos 3 s. Em `CR_HOSTING` e em `CR_LOST` (o Wi-Fi do amigo caiu
  por 3 s) o primeiro que mandar um HELLO com o build certo vira P2. A string do build é pública
  (sai em todo REJECT) e o `fnv1a` é checksum, não MAC.
- O vídeo vai para o **IP de origem** do HELLO, na **porta que o próprio pacote escolhe** (`pl+4`).
  Com UDP de origem forjada, um pacote de 120 B faz o host mandar 6000–12000 kbps para a vítima. Um
  HELLO repetido a cada <3 s, com o mesmo nonce, mantém o fluxo (`!fresh` -> keyframe, `last_rx`
  renovado). O bind é em `::` com dual-stack, e o IPv6 de casa é público.
- **Fix:** código de pareamento mostrado no painel do host (6–8 caracteres) e HMAC dele no HELLO e
  nos pacotes de sessão. O vídeo só começa depois de um *greet* do cliente que ecoe um token do
  WELCOME (prova de que a origem é real). Por padrão, aceitar só faixas da Tailscale/LAN, com opção
  explícita para "internet".

### C2. Botões "segurados" para sempre depois de 24,9 dias de uptime
`coop_session.c:473` (`feed_compute`), `:498`, `:514`, `:525` (`hold_until` zerado);
`coop_follow.c:126-127` (`coop_btn_step`).

`hold_until[i]` nasce em 0 (memset). O teste é `(int32_t)(hold_until[i] - now) > 0`. O `now` é ms
de `CLOCK_MONOTONIC`/QPC truncado em 32 bits, então com `now` em [2^31, 2^32) — uptime entre 24,86
e 49,7 dias, e de novo a cada 49,7 dias — `0 - now` dá positivo e **os 16 botões saem apertados**
no pad 1 (START, SELECT, tudo), no host online e no net M1. No Windows com Inicialização Rápida o
uptime passa de 25 dias com facilidade.

**Fix:** `if (hold_until[i] && (int32_t)(hold_until[i] - now) > 0)`, ou um bitmask de botões
segurados. Vale um teste unitário com `now = 0x80000010`.

## 2. Altos

### H1. Morte do P2 reinicia o mundo do P1
**[log]** `play-20261112-191707.log` (net): 9 ciclos "CHero ctor again ... new world" em
aproximadamente 8 min. Cada ciclo começa com `clone: blocked a pad claim r4=4294967295
lr=0x0028FAE8`, que é o caminho de morte do clone. O mundo reinicia antes dos 5 s do timer de
skills, então o clone nunca recebeu thaw nem pad. A causa daquele loop (spawn embaixo do mapa) foi
corrigida com o `place_clone` no spawn (`coop.c:1356`; 192248 e 195919 não têm reset). Mas
**qualquer** morte do clone (queda, inimigos) continua derrubando o mundo dos dois, porque um
CHero morrendo dispara o reload. **Fix:** interceptar o handler de morte quando o objeto é
`g_puppet_ref`: reviver ou reposicionar o clone, sem deixar o fluxo de "hero died" do jogo rodar.
Outra saída é deixar o clone invulnerável até existir um respawn próprio.

### H2. `on_claim_pad` bloqueia a liberação do pad (r4 = -1), não só o pedido do pad 0
`coop.c:1256`. O código deixa passar só `r4 == 1`. O CLONE_ANIMATION.md R2 passo 2 diz para
bloquear `r4 == 0`. Na morte ou no unspawn, o clone chama `CPo::vf79(clone, -1)` para soltar o pad 1
e recebe `r3 = 0` sem rodar o corpo **[log, todas as mortes do 191707]**. O dono gravado no pad 1
(`PAD1+0x600`) continua apontando para o clone morto, e o próximo `claim_pad1` roda contra um dono
liberado. **Fix:** `if ((uint32_t)x->gpr[4] != 0u) return 0;`.

### H3. Depois de um reset de mundo, a segunda view não volta (split e stream ficam sem P2)
`coop.c:1264-1276` zera `g_v2`/`g_cam2`/`g_view2_done`, mas `v2_hold` (`:668`) deu +1 ref no v2 e no
cam2, e o v2 continua registrado em `PAD1+0x67C`. O `view2_setup` do mundo novo para em
`:699` ("pad 1 already has a view: skip"), ou opera sobre objetos do mundo velho. **Nenhum log de
hoje tem reset e view2 na mesma sessão**, então o caminho nunca rodou. Depois da primeira morte ou
fast travel com split/online: P2 sem câmera, e o amigo sem vídeo ("no frame of P2's view"). **Fix:**
no reset, se `rd32(PAD1+0x67C)` for o v2 velho, soltar com `set_joyid(v2,-1)` e liberar as duas
refs. Ou não segurar ref extra e revalidar pela vtable a cada frame. Testar morrendo com
`PS3RECOMP_COOP_SPLIT=1`.

### H4. Troca do herói global (0xA011A4) sem confinamento de thread e com restauração cega
`coop.c:398-418` (`on_get_hero`) e `:439-449` (`swap_owner_call`). O global é escrito cru e
restaurado com o valor lido antes. As guardas são `__thread`, mas o global é de todos. Duas threads
PPU entrando intercaladas (A salva h1 e põe o clone; B salva "clone" e põe o clone; A restaura h1;
B restaura o clone) deixam o **clone como herói para sempre**: câmera, HUD, missões e "hero asks"
passam a seguir o P2. Isso é candidato para "ações espelhadas" **[palpite]**. Qualquer outra thread
que leia o global durante a janela também vê o clone. **Fix:** só trocar quando
`coop_tid() == g_game_tid` (igual ao `puppet_tick`). Na volta, restaurar só se o valor ainda for o
que foi escrito, e logar se não for.

### H5. Clone com vtable fora da faixa: um segundo clone nasce aleijado no mesmo mundo
`coop.c:1363`: `g_puppet = 0` mantém `g_puppet_ref`, `g_shadow_ok`, `g_v2`/`g_cam2` (o subject do
cam2 continua sendo o clone velho). No tick seguinte, `!g_puppet` (`:1347`) faz outro site spawn
(mais 679 objetos e mais 4 pushes na pair list). Como `g_skills_mode` já está em 0 e
`g_view2_done = 1`, o clone novo fica **sem thaw, sem pad 1 e sem view**. **Fix:** tratar como fim
do clone: limpar o mesmo estado do `coop_world_reset`, mas manter `g_puppet_on = 0` até o próximo
mundo. Ou rearmar `g_skills_mode`/`g_view2_done` de propósito.

### H6. O clamp do relógio come pausas legítimas enquanto o menu do P2 está aberto
`coop.c:1049-1063`. Enquanto existe um menu 690/691 aberto, **toda** escrita < 1.0 nos slots
3/11/14 vira 1.0, venha de onde vier. Se o P1 apertar START (pausa = slot 3 em 0.0), ou se uma
cutscene ou slow-mo usar esses slots, o mundo não pausa. Quando o menu fecha, nada reaplica o valor
que o jogo pediu, então a pausa do P1 continua com o mundo rodando. **Fix:** filtrar pelo chamador
(`lr` do native 0x948, 0x4D1C0, e o caminho do `CMenu::vf77` do menu dono). Outra opção: guardar o
último valor pedido por slot e reemitir `func_00084A90` no `m2_close`.

## 3. Médios

- **M1. Loadout do P2 pode ir para o save do P1** (`coop.c:919-929`, `:1275`). Enquanto o menu do P2
  está aberto, S+0x1C0 guarda o loadout **do P2**. Um autosave nessa janela grava esse loadout como
  do P1 (PINSAVE vem desligado por padrão). Um reset de mundo com `g_lo_in == 2` põe `g_lo_in = 1`
  sem trocar de volta, e o `g_lo_p2` passa a conter o loadout antigo do P1. **Fix:** `lo_use(1)`
  antes do reset e no hook de save (`0x162F0C` / MarkDirty), ou ligar o bloqueio de save
  (0xA008A1) só enquanto `g_lo_in == 2`.
- **M2. Container do clone e ref em SITE_OUT nunca soltos** (`coop.c:265`, `:279`, `:1266`). O doc
  (CLONE_ANIMATION R2 passo 6) diz "guardar C2 para o teardown", e o teardown não existe. A cada
  mundo o `memcpy` zera `0x5A001000` sem decrementar `[C2+0]`. O `dropped 4/8/12/16` **não** é o
  vazamento: `g_pairs_dropped` é cumulativo e cada spawn derruba os 4 pares do clone, como esperado
  (L2). O vazamento real a medir é o refcount de C2 depois do reset (logar `rd32(C2)` e `rd32(C2+4)`
  no `coop_world_reset`).
- **M3. Reentrância do `puppet_tick`** (`coop.c:553-557`, `:1321`). `place_clone` termina com
  `t_in_puppet = 0` fixo. Depois disso `give_clone_skills` (zone update, unfreeze, script init,
  set_root) e `claim_pad1` rodam com o hook de `get_pos` (0xDF64C) livre para reentrar:
  `publish_local`, netplay tick, leash e até `place_clone` no meio do unfreeze. **Fix:**
  salvar e restaurar `t_in_puppet` em vez de zerar.
- **M4. Ponteiro velho entre o teardown e o próximo ctor** (`coop.c:85-86`, `:97-98`).
  `on_power_sync` e `on_tick_mgr` fazem `rd32(cl+0x378)` e `rd32(m+0x34)` sem `ok()`. Com o clone
  já liberado, `m` pode ser lixo, e se cair em página não mapeada da reserva o host leva SIGSEGV.
  **Fix:** `ok()` em `m` e checar a vtable do clone antes.
- **M5. Socket de vídeo aceita NACK/KEYREQ/REPORT de qualquer origem** (`coop_video.c:780-814`). Um
  KEYREQ em loop força IDR em todo frame, e a qualidade cai. NACK com `c = 0xFFFF` reenvia o frame
  inteiro para o amigo: amplificação contra ele. Isso roda com `store_mu` preso durante o laço de
  `sendto`, o que segura o encoder. REPORT forjado mexe no `loss_pct` e no ABR. **Fix:** descartar o
  que não vem do IP do peer (`cv_same_ip`) antes do `switch`. *Arquivo sendo editado por outro
  agente: só registro.*
- **M6. Log inundável por qualquer pacote** (`coop_session.c:555`, `:562`). Uma linha "refused" por
  HELLO, sem limite. **Fix:** rate-limit por origem (1 linha a cada 10 s, com contador).
- **M7. `coop_net` (modo net) aceita estado de qualquer origem** (`coop_net.c:259`, `recvfrom` com
  `NULL`). Posição e botões injetados viram `set_pos` do clone (snap a partir de 800 cm). Os floats
  só passam por `isfinite`, então coordenadas de 1e30 entram. **Fix:** aceitar só o IP do destino
  configurado e limitar as coordenadas (por exemplo, |x|,|y| < 2e5 e |z| < 5e4).
- **M8. ImGui/SDL fora da thread principal** (SIGABRT das 09:00). `rsx_ui_frame` ->
  `ImGui_ImplSDL2_NewFrame` -> `SDL_GetGlobalMouseState` (X11) roda no `frame_clock`, enquanto a
  thread principal bombeia eventos SDL. Xlib/SDL video não são thread-safe. Não está provado que
  seja a causa da corrupção, mas é o suspeito com stack. **Fix:** passar o
  `SDL_GetGlobalMouseState` e a coleta de eventos para a thread que faz o pump, e entregar o
  snapshot ao `NewFrame`.
- **M9. L2/R2 analógicos do amigo descartados** (`ui.cpp:1943`). O sink usa `cellPad_remote_set`,
  que deriva o gatilho 0/255 dos bits, e o protocolo 2 manda L2/R2 analógicos. **Fix:**
  `cellPad_remote_set2(1, ..., p->l2, p->r2)`.

## 4. Baixos

- **L1.** `cellPad_remote_clear` (`cellPad.c:665`) escreve `s_host_state[port].connected` da thread
  da sessão, sem atomic, em corrida com `pad_poll_backend`.
- **L2.** `g_pairs_dropped` é cumulativo no processo (`coop.c:45`, `:302`), então "dropped 4, 8, 12,
  16" parece crescimento. Zerar no reset ou logar o delta.
- **L3.** Volume de log: `view2 eye` a cada 1 s para sempre (586 linhas no 195919), 24 linhas de `bt`
  por `CHero::Create`, 24 de `site: vt` por spawn. Pôr atrás de flag ou logar só a primeira vez.
- **L4.** `coop_port = 65535` passa no settings (`settings.cpp:188`), e `port_coop_boot`
  (`ui.cpp:1957`) rejeita, mas cai no mesmo valor. A porta de vídeo vira `port + 1` -> mesma porta
  (`coop_session.c:806`) -> bind falha. `PS3RECOMP_COOP_VIDEO_PORT` passa por `atoi` sem faixa em
  `ui.cpp:1052` e `:1951`. Limitar a 1024..65534.
- **L5.** Cosmético: `split: ... want -1.000` enquanto `g_split_aspect` não foi calculado (remote sem
  split). `client asks for a keyframe (stuck at frame 14847483)` logo no início do stream: o id do
  cliente parece não começar em 0.
- **L6.** Os statics `lost_ms`/`said` de `stream_leash` (`coop.c:1224`) não zeram no reset. A
  primeira linha "without ground" do mundo novo pode sair cedo ou nunca.

## 5. Conferido sem defeito

- Parsing do pacote de sessão: tamanho exato, `CS_MAX_PKT = 160` < buffer de 512, HELLO >= 88 cobre
  `pl + 8 + 48` e `pl + 56 + 32`, INPUT limita `cnt` a 1..4 contra `len`, `get_str` termina e limpa
  caracteres de controle.
- `host_resend` limita `count` pelo tamanho do datagrama e `i < ndata`.
- O callback de captura checa `s_in.open` sob mutex, então não há use-after-free no `cv_host_stop`.
- Palavra remota do cellPad: ordem release/acquire correta, triggers podem vir de um report
  vizinho, mas nunca lixo.
- `cr_report_video_kbps` com `trylock` evita o deadlock `cr_disconnect` <-> thread da sessão.
- `coop_follow` usa timers com `| 1`, subtração unsigned e NaN filtrado.
- Endian: guest sempre via bswap, rede sempre LE explícito. O único formato host-endian é o
  `coop_pkt` legado (`coop.c:173`), e as threads dele não são mais iniciadas.
- Loop de reset no modo net por spawn embaixo do mapa: corrigido (192248 e 195919 sem `new world`).

## 6. Corrigidos depois (12/11/2026, co-op online)

- **C1**: código de pareamento (8 caracteres, PBKDF2 → chave), HMAC de 16 bytes em todo pacote
  de sessão, janela de replay, CHALLENGE com cookie por endereço antes de um endereço novo virar
  o amigo (o vídeo só vai para um IP:porta provado), respostas e logs limitados por IP.
  [REMOTE_SESSION.md](REMOTE_SESSION.md), "Código de pareamento". Testes em `coop_session_test`.
- **C2**: `hold_until` só vale com o bit de "vivo" (`holding`) em `coop_session.c` e
  `coop_follow.c`; testes com o relógio em 0x80000010, 0x7FFFFFF0, 0xFFFFFFF0 e cruzando 2^31 e
  2^32 numa sessão de verdade (`cs_test_clock_offset_ms`).
- **M5**: o socket de vídeo do host só aceita o IP do amigo e, com a chave, só datagramas selados.
  Teste: 50 KEYREQs sem selo → 0 IDR.
- **M6**: uma linha por IP a cada 10 s, com quantas foram seguradas.
- **M9**: `cellPad_remote_set2` (fork) com L2/R2 analógicos; o sink do host usa.
- **L4**: porta 1024..65534 no settings, no `cs_open_host` e no `PS3RECOMP_COOP_VIDEO_PORT`.
- **L1**: `cellPad_remote_clear` não escreve mais `connected` da thread da sessão: marca, e a
  varredura do pad (a dona do estado) desliga a porta.
