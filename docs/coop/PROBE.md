# Sonda do herói (medido ao vivo, 12/11/2026)

`PS3RECOMP_COOP_PROBE=1 work/play.sh` liga `work/port/coop.c`: observadores nos
construtores `CHero::CHero` (0x14E914) e `CNpc::CNpc` (0x1E0900), que só
registram `this` e deixam o código liftado rodar. Os dois endereços entram em
`PROBES` de `work/tools/ppu_native_entries.py` (o lift precisa ter o gancho).

## Medido

- O herói é um único `CHero`, no endereço de guest `0x493D5E90` nessa sessão
  (acima de 1 GB: o espaço de guest é maior que 0x40000000). Primeira palavra
  = vtable `0x8DD9F8`, confirmando a classe. O endereço muda a cada boot.
- 28 `CNpc` foram construídos no carregamento do save (0x49E7A090 em diante,
  passo ~0x1AE00).
- O ponteiro `[0x9BFC74]` que FEASIBILITY.md dava como candidato do herói é um
  contador de frames. Descartado.

## Posição: confirmada

`CHero + 0x90` é um vetor `float x, y, z, w` em big-endian, com w = 1.0.
Parado ficou fixo (-48229.54, 9247.45, 0.137). Andando em linha reta variou de
forma contínua (x de -48883 a -54538 em 8 s, ~800 por segundo; a unidade parece
ser o centímetro). Durante combate os valores saltam: o herói dá dash, pulo e
recuo, não é erro de leitura.

## Fantoche e rede (medido, 12/11/2026)

`PS3RECOMP_COOP_PUPPET=1` move um NPC (o `CNpc` mais próximo, vtable 0x8E0908)
chamando o `CXo::set_pos` (0x46C884) do próprio jogo, uma vez a cada 100 ms
(`PS3RECOMP_COOP_GAP_MS`), a partir do início de `func_000DF64C`, na thread que
criou o herói, 30 s depois da criação (o save ainda carrega antes disso).
`PS3RECOMP_COOP_SEND=ip:porta` e `PS3RECOMP_COOP_RECV=porta` ligam a posição
do herói de uma instância à outra por UDP (Tailscale).

Três jeitos de chamar `set_pos` que travaram a thread principal (laço de
`lwarx/stwcx` que nunca termina): de dentro do `get_pos`, em outra thread, e
com uma cópia do `ppu_context`. O que funcionou: o contexto real da thread,
guardado antes e restaurado depois, num ponto limpo do laço principal.

PC e ROG viram um ao outro andando, como um civil deslizando em pose.
Falta: animação, aparência do Cole, direção, e tudo que não é posição.

## Como chegar a um Cole de verdade (lido do código, nada testado)

- `CHero::Create` (0x6BCEE4) é fábrica simples: `Create(heap)` aloca 0x2BC0 bytes
  com `func_000AE198(heap, size, align)` e chama o construtor (0x14E914). Um
  `CHero` assim nasce vazio: modelo, esqueleto e poderes vêm das propriedades
  que o carregador do nível grava depois (`set_*`). O construtor não grava
  nenhum global de herói.
- `CDoppelganger` (WRAP/UNWRAP, ADD_JOINT_MAP, ADD_PARADIGM) é o mecanismo de
  retarget de esqueleto do jogo. `CIceShell::set_DOPPELGANGER` e
  `CPlagueManager::set_DOPPELGANGER_FACTORY` mostram que o jogo já faz um
  segundo personagem copiar a pose do Cole.
- Caminhos possíveis para o Cole remoto: (a) um `CHero` extra preenchido
  copiando as propriedades do herói local; (b) um `CNpc` com o modelo do Cole,
  recebendo a pose pela rede via `CDoppelganger`; (c) trocar o pacote de
  personagem (`CWaitCharPacks`) do NPC fantoche.
- Animação do herói por rede: o estado não saiu da correlação com a velocidade
  (só contadores). Precisa ler `CAnimation` (`set_CURRENT_CLIP`, `set_MASTER_SPEED`).
