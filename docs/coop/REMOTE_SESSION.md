# Co-op online: a sessão (o amigo joga no mundo do host)

O amigo, longe, roda o cliente JOIN — o `infamous_join` (sem nada do jogo, pode ser distribuído:
[JOIN_CLIENT.md](JOIN_CLIENT.md)) ou o próprio executável do jogo com `--join`: não boota o jogo,
abre só uma janela com a visão do P2 (vídeo, [REMOTE_VIDEO.md](REMOTE_VIDEO.md)) e o som do jogo
([REMOTE_AUDIO.md](REMOTE_AUDIO.md)), e manda o controle dele de volta.
No host, esse controle entra no pad 1, onde o clone do modo stream já lê (`coop.c`,
`claim_pad1`). Um mundo só, o do host.

Arquivos: `work/port/coop_session.{c,h}` (protocolo, threads, endereços locais),
`work/port/coop_auth.{c,h}` (código de pareamento: SHA-256/HMAC/PBKDF2), `work/port/ui.cpp`
(painel do host, `port_coop_boot`), `work/port/coop_join.cpp` (a janela JOIN),
`work/port/coop_netui.{h,cpp}` (ícone, linhas de estado, controles de som: os dois usam),
`work/port/main.cpp` (`--join`), `work/port/join/` (o `infamous_join`),
`work/port/settings.{h,cpp}` (`[coop]`), `work/port/tests/coop_session_test.c`. Contrato com o
vídeo: `work/port/coop_remote.h`.

## Usar

### Host

1. No jogo (ou na tela inicial): clique no ícone de Wi-Fi no canto superior esquerdo, ou **F2**,
   ou **Select+Triângulo** segurados meio segundo, ou F1 → aba **Online**. Na tela inicial
   também há **JOGAR ONLINE**.
2. **Hospedar** (porta UDP, padrão 47100). O jogo reinicia com o co-op ligado
   (`PS3RECOMP_COOP_MODE=stream`, `PS3RECOMP_COOP_REMOTE=host`, `PS3RECOMP_COOP_VIEW2=1`,
   `PS3RECOMP_COOP_SPLIT=1` se "Tela dividida aqui também", `PS3RECOMP_COOP_HOST=<porta>`) e
   continua o save mais recente. Reinicia porque o `coop.c` registra os ganchos no construtor,
   antes do jogo rodar; num processo já com esses três ligados, Hospedar só abre a porta.
3. No painel aparece o **código** do host (8 caracteres, `K7QX-M2PD`; criado na primeira vez e
   guardado em `[coop] code`; **Novo código** troca). **Copiar** ao lado do endereço Tailscale
   copia endereço e código juntos (`100.94.17.13#K7QX-M2PD`): mande para o amigo. Sem o código
   ninguém entra.

Sem UI: `PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_REMOTE=host PS3RECOMP_COOP_HOST=47100 work/play.sh`
(o código vem de `PS3RECOMP_COOP_CODE` ou de `[coop] code`, e sai no log:
`[coop session] pairing code K7QX-M2PD`).

### Amigo (JOIN)

- `infamous_join 100.94.17.13#K7QX-M2PD` (o pacote do [JOIN_CLIENT.md](JOIN_CLIENT.md):
  `Jogar-Online.sh/.bat/.command`), ou sem argumento e cola no painel; ou
- no jogo: endereço e código → **Conectar** (o processo reabre como convidado), ou
- `MyGameRecomp --join 100.94.17.13 --code K7QX-M2PD` (`--join=[fd7a:115c:a1e0::1]:47100`,
  `PS3RECOMP_COOP_JOIN=...`, `PS3RECOMP_COOP_CODE=...`). Não precisa do disco nem do ELF.

Endereço e código ficam em `user/settings.ini` (`[coop] peer`, `peer_code`): da segunda vez
basta abrir.

Na janela do convidado:
- **Controle**: tudo, com **L2/R2 analógicos** (o curso vai inteiro para o `PRESS_L2/R2` do
  pad 1 do host via `cellPad_remote_set2`; o bit digital acende a partir de ~12%).
