# Co-op online: a sessão (o amigo joga no mundo do host)

O amigo, longe, roda o **mesmo executável** em modo JOIN: não boota o jogo, abre só uma janela
com a visão do P2 (vídeo, [REMOTE_VIDEO.md](REMOTE_VIDEO.md)) e manda o controle dele de volta.
No host, esse controle entra no pad 1, onde o clone do modo stream já lê (`coop.c`,
`claim_pad1`). Um mundo só, o do host.

Arquivos: `work/port/coop_session.{c,h}` (protocolo, threads, endereços locais),
`work/port/ui.cpp` (ícone de Wi-Fi, painel, janela JOIN, `port_coop_boot`),
`work/port/main.cpp` (`--join`), `work/port/settings.{h,cpp}` (`[coop]`),
`work/port/tests/coop_session_test.c`. Contrato com o vídeo: `work/port/coop_remote.h`.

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
3. No painel, **Copiar** ao lado do endereço Tailscale e mande para o amigo.

Sem UI: `PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_REMOTE=host PS3RECOMP_COOP_HOST=47100 work/play.sh`.

### Amigo (JOIN)

- No painel: endereço do host → **Conectar** (o processo reabre como convidado), ou
- `MyGameRecomp --join 100.94.17.13` (`--join=[fd7a:115c:a1e0::1]:47100`, ou
  `PS3RECOMP_COOP_JOIN=...`). Não precisa do disco nem do ELF.

Na janela do convidado: controle (ou WASD/IJKL/Espaço/Shift/F/E, botões do mouse = R1/L1),
**F2** ou **Esc** abre o painel (com o painel aberto o pad vai neutro para o host), **F11** tela
cheia. O endereço fica gravado em `user/settings.ini` (`[coop] peer`).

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

## Protocolo (UDP, um host, um amigo)

Cabeçalho de 28 bytes congelado entre versões (magic `CSES`, proto, tipo, flags, perda medida,
sessão, seq, ts, eco do ts do outro + atraso, tamanho) + payload + FNV-1a de 32 bits.
IPv6 dual stack no host (cai para IPv4 se não houver IPv6).

| Tipo | Sentido | Conteúdo |
|---|---|---|
| HELLO | amigo → host | nonce, porta de vídeo do amigo, qualidade pedida, build id, nome |
| WELCOME | host → amigo | nonce, resolução/fps/kbps/preset, split, build |
| REJECT | host → amigo | motivo (protocolo, build, ocupado) + build do host (layout fixo) |
| INPUT | amigo → host, 120 Hz | seq da amostra mais nova + as 4 últimas amostras (botões, 4 eixos), qualidade, kbps recebidos |
| STATE | host → amigo, 20 Hz | kbps enviados, preset, split |
| DISCONNECT | qualquer | motivo (3 cópias) |

- **Build**: `if2-<commit>-p<proto>` (commit do `cmake` configurado). Diferente → REJECT com os
  dois builds na mensagem. `PS3RECOMP_COOP_ANY_BUILD=1` no host aceita outro build.
- **Ping**: todo datagrama ecoa o ts mais novo do outro lado e há quanto tempo chegou; RTT
  suavizado 1/8. **Perda**: buracos de seq nos últimos 5 s, cada lado manda a sua; o painel
  mostra a maior.
- **Perdido**: 3 s sem nada. O amigo reenvia HELLO a cada 1 s (mesmo nonce, mesma sessão) até
  voltar; o host guarda a vaga e aceita de volta (ou outro amigo). Sem resposta ao primeiro
  JOIN em 20 s, desiste com a mensagem.
- **Entrada**: cada INPUT carrega as 4 últimas amostras, então até 3 datagramas seguidos perdidos
  não custam nada; o host aplica as amostras novas em ordem, conta as que nunca viu, segura cada
  botão apertado por pelo menos 50 ms (dois quadros) e alimenta `cellPad_remote_set(1, ...)`
  (no máximo a cada ~5 ms, e a cada 100 ms mesmo parado). Toque entre duas amostras: o amigo
  manda o OU dos botões vistos desde a amostra anterior.
