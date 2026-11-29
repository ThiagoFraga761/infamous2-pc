# Prompts de botão com teclado e mouse

## Pedido
Com teclado e mouse em uso, os prompts do jogo ("Segure [R1] para usar os propulsores
estáticos", rodapés dos menus) mostram a tecla ou o botão do mouse ligado àquele botão,
não o glifo do PS3. Com controle, voltam os glifos do PS3. `[keyboard] prompts =
auto|pad|kbm` (auto por padrão), nas opções de teclado.

## Investigação (dump de texturas, 26/11/2026)
`PS3RECOMP_TEXPACK_DUMP` numa sessão com o menu de pausa aberto (691 texturas).

- Todos os glifos de botão estão em **um atlas**: `5ae03ae85c05d4d1_512x256.png`
  (hash do level 0 + formato + tamanho; o dump decodifica DXT para RGBA). Brancos
  (RGB 255), forma no canal alfa, com o texto vazado (L1/R1 são blocos brancos com
  "L1" em alfa 0). O jogo tinge na hora de desenhar.
- Prova de que o rodapé do menu e os ícones grandes vêm do mesmo atlas: um pack com o
  atlas pintado (cruz verde, círculo magenta) trocou os glifos inline "Selecionar" e
  "Voltar" do menu de pausa. Não há glifo dentro da fonte do jogo (nenhuma textura A8/L8
  de fonte entra no dump, o glifo vem do atlas).
- Células (pixels do atlas, caixa do alfa): L1 248,8-298,42 · L2 314,8-364,42 ·
  R1 380,8-430,42 · R2 446,8-496,42 · R3 335,59-383,107 · L3 203,129-251,177 ·
  círculo 402,64-440,102 · quadrado 460,64-498,102 · triângulo 6,192-44,230 ·
  cruz 64,192-102,230 · START 1,131-58,175 (palavra sobre triângulo) ·
  SELECT 67,131-124,175 (palavra sobre barra).
- Sobra no atlas, **sem substituição ainda**: três cruzetas (setas separadas, variantes
  cinza), duas bolhas de analógico em branco, relâmpago, bandeira, visto, pedestre, "?",
  logo.
- Ainda não visto em jogo: a tela do prompt "Segure R1 ..." (o save de teste está no
  fim do jogo). O R1 grande é o bloco 54x38 do atlas.

## Desenho
1. `libs/input/pad_prompt.h` (puro): último dispositivo usado. Cada dispositivo carimba
   o instante da última entrada que conta: botão que desceu (borda), analógico além de
   44% do curso, mouse com 200 contagens em 120 ms. Vale o carimbo mais novo, mas a
   resposta só muda 600 ms depois da última mudança (sem piscar). Sem entrada alguma:
   teclado se não há controle, pad se há.
2. `libs/input/pad_kbm.h`: `cellPad_kbm_prompt_code_for_button(bit)` escolhe a tecla que
   representa o botão (mouse esquerdo/direito e setas, depois letras e dígitos, depois o
   resto, botões laterais e roda por último).
3. `libs/video/rsx_kbm_glyphs.{h,c}` (puro, sem fonte externa): repinta as células do
   atlas com keycaps no estilo do jogo (bloco branco, rótulo vazado em alfa). Nomes em
   texto (fonte 5x7 embutida); Espaço, Shift, Enter, Backspace, setas e botões do mouse
   são ícones, então nenhum rótulo precisa de tradução.
4. `rsx_draw_engine.c` (`eng_kbmg_*`): o atlas é reconhecido pelo hash ao criar a
   textura; os pixels do jogo são guardados uma vez (512 KB) e a variante é feita dos
   bytes do jogo + bindings (nada do jogo é distribuído). Uma vez por quadro
   (`eng_present`) pergunta o dispositivo e a geração dos bindings; se mudou, cada
   entrada do atlas troca de handle (variante ou volta ao original por
   `eng_texpack_unpack`): uma textura pequena criada e uma liberada, sem disco e sem
   esperar. Um pack do usuário que nomeia o atlas ganha da variante.
5. Opção `[keyboard] prompts` (settings.cpp/ui.cpp), variável `PS3RECOMP_KBM_PROMPTS`.

## Fora do escopo desta leva
Cruzeta (UP/DOWN/LEFT/RIGHT) e glifos de analógico: o atlas não tem uma imagem por
direção, e como o jogo escolhe a variante precisa de verificação em jogo.

## Resultado (26/11/2026)
- Segunda fonte de glifos achada: o menu de Poderes usa texturas 32x32 próprias, uma por
  botão (cruz `88fdb353fb78f4db`, quadrado `c56fac2163765a90`, triângulo `cddb4519f2f3f3e4`,
  R1 `e09e3398202b17ba`, R2 `e483b864e868d92f`), guardadas de cabeça para baixo (o dump as
  mostra invertidas): a variante sai invertida também.
- Verificado em jogo (screenshots nesta pasta): rodapés dos menus, título ("Pressione
  [Espaço] para continuar") e a lista do menu de Poderes (mouse, espaço, F, E, Q).
- Troca medida em GPU real (`PS3RECOMP_KBMG_FLIP=97`, alterna a cada 97 quadros): para teclas
  0,08 ms (3,3 ms na primeira, que monta a imagem); de volta ao pad 2,2-3,1 ms (re-envia a
  textura do jogo). Nenhum disco, nenhuma espera.
- Troca automática confirmada numa sessão Xvfb: pad (arquivo de pad) -> tecla pressionada ->
  `keys`; botão do pad -> `pad`.
- Não feito: cruzeta (UP/DOWN/LEFT/RIGHT), glifos de analógico, a foto do controle dos
  tutoriais do cais (textura 512x512 `75982c691fcd607f`) e o ícone grande do tutorial
  "Segure R1 ..." (não alcançado: o save de teste já passou dele). São mais texturas por
  nome, na mesma tabela.
