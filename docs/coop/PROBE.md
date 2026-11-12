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

## Posição: ainda não confirmada

Floats que variam no objeto: 0x90 a 0x98 (e cópias em 0xE0, 0x220, 0x280),
0x1534 a 0x1544 (cópias em 0x1BE4, 0x1BF0, 0x1C40). Os saltos eram grandes
demais para um passo de 0,25 s, então a amostra pode ter pego um carregamento.
Falta repetir com o herói correndo reto em campo aberto.