- **Vídeo**: o host chama `cv_host_set_local_port(porta+1)` e `cv_host_start(ip do amigo,
  porta de vídeo do amigo, preset)` ao conectar/voltar/trocar o preset, `cv_host_stop` ao
  perder/acabar, e pede IDR quando o amigo repete o HELLO. O amigo: `cv_client_start_to(porta de
  vídeo, "ip do host:porta+1")`. kbps no ícone: `cv_get_stats` uma vez por segundo.
  Presets: Leve 960x540@30 2,5 Mb/s, Equilibrada 1280x720@60 6 Mb/s, Alta 1920x1080@60 12 Mb/s;
  vale o menor entre o do host e o pedido pelo amigo, e muda na hora.

## Configuração (`user/settings.ini`)

```ini
[coop]
port = 47100          ; o vídeo usa +1
peer = 100.94.17.13   ; o último endereço usado em Conectar
quality = 1           ; 0 leve, 1 equilibrada, 2 alta
split = 0             ; host: tela dividida também na janela dele
icon = 1              ; ícone sempre (0: só durante uma sessão)
overlay_in_video = 0  ; reservado: o vídeo captura antes da UI, o painel nunca vai para o amigo
```

Variáveis: `PS3RECOMP_COOP_HOST`, `PS3RECOMP_COOP_JOIN`, `PS3RECOMP_COOP_VIDEO_PORT` (porta de
vídeo do amigo), `PS3RECOMP_COOP_ANY_BUILD`.

## Logs esperados

Host:
```
[coop session] hosting on UDP 47100 (IPv6+IPv4), build if2-c998d459b5-p1, video preset Equilibrada (720p 60)
[coop session] friend 100.87.111.54:51234 (amigo) connected: session 0x..., video -> 100.87.111.54 port 47101, ...
[coop session] video to 100.87.111.54:47101 1280x720@60 10000 kbps: started
[cellPad] port 1 is fed by the host program from now on
[coop session] friend 100.87.111.54:51234: rtt 23 ms, loss 0.0% here / 0% there, input 120/s, video 5980 kbps here, ... (a cada 10 s)
[coop session] friend ... lost (3001 ms silent): waiting for them to come back
[coop session] friend ... is back (session 0x...)
[coop session] refused 1.2.3.4:5 (x): build if2-outro-p1, this host runs if2-c998d459b5-p1
[coop session] friend ... left (session 0x...): waiting for a friend
```
Amigo:
```
[coop join] JOIN mode: no game here, the host's world in this window (build if2-c998d459b5-p1)
[coop session] joining 100.94.17.13 -> 100.94.17.13:47100 (build ..., video on port 47101)
[coop session] connected to 100.94.17.13:47100: session 0x..., video 1280x720@60 10000 kbps (preset 1)
[coop session] host 100.94.17.13:47100 lost (3002 ms silent): reconnecting
[coop session] reconnected to 100.94.17.13:47100: ...
[coop session] REFUSED by ...: Versão diferente: o host roda ... e você ....
```

## Testes

`work/port/tests/run_coop_net_test.sh` (ou `ctest -R coop_session` no build liftless), em
localhost: parsing de endereço, handshake IPv4 e IPv6 (pulado sem `::1`), build diferente
recusado com os dois nomes, host ocupado, host que sai, `any_build`, endereço inválido, ping < 50
ms, DISCONNECT nos dois sentidos, link perdido e de volta nos dois sentidos, entrada com 1 em 3
datagramas perdidos (300 amostras em ordem, sem buraco, todos os toques de 1 amostra), buraco de
4 datagramas = exatamente 1 amostra perdida, e o enviador automático a ~120 amostras/s com um
toque entre duas amostras. ~4 s.

## O que falta

- Nada disso rodou ponta a ponta numa partida: a janela JOIN, o painel e o ícone só foram
  compilados (build completo e liftless) e a sessão testada em localhost.
- Áudio do host não vai para o amigo.
- Hospedar reinicia o jogo (ganchos do `coop.c` no construtor); o clone existe desde o boot e
  fica parado no pad 1 até o amigo entrar.
- Sem autenticação nem criptografia na sessão: quem alcança a porta com o mesmo build entra. O
  portão é a ACL do Tailscale.
- No JOIN, gatilhos L2/R2 são digitais e o mouse não move a câmera (WASD/IJKL/controle).
- Windows: compila (checado com clang + headers MinGW); macOS não foi compilado aqui.