- **Teclado e mouse** como P2: WASD anda, **o mouse mexe a câmera** (velocidade do mouse →
  analógico direito, sensibilidade no painel; o ponteiro some enquanto a janela tem o foco e o
  painel está fechado), esquerdo = R1, direito = L1, meio = R3, Q/R = R2/L2, Espaço/Shift/F/E
  = X/O/□/△, IJKL também giram a câmera.
- **Painel**: F2 ou Esc; no controle, **Guide**, o **touchpad** (DualShock 4/DualSense) ou
  **Select+Triângulo** segurados meio segundo (esse par não vai para o host enquanto está
  apertado); fecha com Bolinha/B ou Start. Com o painel aberto o pad vai neutro para o host.
  Navega com o controle (ImGui). Tem som liga/desliga e volume, mouse/câmera, qualidade.
- **Estado na tela**: "Conectando a ...", "Sem sinal — reconectando (N s)" com a imagem
  escurecida, "Sem sinal de vídeo há N s" (sessão de pé, imagem parada), o erro quando cai.
- **F11** tela cheia.

## Pelo Tailscale (amigo longe, atrás de CGNAT)

1. O host convida o amigo: admin console → **Users → Invite users** (o amigo entra na tailnet),
   ou **Machines → (o PC do host) → Share** (só aquela máquina). O amigo instala o Tailscale e
   loga.
2. ACL (admin console → **Access controls**), liberando UDP 47100-47101 do amigo para o host:

   ```json
   {
     "grants": [
       { "src": ["amigo@exemplo.com"], "dst": ["host-infamous"], "ip": ["udp:47100-47101"] }
     ],
     "hosts": { "host-infamous": "100.94.17.13" }
   }
   ```

   (sintaxe antiga: `{"action": "accept", "src": ["amigo@exemplo.com"], "proto": "udp",
   "dst": ["host-infamous:47100-47101"]}` em `"acls"`.) Só esse sentido basta: o amigo fala
   primeiro nas duas portas (HELLO da sessão para 47100, hello do vídeo para 47101) e o filtro
   do Tailscale deixa a resposta voltar.
3. O amigo conecta no IP `100.x` do host (o painel mostra; ou `tailscale ip -4` no host).
   Nome MagicDNS também serve (`pc-do-host.tailXXXX.ts.net`): a sessão resolve com getaddrinfo.

**CGNAT** (as duas pontas sem IPv4 público, como a Westlink de casa): port forward IPv4 é
impossível. O Tailscale atravessa sozinho (hole punching); se não conseguir, passa pelo relay
DERP — funciona, com mais ping (o ícone fica amarelo/vermelho). `tailscale ping <ip>` mostra se
está direto ou via DERP. Sem Tailscale, só IPv6 com entrada liberada no roteador do host
(`[ipv6]:47100`) ou um relay com IP público (WireGuard + DNAT, como o da VM Oracle).

## Código de pareamento (autenticação)

Sem ele, qualquer um que alcançasse a porta com o mesmo build virava P2 quando o host esperava
(ou o Wi-Fi do amigo caía 3 s), e um HELLO de origem forjada mandava o vídeo para uma vítima
(BUG_HUNT C1). Agora:

- O host mostra um código de 8 caracteres (alfabeto sem 0/O/1/I, 40 bits). Os dois lados
  derivam a mesma chave de 32 bytes: PBKDF2-HMAC-SHA256, 20000 rodadas, sal fixo
  (`coop_auth.c`, sem biblioteca). Um palpite offline sobre um pacote capturado custa 20000 HMACs.
- **Todo datagrama da sessão** (menos REJECT) termina em 16 bytes de HMAC-SHA256 sob essa
  chave; sem ele é descartado (`bad_mac`). Uma janela de replay de 64 seqs descarta cópias
  (`replayed`).
