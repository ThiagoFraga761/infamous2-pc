# v0.3.0

Windows, FSR 4, mods mais fáceis de criar, botões de teclado e mouse e pular
cutscenes. O texto completo está no [CHANGELOG](../CHANGELOG.md).

- **Windows**: o jogo roda no Windows 10/11 (testado num ROG Xbox Ally X).
  Corrigidos os crashes e travamentos que só aconteciam lá.
- **FSR 4** como opção de upscaling (placas AMD RDNA 4; no Ally, FSR 1 continua
  o padrão por custar menos).
- **Engasgos**: o pico de 100 para 10 fps vinha da busca de controles USB da
  SDL; desligada.
- **Mods**: kit para criar mods, mods do inFAMOUS Mod Manager instalados de um
  zip, trocar de skin a qualquer momento com prévia.
- **Teclado e mouse**: os ícones de botão mudam para teclas e mouse quando você
  joga com eles.
- **Pular cutscenes** pelo menu de pausa.
- CI verde no Linux, Windows e macOS.

Os anexos são **kits de build** (código-fonte do port e o toolkit já com o
patch) e o **cliente JOIN** do co-op online. Nenhum tem arquivos ou código do
jogo: o jogo é traduzido e compilado no seu computador, a partir da sua própria
cópia (veja `docs/ARQUIVOS_NECESSARIOS.md`). Extraia o kit e rode
`build-from-my-disc` do seu sistema.
