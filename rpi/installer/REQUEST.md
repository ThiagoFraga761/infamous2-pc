# Installer: Setup de um clique, em todas as plataformas

Estado em 20/11/2026. Pedido: um instalador que leve alguém do zero ao jogo
rodando, cobrindo o que o projeto não cobre hoje, com tela melhor e caminho até
mobile. O installer do Sami Enazi (`SamiEnazi/infamous2-port`, MIT) é só
referência de fluxo; nenhum código dele é copiado, e o que for adaptado entra
no `CREDITS.md` com a licença.

## O que falta hoje (lacunas)

| Lacuna | Hoje | Alvo |
|---|---|---|
| Um clique | kit + `build-from-my-disc.sh` + toolchain na mão | um Setup que baixa o que falta e compila |
| Entrada do jogo | `EBOOT.elf` já descriptografado via RPCS3 | pasta, `.iso` (inclusive cifrada com disc key) ou `.pkg` + `.rap` |
| Firmware e update 1.04 | exige RPCS3 instalado | baixados dos servidores da Sony, sem RPCS3 |
| Windows | build cruzado MinGW existe (`scripts/build-windows.sh`), jogo nunca rodou lá | release Windows testada em máquina real |
| Hardware | sem detecção | CPU (AVX2/AVX-512), GPU/driver, RAM, disco; preset Standard / Low-end |
| Progresso | log no terminal | etapas com porcentagem e tempo restante |
| Pasta portátil | caminhos soltos | tudo numa pasta que pode mudar de disco/PC |
| Handhelds (Deck, ROG Ally) | nada específico | UI navegável por controle e toque, perfil de energia |
| Atualização | manual | checagem de release e update in-place |
| Mobile | nada | veredito de viabilidade abaixo |

O que já temos e o installer do Sami não tem: mods (co-op, upscale, remaster),
mod manager, ultrawide Hor+, batching Vulkan, dublagem PT-BR. O Setup deve
expor isso, não escondê-lo.

## Arquitetura proposta

Um único app C++ com Dear ImGui + SDL2 (a mesma stack do launcher em
`work/port/ui.cpp`), em vez de um wizard por plataforma (o do Sami é C#
WinForms + PowerShell, só Windows). Motivos:

- um código para Windows, Linux e Steam Deck;
- navegação por gamepad e toque já vem do ImGui/SDL2, que é também o caminho
  para telas pequenas;
- sem runtime extra (.NET, PowerShell) para o usuário.

Núcleo sem UI (`setup_core`, testável por linha de comando): detectar hardware,
validar o jogo (hash do `EBOOT`, versão 01.00 + update 1.04), baixar com SHA-256
fixado, descriptografar, liftar, compilar, empacotar a pasta portátil. A UI só
chama o núcleo.

## Fases

1. **Núcleo + CLI no Linux.** Detecção de hardware, validação do jogo, download
   com hash, pasta portátil. Verificável aqui (esta máquina é Linux).
   *Feito em 20/11/2026:* `tools/setup/` (`infamous2-setup detect | check-game |
   fetch | init`, saída `--json`), SHA-256 próprio, `work/tests/setup_core.sh`
   com 40 checagens (hash contra `sha256sum` de 0 B a 100 MB, dump falso,
   dump real do `disc/`, download https real, pasta portátil). Falta: ligar ao
   `build-from-my-disc.sh` e ao pipeline de lift/build (fase 3 chama isso).
2. **Entrada ISO e decrypt.** *Feito em 20/11/2026:* leitor ISO 9660 + Joliet
   próprio (`iso.cpp`, nomes seguros, limites de profundidade e tamanho),
   `import` de pasta ou `.iso` para `game/PS3_GAME` com hash do `EBOOT.elf`,
   e a interface "cifrado entra, decifrado sai" (`decrypt.cpp`) com o RPCS3
   headless (binário ou flatpak) como motor; testado com o `EBOOT.BIN` real,
   hash igual ao BCUS98125 01.00. **Decryptor próprio: pendente**, porque
   precisa de um arquivo de chaves que o usuário fornece (nenhuma chave entra
   no repositório) e eu não tenho como validar chaves de memória; quando houver
   o arquivo, ele entra como mais um provider, e o hash do `EBOOT.elf` é o
   oráculo de correção. Firmware da Sony e `.pkg` + `.rap`: pendentes (mesmo
   motivo: dependem de chaves).
3. **Tela do Setup (ImGui).** *Feito em 20/11/2026:* `infamous2-launcher`
   (SDL2 + ImGui, `tools/setup/launcher.cpp`): quatro etapas (PC, jogo,
   instalar, jogar), progresso com ETA, log, EN/PT-BR, tema Hero/Infamous,
   gamepad/teclado/toque, arrastar e soltar pasta/.iso. Instala sem cliques com
   `--auto-install`; testes em `work/tests/setup_launcher.sh`. Não coberto:
   uma build completa de ponta a ponta (só até o `--check` do kit).
4. **Windows.** Rodar o jogo de verdade (hoje só há teste sob Wine), release
   zip, Setup.exe. Depende de uma máquina Windows ou de alguém que teste.
5. **Handhelds.** Perfil Steam Deck / ROG Ally (Bazzite, na `rogally`), TDP e
   limite de fps.
6. **Mobile: só spike.** Ver veredito.

## Mobile: veredito de viabilidade

**NO-GO para Android/iOS agora; GO para um spike de ARM64.** Razões medidas ou
lidas no repositório:

- Na área pesada a thread principal, a do RSX, a de gravação e os SPUs ficam
  todos em 85–91% de CPU numa máquina de 16 threads (ROADMAP, "Teto de CPU").
  Um SoC de celular não tem esse teto livre.
- Os jobs SPU nativos e o `PORT_SPU_MARCH=x86-64-v3/v4` são x86 (SSE/AVX). Em
  ARM64 cairiam no interpretador/código traduzido genérico, que é mais lento,
  ou exigiriam reescrita em NEON.
- O jogo ocupa cerca de 9 GB e a memória guest passa de 1 GB.
- Não há como compilar no aparelho (o lift gera ~1,7 GB de C e a build pede
  ~14 GB de RAM); a compilação teria de ser no PC, com o aparelho só rodando.

Caminho honesto, em ordem de risco crescente: x86 handhelds (Deck, ROG Ally) →
Windows on ARM / Linux ARM64 (Snapdragon X) → Android. O spike mede o
frame time do port em ARM64 num alvo real antes de prometer qualquer coisa.

## Decisões em aberto (do Thiago)

- Começar pela fase 1 (núcleo Linux, verificável hoje) ou pela fase 4 (Windows,
  que precisa de máquina de teste)?
- Há uma máquina Windows de teste?
- Hospedagem dos downloads da Sony: só baixar no momento do Setup (como o
  Sami), nunca redistribuir.