- Endereço novo: um HELLO selado vindo de um endereço que ainda não respondeu **não é aceito**:
  o host responde **CHALLENGE** com um cookie (HMAC do endereço:porta e da janela de 30 s); só um
  HELLO que ecoa esse cookie do mesmo endereço vira o amigo. É aí que o IP de destino do vídeo e
  a porta de vídeo (dentro do HELLO selado) passam a valer — nunca de um pacote não autenticado.
  Um HELLO copiado e mandado de outro lugar ganha só um CHALLENGE que não chega a quem copiou.
- O vídeo usa uma subchave (`cv_set_key`): NACK/KEYREQ/REPORT/HELLO do amigo vão selados e o
  host ignora o que não vem do IP do amigo ou sem selo (BUG_HUNT M5); o amigo só aceita vídeo e
  som do IP do host.
- Respostas a estranhos (REJECT, CHALLENGE) e as linhas de log delas: 2/s por IP (rajada 5),
  uma linha a cada 10 s com quantas foram seguradas (`rate_limited`; BUG_HUNT M6).
- Código errado: REJECT motivo 4, "Código errado: confira o código que aparece no painel Online
  do host." A janela JOIN não tenta de novo sozinha.

## Protocolo (UDP, um host, um amigo)

Cabeçalho de 28 bytes congelado entre versões (magic `CSES`, proto, tipo, flags, perda medida,
sessão, seq, ts, eco do ts do outro + atraso, tamanho) + payload + HMAC de 16 bytes (REJECT e
qualquer datagrama de outro protocolo: FNV-1a de 32 bits, para um build diferente sempre saber
por que foi recusado). IPv6 dual stack no host (cai para IPv4 se não houver IPv6). Protocolo 2.

| Tipo | Sentido | Conteúdo |
|---|---|---|
| HELLO | amigo → host | nonce, porta de vídeo do amigo, qualidade pedida, build id, nome, cookie (96 B) |
| CHALLENGE | host → amigo | nonce do HELLO, cookie para esse endereço |
| WELCOME | host → amigo | nonce, resolução/fps/kbps/preset, split, build |
| REJECT | host → amigo | motivo (protocolo, build, ocupado, código) + build do host (layout fixo) |
| INPUT | amigo → host, 120 Hz | seq da amostra mais nova + as 4 últimas amostras (botões, 4 eixos, L2, R2: 8 B cada), qualidade, kbps recebidos |
| STATE | host → amigo, 20 Hz | kbps enviados, preset, split, som ligado, taxa adaptativa e teto do preset |
| DISCONNECT | qualquer | motivo (3 cópias) |

- **Build**: `if2-<commit>-p<proto>.<rev>`. Os dois lados comparam só `p<proto>.<rev>` (o fio:
  `CS_PROTO_NUM` e `CS_NET_REV`, que sobe com qualquer mudança de formato no vídeo/som também):
  um `infamous_join` de outro commit joga com o host enquanto o fio for o mesmo. Diferente →
  REJECT com os dois builds na mensagem. `PS3RECOMP_COOP_ANY_BUILD=1` no host aceita qualquer.
- **Ping**: todo datagrama ecoa o ts mais novo do outro lado e há quanto tempo chegou; RTT
  suavizado 1/8. **Perda**: buracos de seq nos últimos 5 s, cada lado manda a sua; o painel
  mostra a maior.
- **Perdido**: 3 s sem nada. O host põe o P2 **parado** na hora (pad neutro, porta continua
  plugada; `neutral_feeds`) e espera; o amigo reenvia HELLO a cada 1 s (mesmo nonce) e, a cada
  8 s perdido (`CS_REBIND_MS`), abre um socket novo e resolve o nome de novo (a rede embaixo pode
  ter mudado: Wi-Fi trocou, Tailscale voltou por outra rota); a porta nova passa pelo CHALLENGE.
  O host guarda a vaga e aceita de volta (ou outro amigo). Sem resposta ao primeiro JOIN em
  20 s, desiste com a mensagem — e a janela JOIN tenta de novo a cada 5 s (também quando o host
  encerrou: ele pode só estar reiniciando para hospedar), mas não depois de uma recusa.
