# Co-op como mod: build, chaves e portabilidade

O co-op / tela dividida é um **mod**, não parte do port. O build padrão não o
tem; ele entra com uma opção de CMake.

## Build

```sh
scripts/build.sh --coop            # ou INFAMOUS_COOP=1 scripts/build.sh
# na mão:
cmake -S work/port -B work/port/build-vk ... -DINFAMOUS_COOP=ON
```

Builder kit (quem joga a partir do próprio disco): `build-from-my-disc.sh --coop`
(`.command --coop`, `build-from-my-disc.bat -Coop`).

| `INFAMOUS_COOP` | O que entra no executável |
|---|---|
| `OFF` (padrão) | nada do co-op: sem `coop*.c`, sem os `coop_call_*` / `coop_call_addr` / `coop_start` do `main.cpp`, sem o formato de tela dividida do `ui.cpp` (`rsx_window_shape_hook` fica sem definição; o toolkit a declara weak), sem a sonda de split do `ec5f_native.c`. As variáveis `PS3RECOMP_COOP_*` não fazem nada; `PS3RECOMP_COOP_MODE` setada avisa no log que o build não tem o mod. |
| `ON` | `coop.c`, `coop_net.c`, `coop_follow.c`, `coop_netplay.c` (os que existirem), e `INFAMOUS_COOP=1` só em `main.cpp`, `ui.cpp`, `ec5f_native.c` e nos `coop*.c`. No Windows, `ws2_32`. |

A definição vai **por arquivo**, nunca no target: no target ela mudaria a linha
de compilação de todos os TUs traduzidos (dezenas de minutos de rebuild).
Conferido: entre `OFF` e `ON` as 33 linhas de compilação de `work/src/recomp`
são idênticas; só mudam `main.cpp`, `ui.cpp`, `ec5f_native.c`, os `coop*.c` e o
link.

**A tradução não muda com o mod.** Os `PPU_NATIVE_HOOK` dos endereços do co-op
(`work/tools/ppu_native_entries.py`, `PROBES`) ficam no lift nos dois casos:
sem handler registrado, cada um é um teste de ponteiro nulo resolvido uma vez
(`ppu_native_slot`), e a função roda como traduzida.

> Atenção: `scripts/build.sh` sem `--coop` agora configura
> `-DINFAMOUS_COOP=OFF`. O `work/port/build-vk` de quem joga co-op precisa de
> `scripts/build.sh --coop` (os `work/coop-*.sh` não ligam o mod sozinhos).

## Chaves de ambiente (só com o mod)

Inalteradas; as principais:

| Variável | Efeito |
|---|---|
| `PS3RECOMP_COOP_MODE=stream` | dois jogadores numa máquina (clone + pad 1); liga PROBE, PUPPET, CLONE, SKILLS |
| `PS3RECOMP_COOP_MODE=net` | rede (NET_V2): `PS3RECOMP_COOP_SEND=<ip:porta>`, `PS3RECOMP_COOP_RECV=<porta>`; `PS3RECOMP_COOP_NET_PAD=0` volta ao pad-sombra |
| `PS3RECOMP_COOP_HOST=<porta>` / `--join ip[:porta]` (`PS3RECOMP_COOP_JOIN`) | online no mundo do host: hospedar (com `MODE=stream` e `REMOTE=host`) / abrir como convidado; ou pelo ícone de Wi-Fi ([REMOTE_SESSION.md](REMOTE_SESSION.md)) |
| `PS3RECOMP_COOP_VIEW2=1` + `PS3RECOMP_COOP_SPLIT=1` | tela dividida ([SPLIT_SCREEN.md](SPLIT_SCREEN.md)); `_SPLIT_SS`, `_SPLIT_MAXASPECT`, `_SPLIT_LAG`, `_SPLIT_PROBE` |
| `PS3RECOMP_COOP_MENU2` | menu de poderes por jogador (padrão: ligado com o split); `_MENU2_LOADOUT`, `_MENU2_HIDE`, `_MENU2_SLOTS` |
| `PS3RECOMP_COOP_LEASH`, `_INIT`, `_SITE`, `_PINSAVE`, `_MIRROR`, `_STICK_FLIP`, `_YAW_DEG`, `_GAP_MS`, `_BLEED`, `_HERO_DUMP` | ajustes e diagnóstico do clone (ver os docs desta pasta) |

Lançadores: `work/coop-stream.sh` (uma máquina), `work/coop-pc.sh` /
`work/coop-rog.sh` (rede).

## CI

`work/port/liftless/` compila as fontes do port sem o lift (um `ppu_recomp.h`
substituto: o preâmbulo do próprio lifter + uma declaração por `func_<endereço>`
que `main.cpp` e `ppu_native.cpp` chamam), com o mod `OFF` e `ON`, em Linux,
Windows (MinGW) e macOS (arm64), e roda `coop_net_test` e `settings_test`.
Fora do Linux, enquanto o `coop.c` não incluir `coop_compat.h`, ele fica fora
desse build com um aviso (o resto do mod compila); depois da mudança abaixo
ele entra sozinho.

## Portabilidade: o que mudar em `coop.c`

`coop_net.c`, `coop_follow.c` e `coop_netplay.c` já compilam em Windows e
macOS como estão (conferido com `zig cc -target x86_64-windows-gnu` e
`aarch64-macos`). Só o `coop.c` usa POSIX/Linux direto. As trocas usam
`work/port/coop_compat.h`; números de linha do `coop.c` de 12/11/2026 19h
(mudam com as edições em curso — o texto é o que vale):

