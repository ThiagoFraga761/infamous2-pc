# Rede do co-op

## Camada de rede

Arquivos: `work/port/coop_net.h`, `work/port/coop_net.c` (C gnu11, IPv4/UDP, pthreads; no MinGW usa winpthreads, linkar `-lws2_32`). Teste: `work/port/tests/run_coop_net_test.sh`.

### API

```c
int  coop_net_start(const char* send_ip_port /* "ip:porta" ou NULL */, int recv_port /* 0 = não recebe */);
void coop_net_stop(void);                          // para produtores, join, fecha o socket
void coop_net_publish(const coop_state* s);        // thread do jogo, 1x por frame, com o herói local
int  coop_net_remote(coop_state* out, uint32_t now_ms);  // 1 = há estado remoto
void coop_net_stats(coop_net_stat_t* out);         // sent, received, rejected, lost, out_of_order, rtt_ms
uint32_t coop_net_now_ms(void);                    // relógio que remote() espera
```

`coop_state`: `x,y,z`, `vx,vy,vz` (unid./s), `heading` (rad), `stick_x/y` (int8), `buttons` (u16), `anim_clip` + `anim_time_ms` (u16, 0 = desconhecido), `flags` (`COOP_FLAG_AIRBORNE|DEAD|CUTSCENE`), `hero_id` (u32).

Também existe a API por handle (`coop_net_open/close/publish_h/remote_h/stats_h`), na qual o singleton é montado; serve para ter dois endpoints no mesmo processo (testes).

### Comportamento

- Envio: uma thread manda o último estado publicado, no máximo 60 Hz (publicar mais rápido só substitui o estado pendente). Parado por 1 s, manda keepalive (último estado com velocidade zerada, ou pacote sem estado se nunca publicou).
- Recepção: thread própria com `select` de 50 ms; descarta tamanho/magic/versão/checksum errados e floats NaN/Inf (`rejected`).
- Sequência com wrap (diferença assinada de 32 bits): `seq` velho ou repetido vai para `out_of_order`; buracos viram `lost` (e voltam atrás se o atrasado chegar). Se o remetente reinicia (silêncio > 2 s e seq/ts regrediu), o buffer é zerado.
- `coop_net_remote`: renderiza 100 ms atrás do dado mais novo (interpolação linear de posição/velocidade, heading pelo menor arco, campos discretos do snapshot mais próximo); passado do último snapshot extrapola com a velocidade por até 250 ms e depois congela (velocidade 0); sem nenhum pacote há mais de 2 s devolve 0. O offset de relógio remetente→receptor só desce (min-filter) e sobe no máximo 1 ms/s, então o tempo de render nunca anda para trás.
- RTT: cada pacote devolve o `ts` do último recebido e o atraso local; o par que também publica estima o RTT (EMA 1/8). Só receber = `rtt_ms = -1`.

### Pacote (64 bytes, little-endian, serialização campo a campo)

| Off | Tam | Campo |
|---|---|---|
| 0 | u32 | magic `0x54454E43` ("CNET") |
| 4 | u8 | versão (1) |
| 5 | u8 | kind: bit0 eco válido, bit1 sem estado (keepalive) |
| 6 | u16 | echo_delay_ms |
| 8 | u32 | seq |
| 12 | u32 | ts_ms do remetente (momento do `publish`) |
| 16 | u32 | echo_ts_ms |
| 20 | f32 x3 | x, y, z |
| 32 | f32 x3 | vx, vy, vz |
| 44 | f32 | heading |
| 48 | i8 x2 | stick_x, stick_y |
| 50 | u16 | buttons |
| 52 | u16 | anim_clip |
| 54 | u16 | anim_time_ms |
| 56 | u8 | flags |
| 57 | u8 | reservado (0) |
| 58 | u32 | hero_id |
| 62 | u16 | Fletcher-16 dos bytes 0..61 |

Cerca de 3,8 KB/s a 60 Hz.

### Como o coop.c deve chamar

```c
// init (no lugar das threads net_send/net_recv e do coop_pkt)
const char* snd = getenv("PS3RECOMP_COOP_SEND");   // "ip:porta"
const char* rcv = getenv("PS3RECOMP_COOP_RECV");   // porta
coop_net_start(snd && *snd ? snd : NULL, rcv && *rcv ? atoi(rcv) : 0);

// todo frame, thread do jogo
coop_state me = {0};
me.x = rdpos(h,0); me.y = rdpos(h,1); me.z = rdpos(h,2);
// velocidade: a média do histórico de 32 amostras que o coop.c já calcula
me.vx = vx; me.vy = vy; me.vz = vz;
coop_net_publish(&me);

coop_state r;
if (coop_net_remote(&r, coop_net_now_ms())) { /* aplicar r.x/y/z ao clone */ }
else { /* sem parceiro: esconder ou manter o clone parado */ }

// shutdown
coop_net_stop();
```

Notas: usar sempre `coop_net_now_ms()` como `now_ms`; stick/botões/anim podem ficar 0 até o plano A/B de `CLONE_MOTION.md` §7 ser ligado; o filtro de velocidade fica no lado de quem publica.

### Testes

`work/port/tests/run_coop_net_test.sh` compila com `-Wall -Wextra -Werror -DCOOP_NET_TEST` e cobre: ida e volta da serialização e rejeição de pacotes ruins, fora de ordem e wrap de seq/ts, extrapolação parando em 250 ms, silêncio > 2 s, link com 20% de perda e jitter de 0..30 ms (caminho monotônico), e loopback real em 127.0.0.1 com o hook de drop, limite de 60 Hz, keepalive e RTT.
