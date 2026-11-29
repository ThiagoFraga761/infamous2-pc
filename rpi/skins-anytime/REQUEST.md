# Skins do Cole a qualquer hora, com prévia, sem bloqueio

Pedido: trocar a skin (costume) do Cole quando quiser, com uma prévia de verdade, sem depender do
que o save desbloqueou. Código e comentários em inglês, relatório em pt-BR. Escrito antes do código;
as medições entram no fim, em "Resultados".

## O que existia

- Página Skins do F1 (`work/port/ui.cpp`, `page_skins()`): cartão com um círculo colorido no lugar da
  prévia, estados EM USO / LIBERADA / BLOQUEADA, botão "USAR ESTA SKIN".
- A troca é a do próprio jogo: `func_00158A3C(site, idArquivo)` (`SET_CURRENT_SKIN_AND_RELOAD`) grava o
  nome no `CGameState` (0x9F7620), marca o save sujo e recarrega o mundo no mesmo lugar
  (`func_0035E974(0xA26C80)`). Dirigida por `coop_skins_tick` (`work/port/coop_ally.c`), chamada pelo
  tick de frame do `coop.c` (caminho solo e caminho do co-op).
- `PS3RECOMP_COOP_P1_SKIN_FORCE=1` ligava o byte de desbloqueio da skin pedida **na RAM do jogo**: esse
  byte é do save, então o próximo salvamento levava o desbloqueio junto.

## O que bloqueava (achados no código)

1. **Desbloqueio** em três pontos, todos lendo a mesma palavra: a 4ª palavra da entrada da tabela de skins
   (`siteData+0x98`, 16 B por entrada; `-1` = sempre, senão um id para `func_00422AA0(0xABB170, id)`, um byte
   dos flags do save): o menu (`AVAILABLE_SKINS`, 0x158CBC), a escolha (nosso teste em `p1_skin`) e, o mais
   traiçoeiro, a **construção do site** (`func_00158B18`): uma skin cujo desbloqueio falha cai para a primeira
   que passa. Por isso "a skin recarregava e voltava para a padrão".
2. **Só havia tick com herói**: fora de uma fase (menu principal, carregando) `coop_skins_snapshot` devolve 0 e
   a página dizia "O mundo ainda está carregando". Não havia fila: o pedido era descartado se algo desse errado
   e o botão ficava preso 10 s numa janela de tempo da UI, sem saber se a troca terminou.
3. Nada diferenciava "livre" de "numa cena": a troca era disparada em qualquer estado.

## Desenho

### 1. Sem bloqueio e sem tocar o save
A tabela de skins (dados do `CHeroSite`, não é save) tem a palavra de desbloqueio trocada por `-1` **na RAM**,
guardando o valor real ao lado (`skins_patch`, idempotente, a cada frame). Os três pontos acima leem a entrada,
então passam todos. Os flags do save nunca são escritos; o `CGameState` recebe só o que o jogo já grava em
qualquer troca de skin: o nome da skin escolhida. Opção `[coop] skins_all = 1` (padrão), ligável ao vivo na
página; desligada, os valores reais voltam e o jogo recusa a skin que o save não tem. O switch antigo
`..._SKIN_FORCE=1` vira sinônimo (sem escrever flag).
Risco registrado: se o jogo reconstruir a tabela a cada carga de mundo, a construção do site vê o valor real
antes do nosso tick. A página trata: se o mundo novo volta com outra skin, pede de novo uma vez (agora com a
tabela já mexida) e loga qual caso aconteceu; ver "Resultados".

### 2. A qualquer hora, sem soft-lock
Pedido vira fila. O tick só dispara a troca quando o herói pode ser tirado do mundo, por 400 ms seguidos:
o jogador segura o herói (`hero+0x2B4` é o pad 0 `0xA058D0`; pausa, diálogo, cutscene e scripts que pegam o
foco trocam por `0xA065F0`, o pad nulo) e ele não está morrendo (`hero+0x7C0 <= hero+0x7D0`). Fora disso o
estado é `SKIN_WAITING` (a página diz por quê e tem "Cancelar a troca") e a troca sai sozinha quando liberar.
O resultado (`coop_skin_result`: vestiu / não deu) vira toast "Skin aplicada: X" em qualquer tela. Tempo do
reload é medido e logado.

### 3. Prévia de verdade
Escolhido: (a) quadro do próprio jogo, tirado quando a skin acaba de ser vestida (e numa ação "tirar as
prévias de todas as skins" que veste uma a uma e volta para a atual). Fica em `user/skin_previews/<skin>.png`
(256x256, fora do git, `user/` não entra no repositório).
- (b) try-on com "manter / voltar": cada teste custa 2 a 3 s de tela preta e um reload; descartado como forma
  principal, mas a ação em lote faz exatamente isso, uma vez, e guarda o resultado.
- (c) renderizar o modelo fora da tela: precisaria de um segundo mundo/câmera; descartado.
Mecanismo sem tocar `libs/video`: o backend já grava o quadro de saída da cadeia de pós (antes da UI do porte)
como PPM enquanto existir um arquivo "gate" (`PS3RECOMP_VK_POST_SHOT`, `_EVERY=1`, `_GATE`). `settings.cpp`
aponta isso para `user/skin_previews/.shots` (só no build co-op e só se ninguém já usa a variável); a UI cria o
gate, pega o primeiro quadro, remove o gate, recorta o Cole (quadrado de meia altura, câmera atrás dele),
escala para 256 px e grava o PNG; escuro demais (fade) tenta de novo até 3 vezes.
Limite da UI: o slot de imagem aceita uma figura por slot por execução, então as prévias entram em atlas
(slot 1 na primeira abertura, slot 3 quando saem novas); fotos feitas depois disso aparecem na próxima abertura.

### 4. Teclado, mouse e controle; pt-BR
Setas e direcional escolhem; botões em linhas próprias (foco do controle sobe e desce). Textos em pt-BR.

## Fora do escopo
Skin do P2 diferente da do P1 (o jogo carrega um só pacote de skin de herói, `ALLIES.md` 9.2).

## Como verificar
- Linha `[coop skin] unlock table ...` e `[skin status]` no log; flags antes/depois de um autosave pedido
  (`PS3RECOMP_COOP_SKIN_TEST_SAVE=1`), e diff do save copiado (`PS3_SAVEDATA_ROOT`).
- `PS3_UI_TAB=skins PS3_UI_SKIN_BATCH=1` para o lote; capturas em `docs/screenshots/`.
