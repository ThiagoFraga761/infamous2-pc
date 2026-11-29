# Criar mods / Making mods

*Português primeiro, English [further down](#english).* Instalar mods está em [MODS.md](MODS.md); o pacote de
texturas e os shaders do remaster estão em [REMASTER.md](REMASTER.md).

---

# Português (pt-BR)

Uma pasta de mod em `mods/<nome>/` carrega tudo junto, liga e desliga na aba **Mods** (launcher e F1) e segue a ordem
da lista (o último ligado vence):

```
mods/MeuMod/
  mod.json            identidade (game: "inf2"); com ele o mod vira um zip instalável
  textures/           texturas por hash: <16 hex>_<w>x<h>.png ou .dds BC7
  shaders/            vs_<hash>.hlsl|.patch, ps_<hash>.hlsl|.patch
  patches/*.ini       patches de dados (valores na memória do jogo, sem compilar)
  files/              arquivos soltos que espelham o USRDIR (movies/*.bik...), e o formato do Mod Manager
                      (.xpps inteiros, texture_patches/, xpps_patches/)
  modular.json        opções (opcional); a pasta de uma opção também pode ter textures/ e shaders/
```

Nada é obrigatório: um mod pode ter só `textures/`. `user/texpack/` e `user/shaders/` continuam funcionando como
antes e **vencem qualquer mod** (são sua pasta de testes).

## 0. A ferramenta: `work/tools/modkit.py`

Só Python 3, sem dependências. Do diretório do repositório:

```bash
python3 work/tools/modkit.py new MeuMod --author eu       # cria mods/MeuMod/ com modelo (use --files para files/)
python3 work/tools/modkit.py validate MeuMod              # confere como o port lê (use --strict para avisos falharem)
python3 work/tools/modkit.py pack MeuMod                  # mods/MeuMod-0.1.0.zip, pronto para compartilhar
python3 work/tools/modkit.py dump-help                    # como exportar texturas e shaders
```

`<mod>` é uma pasta ou o nome dentro de `mods/` (`--mods-dir`, `$PS3_MODS_DIR` ou `./mods`). O `validate` confere:
`mod.json` e `modular.json`; nomes de arquivo (ASCII, sem `..`, sem nomes de dispositivo); programas (recusados);
nome, tamanho e formato de cada textura (PNG de verdade; DDS DX10 BC7, uma imagem 2D); blocos `@@ find/replace/end` dos
patches de shader; a sintaxe dos patches de dados e a regra do segmento de código; os limites do zip (20.000
arquivos, 512 MB por arquivo, 2 GB); e **conflitos com os outros mods da pasta**. Erro = o port recusaria; aviso = vale
olhar. Código de saída 1 se houver erro.

As regras vêm do próprio port (`work/port/modfmt.cpp`, `modpatch.cpp`, os carregadores do toolkit) e
`work/tests/modkit_test.py` confere a cópia em Python contra o C++.

## 1. Mod de textura

O jogo nomeia cada textura 2D pelo hash dos bytes do nível 0 + formato + tamanho; o mesmo nome em qualquer lugar do
jogo e em toda execução.

1. **Exportar.** Aba Mods > Remaster > *Exportar texturas* (ou `[mod.remaster] texture_dump = 1`, ou só nesta execução
   `PS3RECOMP_TEXPACK_DUMP=user/texdump`). Jogue; cada textura vista vira `user/texdump/<16 hex>_<w>x<h>.png`
   (RGBA, nível 0). O port nunca distribui texturas do jogo: o dump é seu. Desligue a exportação depois (custa disco e CPU).
2. **Editar.** Qualquer ferramenta, **mantendo o nome** (o sufixo `_<w>x<h>` é só um rótulo; o tamanho pode mudar: 2x,
   4x...). Um upscaler como o Real-ESRGAN serve.
3. **BC7 (opcional, recomendado para pacotes grandes).** PNG vira RGBA8 na VRAM; BC7 ocupa 1/4:
   `python3 work/port/mods/remaster/tools/texpack_bc7.py <pasta>` (precisa de Pillow e do bc7enc que você compilou;
   veja o cabeçalho do script). Com `.png` e `.dds` do mesmo nome, vale o `.dds`.
4. **Pasta do mod.** Copie para `mods/MeuMod/textures/`. Regras do nome (as do carregador): 16 dígitos hex, depois
   `_`, `.` ou `-`, e a extensão exata `.png`/`.PNG`/`.dds`/`.DDS`. Um `.dds` precisa ser DX10 com DXGI 98 ou 99 (BC7),
   uma imagem 2D (sem cubo nem array), no máximo 16384x16384; sem a cadeia de mips a textura "brilha" ao longe.
5. **Testar.** `modkit.py validate MeuMod`, ligue o mod na aba Mods, abra o jogo. No log:
   `[texpack] 12 replacement(s) in .../mods/MeuMod/textures` e `[texpack] loaded ...` quando o jogo usa a textura.
   Pontos ainda sem textura trocada: a textura só é pedida quando aparece na tela.

Dois mods com a mesma textura: vence o último da lista; a aba Mods e o log (`[mods] clash: texture ...`) avisam.
O carregador (toolkit, `rsx_remaster_texpack.c`) aceita `PS3RECOMP_TEXPACK_DIR=<pasta>[|<pasta>...]` (até 32; a primeira
pasta que tem o nome vence). O port monta a lista: `user/texpack`, depois as pastas dos mods ligados do último para o primeiro.
Cubos, alvos de render e as texturas por quadro do SPU nunca são nomeados (não dá para trocá-los).

## 2. Mod de arquivos

`files/` espelha o `PS3_GAME/USRDIR` do jogo: um arquivo com o mesmo caminho relativo substitui o original (log:
`[fs] mod file: ...`). Serve para arquivos soltos, como os vídeos `movies/*.bik`. O que mora dentro dos `.psarc` (a
maior parte dos dados) se muda pelo formato do Mod Manager, a seguir. Um mod com `mod.json` e `files/` (sem
`modular.json`) também serve arquivos soltos, então dá para empacotar em zip.

```
mods/MeuMod/mod.json
mods/MeuMod/files/movies/cutscene/v_intro.bik     # exemplo de caminho
```

## 3. Mod no formato do Mod Manager

Para o que está dentro dos `.psarc`: `.xpps` inteiros, `texture_patches/<alvo>.xpps/data<OFFSET>_..._<W>x<H>_<DXTn>_m<mips>.dds`
e `xpps_patches/<alvo>.xpps/file_<i>_<abs>[_offset_<o>].bin`, mais `modular.json` para opções. O formato completo e as
verificações estão em [MODS.md](MODS.md#community-mods-the-infamous-mod-managers-format); mods feitos para o Manager
funcionam sem alteração. O `modkit.py validate` confere os nomes desses arquivos com as mesmas regras do port.

## 4. Patches de dados (sem compilar)

`mods/MeuMod/patches/*.ini` escreve valores na memória do jogo, no modelo do `patch.yml` do RPCS3. Exemplo:

```ini
; patches/patches.ini
[pulo_alto]
name = Pulo mais alto
description = multiplica a constante do pulo
default = on                          ; estado antes de o jogador escolher (on)
apply = load                          ; load | after <ms> | frame
expect be32 0x00A1B2C0 = 0x3F000000   ; só aplica se a memória tiver isto agora (versão certa do jogo)
bef32 0x00A1B2C0 = 1.0
be8   0x00A1B2C4 = 1
bytes 0x00A1B2C8 = 3F 80 00 00
```

(O endereço acima é só um modelo.) Uma `[seção]` é um patch (letras, dígitos, `_ - .`), com seu próprio interruptor na
aba Mods, salvo em `[mod.patches.<mod>] <id> = 0|1`. Chaves: `name`, `description`, `author`, `default`, `apply`,
`rodata`, `game` (informativo).

| Linha | Efeito |
|---|---|
| `be8` `be16` `be32` `be64` `0xENDEREÇO = valor` | inteiro big-endian (decimal ou `0x`; negativo vale, em complemento de dois) |
| `bef32` `bef64` `0xENDEREÇO = 1.5` | float big-endian |
| `bytes 0xENDEREÇO = 3F 80 00 00` | bytes crus (até 4096 por linha) |
| `expect <tipo> 0xENDEREÇO = valor` | guarda: todas valem antes da primeira escrita, senão o patch não escreve nada |

**Quando aplica.** `apply = load` (padrão): uma vez, logo depois de o ELF estar na memória e antes de qualquer código
do jogo. `apply = after <ms>`: uma vez, ms depois. `apply = frame`: a cada ~16 ms, para valores que o jogo reescreve
(a guarda é conferida uma vez, na primeira aplicação). Dez segundos depois de um patch "uma vez", o log diz se o valor
continua lá (`still holds ...`) ou se o jogo o mudou (`the game changed ... use apply = frame`).

**Onde pode escrever.** Só na memória principal (`0x00010000-0x0FFFFFFF`). **O código do jogo é recompilado antes de
rodar**: escrever no segmento de código não muda nada, então o port **recusa** o patch (`REFUSED`, no log e na aba Mods).
Nesta versão (BCUS98125 01.00) o segmento executável é `0x00010000-0x008C96E7`; dados e bss ficam em
`0x008D0000-0x00B2DF87` e o heap vem depois. Constantes (`.rodata`) que moram *dentro* do segmento executável tomam efeito,
porque o código lifted lê a memória; o port não distingue código de constante ali, então o autor diz `rodata = yes` no
patch (nenhuma função lifted começa entre `0x6EB250` e `0x7A3B84`: é onde ficam strings e constantes). Um erro em qualquer linha
recusa o patch inteiro (nunca em parte); o resto do arquivo vale.

**Como achar endereços.** Os de RPCS3 (patch.yml de BCUS98125) servem como ponto de partida para dados e constantes; use
sempre `expect` com os bytes originais, para o patch não escrever numa versão errada do jogo. O dump de memória do
debugger do RPCS3 ou do `re_trace` do port mostram o valor atual.

Exemplo verificado no jogo: [docs/examples/patch-skippable-cutscenes/](examples/patch-skippable-cutscenes/).

## 5. Shaders

*Mods > Remaster > Exportar shaders* (`[mod.remaster] shader_dump = 1` ou `PS3RECOMP_SHADER_DUMPDIR=user/shader_dump`)
grava `vs_<hash>.hlsl`, `ps_<hash>.hlsl` e `index.txt` (qual passe é qual). Para mudar um, ponha em
`mods/MeuMod/shaders/` o texto inteiro editado com o mesmo nome (`.hlsl`) ou um `.patch`:

```
@@ find
return color;
@@ replace
return color * 0.9;
@@ end
```

Cada bloco troca a primeira ocorrência; um bloco que não casa é ignorado e logado (`[shader mods] ... a find block does
not match`). F7 no jogo recompila os shaders cujos arquivos mudaram (itere sem reabrir). O hash nomeia o texto que o
decompilador do port gera: se o decompilador mudar, um patch antigo para de casar. Um shader que não compila volta ao
original. Mesmo nome em dois mods: vence o último; `.hlsl` vence `.patch` na mesma pasta.

## 6. Empacotar e compartilhar

```bash
python3 work/tools/modkit.py validate MeuMod
python3 work/tools/modkit.py pack MeuMod        # mods/MeuMod-<versão>.zip
```

O zip é reproduzível e leva só arquivos de mod (`json xpps xpp dds bin png jpg jpeg txt md ini hlsl patch bik`); o resto
fica de fora e o `pack` diz o quê. Quem recebe usa **Mods > Mods da comunidade > Instalar um mod de um zip** (confere o
zip inteiro antes de gravar) ou descompacta em `mods/`. Programas (`.exe`, `.dll`, `.sh`, `.py`...) dentro do zip
fazem o port recusá-lo inteiro, e o `pack` recusa antes. Informe a versão do jogo (BCUS98125 01.00) na descrição
se o mod tiver patches de dados.

## 7. Conflitos

Com mais de um mod ligado, a aba Mods lista no topo o que dois mods mudam ao mesmo tempo, citando os dois e quem vence
(o último da lista; Subir/Descer mudam isso), e o log traz `[mods] clash: ...`. Contam: o mesmo arquivo solto, o mesmo
`.xpps`, a mesma textura por hash, o mesmo shader, o mesmo offset de patch de textura do Manager, bytes de
`xpps_patches` que se sobrepõem e bytes de patches de dados que se sobrepõem. A pasta `user/texpack` e `user/shaders`
vence todos e não entra na lista.

## 8. Referência rápida

| Quero | Faço |
|---|---|
| ver o que o port leu | log: `[mods] <nome>: N texture(s), N shader file(s), N data patch(es)...`, `[modpatch] ...`, `[texpack] ...` |
| patch não aplicou | `[modpatch] ... NOT applied: guard at ...` (outra versão do jogo) ou `REFUSED` (código / fora da memória) |
| textura não troca | o nome casa com a regra? (`validate`); a textura aparece na tela? log `[texpack] loaded` |
| mod não aparece na aba | falta `mod.json`/`mod.ini`, ou a pasta não está em `mods/` (`PS3_MODS_DIR`) |
| testes das regras | `work/tests/modkit_test.py`, `work/port/tests/modpatch_test.cpp`, `modfmt_test.cpp` |

---

<a id="english"></a>

# English

A mod folder `mods/<name>/` carries everything, is switched on and off in the **Mods** tab (launcher and F1) and
follows the list's order (the last enabled one wins):

```
mods/MyMod/
  mod.json            identity ("game": "inf2"); with it the mod becomes an installable zip
  textures/           textures by hash: <16 hex>_<w>x<h>.png or BC7 .dds
  shaders/            vs_<hash>.hlsl|.patch, ps_<hash>.hlsl|.patch
  patches/*.ini       data patches (values in the game's memory, no compiling)
  files/              loose files mirroring USRDIR (movies/*.bik...), and the Mod Manager's format
                      (whole .xpps, texture_patches/, xpps_patches/)
  modular.json        options (optional); an option's folder may also hold textures/ and shaders/
```

Nothing is required: a mod can hold only `textures/`. `user/texpack/` and `user/shaders/` work as before and **win over
every mod** (they are your scratch folders).

## 0. The tool: `work/tools/modkit.py`

Python 3, standard library only. From the repository folder:

```bash
python3 work/tools/modkit.py new MyMod --author me        # makes mods/MyMod/ from a template (--files adds files/)
python3 work/tools/modkit.py validate MyMod               # check it the way the port reads it (--strict: warnings fail)
python3 work/tools/modkit.py pack MyMod                   # mods/MyMod-0.1.0.zip, ready to share
python3 work/tools/modkit.py dump-help                    # how to dump textures and shaders
```

`<mod>` is a folder or a name inside `mods/` (`--mods-dir`, `$PS3_MODS_DIR` or `./mods`). `validate` checks: `mod.json`
and `modular.json`; file names (ASCII, no `..`, no device names); programs (refused); each texture's name, size and format
(a real PNG; a DX10 BC7 DDS, one 2D image); the `@@ find/replace/end` blocks of shader patches; data patch syntax and the
code-segment rule; the zip's limits (20,000 files, 512 MB per file, 2 GB); and **clashes with the other mods in the folder**.
An error is something the port would refuse; a warning is worth a look. Exit code 1 on errors.

The rules are the port's own (`work/port/modfmt.cpp`, `modpatch.cpp`, the toolkit's loaders), and
`work/tests/modkit_test.py` checks the Python copy against the C++.

## 1. A texture mod

The game names each 2D texture by a hash of its level-0 bytes + format + size: the same name anywhere in the game and in
every run.

1. **Dump.** Mods tab > Remaster > *Exportar texturas* (or `[mod.remaster] texture_dump = 1`, or for one run
   `PS3RECOMP_TEXPACK_DUMP=user/texdump`). Play; every texture shown becomes `user/texdump/<16 hex>_<w>x<h>.png` (RGBA,
   level 0). The port never ships game textures: the dump is yours. Switch the dump off afterwards (it costs disk and CPU).
2. **Edit.** Any tool, **keeping the name** (the `_<w>x<h>` suffix is only a label; the size may change: 2x, 4x...). An
   upscaler such as Real-ESRGAN works.
3. **BC7 (optional, recommended for big packs).** A PNG is RGBA8 in VRAM; BC7 is a quarter of that:
   `python3 work/port/mods/remaster/tools/texpack_bc7.py <folder>` (needs Pillow and the bc7enc you built; see the
   script's header). With a `.png` and a `.dds` of one name, the `.dds` is used.
4. **The mod folder.** Copy into `mods/MyMod/textures/`. Name rules (the loader's): 16 hex digits, then `_`, `.` or `-`, and
   exactly `.png`/`.PNG`/`.dds`/`.DDS`. A `.dds` must be DX10 with DXGI 98 or 99 (BC7), one 2D image (no cube map or
   array), at most 16384x16384; without a mip chain the texture shimmers at a distance.
5. **Test.** `modkit.py validate MyMod`, switch the mod on in the Mods tab, open the game. In the log:
   `[texpack] 12 replacement(s) in .../mods/MyMod/textures`, then `[texpack] loaded ...` when the game uses the texture
   (it is asked for only when it is on screen).

Two mods with one texture: the last in the list wins; the Mods tab and the log (`[mods] clash: texture ...`) say so. The
loader (toolkit, `rsx_remaster_texpack.c`) takes `PS3RECOMP_TEXPACK_DIR=<folder>[|<folder>...]` (up to 32; the first folder
that has a name wins). The port builds the list: `user/texpack`, then the enabled mods' folders from the last to the first.
Cube maps, render targets and the SPU's per-frame textures are never named (they cannot be replaced).

## 2. A file mod

`files/` mirrors the game's `PS3_GAME/USRDIR`: a file with the same relative path replaces the original (log:
`[fs] mod file: ...`). Use it for loose files such as the `movies/*.bik` videos. What lives inside the `.psarc` archives (most
of the data) is changed by the Mod Manager's format, next. A mod with `mod.json` and `files/` (no `modular.json`) serves
loose files too, so it can be shipped as a zip.

## 3. A Mod Manager-format mod

For what is inside the `.psarc`: whole `.xpps` files, `texture_patches/<target>.xpps/data<OFFSET>_..._<W>x<H>_<DXTn>_m<mips>.dds`
and `xpps_patches/<target>.xpps/file_<i>_<abs>[_offset_<o>].bin`, plus `modular.json` for options. The full format and checks are
in [MODS.md](MODS.md#community-mods-the-infamous-mod-managers-format); mods made for the Manager work unchanged.
`modkit.py validate` checks these file names with the port's own rules.

## 4. Data patches (no compiling)

`mods/MyMod/patches/*.ini` writes values into the game's memory, modelled on RPCS3's `patch.yml`. Example:

```ini
; patches/patches.ini
[high_jump]
name = Higher jump
description = changes the jump constant
default = on                          ; state before the player picks one (on)
apply = load                          ; load | after <ms> | frame
expect be32 0x00A1B2C0 = 0x3F000000   ; apply only if memory holds this now (the right game version)
bef32 0x00A1B2C0 = 1.0
be8   0x00A1B2C4 = 1
bytes 0x00A1B2C8 = 3F 80 00 00
```

(The address above is only a model.) A `[section]` is one patch (letters, digits, `_ - .`) with its own switch in the Mods tab,
saved as `[mod.patches.<mod>] <id> = 0|1`. Keys: `name`, `description`, `author`, `default`, `apply`, `rodata`, `game`
(informational).

| Line | Effect |
|---|---|
| `be8` `be16` `be32` `be64` `0xADDRESS = value` | big-endian integer (decimal or `0x`; negative is two's complement) |
| `bef32` `bef64` `0xADDRESS = 1.5` | big-endian float |
| `bytes 0xADDRESS = 3F 80 00 00` | raw bytes (up to 4096 per line) |
| `expect <type> 0xADDRESS = value` | guard: every one must hold before the first write, else the patch writes nothing |

**When it applies.** `apply = load` (default): once, right after the ELF is in memory and before any game code runs.
`apply = after <ms>`: once, that many ms later. `apply = frame`: every ~16 ms, for values the game rewrites (the guard is
checked once, at the first apply). Ten seconds after a once-patch the log says whether the value still holds (`still holds ...`)
or the game changed it (`the game changed ... use apply = frame`).

**Where it may write.** Main memory only (`0x00010000-0x0FFFFFFF`). **The game's code is recompiled ahead of time**: a write
into the code segment changes nothing, so the port **refuses** the patch (`REFUSED`, in the log and the Mods tab). In this
version (BCUS98125 01.00) the executable segment is `0x00010000-0x008C96E7`; data and bss are `0x008D0000-0x00B2DF87`, the heap
follows. Constants (`.rodata`) that live *inside* the executable segment do take effect, because the lifted code reads memory;
the port cannot tell code from constants there, so the author says `rodata = yes` on the patch (no lifted function starts
between `0x6EB250` and `0x7A3B84`: that is where strings and constants sit). An error on any line refuses the whole patch (never
part of it); the rest of the file stands.

**Finding addresses.** RPCS3's patch.yml addresses for BCUS98125 are a starting point for data and constants; always add an
`expect` with the original bytes so the patch cannot write on the wrong game version. The RPCS3 debugger's memory view, or the
port's `re_trace`, show the current value.

Example verified in game: [docs/examples/patch-skippable-cutscenes/](examples/patch-skippable-cutscenes/).

## 5. Shaders

*Mods > Remaster > Exportar shaders* (`[mod.remaster] shader_dump = 1` or `PS3RECOMP_SHADER_DUMPDIR=user/shader_dump`) writes
`vs_<hash>.hlsl`, `ps_<hash>.hlsl` and `index.txt` (which pass is which). To change one, put in `mods/MyMod/shaders/` the whole
edited text under the same name (`.hlsl`) or a `.patch`:

```
@@ find
return color;
@@ replace
return color * 0.9;
@@ end
```

Each block replaces the first match; a block that does not match is skipped and logged (`[shader mods] ... a find block does not
match`). F7 in game rebuilds the shaders whose files changed (iterate without reopening). The hash names the text the port's
decompiler writes: if the decompiler changes, an old patch stops matching. A shader that does not compile falls back to the
original. One name in two mods: the last wins; `.hlsl` beats `.patch` within a folder.

## 6. Packaging and sharing

```bash
python3 work/tools/modkit.py validate MyMod
python3 work/tools/modkit.py pack MyMod         # mods/MyMod-<version>.zip
```

The zip is reproducible and carries only mod files (`json xpps xpp dds bin png jpg jpeg txt md ini hlsl patch bik`); the rest is
left out and `pack` lists it. Whoever gets it uses **Mods > Mods da comunidade > Instalar um mod de um zip** (the whole zip is
checked before anything is written) or unzips into `mods/`. A program (`.exe`, `.dll`, `.sh`, `.py`...) in a zip makes the port
refuse it whole, and `pack` refuses first. Name the game version (BCUS98125 01.00) in the description if the mod has data patches.

## 7. Conflicts

With more than one mod on, the Mods tab lists at the top what two mods change at once, naming both and the winner (the last in
the list; Subir/Descer change it), and the log has `[mods] clash: ...`. It counts: the same loose file, the same `.xpps`, the same
texture hash, the same shader, the same Manager texture-patch offset, overlapping `xpps_patches` bytes and overlapping data patch
bytes. `user/texpack` and `user/shaders` win over all and are not listed.

## 8. Quick reference

| I want | I do |
|---|---|
| to see what the port read | log: `[mods] <name>: N texture(s), N shader file(s), N data patch(es)...`, `[modpatch] ...`, `[texpack] ...` |
| a patch did not apply | `[modpatch] ... NOT applied: guard at ...` (another game version) or `REFUSED` (code / outside memory) |
| a texture does not change | does the name match the rule? (`validate`); is it on screen? log `[texpack] loaded` |
| the mod is not in the tab | no `mod.json`/`mod.ini`, or the folder is not in `mods/` (`PS3_MODS_DIR`) |
| tests of the rules | `work/tests/modkit_test.py`, `work/port/tests/modpatch_test.cpp`, `modfmt_test.cpp` |