- **Entrada parada**: sem INPUT por 250 ms (`CS_INPUT_STALE_MS`) com a sessão de pé (a rajada de
  perda no uplink do log de 12/11, 20%), o P2 também para em vez de seguir no último analógico.
- **Entrada**: cada INPUT carrega as 4 últimas amostras, então até 3 datagramas seguidos perdidos
  não custam nada; o host aplica as amostras novas em ordem, conta as que nunca viu, segura cada
  botão apertado por pelo menos 50 ms (dois quadros) e alimenta `cellPad_remote_set2(1, ..., l2, r2)`
  (no máximo a cada ~5 ms, e a cada 100 ms mesmo parado). Toque entre duas amostras: o amigo
  manda o OU dos botões vistos desde a amostra anterior. Os prazos de "segurar" valem só com o
  bit de "vivo" ligado: com o relógio de 32 bits em ms passando de 2^31 (24,9 dias ligados) um
  prazo zerado não lê mais como futuro (BUG_HUNT C2; o mesmo em `coop_follow.c`).
- **Vídeo**: o host chama `cv_host_set_local_port(porta+1)` e `cv_host_start(ip do amigo,
  porta de vídeo do amigo, preset)` ao conectar/voltar/trocar o preset, `cv_host_stop` ao
  perder/acabar, e pede IDR quando o amigo repete o HELLO. O amigo: `cv_client_start_to(porta de
  vídeo, "ip do host:porta+1")`. kbps no ícone: `cv_get_stats` uma vez por segundo.
  Presets: Leve 960x540@30 3 Mb/s, Equilibrada 1280x720@60 10 Mb/s, Alta 1920x1080@60 25 Mb/s
  (o teto: a taxa real se adapta à rede, [REMOTE_VIDEO.md](REMOTE_VIDEO.md)); vale o menor entre
  o do host e o pedido pelo amigo, e muda na hora. O som vai no mesmo socket do vídeo.

## Configuração (`user/settings.ini`)

```ini
[coop]
port = 47100          ; o vídeo (e o som) usa +1; 1024..65534
peer = 100.94.17.13   ; o último endereço usado em Conectar
quality = 1           ; 0 leve, 1 equilibrada, 2 alta
split = 0             ; host: tela dividida também na janela dele
icon = 1              ; ícone sempre (0: só durante uma sessão)
overlay_in_video = 0  ; reservado: o vídeo captura antes da UI, o painel nunca vai para o amigo
code = K7QX-M2PD      ; host: o código de pareamento (o painel cria e troca)
peer_code = K7QX-M2PD ; amigo: o código do host em peer
volume = 100          ; amigo: som do host, 0..100
mute = 0
mouse = 1             ; amigo: o mouse gira a câmera na janela JOIN
mouse_sensitivity = 1.00
```

Variáveis: `PS3RECOMP_COOP_HOST`, `PS3RECOMP_COOP_JOIN`, `PS3RECOMP_COOP_CODE` (o código: do
host ao hospedar, o digitado ao entrar), `PS3RECOMP_COOP_VIDEO_PORT` (porta de vídeo do amigo,
1024..65535), `PS3RECOMP_COOP_ANY_BUILD`.

## Logs esperados