| Linha | Hoje | Troca |
|---|---|---|
| 5 | `#include <stdint.h>` (primeiro include) | antes dele: `#include "coop_compat.h"` (precisa vir antes de qualquer header que puxe `windows.h`) |
| 10 | `#include <unistd.h>` | apagar |
| 13–15 | `#include <sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>` | apagar |
| 44 | `#include <sys/syscall.h>` | apagar |
| 45 | `ms_now_c`: `clock_gettime(CLOCK_MONOTONIC…)` | `static uint32_t ms_now_c(void) { return coop_mono_ms(); }` |
| 59, 1124, 1303 | `(int)syscall(SYS_gettid)` | `coop_tid()` |
| 63 | `#include <execinfo.h>` | apagar |
| 76 | `int n = backtrace(bt, 24);` | `int n = coop_backtrace(bt, 24);` (0 quadros no Windows) |
| 168 | `now_ns`: `clock_gettime…` | `static uint64_t now_ns(void) { return coop_mono_ns(); }` |
| 185 | `ms_now`: `clock_gettime…` | `static uint32_t ms_now(void) { return coop_mono_ms(); }` |
| 195, 211 | `int fd = socket(AF_INET, SOCK_DGRAM, 0);` | `coop_sock_t fd = coop_udp_open();` + `if (fd == COOP_BAD_SOCK) { fprintf(stderr, "[coop] no udp socket\n"); return NULL; }` |
| 199, 1416 | `usleep(16000)`, `usleep(500000)` | `coop_sleep_us(16000)`, `coop_sleep_us(500000)` |
| 203 | `sendto(fd, &p, sizeof p, 0, (struct sockaddr*)&to, sizeof to);` | `coop_sendto(fd, &p, sizeof p, &to);` |
| 217–218 | `ssize_t n = recv(fd, &p, sizeof p, 0);` / `(ssize_t)sizeof p` | `long n = coop_recv(fd, &p, sizeof p);` / `(long)sizeof p` |
| 1429–1430 | `setenv("PS3RECOMP_COOP_X", "1", 1)` (×8) | `coop_setenv("PS3RECOMP_COOP_X", "1")` |

Opcional: `net_send` / `net_recv` (a rede v1, linhas 191–227) não são chamadas
por ninguém desde o `coop_net.c`; dá para apagar as duas em vez de portar.

O mesmo, como script (falha em vez de adivinhar se um trecho mudou). Rodar na
raiz do repositório depois que as outras edições do `coop.c` terminarem:

```python
# python3 - < este bloco
import re
p = "work/port/coop.c"
s = open(p).read()
def sub(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, f"{old!r}: {n} ocorrência(s), esperado {count}"
    s = s.replace(old, new)
sub("#include <stdint.h>\n#include <stdio.h>\n",
    '#include "coop_compat.h"   /* first: winsock2.h before anything pulls in windows.h */\n#include <stdint.h>\n#include <stdio.h>\n')
for inc in ("unistd.h", "sys/socket.h", "netinet/in.h", "arpa/inet.h", "sys/syscall.h", "execinfo.h"):
    sub(f"#include <{inc}>\n", "")
sub("static uint32_t ms_now_c(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }",
    "static uint32_t ms_now_c(void) { return coop_mono_ms(); }")
sub("static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }",
    "static uint64_t now_ns(void) { return coop_mono_ns(); }")
sub("static uint32_t ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }",
    "static uint32_t ms_now(void) { return coop_mono_ms(); }")
sub("(int)syscall(SYS_gettid)", "coop_tid()", count=s.count("(int)syscall(SYS_gettid)"))
sub("int n = backtrace(bt, 24);", "int n = coop_backtrace(bt, 24);")
sub("usleep(16000);", "coop_sleep_us(16000);")
sub("usleep(500000);", "coop_sleep_us(500000);")
s, n = re.subn(r'setenv\(("PS3RECOMP_COOP_\w+"), "1", 1\)', r'coop_setenv(\1, "1")', s)
assert n == 8, n
sub("    int fd = socket(AF_INET, SOCK_DGRAM, 0);\n",
    '    coop_sock_t fd = coop_udp_open();\n    if (fd == COOP_BAD_SOCK) { fprintf(stderr, "[coop] no udp socket\\n"); return NULL; }\n', count=2)
sub("sendto(fd, &p, sizeof p, 0, (struct sockaddr*)&to, sizeof to);", "coop_sendto(fd, &p, sizeof p, &to);")
sub("ssize_t n = recv(fd, &p, sizeof p, 0);", "long n = coop_recv(fd, &p, sizeof p);")
sub("(ssize_t)sizeof p", "(long)sizeof p")
for bad in ("syscall(", "clock_gettime", "usleep(", "backtrace(bt", " setenv(", "ssize_t"):
    assert bad not in s.replace("coop_backtrace(bt", ""), bad
open(p, "w").write(s)
print("coop.c: coop_compat.h applied")
```

Depois: `cmake -S work/port/liftless -B /tmp/ll -DPS3RECOMP_DIR=ps3recomp
-DINFAMOUS_COOP=ON && cmake --build /tmp/ll` (Linux) e o CI mostram o resto.
Conferido com a cópia de 12/11 19h: Linux (gcc 16, clang), Windows
(`x86_64-windows-gnu`) e macOS (`aarch64-macos`) compilam; sobram só os avisos
de funções sem uso (`net_send`, `net_recv`, `obs_event`, `obs_hero_native`).

## Dependência do toolkit

`coop_netplay.c` chama `cellPad_remote_set` e `cellPad_host_peek`, que hoje só
existem no **working tree** do fork (`libs/input/cellPad.c`, não commitado). O
`work/patches/ps3recomp.patch` é gerado do `HEAD` do fork
(`scripts/make_patch.sh`), então um build com o mod a partir do patch não linka
até isso ser commitado no fork e o patch regenerado. O build local, que usa o
fork direto, não é afetado.
