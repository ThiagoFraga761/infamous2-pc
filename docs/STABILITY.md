# Estabilidade do jogo base — levantamento de 13/11/2026

Escopo: travamentos, congelamentos, engasgos longos, crescimento de memória e
encerramento do jogo base (não o co-op em si). Fontes: os 84 logs
`work/runs/play-*.log` (25/10 a 13/11), os dumps de stall
(`*-stalls/`, `runs/freezes/`), os dois coredumps que o systemd ainda guarda
(`coredumpctl list MyGameRecomp`) e o código.

Legenda: **[medido]** = visto em log ou core; **[código]** = lido no código,
com arquivo:linha; **[hipótese]** = plausível, não provado.

## Resumo

| # | Problema | Causa | Ocorrências | Correção | Verificado ao vivo |
|---|---|---|---|---|---|
| 1 | Congelamento de 0,6 a 4,4 s em pleno jogo | `vkAcquireNextImageKHR` sem timeout: o compositor (X11/Xwayland) segura todas as imagens do swapchain, a thread que apresenta para, a thread do RSX espera por ela, o FIFO para e a thread principal fica girando em `func_003374BC` esperando o SpuLight | 8 congelamentos ≥ 0,6 s em 12/11 (3 com pilha mostrando o acquire/submit) **[medido]** | acquire com teto de 100 ms; depois de um timeout, poll sem espera até voltar imagem; o frame sem imagem não é apresentado e o jogo segue | não (o jogo estava aberto) |
| 2 | Abort no boot: `malloc(): unaligned tcache chunk detected` | `SDL_InitSubSystem` (controle e áudio) chamado da thread do jogo (cellPad/cellAudio) enquanto a thread do RSX bombeia eventos SDL e o overlay pede o mouse ao X11 | 8 abortos: 7 em 25/10, 1 em 12/11 09:00 (core) **[medido]** | os dois subsistemas sobem na thread principal antes de qualquer outra thread existir (`port_sdl_preinit`) | não |
| 3 | SIGSEGV na thread principal em `func_005047F0` (16:53 de 12/11) | memória do guest corrompida depois de chamadas por ponteiro nulo/lixo que começam logo após `[coop] puppet = NPC` — **do mod co-op**, não do jogo base | 1 crash (core) + 8 sessões co-op com rajadas de `[null-call]`/`bctr to NULL` **[medido]** | nenhuma aqui (dono: coop.c / coop_ally.c); o relatório de crash novo registra o próximo | — |
| 4 | Crash sem rastro útil | não havia handler de sinal fatal; o log em memória (log pump) morria junto e o core aponta para um binário que já foi recompilado | todo crash **[código]** `port/main.cpp` (pump), nenhum handler fatal | `port/crash_report.cpp`: relatório `<log>.crash.txt` | handler testado num harness isolado (SIGSEGV e SIGABRT, core preservado); no jogo não |
| 5 | Loop de diálogo "Erro ao salvar." | o save termina (`SAVE complete`), o jogo abre um diálogo sem botões, o HLE fecha na hora e o jogo reabre a cada frame | 3 sessões consecutivas, 12/11 11:14–11:19, 5,8k–17k aberturas cada; de novo no soak de 13/11 aos 118 min **[medido]** | os 64 slots de thread PPU acabam: toda thread era criada joinable e a "Game State Thread" (flags 0, nunca recebe join) ficava FINISHED; a próxima criação falha e o save junto (seção 9) | thread não joinable roda detached e libera o slot ao terminar (fork 5d4e1f5) | sim: slot reutilizado e pilhas de host estáveis em 100 min de soak, nenhum "Erro ao salvar" |
| 6 | Engasgos de 25–100 ms | desempenho, não estabilidade: `ppu_usleep`/`rsx_idle`/`rsx_drain` dominam = CPU do guest ou drenagem do FIFO | ~13,6 mil linhas em ~840 min de mundo, concentradas em 3 sessões de experimento; o resto quase todo no boot/carregamento **[medido]** | nenhuma | — |
| 7 | `[eng] N texture misses ... page faults on the RSX thread` | rajada única de ~80 MB de texturas novas ao entrar no mundo | 1 linha por sessão (54 sessões), ~4,7 mil faltas de página **[medido]** | nenhuma (custo de carga, uma vez) | — |
| 8 | Crescimento de memória | (a) uma pilha de host de 256 MB por "Game State Thread" que nunca era liberada (o mesmo vazamento do #5); (b) o resto cresce cada vez mais devagar: páginas do guest e arenas do malloc | soak de 2 h: 829 → 903 MB; 840 → 863 MB entre 10 e 100 min (15 MB/h) **[medido]** | (a) corrigido junto com o #5; (b) nenhuma (não é vazamento identificado) | sim (seção 9) |

## 1. Congelamento por acquire do swapchain sem timeout

**Sintoma [medido].** Linhas `[vk hitch]` de vários segundos com
`ppu_usleep` dominando e a thread principal 100% ocupada:

```
[vk hitch] 3722.6 ms ... ppu_usleep=3666.0/357244 ... main=3642.1
```

Todos ≥ 0,6 s em 12/11 (sessões co-op, mas o mecanismo é do renderer):
120915 (3,7 s), 153930 (1,9 s), 160801 (1,5 s), 170723 (2,8 s), 173856
(4,4 s), 182114 (2,7 s), 192248 (1,3 s + 0,6 s), 195919 (0,7 s). Aconteceram
50 s a 15 min depois de entrar no mundo, não em carregamento.

**Cadeia [medido + código].**
- Thread principal: `sys_timer_usleep ← func_003374BC`, que é
  `while (obj[+0x318] != 4) usleep(10)` — espera o SpuLight
  (`work/src/recomp/ppu_recomp_001.cpp`, `func_003374BC`).
- Estado no dump (`freezes/play-20261112-120915/stall-1.state`): GCM
  `put=0x12058 get=0x11058`, ou seja 4 KB de comandos não drenados, sem park
  nem acquire pendente; SPUs todos ociosos.
- Thread do RSX: `bq_wait_for ← t_present ← eng_present ← frame_clock`.
- Thread de gravação (bq_worker):
  `wsi_drm_wait_for_explicit_sync_release ← x11_acquire_next_image ←
  vkAcquireNextImageKHR ← vk_eng_present` (120915 e 173856); em 182114 a
  mesma thread estava em `vkQueueSubmit` dentro de `vk_eng_present`.
- `libs/video/rsx_vulkan_backend.c` chamava `pvkAcquireNextImageKHR(...,
  UINT64_MAX, ...)` em `vk_window_record` e em `vk_present_window`
  **[código]**.

Ou seja: o compositor não devolve imagem (janela escondida, em outro
workspace do niri, ou só lenta), o acquire espera para sempre, o RSX não drena,
o label que o SpuLight espera não é escrito e o jogo inteiro congela até o
compositor soltar uma imagem. **[hipótese]** o gatilho mais comum é trocar de
janela/workspace durante a sessão de co-op (Discord etc.); não há registro do
foco da janela no log para confirmar.

**Correção [código].** `vk_acquire_bounded()` em
`libs/video/rsx_vulkan_backend.c`: espera no máximo
`PS3RECOMP_VK_ACQUIRE_MS` (100 ms; `-1` volta ao comportamento antigo). Depois
de um timeout, os acquires seguintes usam timeout 0 até 30 imagens seguidas
voltarem (uma janela escondida devolve uma imagem de vez em quando) —
quem esperava 4 s agora tem um engasgo de 100 ms e o jogo segue rodando (e
gravando o vídeo do P2) sem apresentar. Os dois chamadores tratam
`VK_TIMEOUT`/`VK_NOT_READY` como "sem imagem neste frame" (nada fica esperando
o `sem_acquire`). Log: `no swapchain image within 100 ms ...` uma vez e
`swapchain images back (N frame(s) went unpresented)` quando volta.

**Não coberto:** o caso 182114 (bloqueio em `vkQueueSubmit`) pode ser o mesmo
mecanismo visto do lado do kernel (submit esperando o semáforo do acquire) —
**[hipótese]**. Os ~460 engasgos de 50–100 ms com `rsx_present` dominando
ficam abaixo do teto e não mudam.

## 2. Corrupção de heap no boot (SDL fora da thread)

**Sintoma [medido].** `malloc(): unaligned tcache chunk detected`, sempre
logo depois de `[cellPad] Init` / `[cellKb] Init`: 7 boots seguidos em 25/10
(23:11–23:16) e 1 em 12/11 09:00. O core de 09:00 (PID 602484):

```
#4 malloc_printerr
#6 SDL_GetDisplays_REAL
#7 X11_GetGlobalMouseState
#9 SDL_GetGlobalMouseState_REAL (libSDL2-2.0.so.0)
#10 ImGui_ImplSDL2_NewFrame
#11 rsx_ui_frame
#12 rsx_vulkan_backend_present
#13 frame_clock
```

O ImGui está na thread certa (a do RSX, a mesma que faz `SDL_PollEvent`): ele
é a vítima, não a causa. A causa: `pad_init_backend` chama
`SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)` na thread do jogo
(`libs/input/cellPad.c:401`) e `audio_backend_init` chama
`SDL_InitSubSystem(SDL_INIT_AUDIO)` (`libs/audio/cellAudio.c:171`), ao mesmo
tempo em que a thread do RSX usa vídeo/eventos do SDL **[código]**. O
`SDL_LockJoysticks` de 25/10 (commit 5b44a49) protege abrir/ler um controle,
não a subida do subsistema (eventos, hints, watchers). Por isso o caso de
12/11 voltou.

**Correção [código].** `port_sdl_preinit()` (`work/port/ui.cpp`), chamado em
`main()` depois do último `setenv` (o init sobe threads de hotplug do próprio
SDL) e logo antes de criar a thread do RSX e de rodar o guest: sobe `SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO` na
thread principal. cellPad e cellAudio já checam `SDL_WasInit` e pulam a
inicialização.

## 3. SIGSEGV de 12/11 16:53 (co-op)

Core PID 1243235, thread principal em `func_005047F0` lendo o guest em
`0xD048FFFC` **[medido]**. Antes disso, no mesmo log
(`play-20261112-165020.log`), 400 linhas de `bctr to NULL from
func_00049150+0x554`, `[null-call]` e `unresolved indirect call -> 0x00000002`,
começando logo depois de `[coop] puppet = NPC 0x4A0A2FD0`. O mesmo padrão
(`[null-read]`/`bctr to NULL`) só aparece em sessões co-op de 12/11 (8 de 41);
nenhuma das sessões sem co-op tem. É dano de memória do guest vindo do mod,
fora do escopo deste trabalho — repassado ao dono de coop.c/coop_ally.c.

## 4. Relatório de crash

`work/port/crash_report.cpp`, instalado como o primeiro handler de sinal
(logo depois do log pump), então fica por último na cadeia dos handlers do
runtime (trap de ponteiro do guest, guard page, write tracker, shim de
exceções Win32), que repassam o que não é deles. Só roda num sinal que
ninguém tratou: SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT.

Escreve em `<log>.crash.txt` (ao lado do `play-*.log`, via
`PS3_FREEZE_LOG` que o play.sh já exporta; `PS3_CRASH_FILE` /
`PS3_CRASH_DIR` sobrescrevem) e no stderr original:

1. sinal, endereço e offset no guest, thread, pc do host e a função do guest
   correspondente, registradores do guest da thread, backtrace do host com
   função do guest por frame (só dentro da faixa do código lifted), só com
   `write()`;
2. o log pump drenado sem locks (até 1 s) e os últimos 64 KB do log;
3. o estado do runtime (`ps3_freeze_dump_to`) em `<log>.crash.txt.state` —
   não depois de SIGABRT, que vem de dentro do malloc.

Um `alarm(4)` garante que um handler travado vira SIGABRT com core em vez de
um processo pendurado. No fim volta a ação padrão: o core continua sendo
gerado. `PS3_CRASH_REPORT=0` desliga.

Teste: harness isolado (`crash_report.cpp` + stubs) com SIGSEGV num endereço
do guest e com `abort()` — relatório completo, estado escrito no SIGSEGV,
pulado no SIGABRT, core preservado nos dois. Ainda não exercitado dentro do
jogo.

## 5. "Erro ao salvar." em loop

Três sessões seguidas (11:14, 11:16, 11:19 de 12/11): o HLE registra
`SAVE complete for 'BCUS98125_INFAMOUS2_0'` e em seguida o jogo abre
`cellMsgDialogOpen2(type=0, 'Erro ao salvar.')` milhares de vezes
**[medido]**. O tipo 0 é sem botões; o HLE responde `NONE` e fecha na hora
(`libs/system/cellMsgDialog.c:233`; manter aberto fica atrás de
`MSGDIALOG_NOBUTTON_WAITS=1` por causa do VF5) e o jogo reabre a cada frame.
**Causa (13/11) [medido]:** a tabela de threads PPU tinha esgotado. Nas
três sessões de 12/11 e no soak de 13/11, a última thread criada antes do
erro é a de tid 64 (`PPU_THREAD_MAX`); a criação seguinte da
"Game State Thread" retorna EAGAIN e o jogo mostra o erro de save. Ver
seção 9.

## 6–8. Engasgos, faltas de página, memória

- Os ~530 `[vk hitch]` por sessão quase todos acontecem antes do primeiro
  frame de mundo (vídeos e telas de carregamento). Em jogo, 3 sessões
  (113749, 114954, 214301 de 07/11) concentram a maioria, com mediana
  27–33 ms: queda de vazão (CPU do guest, drenagem do FIFO), não
  congelamento.
- A linha `[eng] ... texture misses` sai uma vez por sessão (~80 MB, ~4,7 mil
  faltas) na entrada do mundo.
- Memória: a thread stall-watch escreve
  `[mem] rss N MB (first F, peak P) at frame X` a cada 60 s (quando
  `PS3_STALL_MS` está ligado, como no play.sh). Medição na seção 9.

## 9. Memória e slots de thread PPU (soak de 13/11)

Bot `tests/autoplay.sh solo` (seed 11, mundo aberto, cópia do save),
`/proc/<pid>/smaps` a cada 5–10 min, agrupado por faixa (VM do guest, binário,
anônimo do host, pilhas de host). Ferramentas e dados:
`work/runs/soak2h_tools/`, `work/runs/autoplay_solo_soak2h_125024` (antes),
`autoplay_solo_fixverify2_150827` e `autoplay_solo_fixverify3_161748`
(depois).

**Antes (build sem a correção, 120 min) [medido].** `[mem] rss`:
829 MB (min 1), 840 (10), 848 (30), 855 (60), 857 (90), 863 (100),
886 (110), 903 (119). De 10 a 100 min: +23 MB, 15 MB/h, desacelerando
(60–100 min: 12 MB/h). Aos ~100 min, +23 MB em 10 min; aos 118 min,
`save_error_loop` (o bot fechou o jogo no tempo, sem crash).

**Causa [código + medido].** `sys_ppu_thread_create` ignorava o argumento
flags e marcava toda thread como joinable. O jogo cria a
"Game State Thread" com `flags=0x0` (todas as outras usam `0x1`), uma a cada
5–10 min, e nunca dá join nela, como o lv2 espera de uma thread não
joinable. Cada uma ficava FINISHED para sempre: o slot nunca voltava (tids
20 → 64 sem reuso) e o pthread nunca era reaproveitado, então a pilha de host
de 256 MB (`PPU_HOST_STACK_BYTES`) continuava mapeada. As pilhas de host
mapeadas foram de 12 (10 min) para 44 (110 min). Cada uma custa ~0,2 MB de
RSS e 256 MB de VSZ; o dano real é o slot: com 64 ocupados, a criação
seguinte falha.

**Correção** (`runtime/syscalls/sys_ppu_thread.c`, fork 5d4e1f5).
Uma thread sem `SYS_PPU_THREAD_CREATE_JOINABLE` (nem `_INTERRUPT`) nasce
DETACHED com o pthread detached; o slot vira FREE como último passo do
thread proc, sob o table lock (antes, `sys_ppu_thread_exit` liberava o slot
e o thread proc ainda o lia). Join nela dá EINVAL e detach dá EINVAL, como
no lv2. A linha `sys_ppu_thread_create` agora mostra `flags=`.

**Depois [medido].**
- fixverify3 (40 min, máquina sem pressão de memória): 833 MB (min 1),
  847 (10), 848 (20), 849 (22–39). De 10 a 39 min: +2 MB, 4 MB/h (o build
  antigo, na mesma janela: +8 MB, 16 MB/h). 7 "Game State Thread", todas
  no tid 21; pilhas de host estáveis em 16.
- fixverify2 (60 min): 11 "Game State Thread", todas no tid 21; pilhas de
  host entre 16 e 18. A partir de 40 min, outro processo levou 117–203 MB
  do jogo para o swap (zram) e o VmRSS caiu; medido como Anonymous + Swap,
  foi de 649,3 para 662,1 MB entre 10 e 60 min (+12,8 MB; o build antigo,
  na mesma janela: +14,7 MB).
- Nenhum "Erro ao salvar" nos dois.

**O que sobra [medido + hipótese].** Na primeira hora, nas duas builds,
~5 MB vêm de páginas do guest tocadas pela primeira vez e ~7 MB de arenas do
malloc do host, cada vez mais devagar. O salto de +23 MB aos 100 min do soak
antigo coincide com 10 recargas seguidas (Bink IO + workloads Wws_Job
recriados); não reproduzido nos soaks curtos, então não dá pra dizer se é
custo de pico ou vazamento por recarga **[hipótese]**. Também não corrigido:
as pilhas de guest saem de um alocador bump (`vm_stack_allocate`) que nunca
devolve; 16–32 KB por thread num espaço de 256 MB, e não é limite numa
sessão real.

## Sessões que terminam sem "[rsx] window closed"

23 dos 84 logs. Sem core para quase todos (o systemd guarda só os dois
acima), e boa parte são execuções de teste encerradas pelos próprios scripts.
Sem como classificar a partir dos dados existentes; com o relatório de crash,
um crash futuro deixa `<log>.crash.txt`, e a ausência dele indica kill.

## Verificação ao vivo pendente

O jogo estava aberto (sessão co-op do Thiago) durante todo o trabalho, então
nada foi testado no jogo. Para validar com o jogo fechado:

1. `heavy_bench.sh` / `soak.sh` (cópia do save) e conferir no log
   `[mem] rss` a cada minuto.
2. Congelamento: durante o soak com janela, trocar o niri para outro
   workspace por 10 s — o log deve mostrar `no swapchain image within 100 ms`
   e `swapchain images back`, e nenhum `[vk hitch]` acima de ~150 ms.
3. Boot: 20 boots seguidos sem `malloc(): unaligned tcache` (antes: 7 de 8
   em 25/10 antes da trava de joystick, 1 de ~40 em 12/11).
4. Crash: `kill -SEGV <pid de um teste próprio>` deve deixar
   `<log>.crash.txt` e o core.

## Revisão independente (code-reviewer, 13/11)

Aplicado: preinit do SDL depois dos `setenv`; o alarme de segurança
desbloqueia SIGABRT antes de levantá-lo; o drain não faz mais flush do stdout;
histerese no acquire. Não aplicado (baixo risco, anotado): o `.state` ainda
pode travar até o alarme de 4 s se o crash for dentro do malloc; o relatório
no stderr pode aparecer antes das últimas linhas do pump; em
`vk_present_window` (código anterior), um erro depois de um acquire bem-sucedido
deixa a imagem presa e o `sem_acquire` sinalizado.