Host:
```
[coop session] pairing code K7QX-M2PD (the friend types it once; the Online panel shows it)
[coop session] hosting on UDP 47100 (IPv6+IPv4), build if2-c998d459b5-p2.1, video preset Equilibrada (720p 60)
[coop session] friend 100.87.111.54:51234 (amigo) connected: session 0x..., video -> 100.87.111.54 port 47101, ...
[coop session] video to 100.87.111.54:47101 1280x720@60 10000 kbps: started
[cellPad] port 1 is fed by the host program from now on
[coop session] friend 100.87.111.54:51234: rtt 23 ms, loss 0.0% here / 0% there, input 120/s, video 5980 kbps here, ... (a cada 10 s)
[coop session] no input from 100.87.111.54:51234 for 260 ms: P2 at rest until it comes back
[coop session] friend input is back
[coop session] friend ... lost (3001 ms silent): P2 at rest, waiting for them to come back
[coop session] friend ... is back (session 0x...)
[coop session] refused 1.2.3.4:5 (x): build if2-outro-p1, this host runs if2-c998d459b5-p2.1 (0 more held back)
[coop session] refused 1.2.3.4:5 (x): wrong pairing code (37 more held back)
[coop session] friend ... left (session 0x...): waiting for a friend
```
Amigo:
```
[coop join] JOIN mode: no game here, the host's world in this window (build if2-c998d459b5-p1)
[coop session] joining 100.94.17.13 -> 100.94.17.13:47100 (build ..., video on port 47101)
[coop session] connected to 100.94.17.13:47100: session 0x..., video 1280x720@60 10000 kbps (preset 1)
[coop session] host 100.94.17.13:47100 lost (3002 ms silent): reconnecting
[coop session] joining 100.94.17.13 -> 100.94.17.13:47100 (...)     (a cada 8 s perdido: socket novo)
[coop session] reconnected to 100.94.17.13:47100: ...
[coop session] REFUSED by ...: Versão diferente: o host roda ... e você ....
```

## Testes

`work/port/tests/run_coop_net_test.sh` (ou `ctest -R coop_session` no build liftless), em
localhost: parsing de endereço, SHA-256/HMAC/PBKDF2 contra vetores publicados (FIPS 180-4,
RFC 4231, RFC 7914) e a normalização do código, handshake IPv4 e IPv6 (pulado sem `::1`), build
diferente recusado com os dois nomes, outro commit com o mesmo fio aceito, host ocupado, host que
sai, `any_build`, endereço inválido, ping < 50 ms, DISCONNECT nos dois sentidos, link perdido e de
volta nos dois sentidos, entrada com 1 em 3 datagramas perdidos (300 amostras em ordem, sem
buraco, todos os toques de 1 amostra), buraco de 4 datagramas = exatamente 1 amostra perdida, o
enviador automático a ~120 amostras/s; **pareamento**: código errado recusado com a mensagem,
código certo digitado solto (`k7qx m2pd`) entra passando pelo CHALLENGE, o HELLO do amigo copiado
e mandado de outro socket recebe "ocupado" com o amigo jogando e só um CHALLENGE com ele perdido
(o amigo segue com a vaga), HELLO adulterado = código errado, 200 HELLOs forjados → ≤ 6
respostas; **pad**: nada apertado = nada, L2/R2 analógicos chegam ao sink, soltos depois do hold,
P2 parado 250 ms depois do último INPUT e na hora em que o link cai — com o relógio em 0,
cruzando 2^31 ms e cruzando o wrap de 2^32 ms; **rebind**: amigo perdido além de `rebind_ms`
volta por um socket novo e um CHALLENGE. `coop_net_test` cobre `coop_btn_step` em 0x80000010,
0xFFFFFFF0 e 0x7FFFFFF0 (o código antigo falha 9 checagens ali). ~15 s.

## O que falta

- A janela JOIN, o painel, o som e a taxa adaptativa só rodaram em testes (localhost, loopback,
  relógio virtual) e compilados no build completo e no liftless; a primeira partida real
  (PC ↔ ROG Ally, 12/11) foi antes deles.
- Hospedar reinicia o jogo (ganchos do `coop.c` no construtor); o clone existe desde o boot e
  fica parado no pad 1 até o amigo entrar.
- Sem criptografia: o código autentica (ninguém entra, nada é forjado), mas vídeo, som e
  controle vão em claro. Na tailnet o WireGuard já cifra. Os datagramas de vídeo/som do host para
  o amigo não são selados (o amigo só filtra pelo IP do host).
- O rebind resolve o nome de novo para a sessão; o "hello" do vídeo segue para o IP resolvido
  no início (um nome que muda de IP no meio da sessão fica sem imagem até reconectar).
- Windows/macOS: compilam no CI (liftless e `infamous_join`); ninguém jogou neles ainda.
