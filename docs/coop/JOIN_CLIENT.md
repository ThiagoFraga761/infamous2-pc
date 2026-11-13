# infamous_join: o cliente do amigo, sem o jogo

O amigo que entra no mundo do host não precisa do disco: ele só vê o vídeo, ouve o som e manda
o controle. Até agora ele rodava o executável do jogo com `--join` — e esse executável tem o
código do jogo recompilado, que **não pode ser distribuído**. O `infamous_join` é o mesmo modo
JOIN compilado **sem nada do jogo**: pode ir num release.

## O que entra

`work/port/join/join.cmake` (`infamous_add_join`) compila só:

| Arquivo | O quê |
|---|---|
| `join/join_main.cpp` | `main`, `--version`, `--help` |
| `coop_join.cpp` | a janela JOIN (vídeo, banners, painel, controle/teclado/mouse) |
| `coop_netui.cpp` | ícone e linhas de estado (os mesmos do painel do jogo) |
| `coop_session.c`, `coop_auth.c` | a sessão e o código de pareamento |
| `coop_video.c` | recepção, FEC, decoder (FFmpeg), apresentação SDL |
| `coop_audio.c` | recepção, Opus, jitter buffer, SDL audio |
| `settings.cpp` | `user/settings.ini` (endereço, código, volume, mouse) |
| Dear ImGui + backends SDL2/SDL_Renderer | do checkout do ImGui |

Nada de `work/src/recomp` (o lift), do runtime ps3recomp (`ps3recomp_runtime`), do SPU, do
`main.cpp`/`ui.cpp` do jogo. `CV_STANDALONE`/`CA_NO_TAP` tiram até a captura e a derivação de
áudio do host (que estão no fork).

**Verificação**: depois de todo link, `join/check_no_lift.cmake` procura nos símbolos (`nm`) e
nas strings do binário `func_XXXXXXXX` (os nomes do lifter), `ppu_context`,
`g_ppu_func_table`, `ppu_recomp`, `spu_recomp`; achou, o build falha. Também é o teste
`join_no_lift` (ctest) e roda de novo no `make_join.sh` antes de empacotar. Hoje: 1795 símbolos,
nenhum do lift.

## Compilar

- No build do jogo (`-DINFAMOUS_COOP=ON`): o alvo `infamous_join` sai junto
  (`cmake --build port/build-vk --target infamous_join`).
- No liftless (`work/port/liftless -DINFAMOUS_COOP=ON`): também, com os testes `join_no_lift` e
  `join_version`.
- Sozinho (o que o CI faz), só com SDL2, FFmpeg, Opus e um checkout do ImGui:

  ```sh
  cmake -S work/port/join -B build-join -G Ninja -DCMAKE_BUILD_TYPE=Release -DIMGUI_DIR=<imgui>
  cmake --build build-join && ctest --test-dir build-join
  ```

  `JOIN_BUNDLE_RPATH=ON` (padrão): o binário procura as bibliotecas em `./lib` ao lado dele
  (`$ORIGIN/lib`, `@executable_path/lib`).

O build id é o mesmo do jogo (`if2-<commit>-p2.<rev>`), mas o host compara só o protocolo e a
revisão do fio: um `infamous_join` de um release joga com um host compilado de outro commit
enquanto `CS_PROTO_NUM`/`CS_NET_REV` forem iguais.

## Empacotar: `scripts/kit/make_join.sh`

```sh
scripts/kit/make_join.sh <linux|windows|macos> <dir do build> <saída> [--ffmpeg-src <fonte>] [--allow-gpl]
```

Gera `infamous2-join-<plataforma>-<versão>.tar.gz` (`.zip` no Windows) com o binário, as
bibliotecas (libavcodec/libavutil, libopus, SDL2: em `lib/`, ou ao lado do `.exe`), um
`Jogar-Online.sh/.bat/.command`, a licença do FFmpeg e um `LEIA-ME.txt` (uso, licenças, a saída
de `--version`). No macOS reescreve os install names para `@rpath` e assina ad hoc.

### Licenças

- **FFmpeg**: LGPL só se compilado **sem** `--enable-gpl`. O `make_join.sh` lê
  `avcodec_license()` do binário empacotado e **recusa** um libavcodec GPL (o do Fedora/RPM
  Fusion tem x264: GPL 3). `--allow-gpl` empacota mesmo assim, para uso próprio. Ligação
  **dinâmica** de propósito: a LGPL pede que o usuário possa trocar a biblioteca.
- **Opus**: BSD-3-Clause. **SDL2**: zlib. **Dear ImGui**: MIT.

O CI compila o FFmpeg 7.1.1 mínimo, LGPL, só decoder H.264:

```sh
./configure --enable-shared --disable-static --disable-programs --disable-doc \
  --disable-avdevice --disable-avformat --disable-avfilter --disable-swscale --disable-swresample \
  --disable-network --disable-autodetect --disable-everything \
  --enable-decoder=h264 --enable-parser=h264 --enable-parser=hevc
```

(o parser HEVC só pelo código de SEI que o decoder H.264 do 7.1 referencia: sem ele o
libavcodec fica com `ff_aom_uninit_film_grain_params` indefinido). Sem nasm (como foi testado
aqui) usar `--disable-x86asm`, mas o decoder fica bem mais lento: o CI instala nasm.

## CI (`.github/workflows/ci.yml`, job `join`)

Linux (ubuntu-22.04, glibc antiga para rodar em mais distros), macOS (arm64) e Windows (MSYS2
UCRT64): FFmpeg acima, SDL2 e Opus do sistema, `cmake -S work/port/join`, `ctest`
(`join_no_lift`, `join_version`), `make_join.sh`, artefato `infamous2-join-<plataforma>`. Uma tag
`v*` anexa os pacotes ao release junto com os kits.

## Testado aqui (12/11/2026, Fedora)

- `infamous_join` no build do jogo (`build-vk`), no liftless e sozinho: compila sem avisos,
  `check_no_lift` passa.
- FFmpeg 7.1.1 LGPL mínimo (sem nasm) + `make_join.sh linux`: pacote com `lib/libavcodec.so.61`,
  `libavutil.so.59`, `libopus.so.0`, `libSDL2-2.0.so.0`; o binário do pacote resolve tudo de
  `lib/` (`ldd`) e diz `libavcodec 7.1.1, LGPL version 2.1 or later`. Com o FFmpeg do sistema
  (GPL) o script recusa.
- Windows e macOS: só pelo CI (não rodou aqui). A janela em si não foi aberta (sem lançar
  processos gráficos nesta sessão).
